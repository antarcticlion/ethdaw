#include "engine/mixer_engine.hpp"

#include "core/smf_io.hpp"
#include "core/utf8_path.hpp"
#include "engine/builtin_synth.hpp"
#include "vst3/vst3_instrument.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <unordered_set>

namespace fs = std::filesystem;

namespace ethdaw {
namespace {

void storeAtomicMax(std::atomic<float>& atom, float val) {
    float cur = atom.load(std::memory_order_relaxed);
    while (val > cur && !atom.compare_exchange_weak(cur, val, std::memory_order_relaxed)) {
    }
}

} // namespace

MixerEngine::MixerEngine() {
    resetPeaks();
}

MixerEngine::~MixerEngine() = default;

AudioBuffer MixerEngine::resampleLinear(const AudioBuffer& src, uint32_t target_sr) {
    if (src.sample_rate == target_sr || src.empty() || src.sample_rate == 0 || target_sr == 0) {
        return src;
    }
    double ratio = static_cast<double>(src.sample_rate) / static_cast<double>(target_sr);
    size_t dst_frames = static_cast<size_t>(std::llround(static_cast<double>(src.numFrames()) / ratio));
    AudioBuffer dst;
    dst.allocate(static_cast<uint32_t>(src.numChannels()), dst_frames, target_sr, src.layout, src.channel_mask);
    dst.source_bits_per_sample = src.source_bits_per_sample;

    size_t src_n = src.numFrames();
    for (size_t c = 0; c < src.numChannels(); ++c) {
        const float* s = src.channels[c].data();
        float* d = dst.channels[c].data();
        for (size_t f = 0; f < dst_frames; ++f) {
            double pos = static_cast<double>(f) * ratio;
            size_t idx = static_cast<size_t>(pos);
            float frac = static_cast<float>(pos - static_cast<double>(idx));
            if (idx + 1 < src_n) {
                d[f] = s[idx] * (1.0f - frac) + s[idx + 1] * frac;
            } else if (idx < src_n) {
                d[f] = s[idx];
            } else {
                d[f] = 0.0f;
            }
        }
    }
    return dst;
}

Result MixerEngine::loadProject(const Project& project, uint32_t max_block_size) {
    Result vr = project.validate();
    if (!vr) return vr;

    std::lock_guard<std::mutex> lock(mutex_);
    project_ = project;
    project_.conductor.ppqn = project_.ppqn;
    project_.conductor.ensureDefaults();
    max_block_size_ = std::max<uint32_t>(64, max_block_size);

    load_warnings_.clear();
    instruments_.clear();
    fx_instances_.clear();
    midi_tracks_.clear();
    audio_tracks_.clear();

    // 1. Instantiate instrument slots (VST3 or BuiltinSynth)
    for (const auto& slot : project_.instruments) {
        if (slot.type == InstrumentType::Vst3) {
            auto vst = std::make_unique<Vst3Instrument>();
            std::string resolved_plugin = project_.resolveAssetPath(slot.plugin_path);
            Result lr = vst->load(resolved_plugin, slot.class_id);
            if (lr) {
                vst->prepare(project_.sample_rate, max_block_size_);
                if (!slot.state_file.empty()) {
                    std::string resolved_state = project_.resolveAssetPath(slot.state_file);
                    std::error_code ec;
                    if (fs::exists(fsPathFromUtf8(resolved_state), ec)) {
                        Result sr = vst->loadStateFromFile(resolved_state);
                        if (!sr) {
                            load_warnings_.push_back("Instrument '" + slot.id + "' state load warning: " + sr.error);
                        }
                    }
                }
                instruments_[slot.id] = std::move(vst);
                continue;
            }
            load_warnings_.push_back("VST3 '" + slot.name + "' (" + slot.plugin_path +
                                     ") failed to load [" + lr.error + "]; using BuiltinSynth fallback.");
        }

        auto synth = std::make_unique<BuiltinSynth>(slot.preset_index);
        synth->prepare(project_.sample_rate, max_block_size_);
        instruments_[slot.id] = std::move(synth);
    }

    // 1b. Instantiate FX slots (track chains + master chain)
    {
        auto loadFxSlot = [&](const FxSlot& fx, uint32_t requested_in) {
            auto vst = std::make_unique<Vst3Instrument>();
            vst->setFxMode(requested_in);
            std::string resolved_plugin = project_.resolveAssetPath(fx.plugin_path);
            Result lr = vst->load(resolved_plugin, fx.class_id);
            if (lr) {
                vst->prepare(project_.sample_rate, max_block_size_);
                if (!fx.state_file.empty()) {
                    std::string resolved_state = project_.resolveAssetPath(fx.state_file);
                    std::error_code ec;
                    if (fs::exists(fsPathFromUtf8(resolved_state), ec)) {
                        Result sr = vst->loadStateFromFile(resolved_state);
                        if (!sr) {
                            load_warnings_.push_back("FX '" + fx.id + "' state load warning: " + sr.error);
                        }
                    }
                }
                fx_instances_[fx.id] = std::move(vst);
                return;
            }
            load_warnings_.push_back("FX VST3 '" + fx.name + "' (" + fx.plugin_path +
                                     ") failed to load [" + lr.error + "]; slot will be bypassed.");
        };
        for (const auto& trk : project_.tracks) {
            uint32_t req_in = 2;
            if (trk.kind == TrackKind::Audio) {
                req_in = std::clamp(trk.channels, 1u, 8u);
            } else {
                for (const auto& iid : trk.allInstrumentIds()) {
                    auto iit = instruments_.find(iid);
                    if (iit != instruments_.end() && iit->second) {
                        req_in = std::max(req_in, std::clamp(iit->second->outputChannels(), 1u, 8u));
                    }
                }
            }
            for (const auto& fx : trk.fx_slots) loadFxSlot(fx, req_in);
        }
        for (const auto& fx : project_.master_bus.fx_slots) {
            loadFxSlot(fx, std::clamp(project_.master_bus.channels, 1u, 8u));
        }
    }

    std::map<std::string, SmfFile> smf_cache;

    // 2. Load external assets for every track
    for (auto& trk : project_.tracks) {
        if (trk.kind == TrackKind::Midi) {
            RuntimeMidiTrack rmt;
            rmt.track_id = trk.id;
            if (!trk.midi_file.empty()) {
                std::string full_path = project_.resolveAssetPath(trk.midi_file);
                auto it = smf_cache.find(full_path);
                if (it == smf_cache.end()) {
                    SmfFile smf;
                    Result r = SmfIO::readFile(full_path, smf);
                    if (!r) return Result::fail("Track '" + trk.id + "': " + r.error);
                    it = smf_cache.emplace(full_path, std::move(smf)).first;
                }
                rmt.document = SmfIO::extractChannel(it->second, trk.midi_channel);
            } else {
                rmt.document.ppqn = project_.ppqn;
                rmt.document.channel = trk.midi_channel;
                rmt.document.conductor = project_.conductor;
            }
            rebuildMidiTimelineLocked(rmt);
            midi_tracks_[trk.id] = std::move(rmt);
        } else {
            RuntimeAudioTrack rat;
            rat.track_id = trk.id;
            rat.clip_buffer.assign(trk.clips.size(), RuntimeAudioTrack::kNoBuffer);
            std::unordered_map<std::string, size_t> by_path;
            for (size_t ci = 0; ci < trk.clips.size(); ++ci) {
                const AudioClip& clip = trk.clips[ci];
                if (clip.file.empty()) continue;
                std::string full_path = project_.resolveAssetPath(clip.file);
                auto pit = by_path.find(full_path);
                if (pit != by_path.end()) {
                    rat.clip_buffer[ci] = pit->second;
                    continue;
                }
                AudioBuffer loaded;
                Result r = AudioIO::readFile(full_path, loaded);
                if (!r) return Result::fail("Track '" + trk.id + "': " + r.error);
                if (loaded.sample_rate != project_.sample_rate) {
                    loaded = resampleLinear(loaded, project_.sample_rate);
                }
                if (rat.buffers.empty()) {
                    trk.channels = static_cast<uint32_t>(loaded.numChannels());
                    trk.channel_layout = loaded.layout;
                    trk.channel_mask = loaded.channel_mask;
                }
                rat.clip_buffer[ci] = rat.buffers.size();
                by_path.emplace(full_path, rat.buffers.size());
                rat.buffers.push_back(std::move(loaded));
            }
            audio_tracks_[trk.id] = std::move(rat);
        }
    }

    scratch_synth_.allocate(2, max_block_size_, project_.sample_rate, ChannelLayout::Stereo, kMaskStereo);
    scratch_audio_.allocate(8, max_block_size_, project_.sample_rate, ChannelLayout::Surround71, kMask71);

    live_midi_queue_.clear();
    live_tail_samples_ = 0;
    live_held_notes_ = 0;
    live_monitor_track_id_.clear();
    for (const auto& t : project_.tracks) {
        if (t.kind == TrackKind::Midi) { live_monitor_track_id_ = t.id; break; }
    }

    playing_.store(false, std::memory_order_release);
    playhead_sample_.store(0, std::memory_order_release);
    resetPeaks();
    return Result::success();
}

std::vector<std::string> MixerEngine::loadWarnings() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return load_warnings_;
}

