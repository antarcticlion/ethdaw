#include "core/audio_io.hpp"
#include "core/project.hpp"
#include "core/smf_io.hpp"
#include "engine/mixer_engine.hpp"
#include "vst3/vst3_instrument.hpp"
#include "vst3/vst3_scanner.hpp"

#include <cmath>
#include <filesystem>
#include <iostream>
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

double dftMagnitudeAt(const std::vector<float>& x, uint32_t sr, double freq_hz, size_t start, size_t len) {
    double re = 0.0, im = 0.0;
    const double two_pi_f = 2.0 * 3.14159265358979323846 * freq_hz / static_cast<double>(sr);
    for (size_t i = 0; i < len; ++i) {
        double w = 0.5 * (1.0 - std::cos(2.0 * 3.14159265358979323846 * i / static_cast<double>(len)));
        double s = static_cast<double>(x[start + i]) * w;
        double ang = two_pi_f * static_cast<double>(i);
        re += s * std::cos(ang);
        im -= s * std::sin(ang);
    }
    return std::sqrt(re * re + im * im) / static_cast<double>(len);
}

const std::string kPluginDir    = "build/plugins";
const std::string kPluginBundle = "build/plugins/EarthTestSynth.vst3";

void testVst3ScannerDiscovery() {
    auto found = Vst3Scanner::scanDirectory(kPluginDir, /*instruments_only=*/true);
    CHECK(found.size() == 1, "Expected 1 VST3 instrument in build/plugins, got " + std::to_string(found.size()));
    const auto& pi = found[0];
    CHECK(pi.name == "EarthTestSynth", "Unexpected plugin name: " + pi.name);
    CHECK(pi.vendor == "Earth Audio Lab", "Unexpected vendor: " + pi.vendor);
    CHECK(pi.version == "1.0.0", "Unexpected version: " + pi.version);
    CHECK(pi.sub_categories == "Instrument|Synth", "Unexpected sub_categories: " + pi.sub_categories);
    CHECK(pi.is_instrument, "Plugin should be marked as instrument");
    CHECK(pi.class_id.size() == 32, "Class ID hex must be 32 chars");

    passTest("Vst3Scanner bundle resolution & IPluginFactory2 discovery (EarthTestSynth.vst3)");
}

