#include "core/audio_io.hpp"
#include "core/flac_io.hpp"
#include "core/json.hpp"
#include "core/project.hpp"
#include "core/smf_io.hpp"
#include "core/wav_io.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace ethdaw;

namespace {

int g_pass = 0;
int g_fail = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        std::cerr << "[FAIL] " << __func__ << ":" << __LINE__ << " -> " << (msg) << "\n"; \
        ++g_fail; \
        return; \
    } \
} while (0)

void passTest(const char* name) {
    ++g_pass;
    std::cout << "[PASS] " << name << "\n";
}

AudioBuffer makeTestWave(ChannelLayout layout, uint32_t sample_rate, size_t frames) {
    uint32_t nch = defaultChannelCount(layout);
    AudioBuffer buf;
    buf.allocate(nch, frames, sample_rate, layout, defaultChannelMask(layout));

    std::mt19937 rng(12345u + nch * 77u);
    std::uniform_real_distribution<float> dist(-0.25f, 0.25f);

    for (uint32_t c = 0; c < nch; ++c) {
        double freq = 220.0 + 110.0 * static_cast<double>(c);
        for (size_t f = 0; f < frames; ++f) {
            if (c == 0 && f >= 100 && f < 600) {
                // Constant DC region to exercise FLAC CONSTANT / FIXED
                buf.channels[c][f] = 0.0f;
            } else if (c == nch - 1 && f >= 4096 && f < 4500) {
                // White noise burst to exercise Rice2 / VERBATIM fallback
                buf.channels[c][f] = dist(rng);
            } else {
                double t = static_cast<double>(f) / static_cast<double>(sample_rate);
                buf.channels[c][f] = static_cast<float>(0.6 * std::sin(2.0 * 3.141592653589793 * freq * t + 0.3 * c));
            }
        }
    }
    return buf;
}

void testJsonRoundTrip() {
    JsonValue obj = JsonValue::makeObject();
    obj["title"] = "日本語タイトル \"Quote\" \\Slash\nLine2";
    obj["pi"] = 3.14159265358979;
    obj["neg"] = -42;
    obj["flag"] = true;
    obj["empty"] = nullptr;
    JsonValue arr = JsonValue::makeArray();
    arr.push_back(1);
    arr.push_back("abc");
    arr.push_back(false);
    obj["arr"] = std::move(arr);

    std::string dumped = obj.dump(2);
    JsonValue parsed;
    std::string err;
    CHECK(JsonValue::parse(dumped, parsed, err), "JSON parse failed: " + err);
    CHECK(parsed.at("title").asString() == "日本語タイトル \"Quote\" \\Slash\nLine2", "UTF-8/escape mismatch");
    CHECK(std::fabs(parsed.at("pi").asDouble() - 3.14159265358979) < 1e-12, "Float mismatch");
    CHECK(parsed.at("neg").asInt() == -42, "Negative int mismatch");
    CHECK(parsed.at("flag").asBool() == true, "Bool mismatch");
    CHECK(parsed.at("empty").isNull(), "Null mismatch");
    CHECK(parsed.at("arr").asArray().size() == 3, "Array size mismatch");

    // Malformed JSON must fail
    JsonValue bad;
    CHECK(!JsonValue::parse("{bad json}", bad, err), "Malformed JSON should fail");
    passTest("JSON round-trip & error detection");
}