Result MixerEngine::setInstrumentInstance(const std::string& instrument_id, std::unique_ptr<IInstrument> inst) {
    if (!inst) return Result::fail("Null instrument instance");
    std::lock_guard<std::mutex> lock(mutex_);
    if (!project_.findInstrument(instrument_id)) {
        return Result::fail("Unknown instrument_id: " + instrument_id);
    }
    inst->prepare(project_.sample_rate, max_block_size_);
    instruments_[instrument_id] = std::move(inst);
    return Result::success();
}

bool MixerEngine::isInstrumentVst3(const std::string& instrument_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instruments_.find(instrument_id);
    return (it != instruments_.end() && it->second && it->second->isVst3());
}

std::string MixerEngine::instrumentDisplayName(const std::string& instrument_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instruments_.find(instrument_id);
    if (it != instruments_.end() && it->second) return it->second->name();
    return "";
}

std::string MixerEngine::instrumentChannelLabel(const std::string& instrument_id, int channel) const {
    // try_lock: this is called from the GUI tick timer, which can fire
    // (via processEvents in progress callbacks) while an offline render
    // on the same thread already holds mutex_ -- a plain lock deadlocks.
    std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
    if (!lock.owns_lock()) return "";
    auto it = instruments_.find(instrument_id);
    if (it == instruments_.end() || !it->second) return "";
    return it->second->channelBankPatchLabel(channel);
}

std::vector<InstrumentParamInfo> MixerEngine::getInstrumentParameters(const std::string& instrument_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instruments_.find(instrument_id);
    if (it == instruments_.end() || !it->second) return {};
    return it->second->getParameters();
}

double MixerEngine::getInstrumentParameter(const std::string& instrument_id, uint32_t param_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instruments_.find(instrument_id);
    if (it == instruments_.end() || !it->second) return 0.0;
    return it->second->getParameterNormalized(param_id);
}

bool MixerEngine::setInstrumentParameter(const std::string& instrument_id, uint32_t param_id, double norm_value) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instruments_.find(instrument_id);
    if (it == instruments_.end() || !it->second) return false;
    return it->second->setParameterNormalized(param_id, norm_value);
}

std::string MixerEngine::formatInstrumentParameter(const std::string& instrument_id,
                                                   uint32_t param_id, double norm_value) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instruments_.find(instrument_id);
    if (it == instruments_.end() || !it->second) return "";
    return it->second->formatParameterValue(param_id, norm_value);
}

Result MixerEngine::saveInstrumentState(const std::string& instrument_id, const std::string& state_path) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instruments_.find(instrument_id);
    if (it == instruments_.end() || !it->second) {
        return Result::fail("Unknown instrument_id: " + instrument_id);
    }
    std::vector<uint8_t> bytes;
    Result r = it->second->saveState(bytes);
    if (!r) return r;

    fs::path p = fsPathFromUtf8(state_path);
    if (p.has_parent_path()) {
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
    }
    std::ofstream ofs = openOutputFileUtf8(state_path, std::ios::binary);
    if (!ofs) return Result::fail("Cannot write instrument state file: " + state_path);
    if (!bytes.empty()) {
        ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    if (!ofs) return Result::fail("Failed writing instrument state file: " + state_path);
    return Result::success();
}