void testVst3DirectDspMidiMappingAndStateRoundTrip() {
    const uint32_t sr = 48000;
    Vst3Instrument inst;
    Result r = inst.load(kPluginBundle);
    CHECK(r.ok, "Vst3Instrument::load failed: " + r.error);
    CHECK(inst.isLoaded() && inst.outputChannels() == 2, "VST3 stereo output bus check failed");

    // 1. Parameter enumeration & value formatting
    auto params = inst.getParameters();
    CHECK(params.size() == 4, "Expected 4 parameters, got " + std::to_string(params.size()));
    CHECK(params[0].title == "Output Gain" && params[2].title == "Transpose", "Parameter titles mismatch");
    CHECK(inst.formatParameterValue(2, 1.0) == "+12 st", "Unexpected formatted value: " + inst.formatParameterValue(2, 1.0));

    inst.prepare(sr, 512);

    // 2. Sample-accurate NoteOn at sample_offset = 137 (A4 = 440 Hz)
    AudioBuffer blk;
    blk.allocate(2, 512, sr, ChannelLayout::Stereo, kMaskStereo);
    std::vector<ScheduledMidiEvent> evs;
    evs.push_back({137, {0, MidiEventKind::NoteOn, 0, 69, 127, 0, {}}});
    inst.processBlock(evs, blk, 512);

    for (uint32_t i = 0; i < 137; ++i) {
        CHECK(blk.channels[0][i] == 0.0f && blk.channels[1][i] == 0.0f,
              "Non-zero audio before sample_offset=137");
    }
    CHECK(blk.peakAll() > 0.1f, "Expected audio output after sample_offset=137");

    // Capture 4096 samples of pure sine A4 -> strong 440 Hz, negligible 880 Hz
    std::vector<float> cap;
    cap.reserve(4096);
    std::vector<ScheduledMidiEvent> none;
    for (int b = 0; b < 8; ++b) {
        inst.processBlock(none, blk, 512);
        cap.insert(cap.end(), blk.channels[0].begin(), blk.channels[0].end());
    }
    double mag440_pure = dftMagnitudeAt(cap, sr, 440.0, 0, 4096);
    double mag880_pure = dftMagnitudeAt(cap, sr, 880.0, 0, 4096);
    CHECK(mag440_pure > 0.05 && mag880_pure < mag440_pure * 0.02,
          "Pure A4 sine DFT check failed (440=" + std::to_string(mag440_pure) +
          ", 880=" + std::to_string(mag880_pure) + ")");

    // 3. IMidiMapping test #1: MIDI CC#74 = 127 enables 2nd harmonic -> strong 880 Hz!
    evs.clear();
    evs.push_back({0, {0, MidiEventKind::ControlChange, 0, 74, 127, 0, {}}});
    inst.processBlock(evs, blk, 512);
    cap.clear();
    for (int b = 0; b < 8; ++b) {
        inst.processBlock(none, blk, 512);
        cap.insert(cap.end(), blk.channels[0].begin(), blk.channels[0].end());
    }
    double mag880_harm = dftMagnitudeAt(cap, sr, 880.0, 0, 4096);
    CHECK(mag880_harm > mag440_pure * 0.4,
          "IMidiMapping CC#74 failed to boost 880 Hz 2nd harmonic (got " + std::to_string(mag880_harm) + ")");

    // 4. IMidiMapping test #2: PitchBend = +8191 (+2 semitones: A4 -> B4 = 493.88 Hz)
    evs.clear();
    MidiEvent pb{0, MidiEventKind::PitchBend, 0, 0, 0, 0, {}};
    pb.setPitchBendValue(8191);
    evs.push_back({0, pb});
    inst.processBlock(evs, blk, 512);
    cap.clear();
    for (int b = 0; b < 8; ++b) {
        inst.processBlock(none, blk, 512);
        cap.insert(cap.end(), blk.channels[0].begin(), blk.channels[0].end());
    }
    double mag494_bend = dftMagnitudeAt(cap, sr, 493.883, 0, 4096);
    double mag440_bend = dftMagnitudeAt(cap, sr, 440.0, 0, 4096);
    CHECK(mag494_bend > mag440_bend * 10.0 && mag494_bend > 0.05,
          "IMidiMapping PitchBend +2st (493.88 Hz) check failed");

    // 5. Reset pitch bend, set Transpose = 1.0 (+12st), Gain = 0.5, Harmonic = 0.0 -> save .vststate
    CHECK(inst.setParameterNormalized(0, 0.5), "setParam Gain failed");
    CHECK(inst.setParameterNormalized(1, 0.0), "setParam Harmonic failed");
    CHECK(inst.setParameterNormalized(2, 1.0), "setParam Transpose (+12st) failed");
    CHECK(inst.setParameterNormalized(3, 0.5), "setParam PitchBend (0st) failed");
    inst.processBlock(none, blk, 512); // flush parameter queue into component

    const std::string state_path = "build/test_proj_step6/direct_test.vststate";
    CHECK(inst.saveStateToFile(state_path).ok, "saveStateToFile failed");
    inst.unload();

    // Reload into fresh Vst3Instrument instance and restore .vststate
    Vst3Instrument inst2;
    CHECK(inst2.load(kPluginBundle).ok, "Reload VST3 failed");
    CHECK(inst2.loadStateFromFile(state_path).ok, "loadStateFromFile failed");
    CHECK(std::fabs(inst2.getParameterNormalized(0) - 0.5) < 1e-6, "Restored Gain mismatch");
    CHECK(std::fabs(inst2.getParameterNormalized(2) - 1.0) < 1e-6, "Restored Transpose mismatch");

    // Playing A4 (69) with restored +12st transpose must yield 880 Hz (A5)!
    inst2.prepare(sr, 512);
    evs.clear();
    evs.push_back({0, {0, MidiEventKind::NoteOn, 0, 69, 127, 0, {}}});
    inst2.processBlock(evs, blk, 512);
    cap.clear();
    for (int b = 0; b < 8; ++b) {
        inst2.processBlock(none, blk, 512);
        cap.insert(cap.end(), blk.channels[0].begin(), blk.channels[0].end());
    }
    double mag880_restored = dftMagnitudeAt(cap, sr, 880.0, 0, 4096);
    double mag440_restored = dftMagnitudeAt(cap, sr, 440.0, 0, 4096);
    CHECK(mag880_restored > mag440_restored * 10.0 && mag880_restored > 0.03,
          "Restored .vststate +12st transpose (880 Hz) audio verification failed");

    passTest("Vst3Instrument direct DSP (sample accuracy, 440Hz DFT, IMidiMapping CC74/PitchBend, IBStream .vststate)");
}