void testSmfMultichannelAndSingleChannelWriteback() {
    // Build a Format 1 SMF with Conductor + 3 channels (CH1 Lead, CH2 Bass, CH10 Drums)
    SmfFile smf;
    smf.format = 1;
    smf.ppqn = 480;

    // Track 0: Conductor (120 BPM @ 0, 150 BPM @ 960; 4/4 @ 0, 3/4 @ 1920)
    SmfTrack cond;
    cond.name = "Conductor";
    cond.events.push_back({0, MidiEventKind::Meta, 0, 0, 0, 0x51, {0x07, 0xA1, 0x20}}); // 500000us = 120 BPM
    cond.events.push_back({960, MidiEventKind::Meta, 0, 0, 0, 0x51, {0x06, 0x1A, 0x80}}); // 400000us = 150 BPM
    cond.events.push_back({0, MidiEventKind::Meta, 0, 0, 0, 0x58, {4, 2, 24, 8}}); // 4/4
    cond.events.push_back({1920, MidiEventKind::Meta, 0, 0, 0, 0x58, {3, 2, 24, 8}}); // 3/4
    cond.events.push_back({0, MidiEventKind::Meta, 0, 0, 0, 0x59, {2, 0}}); // D major
    smf.tracks.push_back(cond);

    // Track 1: CH1 Lead + CH2 Bass intentionally mixed in same track to test surgical CH separation
    SmfTrack mix_trk;
    mix_trk.name = "MixedLeads";
    // CH1 (0)
    mix_trk.events.push_back({0, MidiEventKind::ProgramChange, 0, 81, 0, 0, {}});
    mix_trk.events.push_back({0, MidiEventKind::ControlChange, 0, 7, 110, 0, {}});
    mix_trk.events.push_back({0, MidiEventKind::NoteOn, 0, 60, 100, 0, {}});
    mix_trk.events.push_back({480, MidiEventKind::NoteOff, 0, 60, 0, 0, {}});
    // Overlapping same-pitch note on CH1 (stress test FIFO pairing)
    mix_trk.events.push_back({480, MidiEventKind::NoteOn, 0, 64, 90, 0, {}});
    mix_trk.events.push_back({720, MidiEventKind::NoteOn, 0, 64, 80, 0, {}});
    mix_trk.events.push_back({960, MidiEventKind::NoteOff, 0, 64, 0, 0, {}});
    mix_trk.events.push_back({1200, MidiEventKind::NoteOff, 0, 64, 0, 0, {}});
    // PitchBend on CH1
    MidiEvent pb;
    pb.tick = 240;
    pb.kind = MidiEventKind::PitchBend;
    pb.channel = 0;
    pb.setPitchBendValue(2048);
    mix_trk.events.push_back(pb);

    // CH2 (1) Bass
    mix_trk.events.push_back({0, MidiEventKind::NoteOn, 1, 36, 120, 0, {}});
    mix_trk.events.push_back({960, MidiEventKind::NoteOff, 1, 36, 0, 0, {}});
    smf.tracks.push_back(mix_trk);

    // Track 2: CH10 (9) Drums + SysEx
    SmfTrack drum_trk;
    drum_trk.name = "Drums";
    drum_trk.events.push_back({0, MidiEventKind::SysEx, 0, 0, 0, 0, {0x7E, 0x7F, 0x09, 0x01, 0xF7}});
    drum_trk.events.push_back({0, MidiEventKind::NoteOn, 9, 36, 127, 0, {}});
    drum_trk.events.push_back({240, MidiEventKind::NoteOn, 9, 36, 0, 0, {}}); // NoteOn vel=0 as NoteOff
    smf.tracks.push_back(drum_trk);

    std::vector<uint8_t> smf_bytes;
    Result r = SmfIO::encodeBytes(smf, smf_bytes);
    CHECK(r.ok, "SMF encode failed: " + r.error);

    SmfFile decoded;
    r = SmfIO::decodeBytes(smf_bytes, decoded);
    CHECK(r.ok, "SMF decode failed: " + r.error);
    CHECK(decoded.ppqn == 480 && decoded.tracks.size() == 3, "SMF header mismatch");

    // Verify TempoMap across tempo change:
    // 0..960 ticks (2 beats @ 120 BPM = 1.0s) + 960..1920 ticks (2 beats @ 150 BPM = 0.8s) = 1.8s
    TempoMap tm = SmfIO::extractTempoMap(decoded);
    double sec1920 = tm.tickToSeconds(1920);
    CHECK(std::fabs(sec1920 - 1.8) < 1e-6, "TempoMap tickToSeconds error: " + std::to_string(sec1920));
    CHECK(tm.secondsToTick(1.8) == 1920, "TempoMap secondsToTick mismatch");
    CHECK(tm.tickToSample(1920, 48000) == 86400, "TempoMap tickToSample mismatch");

    // Extract CH1 only, edit notes, sync back to events, merge into original SMF
    MidiDocument ch1 = SmfIO::extractChannel(decoded, 1);
    CHECK(ch1.channel == 1, "CH1 channel mismatch");
    CHECK(ch1.notes.size() == 3, "CH1 note count expected 3 (incl. overlapping), got " + std::to_string(ch1.notes.size()));

    // Edit CH1: remove second note, transpose first note up +12, add new note at tick 1440
    ch1.notes[0].pitch = 72;
    ch1.notes.erase(ch1.notes.begin() + 1);
    ch1.notes.push_back({1440, 480, 67, 115, 0});
    ch1.syncEventsFromNotes();

    SmfIO::mergeChannelIntoSmf(decoded, ch1);

    // Re-encode and re-decode to verify persistence
    std::vector<uint8_t> smf_bytes2;
    CHECK(SmfIO::encodeBytes(decoded, smf_bytes2).ok, "Re-encode SMF failed");
    SmfFile decoded2;
    CHECK(SmfIO::decodeBytes(smf_bytes2, decoded2).ok, "Re-decode SMF failed");

    // Verify CH1 updated and CC/Program/PitchBend preserved
    MidiDocument ch1_after = SmfIO::extractChannel(decoded2, 1);
    CHECK(ch1_after.notes.size() == 3, "CH1 after edit should have 3 notes");
    CHECK(ch1_after.notes[0].pitch == 72, "CH1 transposed note mismatch");
    CHECK(ch1_after.notes[2].start_tick == 1440 && ch1_after.notes[2].pitch == 67, "CH1 added note mismatch");

    bool found_pb = false, found_pc = false;
    for (const auto& ev : ch1_after.events) {
        if (ev.kind == MidiEventKind::PitchBend && ev.pitchBendValue() == 2048) found_pb = true;
        if (ev.kind == MidiEventKind::ProgramChange && ev.data1 == 81) found_pc = true;
    }
    CHECK(found_pb && found_pc, "CH1 non-note events (PB/PC) must survive note sync & merge");

    // Verify CH2 and CH10 untouched!
    MidiDocument ch2_after = SmfIO::extractChannel(decoded2, 2);
    CHECK(ch2_after.notes.size() == 1 && ch2_after.notes[0].pitch == 36 && ch2_after.notes[0].duration_ticks == 960,
          "CH2 was corrupted by CH1 writeback");
    MidiDocument ch10_after = SmfIO::extractChannel(decoded2, 10);
    CHECK(ch10_after.notes.size() == 1 && ch10_after.notes[0].pitch == 36 && ch10_after.notes[0].duration_ticks == 240,
          "CH10 was corrupted by CH1 writeback");

    // Verify TempoMap still intact
    TempoMap tm2 = SmfIO::extractTempoMap(decoded2);
    CHECK(std::fabs(tm2.tickToSeconds(1920) - 1.8) < 1e-6, "TempoMap corrupted after CH1 writeback");

    passTest("SMF Format 1 round-trip, TempoMap, 1CH extraction & surgical CH writeback");
}