Result MixerEngine::loadInstrumentState(const std::string& instrument_id, const std::string& state_path) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instruments_.find(instrument_id);
    if (it == instruments_.end() || !it->second) {
        return Result::fail("Unknown instrument_id: " + instrument_id);
    }
    std::ifstream ifs = openInputFileUtf8(state_path, std::ios::binary);
    if (!ifs) return Result::fail("Cannot open instrument state file: " + state_path);
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    return it->second->loadState(bytes);
}

Result MixerEngine::saveAllVst3States() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& slot : project_.instruments) {
        if (slot.type != InstrumentType::Vst3) continue;
        if (slot.state_file.empty()) {
            slot.state_file = "assets/states/" + slot.id + ".vststate";
        }
        auto it = instruments_.find(slot.id);
        if (it == instruments_.end() || !it->second || !it->second->isVst3()) continue;

        std::string full_path = project_.resolveAssetPath(slot.state_file);
        auto* vst = dynamic_cast<Vst3Instrument*>(it->second.get());
        if (vst) {
            Result r = vst->saveStateToFile(full_path);
            if (!r) return r;
        }
    }
    auto saveFxList = [&](std::vector<FxSlot>& slots) -> Result {
        for (auto& slot : slots) {
            if (slot.state_file.empty()) {
                slot.state_file = "assets/states/" + slot.id + ".vststate";
            }
            auto it = fx_instances_.find(slot.id);
            if (it == fx_instances_.end() || !it->second || !it->second->isVst3()) continue;
            auto* vst = dynamic_cast<Vst3Instrument*>(it->second.get());
            if (vst) {
                Result r = vst->saveStateToFile(project_.resolveAssetPath(slot.state_file));
                if (!r) return r;
            }
        }
        return Result::success();
    };
    if (Result r = saveFxList(project_.master_bus.fx_slots); !r) return r;
    for (auto& trk : project_.tracks) {
        if (Result r = saveFxList(trk.fx_slots); !r) return r;
    }
    return Result::success();
}

vst3::IPlugView* MixerEngine::createInstrumentPlugView(const std::string& instrument_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = instruments_.find(instrument_id);
    if (it == instruments_.end() || !it->second || !it->second->isVst3()) return nullptr;
    auto* vst = dynamic_cast<Vst3Instrument*>(it->second.get());
    return vst ? vst->createPlugView() : nullptr;
}

bool MixerEngine::hasFxInstance(const std::string& fx_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = fx_instances_.find(fx_id);
    return it != fx_instances_.end() && it->second;
}

bool MixerEngine::isFxVst3(const std::string& fx_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = fx_instances_.find(fx_id);
    return it != fx_instances_.end() && it->second && it->second->isVst3();
}

std::string MixerEngine::fxDisplayName(const std::string& fx_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = fx_instances_.find(fx_id);
    if (it != fx_instances_.end() && it->second) return it->second->name();
    return "";
}

std::vector<InstrumentParamInfo> MixerEngine::getFxParameters(const std::string& fx_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = fx_instances_.find(fx_id);
    if (it == fx_instances_.end() || !it->second) return {};
    return it->second->getParameters();
}

double MixerEngine::getFxParameter(const std::string& fx_id, uint32_t param_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = fx_instances_.find(fx_id);
    if (it == fx_instances_.end() || !it->second) return 0.0;
    return it->second->getParameterNormalized(param_id);
}

bool MixerEngine::setFxParameter(const std::string& fx_id, uint32_t param_id, double norm_value) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = fx_instances_.find(fx_id);
    if (it == fx_instances_.end() || !it->second) return false;
    return it->second->setParameterNormalized(param_id, norm_value);
}

std::string MixerEngine::formatFxParameter(const std::string& fx_id, uint32_t param_id, double norm_value) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = fx_instances_.find(fx_id);
    if (it == fx_instances_.end() || !it->second) return "";
    return it->second->formatParameterValue(param_id, norm_value);
}

Result MixerEngine::saveFxState(const std::string& fx_id, const std::string& state_path) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = fx_instances_.find(fx_id);
    if (it == fx_instances_.end() || !it->second) {
        return Result::fail("Unknown fx_id: " + fx_id);
    }
    std::vector<uint8_t> bytes;
    Result r = it->second->saveState(bytes);
    if (!r) return r;
    fs::path p = fsPathFromUtf8(state_path);
    if (p.has_parent_path()) {
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
    }
    std::ofstream ofs = openOutputFileUtf8(state_path, std::ios::binary);
    if (!ofs) return Result::fail("Cannot write FX state file: " + state_path);
    if (!bytes.empty()) {
        ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    if (!ofs) return Result::fail("Failed writing FX state file: " + state_path);
    return Result::success();
}

Result MixerEngine::loadFxState(const std::string& fx_id, const std::string& state_path) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = fx_instances_.find(fx_id);
    if (it == fx_instances_.end() || !it->second) {
        return Result::fail("Unknown fx_id: " + fx_id);
    }
    std::ifstream ifs = openInputFileUtf8(state_path, std::ios::binary);
    if (!ifs) return Result::fail("Cannot open FX state file: " + state_path);
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    return it->second->loadState(bytes);
}

vst3::IPlugView* MixerEngine::createFxPlugView(const std::string& fx_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = fx_instances_.find(fx_id);
    if (it == fx_instances_.end() || !it->second || !it->second->isVst3()) return nullptr;
    auto* vst = dynamic_cast<Vst3Instrument*>(it->second.get());
    return vst ? vst->createPlugView() : nullptr;
}

void MixerEngine::setLiveMonitorTrack(const std::string& track_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    live_monitor_track_id_ = track_id;
}

std::string MixerEngine::liveMonitorTrack() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return live_monitor_track_id_;
}

void MixerEngine::pushLiveMidiEvent(const std::string& track_id, const MidiEvent& ev) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::string target = track_id;
    if (target.empty()) target = live_monitor_track_id_;
    const Track* trk = project_.findTrack(target);
    if (!trk || trk->kind != TrackKind::Midi) return;

    MidiEvent mapped = ev;
    if (mapped.isChannelEvent()) {
        mapped.channel = static_cast<uint8_t>((trk->midi_channel > 0 ? trk->midi_channel - 1 : 0) & 0x0Fu);
    }
    live_midi_queue_.push_back({target, std::move(mapped)});
    if (ev.kind == MidiEventKind::NoteOn && ev.data2 > 0) {
        ++live_held_notes_;
    } else if (ev.kind == MidiEventKind::NoteOff || (ev.kind == MidiEventKind::NoteOn && ev.data2 == 0)) {
        live_held_notes_ = std::max(0, live_held_notes_ - 1);
    }
    live_tail_samples_ = static_cast<int64_t>(project_.sample_rate) * 2;
}

