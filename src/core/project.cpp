#include "project.hpp"
#include "utf8_path.hpp"
#include "json.hpp"

#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

namespace ethdaw {
namespace fs = std::filesystem;

namespace {

std::string instrumentTypeToString(InstrumentType t) {
    return (t == InstrumentType::Vst3) ? "vst3" : "builtin_synth";
}

InstrumentType instrumentTypeFromString(const std::string& s) {
    return (s == "vst3") ? InstrumentType::Vst3 : InstrumentType::BuiltinSynth;
}

std::string trackKindToString(TrackKind k) {
    return (k == TrackKind::Audio) ? "audio" : "midi";
}

TrackKind trackKindFromString(const std::string& s) {
    return (s == "audio") ? TrackKind::Audio : TrackKind::Midi;
}

JsonValue fxSlotToJson(const FxSlot& fx) {
    JsonValue o = JsonValue::makeObject();
    o["id"] = fx.id;
    o["name"] = fx.name;
    o["plugin_path"] = fx.plugin_path;
    o["class_id"] = fx.class_id;
    o["state_file"] = fx.state_file;
    o["enabled"] = fx.enabled;
    return o;
}

std::vector<FxSlot> fxSlotsFromJson(const JsonValue& arr) {
    std::vector<FxSlot> out;
    if (!arr.isArray()) return out;
    for (const auto& o : arr.asArray()) {
        FxSlot fx;
        fx.id = o.at("id").asStringOr("");
        fx.name = o.at("name").asStringOr("");
        fx.plugin_path = o.at("plugin_path").asStringOr("");
        fx.class_id = o.at("class_id").asStringOr("");
        fx.state_file = o.at("state_file").asStringOr("");
        fx.enabled = o.at("enabled").asBool(true);
        out.push_back(std::move(fx));
    }
    return out;
}

JsonValue fxSlotsToJson(const std::vector<FxSlot>& slots) {
    JsonValue arr = JsonValue::makeArray();
    for (const auto& fx : slots) arr.push_back(fxSlotToJson(fx));
    return arr;
}

} // namespace

const InstrumentSlot* Project::findInstrument(const std::string& inst_id) const {
    for (const auto& inst : instruments) {
        if (inst.id == inst_id) return &inst;
    }
    return nullptr;
}

const Track* Project::findTrack(const std::string& track_id) const {
    for (const auto& t : tracks) {
        if (t.id == track_id) return &t;
    }
    return nullptr;
}

Track* Project::findTrack(const std::string& track_id) {
    for (auto& t : tracks) {
        if (t.id == track_id) return &t;
    }
    return nullptr;
}

std::string Project::resolveAssetPath(const std::string& rel_or_abs) const {
    if (rel_or_abs.empty()) return "";
    fs::path p = fsPathFromUtf8(rel_or_abs);
    if (p.is_absolute() || base_dir.empty()) {
        return utf8FromFsPath(p.lexically_normal());
    }
    return utf8FromFsPath((fsPathFromUtf8(base_dir) / p).lexically_normal());
}

Result Project::validate() const {
    if (format_version <= 0) return Result::fail("Invalid format_version");
    if (sample_rate == 0) return Result::fail("sample_rate must be > 0");
    if (ppqn == 0) return Result::fail("ppqn must be > 0");
    if (master_bus.channels == 0 || master_bus.channels > 8) {
        return Result::fail("master_bus.channels must be 1..8");
    }

    std::set<std::string> inst_ids;
    for (const auto& inst : instruments) {
        if (inst.id.empty()) return Result::fail("InstrumentSlot has empty id");
        if (!inst_ids.insert(inst.id).second) {
            return Result::fail("Duplicate InstrumentSlot id: " + inst.id);
        }
        if (inst.type == InstrumentType::Vst3 && inst.plugin_path.empty()) {
            return Result::fail("VST3 InstrumentSlot '" + inst.id + "' missing plugin_path");
        }
    }

    std::set<std::string> track_ids;
    for (const auto& trk : tracks) {
        if (trk.id.empty()) return Result::fail("Track has empty id");
        if (!track_ids.insert(trk.id).second) {
            return Result::fail("Duplicate Track id: " + trk.id);
        }
        if (trk.kind == TrackKind::Midi) {
            if (trk.midi_channel < 1 || trk.midi_channel > 16) {
                return Result::fail("MIDI track '" + trk.id + "' channel must be 1..16");
            }
            if (trk.instrument_id.empty() || inst_ids.find(trk.instrument_id) == inst_ids.end()) {
                return Result::fail("MIDI track '" + trk.id + "' references unknown instrument_id: '" +
                                    trk.instrument_id + "'");
            }
            for (const auto& extra : trk.instrument_ids_extra) {
                if (!extra.empty() && inst_ids.find(extra) == inst_ids.end()) {
                    return Result::fail("MIDI track '" + trk.id + "' references unknown extra instrument_id: '" +
                                        extra + "'");
                }
            }
        } else {
            if (trk.channels < 1 || trk.channels > 8) {
                return Result::fail("Audio track '" + trk.id + "' channels must be 1..8");
            }
            for (const auto& clip : trk.clips) {
                if (clip.start_sample < 0 || clip.trim_start_sample < 0) {
                    return Result::fail("Audio track '" + trk.id + "' has negative sample offset");
                }
            }
        }
    }

    {
        std::set<std::string> fx_ids;
        auto checkFx = [&fx_ids](const std::vector<FxSlot>& slots, const std::string& owner) -> Result {
            for (const auto& fx : slots) {
                if (fx.id.empty()) return Result::fail("FxSlot on '" + owner + "' has empty id");
                if (!fx_ids.insert(fx.id).second) {
                    return Result::fail("Duplicate FxSlot id: " + fx.id);
                }
                if (fx.plugin_path.empty()) {
                    return Result::fail("FxSlot '" + fx.id + "' missing plugin_path");
                }
            }
            return Result::success();
        };
        if (Result r = checkFx(master_bus.fx_slots, "master_bus"); !r) return r;
        for (const auto& trk : tracks) {
            if (Result r = checkFx(trk.fx_slots, trk.id); !r) return r;
        }
    }

    return Result::success();
}

Result Project::saveFile(const std::string& ethdaw_path, const Project& project) {
    Result vr = project.validate();
    if (!vr) return vr;

    JsonValue root = JsonValue::makeObject();
    root["format_version"] = project.format_version;
    root["name"] = project.name;
    root["sample_rate"] = project.sample_rate;
    root["ppqn"] = static_cast<int>(project.ppqn);

    // Master bus
    JsonValue mb = JsonValue::makeObject();
    mb["layout"] = channelLayoutToString(project.master_bus.layout);
    mb["channels"] = project.master_bus.channels;
    mb["channel_mask"] = project.master_bus.channel_mask;
    mb["volume_db"] = static_cast<double>(project.master_bus.volume_db);
    if (!project.master_bus.fx_slots.empty()) {
        mb["fx_slots"] = fxSlotsToJson(project.master_bus.fx_slots);
    }
    root["master_bus"] = std::move(mb);

    // Conductor map
    TempoMap tm = project.conductor;
    tm.ppqn = project.ppqn;
    tm.ensureDefaults();
    JsonValue cond = JsonValue::makeObject();
    JsonValue tempos = JsonValue::makeArray();
    for (const auto& t : tm.tempos) {
        JsonValue to = JsonValue::makeObject();
        to["tick"] = t.tick;
        to["us_per_quarter"] = t.microseconds_per_quarter;
        tempos.push_back(std::move(to));
    }
    cond["tempos"] = std::move(tempos);

    JsonValue tsigs = JsonValue::makeArray();
    for (const auto& ts : tm.time_signatures) {
        JsonValue tso = JsonValue::makeObject();
        tso["tick"] = ts.tick;
        tso["numerator"] = static_cast<int>(ts.numerator);
        tso["denominator"] = static_cast<int>(ts.denominator);
        tsigs.push_back(std::move(tso));
    }
    cond["time_signatures"] = std::move(tsigs);

    JsonValue ksigs = JsonValue::makeArray();
    for (const auto& ks : tm.key_signatures) {
        JsonValue kso = JsonValue::makeObject();
        kso["tick"] = ks.tick;
        kso["sharps_flats"] = static_cast<int>(ks.sharps_flats);
        kso["is_minor"] = static_cast<int>(ks.is_minor);
        ksigs.push_back(std::move(kso));
    }
    cond["key_signatures"] = std::move(ksigs);
    root["conductor"] = std::move(cond);

    // Instruments
    JsonValue insts = JsonValue::makeArray();
    for (const auto& inst : project.instruments) {
        JsonValue io = JsonValue::makeObject();
        io["id"] = inst.id;
        io["name"] = inst.name;
        io["type"] = instrumentTypeToString(inst.type);
        io["plugin_path"] = inst.plugin_path;
        io["class_id"] = inst.class_id;
        io["state_file"] = inst.state_file;
        io["preset_index"] = inst.preset_index;
        insts.push_back(std::move(io));
    }
    root["instruments"] = std::move(insts);

    // Tracks
    JsonValue trks = JsonValue::makeArray();
    for (const auto& trk : project.tracks) {
        JsonValue to = JsonValue::makeObject();
        to["id"] = trk.id;
        to["kind"] = trackKindToString(trk.kind);
        to["name"] = trk.name;
        to["color_hex"] = trk.color_hex;
        to["volume_db"] = static_cast<double>(trk.volume_db);
        to["pan_x"] = static_cast<double>(trk.pan_x);
        to["pan_y"] = static_cast<double>(trk.pan_y);
        to["lfe_send_db"] = static_cast<double>(trk.lfe_send_db);
        to["mute"] = trk.mute;
        to["selected"] = trk.selected;
        to["collapsed"] = trk.collapsed;
        to["solo"] = trk.selected; // legacy mirror for older builds

        if (trk.kind == TrackKind::Midi) {
            to["midi_file"] = trk.midi_file;
            to["midi_channel"] = static_cast<int>(trk.midi_channel);
            to["instrument_id"] = trk.instrument_id;
            if (!trk.instrument_ids_extra.empty()) {
                JsonValue extras = JsonValue::makeArray();
                for (const auto& e : trk.instrument_ids_extra) extras.push_back(JsonValue(e));
                to["instrument_ids_extra"] = std::move(extras);
            }
        } else {
            to["channels"] = trk.channels;
            to["channel_layout"] = channelLayoutToString(trk.channel_layout);
            to["channel_mask"] = trk.channel_mask;
            JsonValue clips = JsonValue::makeArray();
            for (const auto& clip : trk.clips) {
                JsonValue co = JsonValue::makeObject();
                co["file"] = clip.file;
                co["start_sample"] = clip.start_sample;
                co["trim_start_sample"] = clip.trim_start_sample;
                co["trim_end_sample"] = clip.trim_end_sample;
                co["fade_in_samples"] = clip.fade_in_samples;
                co["fade_out_samples"] = clip.fade_out_samples;
                co["clip_gain_db"] = static_cast<double>(clip.clip_gain_db);
                clips.push_back(std::move(co));
            }
            to["clips"] = std::move(clips);
            // Legacy mirror of clip 0 so older builds can still open the file.
            if (const AudioClip* c0 = trk.primaryClip()) {
                to["audio_file"] = c0->file;
                to["start_sample"] = c0->start_sample;
                to["trim_start_sample"] = c0->trim_start_sample;
                to["trim_end_sample"] = c0->trim_end_sample;
                to["fade_in_samples"] = c0->fade_in_samples;
                to["fade_out_samples"] = c0->fade_out_samples;
                to["clip_gain_db"] = static_cast<double>(c0->clip_gain_db);
            }
        }
        if (!trk.fx_slots.empty()) {
            to["fx_slots"] = fxSlotsToJson(trk.fx_slots);
        }
        trks.push_back(std::move(to));
    }
    root["tracks"] = std::move(trks);

    fs::path p = fsPathFromUtf8(ethdaw_path);
    if (p.has_parent_path()) {
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
    }

    std::ofstream ofs = openOutputFileUtf8(ethdaw_path, std::ios::binary);
    if (!ofs) return Result::fail("Cannot open project file for writing: " + ethdaw_path);
    std::string serialized = root.dump(2) + "\n";
    ofs.write(serialized.data(), static_cast<std::streamsize>(serialized.size()));
    if (!ofs) return Result::fail("Failed writing project file: " + ethdaw_path);
    return Result::success();
}

Result Project::loadFile(const std::string& ethdaw_path, Project& out) {
    out = Project{};
    std::ifstream ifs = openInputFileUtf8(ethdaw_path, std::ios::binary);
    if (!ifs) return Result::fail("Cannot open project file: " + ethdaw_path);
    std::ostringstream ss;
    ss << ifs.rdbuf();

    JsonValue root;
    std::string err;
    if (!JsonValue::parse(ss.str(), root, err) || !root.isObject()) {
        return Result::fail("Invalid .ethdaw JSON: " + err);
    }

    out.format_version = root.at("format_version").asInt(1);
    out.name = root.at("name").asStringOr("Untitled");
    out.sample_rate = static_cast<uint32_t>(root.at("sample_rate").asInt64(48000));
    out.ppqn = static_cast<uint16_t>(root.at("ppqn").asInt(480));

    if (root.contains("master_bus") && root.at("master_bus").isObject()) {
        const auto& mb = root.at("master_bus");
        out.master_bus.layout = channelLayoutFromString(mb.at("layout").asStringOr("stereo"));
        out.master_bus.channels = static_cast<uint32_t>(
            mb.at("channels").asInt64(defaultChannelCount(out.master_bus.layout)));
        out.master_bus.channel_mask = static_cast<uint32_t>(
            mb.at("channel_mask").asInt64(defaultChannelMask(out.master_bus.layout)));
        out.master_bus.volume_db = static_cast<float>(mb.at("volume_db").asDouble(0.0));
        if (mb.contains("fx_slots")) {
            out.master_bus.fx_slots = fxSlotsFromJson(mb.at("fx_slots"));
        }
    }

    out.conductor = TempoMap{};
    out.conductor.ppqn = out.ppqn;
    if (root.contains("conductor") && root.at("conductor").isObject()) {
        const auto& cond = root.at("conductor");
        if (cond.contains("tempos") && cond.at("tempos").isArray()) {
            for (const auto& t : cond.at("tempos").asArray()) {
                out.conductor.tempos.push_back({
                    t.at("tick").asInt64(0),
                    static_cast<uint32_t>(t.at("us_per_quarter").asInt64(500000))
                });
            }
        }
        if (cond.contains("time_signatures") && cond.at("time_signatures").isArray()) {
            for (const auto& ts : cond.at("time_signatures").asArray()) {
                TimeSignatureEvent e;
                e.tick = ts.at("tick").asInt64(0);
                e.numerator = static_cast<uint8_t>(ts.at("numerator").asInt(4));
                e.denominator = static_cast<uint8_t>(ts.at("denominator").asInt(4));
                out.conductor.time_signatures.push_back(e);
            }
        }
        if (cond.contains("key_signatures") && cond.at("key_signatures").isArray()) {
            for (const auto& ks : cond.at("key_signatures").asArray()) {
                KeySignatureEvent e;
                e.tick = ks.at("tick").asInt64(0);
                e.sharps_flats = static_cast<int8_t>(ks.at("sharps_flats").asInt(0));
                e.is_minor = static_cast<uint8_t>(ks.at("is_minor").asInt(0));
                out.conductor.key_signatures.push_back(e);
            }
        }
    }
    out.conductor.ensureDefaults();

    if (root.contains("instruments") && root.at("instruments").isArray()) {
        for (const auto& io : root.at("instruments").asArray()) {
            InstrumentSlot inst;
            inst.id = io.at("id").asStringOr("");
            inst.name = io.at("name").asStringOr("");
            inst.type = instrumentTypeFromString(io.at("type").asStringOr("builtin_synth"));
            inst.plugin_path = io.at("plugin_path").asStringOr("");
            inst.class_id = io.at("class_id").asStringOr("");
            inst.state_file = io.at("state_file").asStringOr("");
            inst.preset_index = io.at("preset_index").asInt(0);
            out.instruments.push_back(std::move(inst));
        }
    }

    if (root.contains("tracks") && root.at("tracks").isArray()) {
        for (const auto& to : root.at("tracks").asArray()) {
            Track trk;
            trk.id = to.at("id").asStringOr("");
            trk.kind = trackKindFromString(to.at("kind").asStringOr("midi"));
            trk.name = to.at("name").asStringOr("");
            trk.color_hex = to.at("color_hex").asStringOr("#4A90E2");
            trk.volume_db = static_cast<float>(to.at("volume_db").asDouble(0.0));
            trk.pan_x = static_cast<float>(to.at("pan_x").asDouble(0.0));
            trk.pan_y = static_cast<float>(to.at("pan_y").asDouble(1.0));
            trk.lfe_send_db = static_cast<float>(to.at("lfe_send_db").asDouble(-120.0));
            trk.mute = to.at("mute").asBool(false);
            trk.selected = to.contains("selected") ? to.at("selected").asBool(false)
                                                   : to.at("solo").asBool(false);
            trk.collapsed = to.contains("collapsed") ? to.at("collapsed").asBool(false)
                                                     : false;

            if (trk.kind == TrackKind::Midi) {
                trk.midi_file = to.at("midi_file").asStringOr("");
                trk.midi_channel = static_cast<uint8_t>(to.at("midi_channel").asInt(1));
                trk.instrument_id = to.at("instrument_id").asStringOr("");
                if (to.contains("instrument_ids_extra") && to.at("instrument_ids_extra").isArray()) {
                    for (const auto& e : to.at("instrument_ids_extra").asArray()) {
                        trk.instrument_ids_extra.push_back(e.asStringOr(""));
                    }
                }
            } else {
                trk.channels = static_cast<uint32_t>(to.at("channels").asInt64(2));
                trk.channel_layout = channelLayoutFromString(to.at("channel_layout").asStringOr("stereo"));
                trk.channel_mask = static_cast<uint32_t>(
                    to.at("channel_mask").asInt64(defaultChannelMask(trk.channel_layout)));
                if (to.contains("clips") && to.at("clips").isArray()) {
                    for (const auto& co : to.at("clips").asArray()) {
                        AudioClip clip;
                        clip.file = co.at("file").asStringOr("");
                        clip.start_sample = co.at("start_sample").asInt64(0);
                        clip.trim_start_sample = co.at("trim_start_sample").asInt64(0);
                        clip.trim_end_sample = co.at("trim_end_sample").asInt64(-1);
                        clip.fade_in_samples = co.at("fade_in_samples").asInt64(0);
                        clip.fade_out_samples = co.at("fade_out_samples").asInt64(0);
                        clip.clip_gain_db = static_cast<float>(co.at("clip_gain_db").asDouble(0.0));
                        trk.clips.push_back(std::move(clip));
                    }
                } else {
                    // Legacy single-clip layout
                    AudioClip clip;
                    clip.file = to.at("audio_file").asStringOr("");
                    clip.start_sample = to.at("start_sample").asInt64(0);
                    clip.trim_start_sample = to.at("trim_start_sample").asInt64(0);
                    clip.trim_end_sample = to.at("trim_end_sample").asInt64(-1);
                    clip.fade_in_samples = to.at("fade_in_samples").asInt64(0);
                    clip.fade_out_samples = to.at("fade_out_samples").asInt64(0);
                    clip.clip_gain_db = static_cast<float>(to.at("clip_gain_db").asDouble(0.0));
                    trk.clips.push_back(std::move(clip));
                }
            }
            if (to.contains("fx_slots")) {
                trk.fx_slots = fxSlotsFromJson(to.at("fx_slots"));
            }
            out.tracks.push_back(std::move(trk));
        }
    }

    fs::path p = fsPathFromUtf8(ethdaw_path);
    out.base_dir = p.has_parent_path() ? utf8FromFsPath(p.parent_path().lexically_normal()) : ".";

    return out.validate();
}

} // namespace ethdaw