void testMultichannelWavRoundTrip() {
    const std::vector<ChannelLayout> layouts = {
        ChannelLayout::Mono,
        ChannelLayout::Stereo,
        ChannelLayout::Surround50,
        ChannelLayout::Surround51,
        ChannelLayout::Surround70,
        ChannelLayout::Surround71
    };
    const std::vector<WavSampleFormat> formats = {
        WavSampleFormat::Pcm16,
        WavSampleFormat::Pcm24,
        WavSampleFormat::Float32
    };

    for (auto layout : layouts) {
        AudioBuffer orig = makeTestWave(layout, 48000, 1234);
        for (auto fmt : formats) {
            std::vector<uint8_t> bytes;
            Result r = WavIO::encodeBytes(orig, fmt, bytes);
            CHECK(r.ok, "WAV encode failed: " + r.error);

            AudioBuffer dec;
            r = WavIO::decodeBytes(bytes, dec);
            CHECK(r.ok, "WAV decode failed: " + r.error);

            CHECK(dec.numChannels() == orig.numChannels(), "WAV channel count mismatch");
            CHECK(dec.numFrames() == orig.numFrames(), "WAV frame count mismatch");
            CHECK(dec.sample_rate == orig.sample_rate, "WAV sample_rate mismatch");
            CHECK(dec.layout == orig.layout, "WAV layout mismatch");
            if (orig.numChannels() > 2) {
                CHECK(dec.channel_mask == orig.channel_mask, "WAV extensible channel_mask mismatch");
            }

            float tol = (fmt == WavSampleFormat::Pcm16) ? (1.1f / 32768.0f)
                      : (fmt == WavSampleFormat::Pcm24) ? (1.1f / 8388608.0f)
                      : 0.0f;
            for (size_t c = 0; c < orig.numChannels(); ++c) {
                for (size_t f = 0; f < orig.numFrames(); ++f) {
                    float diff = std::fabs(dec.channels[c][f] - orig.channels[c][f]);
                    CHECK(diff <= tol, "WAV sample diff exceeded tol: " + std::to_string(diff));
                }
            }
        }
    }
    passTest("Multichannel WAV (1/2/5.0/5.1/7.0/7.1 x PCM16/PCM24/Float32) round-trip");
}