void MixerEngine::pushLiveMidiToMonitored(const MidiEvent& ev) {
    pushLiveMidiEvent("", ev);
}

Result MixerEngine::updateMidiDocument(const std::string& track_id, const MidiDocument& doc) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!project_.findTrack(track_id)) return Result::fail("Unknown track_id: " + track_id);
    RuntimeMidiTrack& rmt = midi_tracks_[track_id];
    rmt.track_id = track_id;
    rmt.document = doc;
    rebuildMidiTimelineLocked(rmt);
    return Result::success();
}

Result MixerEngine::updateAudioBuffer(const std::string& track_id, const AudioBuffer& buf, int clip_idx) {
    std::lock_guard<std::mutex> lock(mutex_);
    Track* trk = project_.findTrack(track_id);
    if (!trk) return Result::fail("Unknown track_id: " + track_id);
    const int ci = (clip_idx >= 0) ? clip_idx : 0;
    if (ci >= static_cast<int>(trk->clips.size())) {
        return Result::fail("Track '" + track_id + "' has no clip " + std::to_string(ci));
    }
    AudioBuffer copy = (buf.sample_rate != project_.sample_rate)
                           ? resampleLinear(buf, project_.sample_rate)
                           : buf;
    if (ci == 0) {
        trk->channels = static_cast<uint32_t>(copy.numChannels());
        trk->channel_layout = copy.layout;
        trk->channel_mask = copy.channel_mask;
    }
    RuntimeAudioTrack& rat = audio_tracks_[track_id];
    rat.track_id = track_id;
    if (rat.clip_buffer.size() != trk->clips.size()) {
        rat.clip_buffer.assign(trk->clips.size(), RuntimeAudioTrack::kNoBuffer);
    }
    size_t& slot = rat.clip_buffer[static_cast<size_t>(ci)];
    if (slot != RuntimeAudioTrack::kNoBuffer && slot < rat.buffers.size()) {
        rat.buffers[slot] = std::move(copy);
    } else {
        slot = rat.buffers.size();
        rat.buffers.push_back(std::move(copy));
    }
    return Result::success();
}

bool MixerEngine::getMidiDocument(const std::string& track_id, MidiDocument& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = midi_tracks_.find(track_id);
    if (it == midi_tracks_.end()) return false;
    out = it->second.document;
    return true;
}

bool MixerEngine::getAudioBuffer(const std::string& track_id, AudioBuffer& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = audio_tracks_.find(track_id);
    if (it == audio_tracks_.end()) return false;
    if (const AudioBuffer* pb = it->second.primaryBuffer()) out = *pb;
    else out = AudioBuffer();
    return true;
}

bool MixerEngine::getAudioClipBuffer(const std::string& track_id, size_t clip_idx,
                                     AudioBuffer& out) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = audio_tracks_.find(track_id);
    if (it == audio_tracks_.end()) return false;
    if (const AudioBuffer* pb = it->second.clipBuffer(clip_idx)) out = *pb;
    else out = AudioBuffer();
    return true;
}

void MixerEngine::rebuildMidiTimelineLocked(RuntimeMidiTrack& rmt) {
    rmt.timeline.clear();
    rmt.timeline.reserve(rmt.document.events.size());

    // Schedule with the SMF file's own tempo map (147 BPM etc.), not the
    // project's default 120 BPM conductor.
    const TempoMap& tm = !rmt.document.conductor.tempos.empty()
                             ? rmt.document.conductor
                             : project_.conductor;
    uint16_t doc_ppqn = (rmt.document.ppqn > 0) ? rmt.document.ppqn : project_.ppqn;

    for (const auto& ev : rmt.document.events) {
        if (!ev.isChannelEvent() &&
            ev.kind != MidiEventKind::SysEx && ev.kind != MidiEventKind::SysExContinued)
            continue;
        int64_t mapped_tick = (doc_ppqn == tm.ppqn)
                                  ? ev.tick
                                  : ((ev.tick * tm.ppqn + doc_ppqn / 2) / doc_ppqn);
        int64_t sample = tm.tickToSample(mapped_tick, project_.sample_rate);
        rmt.timeline.push_back({std::max<int64_t>(0, sample), ev});
    }

    std::stable_sort(rmt.timeline.begin(), rmt.timeline.end(),
                     [](const RuntimeMidiTrack::TimedEvent& a, const RuntimeMidiTrack::TimedEvent& b) {
                         return a.sample < b.sample;
                     });
}

void MixerEngine::setTrackVolumeDb(const std::string& track_id, float db) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (Track* t = project_.findTrack(track_id)) t->volume_db = db;
}

void MixerEngine::setTrackPan(const std::string& track_id, float pan_x, float pan_y) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (Track* t = project_.findTrack(track_id)) {
        t->pan_x = std::clamp(pan_x, -1.0f, 1.0f);
        t->pan_y = std::clamp(pan_y, -1.0f, 1.0f);
    }
}

void MixerEngine::setTrackMute(const std::string& track_id, bool mute) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (Track* t = project_.findTrack(track_id)) t->mute = mute;
}

void MixerEngine::setTrackSelected(const std::string& track_id, bool selected) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (Track* t = project_.findTrack(track_id)) t->selected = selected;
}

void MixerEngine::setMasterVolumeDb(float db) {
    std::lock_guard<std::mutex> lock(mutex_);
    project_.master_bus.volume_db = db;
}

void MixerEngine::play() {
    playing_.store(true, std::memory_order_release);
}

void MixerEngine::pause() {
    std::lock_guard<std::mutex> lock(mutex_);
    playing_.store(false, std::memory_order_release);
    allNotesOffLocked();
}

void MixerEngine::stop() {
    std::lock_guard<std::mutex> lock(mutex_);
    playing_.store(false, std::memory_order_release);
    playhead_sample_.store(0, std::memory_order_release);
    live_midi_queue_.clear();
    live_held_notes_ = 0;
    live_tail_samples_ = 0;
    resetAllInstrumentsLocked();
}