void testMixerEngineVst3ProjectStateAndOfflineBounce() {
    const std::string dir = "build/test_proj_step6";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir + "/assets/midi");
    fs::create_directories(dir + "/assets/audio");
    fs::create_directories(dir + "/assets/states");

    const uint32_t sr = 48000;

    // 1. Create SMF with CH1 A4 (69) for 0.5s
    SmfFile smf;
    smf.format = 1;
    smf.ppqn = 480;
    SmfTrack cond;
    cond.events.push_back({0, MidiEventKind::Meta, 0, 0, 0, 0x51, {0x07, 0xA1, 0x20}}); // 120 BPM
    smf.tracks.push_back(cond);
    SmfTrack ch1;
    ch1.events.push_back({0, MidiEventKind::NoteOn, 0, 69, 120, 0, {}});
    ch1.events.push_back({480, MidiEventKind::NoteOff, 0, 69, 0, 0, {}});
    smf.tracks.push_back(ch1);
    CHECK(SmfIO::writeFile(dir + "/assets/midi/vst_lead.mid", smf).ok, "Write SMF failed");

    // 2. Create 5.1ch FLAC bed with 1500 Hz on Center (ch2)
    AudioBuffer bed51;
    bed51.allocate(6, sr, sr, ChannelLayout::Surround51, kMask51);
    for (size_t f = 0; f < sr; ++f) {
        bed51.channels[2][f] = static_cast<float>(0.2 * std::sin(2.0 * 3.141592653589793 * 1500.0 * f / sr));
    }
    CHECK(AudioIO::writeFile(dir + "/assets/audio/bed_51.flac", bed51, AudioFileFormat::Flac24).ok,
          "Write 5.1 FLAC failed");

    // 3. Build 5.1ch Project referencing EarthTestSynth.vst3 + external .vststate
    auto found = Vst3Scanner::scanDirectory(kPluginDir, true);
    CHECK(!found.empty(), "EarthTestSynth.vst3 not found");
    std::string abs_bundle = fs::absolute(found[0].bundle_path).lexically_normal().generic_string();

    Project proj;
    proj.name = "Step6 VST3 5.1 Project";
    proj.sample_rate = sr;
    proj.ppqn = 480;
    proj.master_bus = {ChannelLayout::Surround51, 6, kMask51, 0.0f};
    proj.conductor.ppqn = 480;
    proj.conductor.ensureDefaults();

    proj.instruments.push_back({
        "inst_vst_1", "EarthTestSynth", InstrumentType::Vst3,
        abs_bundle, found[0].class_id, "assets/states/inst_vst_1.vststate", 0
    });

    Track tm;
    tm.id = "trk_vst"; tm.kind = TrackKind::Midi; tm.name = "VST3 Lead CH1";
    tm.midi_file = "assets/midi/vst_lead.mid"; tm.midi_channel = 1; tm.instrument_id = "inst_vst_1";
    tm.pan_x = -0.5f; tm.pan_y = 1.0f; // Front-Left
    proj.tracks.push_back(tm);

    Track ta;
    ta.id = "trk_bed"; ta.kind = TrackKind::Audio; ta.name = "5.1 Bed";
    { AudioClip c; c.file = "assets/audio/bed_51.flac"; ta.setSingleClip(c); }
    ta.channels = 6; ta.channel_layout = ChannelLayout::Surround51; ta.channel_mask = kMask51;
    proj.tracks.push_back(ta);

    const std::string proj_path = dir + "/project.ethdaw";
    CHECK(Project::saveFile(proj_path, proj).ok, "Save project.ethdaw failed");

    // 4. Load into MixerEngine #1, tweak Transpose = +12st (1.0), flush & saveAllVst3States()
    Project p1;
    CHECK(Project::loadFile(proj_path, p1).ok, "Load p1 failed");
    MixerEngine eng1;
    CHECK(eng1.loadProject(p1).ok, "eng1.loadProject failed");
    CHECK(eng1.loadWarnings().empty(), "Unexpected loadWarnings on valid VST3");
    CHECK(eng1.isInstrumentVst3("inst_vst_1"), "inst_vst_1 should be live VST3");
    CHECK(eng1.setInstrumentParameter("inst_vst_1", 2, 1.0), "setInstrumentParameter Transpose failed");
    // Render one dummy block so controller/host queue syncs into processor state
    AudioBuffer dummy;
    eng1.processBlock(dummy, 512, true);
    CHECK(eng1.saveAllVst3States().ok, "saveAllVst3States failed");
    CHECK(fs::exists(dir + "/assets/states/inst_vst_1.vststate"), ".vststate asset file missing");

    // 5. Reload brand-new MixerEngine #2 from project.ethdaw -> auto-loads VST3 + .vststate!
    Project p2;
    CHECK(Project::loadFile(proj_path, p2).ok, "Load p2 failed");
    MixerEngine eng2;
    CHECK(eng2.loadProject(p2).ok, "eng2.loadProject failed");
    CHECK(eng2.isInstrumentVst3("inst_vst_1"), "eng2 inst_vst_1 should be live VST3");
    CHECK(std::fabs(eng2.getInstrumentParameter("inst_vst_1", 2) - 1.0) < 1e-6,
          "eng2 failed to auto-restore Transpose=+12st from .vststate");

    // 6. Offline bounce 5.1ch WAV (24-bit) & FLAC (24-bit) -> verify bit-exact + DFT (880Hz on FL, 1500Hz on C)
    ExportOptions opt;
    opt.start_sample = 0;
    opt.end_sample = sr;
    opt.file_format = AudioFileFormat::WavPcm24;
    const std::string out_wav = dir + "/vst_mix_51.wav";
    CHECK(eng2.exportToFile(out_wav, opt).ok, "5.1 WAV bounce with VST3 failed");

    opt.file_format = AudioFileFormat::Flac24;
    const std::string out_flac = dir + "/vst_mix_51.flac";
    CHECK(eng2.exportToFile(out_flac, opt).ok, "5.1 FLAC bounce with VST3 failed");

    AudioBuffer b_wav, b_flac;
    CHECK(AudioIO::readFile(out_wav, b_wav).ok && AudioIO::readFile(out_flac, b_flac).ok,
          "Read bounced VST3 5.1 files failed");
    CHECK(b_wav.numChannels() == 6 && b_wav.numFrames() == sr && b_flac.numChannels() == 6 && b_flac.numFrames() == sr,
          "Bounced 5.1 dimensions mismatch");

    for (uint32_t c = 0; c < 6; ++c) {
        for (size_t f = 0; f < sr; ++f) {
            CHECK(std::fabs(b_wav.channels[c][f] - b_flac.channels[c][f]) < 1e-6f,
                  "VST3 24-bit WAV vs FLAC bounce mismatch");
        }
    }

    double m880_fl  = dftMagnitudeAt(b_wav.channels[0], sr, 880.0, 4096, 4096);
    double m440_fl  = dftMagnitudeAt(b_wav.channels[0], sr, 440.0, 4096, 4096);
    double m1500_c  = dftMagnitudeAt(b_wav.channels[2], sr, 1500.0, 4096, 4096);
    CHECK(m880_fl > m440_fl * 10.0 && m880_fl > 0.03,
          "Bounced Front-L missing VST3 restored 880 Hz (880=" + std::to_string(m880_fl) + ")");
    double m1000_c = dftMagnitudeAt(b_wav.channels[2], sr, 1000.0, 4096, 4096);
    CHECK(m1500_c > 0.04 && m1500_c > m1000_c * 20.0, "Bounced Center missing 1500 Hz 5.1 FLAC bed");

    // 7. Missing VST3 fallback test: point to nonexistent .vst3 -> must NOT crash, emit warning, fallback to BuiltinSynth
    Project p_missing = p2;
    p_missing.instruments[0].plugin_path = "/nonexistent/MissingSynth.vst3";
    MixerEngine eng_fb;
    CHECK(eng_fb.loadProject(p_missing).ok, "Missing VST3 should fallback cleanly without failing loadProject");
    CHECK(!eng_fb.isInstrumentVst3("inst_vst_1"), "Fallback instrument should not report isVst3()");
    CHECK(!eng_fb.loadWarnings().empty(), "Missing VST3 should record a loadWarning");

    passTest("MixerEngine + .ethdaw VST3 mount, .vststate auto-restore, 5.1ch WAV/FLAC bounce & missing-plugin fallback");
}

} // namespace

int main() {
    testVst3ScannerDiscovery();
    testVst3DirectDspMidiMappingAndStateRoundTrip();
    testMixerEngineVst3ProjectStateAndOfflineBounce();

    std::cout << "\n=== Step 6 Test Summary: " << g_pass << " passed, " << g_fail << " failed ===\n";
    return (g_fail == 0) ? 0 : 1;
}