void testMultichannelFlacRoundTripAndCorruption() {
    const std::vector<ChannelLayout> layouts = {
        ChannelLayout::Mono,
        ChannelLayout::Stereo,
        ChannelLayout::Surround50,
        ChannelLayout::Surround51,
        ChannelLayout::Surround70,
        ChannelLayout::Surround71
    };
    const std::vector<uint16_t> depths = {16, 24};

    for (auto layout : layouts) {
        // Non-multiple of 4096 (5003 frames) to test multi-frame + trailing partial block
        AudioBuffer orig = makeTestWave(layout, 48000, 5003);
        for (uint16_t bps : depths) {
            std::vector<uint8_t> bytes;
            Result r = FlacIO::encodeBytes(orig, bps, bytes);
            CHECK(r.ok, "FLAC encode failed: " + r.error);

            AudioBuffer dec;
            r = FlacIO::decodeBytes(bytes, dec);
            CHECK(r.ok, "FLAC decode failed: " + r.error);

            CHECK(dec.numChannels() == orig.numChannels(), "FLAC channel count mismatch");
            CHECK(dec.numFrames() == orig.numFrames(), "FLAC frame count mismatch");
            CHECK(dec.sample_rate == orig.sample_rate, "FLAC sample_rate mismatch");
            CHECK(dec.channel_mask == orig.channel_mask, "FLAC channel_mask mismatch");
            CHECK(dec.layout == orig.layout, "FLAC layout mismatch");
            CHECK(dec.source_bits_per_sample == bps, "FLAC bps mismatch");

            // Verify exact quantized sample fidelity (lossless!)
            double scale = (bps == 16) ? 32768.0 : 8388608.0;
            int32_t qmin = (bps == 16) ? -32768 : -8388608;
            int32_t qmax = (bps == 16) ? 32767 : 8388607;
            for (size_t c = 0; c < orig.numChannels(); ++c) {
                for (size_t f = 0; f < orig.numFrames(); ++f) {
                    int32_t q_orig = std::clamp<int32_t>(
                        static_cast<int32_t>(std::llrint(static_cast<double>(orig.channels[c][f]) * scale)), qmin, qmax);
                    int32_t q_dec = std::clamp<int32_t>(
                        static_cast<int32_t>(std::llrint(static_cast<double>(dec.channels[c][f]) * scale)), qmin, qmax);
                    CHECK(q_orig == q_dec, "FLAC lossless integer sample mismatch!");
                }
            }

            // Corruption test: flip 1 bit inside frame payload -> CRC-16/CRC-8/MD5 must reject!
            if (layout == ChannelLayout::Surround51 && bps == 24) {
                std::vector<uint8_t> corrupted = bytes;
                corrupted[corrupted.size() / 2] ^= 0x04u;
                AudioBuffer dummy;
                Result bad = FlacIO::decodeBytes(corrupted, dummy);
                CHECK(!bad.ok, "Corrupted FLAC stream must be rejected by CRC/MD5 check");
            }
        }
    }
    passTest("Multichannel FLAC (1/2/5.0/5.1/7.0/7.1 x 16/24-bit, lossless + CRC/MD5 rejection)");
}