void MixerEngine::seekSample(int64_t sample_pos) {
    std::lock_guard<std::mutex> lock(mutex_);
    playhead_sample_.store(std::max<int64_t>(0, sample_pos), std::memory_order_release);
    allNotesOffLocked();
}

void MixerEngine::seekTick(int64_t tick) {
    int64_t sample = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        sample = effectiveConductorLocked().tickToSample(tick, project_.sample_rate);
    }
    seekSample(sample);
}

void MixerEngine::setLoop(bool enabled, int64_t start_sample, int64_t end_sample) {
    loop_start_.store(std::max<int64_t>(0, start_sample), std::memory_order_release);
    loop_end_.store(std::max<int64_t>(start_sample + 1, end_sample), std::memory_order_release);
    loop_enabled_.store(enabled, std::memory_order_release);
}

int64_t MixerEngine::totalLengthSamples() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return totalLengthLocked();
}

int64_t MixerEngine::totalLengthLocked() const {
    int64_t max_len = 0;
    for (const auto& trk : project_.tracks) {
        if (trk.kind == TrackKind::Midi) {
            auto it = midi_tracks_.find(trk.id);
            if (it != midi_tracks_.end() && !it->second.timeline.empty()) {
                max_len = std::max(max_len, it->second.timeline.back().sample);
            }
        } else {
            auto it = audio_tracks_.find(trk.id);
            if (it != audio_tracks_.end()) {
                for (size_t ci = 0; ci < trk.clips.size(); ++ci) {
                    const AudioBuffer* pb = it->second.clipBuffer(ci);
                    if (!pb) continue;
                    const int64_t len = trk.clips[ci].lengthSamples(
                        static_cast<int64_t>(pb->numFrames()));
                    if (len > 0) {
                        max_len = std::max(max_len, trk.clips[ci].start_sample + len);
                    }
                }
            }
        }
    }
    return max_len;
}

float MixerEngine::getTrackPeak(size_t track_index) const {
    if (track_index >= kMaxMeterTracks) return 0.0f;
    return track_peaks_[track_index].load(std::memory_order_relaxed);
}

float MixerEngine::getMasterPeak(uint32_t channel) const {
    if (channel >= 8) return 0.0f;
    return master_peaks_[channel].load(std::memory_order_relaxed);
}

void MixerEngine::resetPeaks() {
    for (auto& p : track_peaks_) p.store(0.0f, std::memory_order_relaxed);
    for (auto& p : master_peaks_) p.store(0.0f, std::memory_order_relaxed);
}

void MixerEngine::resetAllInstrumentsLocked() {
    for (auto& kv : instruments_) {
        if (kv.second) kv.second->reset();
    }
    for (auto& kv : fx_instances_) {
        if (kv.second) kv.second->reset();
    }
}

void MixerEngine::allNotesOffLocked() {
    for (auto& kv : instruments_) {
        if (kv.second) kv.second->allNotesOff();
    }
    for (auto& kv : fx_instances_) {
        if (kv.second) kv.second->allNotesOff();
    }
}

void MixerEngine::setAllInstrumentsOfflineLocked(bool offline) {
    for (auto& kv : instruments_) {
        if (kv.second) kv.second->setOfflineMode(offline);
    }
    for (auto& kv : fx_instances_) {
        if (kv.second) kv.second->setOfflineMode(offline);
    }
}

TempoMap MixerEngine::effectiveConductor() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return effectiveConductorLocked();
}

const TempoMap& MixerEngine::effectiveConductorLocked() const {
    for (const auto& kv : midi_tracks_) {
        if (!kv.second.document.conductor.tempos.empty())
            return kv.second.document.conductor;
    }
    return project_.conductor;
}

ProcessTransportInfo MixerEngine::computeTransportInfoLocked(int64_t sample_pos, bool playing) const {
    ProcessTransportInfo info;
    info.sample_pos = sample_pos;
    info.playing = playing;
    info.tempo_bpm = 120.0;
    info.time_sig_num = 4;
    info.time_sig_den = 4;

    const TempoMap& conductor = effectiveConductorLocked();
    if (project_.sample_rate > 0) {
        double sec = static_cast<double>(sample_pos) / static_cast<double>(project_.sample_rate);
        int64_t tick = conductor.secondsToTick(sec);
        for (const auto& t : conductor.tempos) {
            if (t.tick <= tick) info.tempo_bpm = t.bpm();
            else break;
        }
        for (const auto& ts : conductor.time_signatures) {
            if (ts.tick <= tick) {
                info.time_sig_num = ts.numerator;
                info.time_sig_den = ts.denominator;
            } else break;
        }
    }
    return info;
}

void MixerEngine::processBlock(AudioBuffer& master_out, uint32_t num_frames, bool force_active) {
    std::lock_guard<std::mutex> lock(mutex_);
    processBlockLocked(master_out, num_frames, force_active);
}

void MixerEngine::processBlockLocked(AudioBuffer& master_out, uint32_t num_frames, bool force_active) {
    uint32_t m_ch = project_.master_bus.channels;
    if (master_out.numChannels() != m_ch || master_out.numFrames() < num_frames ||
        master_out.layout != project_.master_bus.layout) {
        master_out.allocate(m_ch, num_frames, project_.sample_rate,
                            project_.master_bus.layout, project_.master_bus.channel_mask);
    }
    for (uint32_t c = 0; c < m_ch; ++c) {
        std::fill(master_out.channels[c].begin(), master_out.channels[c].begin() + num_frames, 0.0f);
    }

    bool transport_playing = force_active || playing_.load(std::memory_order_acquire);
    bool has_live_activity = (!force_active) && (!live_midi_queue_.empty() || live_held_notes_ > 0 || live_tail_samples_ > 0);
    if (!transport_playing && !has_live_activity &&
        !process_while_stopped_.load(std::memory_order_acquire)) {
        return;
    }

    int64_t block_start = playhead_sample_.load(std::memory_order_acquire);
    int64_t block_end = block_start + static_cast<int64_t>(num_frames);
    ProcessTransportInfo tinfo = computeTransportInfoLocked(block_start, transport_playing);

    // FX insert chains: run enabled VST3 effect slots over `buf` in order,
    // ping-ponging with scratch_fx_. Channel-count mismatches are adapted
    // by copy/truncate (plugin input channels are zero-padded inside the
    // VST3 wrapper; output beyond the buffer width is dropped).
    auto applyFxChain = [&](const std::vector<FxSlot>& chain, AudioBuffer& buf,
                            uint32_t frames, const std::vector<ScheduledMidiEvent>* evts) {
        if (chain.empty()) return;
        static const std::vector<ScheduledMidiEvent> kNoEvents;
        for (const auto& fx : chain) {
            if (!fx.enabled) continue;
            auto fit = fx_instances_.find(fx.id);
            if (fit == fx_instances_.end() || !fit->second) continue;
            IInstrument* fxi = fit->second.get();
            const uint32_t ch = buf.numChannels();
            if (scratch_fx_.numChannels() != ch || scratch_fx_.numFrames() < frames) {
                scratch_fx_.allocate(ch, frames, project_.sample_rate, buf.layout, buf.channel_mask);
            }
            fxi->setTransportInfo(tinfo);
            fxi->processBlockFx(evts ? *evts : kNoEvents, buf, scratch_fx_, frames);
            if (scratch_fx_.numChannels() == ch) {
                std::swap(buf, scratch_fx_);
            } else {
                const uint32_t copy_ch = std::min(ch, static_cast<uint32_t>(scratch_fx_.numChannels()));
                const uint32_t fr = std::min({frames,
                                        static_cast<uint32_t>(scratch_fx_.numFrames()),
                                        static_cast<uint32_t>(buf.numFrames())});
                for (uint32_t c = 0; c < copy_ch; ++c) {
                    std::copy(scratch_fx_.channels[c].begin(),
                              scratch_fx_.channels[c].begin() + fr,
                              buf.channels[c].begin());
                }
                for (uint32_t c = copy_ch; c < ch; ++c) {
                    std::fill(buf.channels[c].begin(), buf.channels[c].begin() + fr, 0.0f);
                }
            }
        }
    };

    bool any_selected = false;
    for (const auto& trk : project_.tracks) {
        if (trk.selected) { any_selected = true; break; }
    }

    auto isTrackAudible = [this, any_selected](const Track& t) -> bool {
        if (mute_all_.load(std::memory_order_relaxed)) return false;
        if (t.mute) return false;
        if (any_selected && !t.selected) return false;
        return true;
    };

    // Reused scratch groups (capacity retained across blocks; no per-block
    // map/vector allocation in the real-time path)
    auto& slot_groups = slot_scratch_;
    for (auto& g : slot_groups) {
        g.events.clear();
        g.track_indices.clear();
    }
    size_t group_used = 0;
    auto findGroup = [&slot_groups, &group_used](const std::string& inst_id) -> SlotGroupScratch& {
        for (size_t gi = 0; gi < group_used; ++gi) {
            if (slot_groups[gi].instrument_id == inst_id) return slot_groups[gi];
        }
        if (group_used == slot_groups.size()) {
            slot_groups.push_back(SlotGroupScratch{inst_id, {}, {}});
        } else {
            slot_groups[group_used].instrument_id = inst_id;
        }
        return slot_groups[group_used++];
    };

    // Tracks that actually contributed audible events this block (for meters:
    // tracks sharing one instrument slot must each light up on their own notes)
    auto& contributed = contributed_scratch_;
    contributed.assign(project_.tracks.size(), 0);

    for (size_t i = 0; i < project_.tracks.size(); ++i) {
        const Track& trk = project_.tracks[i];
        if (trk.kind != TrackKind::Midi) continue;
        // Layered instruments: this track feeds every assigned slot group.
        // (Resolve indices first: findGroup may reallocate slot_groups.)
        std::vector<size_t> gidx;
        for (const auto& iid : trk.allInstrumentIds()) {
            SlotGroupScratch& g = findGroup(iid);
            gidx.push_back(static_cast<size_t>(&g - slot_groups.data()));
            slot_groups[gidx.back()].track_indices.push_back(i);
        }

        bool audible = isTrackAudible(trk);
        if (transport_playing) {
            auto mit = midi_tracks_.find(trk.id);
            if (mit != midi_tracks_.end()) {
                const auto& timeline = mit->second.timeline;
                auto lb = std::lower_bound(timeline.begin(), timeline.end(), block_start,
                                           [](const RuntimeMidiTrack::TimedEvent& te, int64_t val) {
                                               return te.sample < val;
                                           });
                for (auto it = lb; it != timeline.end() && it->sample < block_end; ++it) {
                    // Muted/soloed-out tracks contribute nothing at all:
                    // forwarding their CCs would let them drive shared
                    // plugin state (e.g. a muted track's CC7=0 silencing a
                    // single-timbral plugin's master volume).
                    if (!audible) {
                        continue;
                    }
                    ScheduledMidiEvent se;
                    se.sample_offset = static_cast<uint32_t>(it->sample - block_start);
                    se.event = it->event;
                    for (size_t gi : gidx) slot_groups[gi].events.push_back(se);
                    if (audible && it->event.kind == MidiEventKind::NoteOn && it->event.data2 > 0) {
                        contributed[i] = 1;
                        track_last_note_sample_[i] = it->sample;
                    }
                }
            }
        }
    }

    // Drain real-time live MIDI events (PC keyboard / hardware MIDI) unless rendering offline
    if (!force_active && !live_midi_queue_.empty()) {
        for (const auto& lm : live_midi_queue_) {
            const Track* trk = project_.findTrack(lm.track_id);
            if (!trk || trk->kind != TrackKind::Midi) continue;
            ScheduledMidiEvent se;
            se.sample_offset = 0;
            se.event = lm.event;
            for (const auto& iid : trk->allInstrumentIds()) {
                findGroup(iid).events.push_back(se);
            }
        }
        live_midi_queue_.clear();
    }
    if (!force_active && live_held_notes_ == 0 && live_tail_samples_ > 0) {
        live_tail_samples_ = std::max<int64_t>(0, live_tail_samples_ - static_cast<int64_t>(num_frames));
    }

    // 1. Render MIDI InstrumentSlots (BuiltinSynth & VST3) and mix into master bus
    for (size_t gi = 0; gi < group_used; ++gi) {
        auto& group = slot_groups[gi];
        auto iit = instruments_.find(group.instrument_id);
        if (iit == instruments_.end() || !iit->second) continue;
        IInstrument* inst = iit->second.get();
        std::stable_sort(group.events.begin(), group.events.end(),
                         [](const ScheduledMidiEvent& a, const ScheduledMidiEvent& b) {
                             return a.sample_offset < b.sample_offset;
                         });

        uint32_t inst_ch = inst->outputChannels();
        if (scratch_synth_.numChannels() != inst_ch || scratch_synth_.numFrames() < num_frames) {
            scratch_synth_.allocate(inst_ch, num_frames, project_.sample_rate,
                                    inferChannelLayout(inst_ch), 0);
        }
        inst->setTransportInfo(tinfo);
        inst->processBlock(group.events, scratch_synth_, num_frames);

        const Track* routing_trk = nullptr;
        size_t meter_idx = group.track_indices.front();
        bool any_audible_in_group = false;
        for (size_t idx : group.track_indices) {
            if (isTrackAudible(project_.tracks[idx])) {
                if (!routing_trk) {
                    routing_trk = &project_.tracks[idx];
                    meter_idx = idx;
                }
                any_audible_in_group = true;
            }
        }
        if (!any_audible_in_group) continue;

        // Track FX chain of the routing track (first audible in group).
        applyFxChain(routing_trk->fx_slots, scratch_synth_, num_frames, &group.events);

        PanParams pp;
        pp.volume_db = routing_trk->volume_db;
        pp.pan_x = routing_trk->pan_x;
        pp.pan_y = routing_trk->pan_y;
        pp.lfe_send_db = routing_trk->lfe_send_db;

        float pk = SurroundPanner::mixIntoBus(scratch_synth_, num_frames, master_out, pp);
        // Attribute the (shared-slot) peak to every track that contributed
        // notes recently (still sounding), so each channel row meters its
        // own activity instead of everything landing on the first track.
        const int64_t fresh_window = project_.sample_rate / 4; // 250 ms
        for (size_t idx : group.track_indices) {
            bool active = idx < contributed.size() && contributed[idx];
            if (!active) {
                auto ln = track_last_note_sample_.find(idx);
                active = ln != track_last_note_sample_.end() &&
                         block_start - ln->second >= 0 &&
                         block_start - ln->second <= fresh_window;
            }
            if (active && idx < kMaxMeterTracks) {
                storeAtomicMax(track_peaks_[idx], pk);
            }
        }
        (void)meter_idx;
    }

    // 2. Render Waveform (Audio) tracks and mix into master bus (only when transport is running)
    for (size_t i = 0; transport_playing && i < project_.tracks.size(); ++i) {
        const Track& trk = project_.tracks[i];
        if (trk.kind != TrackKind::Audio) continue;
        if (!isTrackAudible(trk)) continue;

        auto ait = audio_tracks_.find(trk.id);
        if (ait == audio_tracks_.end()) continue;
        const RuntimeAudioTrack& rat = ait->second;

        PanParams pp;
        pp.volume_db = trk.volume_db;
        pp.pan_x = trk.pan_x;
        pp.pan_y = trk.pan_y;
        pp.lfe_send_db = trk.lfe_send_db;

        for (size_t ci = 0; ci < trk.clips.size(); ++ci) {
            const AudioClip& clip = trk.clips[ci];
            const AudioBuffer* pb = rat.clipBuffer(ci);
            if (!pb || pb->empty()) continue;
            const AudioBuffer& src = *pb;

            int64_t src_len = static_cast<int64_t>(src.numFrames());
            int64_t trim_start = std::clamp<int64_t>(clip.trim_start_sample, 0, src_len);
            int64_t trim_end = (clip.trim_end_sample >= 0)
                                   ? std::min<int64_t>(clip.trim_end_sample, src_len)
                                   : src_len;
            int64_t clip_len = trim_end - trim_start;
            if (clip_len <= 0) continue;

            int64_t clip_tl_start = clip.start_sample;
            int64_t clip_tl_end = clip_tl_start + clip_len;

            int64_t ov_start = std::max(block_start, clip_tl_start);
            int64_t ov_end = std::min(block_end, clip_tl_end);
            if (ov_end <= ov_start) continue;

            uint32_t sch = static_cast<uint32_t>(src.numChannels());
            if (scratch_audio_.numChannels() != sch || scratch_audio_.numFrames() < num_frames ||
                scratch_audio_.layout != src.layout) {
                scratch_audio_.allocate(sch, num_frames, project_.sample_rate, src.layout, src.channel_mask);
            }
            for (uint32_t c = 0; c < sch; ++c) {
                std::fill(scratch_audio_.channels[c].begin(), scratch_audio_.channels[c].begin() + num_frames, 0.0f);
            }

            float clip_gain = dbToLinear(clip.clip_gain_db);
            int64_t fade_in = std::max<int64_t>(0, clip.fade_in_samples);
            int64_t fade_out = std::max<int64_t>(0, clip.fade_out_samples);

            for (int64_t tl = ov_start; tl < ov_end; ++tl) {
                int64_t rel = tl - clip_tl_start;
                size_t src_idx = static_cast<size_t>(trim_start + rel);
                uint32_t dst_idx = static_cast<uint32_t>(tl - block_start);

                float env = clip_gain;
                if (fade_in > 0 && rel < fade_in) {
                    env *= static_cast<float>(rel) / static_cast<float>(fade_in);
                }
                if (fade_out > 0 && rel >= clip_len - fade_out) {
                    env *= static_cast<float>(clip_len - 1 - rel) / static_cast<float>(fade_out);
                }

                for (uint32_t c = 0; c < sch; ++c) {
                    scratch_audio_.channels[c][dst_idx] = src.channels[c][src_idx] * env;
                }
            }

            applyFxChain(trk.fx_slots, scratch_audio_, num_frames, nullptr);

            float pk = SurroundPanner::mixIntoBus(scratch_audio_, num_frames, master_out, pp);
            if (i < kMaxMeterTracks) {
                storeAtomicMax(track_peaks_[i], pk);
            }
        }
    }

    // 2b. Master FX chain (after mixdown, before master volume)
    applyFxChain(project_.master_bus.fx_slots, master_out, num_frames, nullptr);

    // 3. Apply master volume & update master peak meters
    float master_gain = dbToLinear(project_.master_bus.volume_db);
    for (uint32_t c = 0; c < m_ch; ++c) {
        float* buf = master_out.channels[c].data();
        float ch_pk = 0.0f;
        for (uint32_t f = 0; f < num_frames; ++f) {
            float v = buf[f] * master_gain;
            buf[f] = v;
            ch_pk = std::max(ch_pk, std::fabs(v));
        }
        if (c < 8) storeAtomicMax(master_peaks_[c], ch_pk);
    }

    // 4. Advance playhead (only when transport is playing; live stopped audition leaves playhead fixed)
    if (transport_playing) {
        int64_t next_pos = block_end;
        const bool loop_on = !force_active && loop_enabled_.load(std::memory_order_acquire);
        if (loop_on) {
            int64_t le = loop_end_.load(std::memory_order_acquire);
            int64_t ls = loop_start_.load(std::memory_order_acquire);
            if (le > ls && next_pos >= le) {
                next_pos = ls;
                allNotesOffLocked();
            }
        } else if (!force_active) {
            // Auto-stop: halt transport 2 s past the end of the content so
            // synth release/reverb tails ring out, then return to zero
            // (stop-button equivalent: playhead back at the song start).
            const int64_t content_end = totalLengthLocked();
            if (content_end > 0 && project_.sample_rate > 0) {
                const int64_t stop_at = content_end + 2 * static_cast<int64_t>(project_.sample_rate);
                if (next_pos >= stop_at) {
                    next_pos = 0;
                    playing_.store(false, std::memory_order_release);
                }
            }
        }
        playhead_sample_.store(next_pos, std::memory_order_release);
    }
}