void testProjectSeparateAssetsAndValidation() {
    const std::string proj_dir = "build/test_proj_step1";
    std::error_code ec;
    fs::remove_all(proj_dir, ec);
    fs::create_directories(proj_dir + "/assets/midi");
    fs::create_directories(proj_dir + "/assets/audio");
    fs::create_directories(proj_dir + "/assets/states");

    // 1. Write separate external assets
    MidiDocument doc;
    doc.ppqn = 480;
    doc.channel = 1;
    doc.track_name = "Lead";
    doc.conductor.ensureDefaults();
    doc.notes.push_back({0, 480, 60, 100, 0});
    doc.notes.push_back({480, 480, 64, 105, 0});
    doc.syncEventsFromNotes();
    SmfFile smf = SmfIO::buildSmfFromDocument(doc);
    CHECK(SmfIO::writeFile(proj_dir + "/assets/midi/song.mid", smf).ok, "Write external SMF failed");

    AudioBuffer mono_buf = makeTestWave(ChannelLayout::Mono, 48000, 1024);
    AudioBuffer surr_buf = makeTestWave(ChannelLayout::Surround51, 48000, 2048);
    CHECK(AudioIO::writeFile(proj_dir + "/assets/audio/vox_mono.wav", mono_buf, AudioFileFormat::WavPcm24).ok,
          "Write mono WAV failed");
    CHECK(AudioIO::writeFile(proj_dir + "/assets/audio/bed_5_1.flac", surr_buf, AudioFileFormat::Flac24).ok,
          "Write 5.1 FLAC failed");

    // 2. Build Project referencing external assets without embedding them
    Project proj;
    proj.name = "Surround Synth Demo";
    proj.sample_rate = 48000;
    proj.ppqn = 480;
    proj.master_bus = {ChannelLayout::Surround51, 6, kMask51, -1.5f};
    proj.conductor.ppqn = 480;
    proj.conductor.tempos = {{0, 461538}}; // ~130 BPM
    proj.conductor.time_signatures = {{0, 4, 4, 24, 8}};

    proj.instruments.push_back({
        "inst_builtin", "Builtin Poly", InstrumentType::BuiltinSynth, "", "", "", 0
    });
    proj.instruments.push_back({
        "inst_klick809", "KLICK-809", InstrumentType::Vst3,
        "/usr/local/lib/vst3/KLICK-809.vst3", "0123456789ABCDEF0123456789ABCDEF",
        "assets/states/inst_klick809.vststate", 2
    });

    Track t1;
    t1.id = "trk_midi_1";
    t1.kind = TrackKind::Midi;
    t1.name = "Lead CH1";
    t1.midi_file = "assets/midi/song.mid";
    t1.midi_channel = 1;
    t1.instrument_id = "inst_builtin";
    t1.volume_db = -3.0f;
    proj.tracks.push_back(t1);

    Track t2;
    t2.id = "trk_midi_2";
    t2.kind = TrackKind::Midi;
    t2.name = "Drums CH10";
    t2.midi_file = "assets/midi/song.mid";
    t2.midi_channel = 10;
    t2.instrument_id = "inst_klick809";
    proj.tracks.push_back(t2);

    Track t3;
    t3.id = "trk_audio_1";
    t3.kind = TrackKind::Audio;
    t3.name = "Vocal Mono";
    { AudioClip c; c.file = "assets/audio/vox_mono.wav"; c.start_sample = 48000; t3.setSingleClip(c); }
    t3.channels = 1;
    t3.channel_layout = ChannelLayout::Mono;
    t3.channel_mask = kMaskMono;
    proj.tracks.push_back(t3);

    Track t4;
    t4.id = "trk_audio_2";
    t4.kind = TrackKind::Audio;
    t4.name = "Surround 5.1 Bed";
    { AudioClip c; c.file = "assets/audio/bed_5_1.flac"; t4.setSingleClip(c); }
    t4.channels = 6;
    t4.channel_layout = ChannelLayout::Surround51;
    t4.channel_mask = kMask51;
    proj.tracks.push_back(t4);

    const std::string ethdaw_file = proj_dir + "/project.ethdaw";
    Result r = Project::saveFile(ethdaw_file, proj);
    CHECK(r.ok, "Project::saveFile failed: " + r.error);

    // Ensure .ethdaw is a lightweight manifest (not embedding PCM audio!)
    CHECK(fs::file_size(ethdaw_file) < 8192, ".ethdaw file unexpectedly large");

    Project loaded;
    r = Project::loadFile(ethdaw_file, loaded);
    CHECK(r.ok, "Project::loadFile failed: " + r.error);
    CHECK(loaded.name == proj.name, "Project name mismatch");
    CHECK(loaded.master_bus.layout == ChannelLayout::Surround51 && loaded.master_bus.channels == 6,
          "Master bus mismatch");
    CHECK(loaded.instruments.size() == 2 && loaded.tracks.size() == 4, "Track/instrument count mismatch");
    CHECK(loaded.tracks[1].midi_channel == 10 && loaded.tracks[1].instrument_id == "inst_klick809",
          "MIDI track 2 mapping mismatch");

    // Verify resolved external assets load cleanly via AudioIO & SmfIO
    SmfFile loaded_smf;
    CHECK(SmfIO::readFile(loaded.resolveAssetPath(loaded.tracks[0].midi_file), loaded_smf).ok,
          "Resolved SMF asset failed to load");
    AudioBuffer loaded_mono, loaded_51;
    CHECK(AudioIO::readFile(loaded.resolveAssetPath(loaded.tracks[2].clips[0].file), loaded_mono).ok,
          "Resolved WAV asset failed to load");
    CHECK(AudioIO::readFile(loaded.resolveAssetPath(loaded.tracks[3].clips[0].file), loaded_51).ok,
          "Resolved FLAC asset failed to load");
    CHECK(loaded_mono.numChannels() == 1 && loaded_51.numChannels() == 6 &&
          loaded_51.layout == ChannelLayout::Surround51, "Loaded asset layouts mismatch");

    // Validation tests: invalid MIDI channel or dangling instrument_id must fail
    Project bad = proj;
    bad.tracks[0].midi_channel = 0;
    CHECK(!bad.validate().ok, "MIDI channel 0 should fail validation");

    bad = proj;
    bad.tracks[0].instrument_id = "nonexistent";
    CHECK(!bad.validate().ok, "Unknown instrument_id should fail validation");

    passTest("Project (.ethdaw) separate-asset save/load, asset resolution & validation");
}

} // namespace

int main() {
    testJsonRoundTrip();
    testSmfMultichannelAndSingleChannelWriteback();
    testMultichannelWavRoundTrip();
    testMultichannelFlacRoundTripAndCorruption();
    testProjectSeparateAssetsAndValidation();

    std::cout << "\n=== Step 1 Test Summary: " << g_pass << " passed, " << g_fail << " failed ===\n";
    return (g_fail == 0) ? 0 : 1;
}