Result MixerEngine::renderOffline(AudioBuffer& out_buffer, const ExportOptions& opt,
                                  std::function<void(double)> progress_cb) {
    int64_t start = std::max<int64_t>(0, opt.start_sample);
    int64_t end = opt.end_sample;
    if (end < 0) {
        int64_t content_len = totalLengthSamples();
        int64_t tail = static_cast<int64_t>(std::llround(std::max(0.0, opt.tail_seconds) *
                                                         static_cast<double>(project_.sample_rate)));
        end = content_len + tail;
    }
    if (end <= start) {
        return Result::fail("Nothing to render (project length is 0 samples)");
    }

    std::lock_guard<std::mutex> lock(mutex_);

    int64_t saved_pos = playhead_sample_.load(std::memory_order_acquire);
    bool saved_playing = playing_.load(std::memory_order_acquire);

    // Single-track bounce: mute everything except the target track for the
    // duration of the render (restored below). Muted tracks contribute no
    // events at all (see processBlockLocked), so heavy plugins on other
    // tracks cost nothing here.
    std::vector<char> saved_mute;
    std::vector<char> saved_selected;
    const bool use_only = !opt.only_track_id.empty() || !opt.only_track_ids.empty();
    if (use_only) {
        std::unordered_set<std::string> keep(opt.only_track_ids.begin(),
                                             opt.only_track_ids.end());
        if (!opt.only_track_id.empty()) keep.insert(opt.only_track_id);
        saved_mute.reserve(project_.tracks.size());
        saved_selected.reserve(project_.tracks.size());
        for (auto& t : project_.tracks) {
            saved_mute.push_back(t.mute ? 1 : 0);
            saved_selected.push_back(t.selected ? 1 : 0);
            t.mute = keep.count(t.id) == 0;
            t.selected = false;
        }
    }

    setAllInstrumentsOfflineLocked(true);
    resetAllInstrumentsLocked();
    playhead_sample_.store(start, std::memory_order_release);

    size_t total_frames = static_cast<size_t>(end - start);
    uint32_t m_ch = project_.master_bus.channels;
    AudioBuffer full_master;
    full_master.allocate(m_ch, total_frames, project_.sample_rate,
                         project_.master_bus.layout, project_.master_bus.channel_mask);

    uint32_t bs = std::max<uint32_t>(64, opt.block_size);
    AudioBuffer block_buf;
    block_buf.allocate(m_ch, bs, project_.sample_rate,
                       project_.master_bus.layout, project_.master_bus.channel_mask);

    size_t rendered = 0;
    while (rendered < total_frames) {
        uint32_t n = static_cast<uint32_t>(std::min<size_t>(bs, total_frames - rendered));
        processBlockLocked(block_buf, n, /*force_active=*/true);
        for (uint32_t c = 0; c < m_ch; ++c) {
            std::copy(block_buf.channels[c].begin(),
                      block_buf.channels[c].begin() + n,
                      full_master.channels[c].begin() + static_cast<ptrdiff_t>(rendered));
        }
        rendered += n;
        if (progress_cb) {
            progress_cb(static_cast<double>(rendered) / static_cast<double>(total_frames));
        }
    }

    setAllInstrumentsOfflineLocked(false);
    resetAllInstrumentsLocked();
    playhead_sample_.store(saved_pos, std::memory_order_release);
    playing_.store(saved_playing, std::memory_order_release);
    if (use_only) {
        for (size_t i = 0; i < project_.tracks.size() && i < saved_mute.size(); ++i) {
            project_.tracks[i].mute = saved_mute[i] != 0;
            project_.tracks[i].selected = saved_selected[i] != 0;
        }
    }

    if (opt.downmix_to_stereo && m_ch != 2) {
        out_buffer = Downmixer::downmixBufferToStereo(full_master, opt.downmix_options);
    } else {
        out_buffer = std::move(full_master);
    }

    if (opt.soft_limiter) {
        for (auto& ch : out_buffer.channels) {
            for (float& s : ch) {
                if (std::fabs(s) > 0.9f) {
                    s = std::tanh(s);
                }
            }
        }
    }

    if (opt.normalize_peak) {
        float pk = out_buffer.peakAll();
        if (pk > 1e-6f) {
            float target = dbToLinear(opt.normalize_target_db);
            float scale = target / pk;
            for (auto& ch : out_buffer.channels) {
                for (float& s : ch) s *= scale;
            }
        }
    }

    return Result::success();
}

Result MixerEngine::exportToFile(const std::string& output_path, const ExportOptions& opt,
                                 std::function<void(double)> progress_cb) {
    AudioBuffer rendered;
    Result r = renderOffline(rendered, opt, std::move(progress_cb));
    if (!r) return r;
    return AudioIO::writeFile(output_path, rendered, opt.file_format);
}

} // namespace ethdaw
