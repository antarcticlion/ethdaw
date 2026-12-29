#include "core/audio_io.hpp"
#include "core/project.hpp"
#include "core/smf_io.hpp"
#include "engine/audio_output.hpp"
#include "engine/builtin_synth.hpp"
#include "engine/mixer_engine.hpp"
#include "engine/surround_panner.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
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

// Compute DFT magnitude at a target frequency (Hz) for spectral verification
double dftMagnitudeAt(const std::vector<float>& x, uint32_t sr, double freq_hz, size_t start, size_t len) {
    double re = 0.0, im = 0.0;
    const double two_pi_f = 2.0 * 3.14159265358979323846 * freq_hz / static_cast<double>(sr);
    for (size_t i = 0; i < len; ++i) {
        double w = 0.5 * (1.0 - std::cos(2.0 * 3.14159265358979323846 * i / static_cast<double>(len))); // Hann
        double s = static_cast<double>(x[start + i]) * w;
        double ang = two_pi_f * static_cast<double>(i);
        re += s * std::cos(ang);
        im -= s * std::sin(ang);
    }
    return std::sqrt(re * re + im * im) / static_cast<double>(len);
}

void testBuiltinSynthDspAndSampleAccuracy() {
    const uint32_t sr = 48000;
    BuiltinSynth synth(1); // FM Electric Piano (clean fundamental)
    synth.prepare(sr, 512);

    // 1. Sample-accurate NoteOn at sample_offset = 173 inside first 512-sample block
    AudioBuffer blk;
    blk.allocate(2, 512, sr, ChannelLayout::Stereo, kMaskStereo);
    std::vector<ScheduledMidiEvent> evs;
    evs.push_back({173, {0, MidiEventKind::NoteOn, 0, 69, 110, 0, {}}}); // A4 = 440 Hz
    synth.processBlock(evs, blk, 512);

    // Samples 0..172 MUST be strictly 0.0, and after 173 must be non-zero
    for (uint32_t i = 0; i < 173; ++i) {
        CHECK(blk.channels[0][i] == 0.0f && blk.channels[1][i] == 0.0f,
              "Non-zero output before sample_offset=173");
    }
    float post_peak = 0.0f;
    for (uint32_t i = 173; i < 512; ++i) {
        post_peak = std::max(post_peak, std::fabs(blk.channels[0][i]));
    }
    CHECK(post_peak > 0.01f, "Expected sound after sample_offset=173");

    // 2. Render 4096 samples of A4 (440 Hz) and verify spectral peak at 440 Hz vs 330 Hz
    std::vector<float> capture;
    capture.reserve(4096);
    std::vector<ScheduledMidiEvent> none;
    for (int b = 0; b < 8; ++b) {
        synth.processBlock(none, blk, 512);
        capture.insert(capture.end(), blk.channels[0].begin(), blk.channels[0].end());
    }
    double mag440 = dftMagnitudeAt(capture, sr, 440.0, 0, 4096);
    double mag330 = dftMagnitudeAt(capture, sr, 330.0, 0, 4096);
    CHECK(mag440 > mag330 * 20.0 && mag440 > 0.01, "A4 440 Hz spectral peak check failed");

    // 3. Sustain pedal (CC64=127) must hold voice across NoteOff until CC64=0
    evs.clear();
    evs.push_back({0, {0, MidiEventKind::ControlChange, 0, 64, 127, 0, {}}});
    evs.push_back({10, {0, MidiEventKind::NoteOff, 0, 69, 0, 0, {}}});
    synth.processBlock(evs, blk, 512);
    CHECK(synth.activeVoiceCount() == 1, "Voice should remain active while CC64 sustain is held");

    // Release sustain -> voice enters release and decays to 0
    evs.clear();
    evs.push_back({0, {0, MidiEventKind::ControlChange, 0, 64, 0, 0, {}}});
    synth.processBlock(evs, blk, 512);
    for (int b = 0; b < 80; ++b) synth.processBlock(none, blk, 512);
    CHECK(synth.activeVoiceCount() == 0, "Voice should finish releasing after CC64=0");

    // 4. Drum kit on CH10 (index 9): kick + open hat choked by closed hat
    evs.clear();
    evs.push_back({0, {0, MidiEventKind::NoteOn, 9, 36, 127, 0, {}}});  // Kick
    evs.push_back({10, {0, MidiEventKind::NoteOn, 9, 46, 100, 0, {}}}); // Open Hat
    synth.processBlock(evs, blk, 512);
    CHECK(synth.activeVoiceCount() == 2 && blk.peakAll() > 0.05f, "CH10 Drum voices failed");
    evs.clear();
    evs.push_back({0, {0, MidiEventKind::NoteOn, 9, 42, 100, 0, {}}}); // Closed Hat chokes Open Hat
    synth.processBlock(evs, blk, 512);
    CHECK(synth.activeVoiceCount() == 2, "Closed hat should choke open hat (Kick + CH = 2 voices)");

    passTest("BuiltinSynth DSP (sample accuracy, 440Hz DFT peak, CC64 sustain, CH10 drums)");
}

void testSurroundPannerAndDownmixer() {
    const uint32_t N = 256;
    AudioBuffer mono;
    mono.allocate(1, N, 48000, ChannelLayout::Mono, kMaskMono);
    std::fill(mono.channels[0].begin(), mono.channels[0].end(), 1.0f);

    // 1. Mono -> 5.1ch at Rear-Right (pan_x=+1, pan_y=-1) with LFE send -6 dB
    AudioBuffer bus51;
    bus51.allocate(6, N, 48000, ChannelLayout::Surround51, kMask51);
    PanParams pp;
    pp.volume_db = 0.0f;
    pp.pan_x = 1.0f;
    pp.pan_y = -1.0f;
    pp.lfe_send_db = -6.0206f; // ~0.5 linear
    SurroundPanner::mixIntoBus(mono, N, bus51, pp);

    CHECK(std::fabs(bus51.channels[0][0]) < 1e-5f, "Front-L should be ~0 at Rear-Right");
    CHECK(std::fabs(bus51.channels[1][0]) < 1e-5f, "Front-R should be ~0 at Rear-Right");
    CHECK(std::fabs(bus51.channels[3][0] - 0.5f) < 1e-3f, "LFE send should be ~0.5");
    CHECK(std::fabs(bus51.channels[4][0]) < 1e-5f, "Rear-Ls should be ~0 at Rear-Right");
    CHECK(std::fabs(bus51.channels[5][0] - 1.0f) < 1e-5f, "Rear-Rs should be ~1.0 at Rear-Right");

    // 2. Mono -> 7.1ch at Side-Left (pan_x=-1, pan_y=0)
    AudioBuffer bus71;
    bus71.allocate(8, N, 48000, ChannelLayout::Surround71, kMask71);
    PanParams pp71;
    pp71.pan_x = -1.0f;
    pp71.pan_y = 0.0f;
    SurroundPanner::mixIntoBus(mono, N, bus71, pp71);
    CHECK(std::fabs(bus71.channels[6][0] - 1.0f) < 1e-5f, "7.1 Side-Ls (ch6) should be 1.0 at pan=(-1,0)");
    CHECK(std::fabs(bus71.channels[0][0]) < 1e-5f && std::fabs(bus71.channels[4][0]) < 1e-5f,
          "7.1 Front/Back should be ~0 at pan_y=0");

    // 3. ITU-R BS.775-3 Downmix: 5.1ch -> Stereo
    // Set L=0.2, R=0.1, C=0.4, LFE=0.8, Ls=0.6, Rs=0.3
    AudioBuffer src51;
    src51.allocate(6, N, 48000, ChannelLayout::Surround51, kMask51);
    std::fill(src51.channels[0].begin(), src51.channels[0].end(), 0.2f);
    std::fill(src51.channels[1].begin(), src51.channels[1].end(), 0.1f);
    std::fill(src51.channels[2].begin(), src51.channels[2].end(), 0.4f);
    std::fill(src51.channels[3].begin(), src51.channels[3].end(), 0.8f);
    std::fill(src51.channels[4].begin(), src51.channels[4].end(), 0.6f);
    std::fill(src51.channels[5].begin(), src51.channels[5].end(), 0.3f);

    AudioBuffer st = Downmixer::downmixBufferToStereo(src51); // include_lfe = false
    const float kInvS2 = 0.70710678f;
    float exp_l = 0.2f + kInvS2 * 0.4f + kInvS2 * 0.6f;
    float exp_r = 0.1f + kInvS2 * 0.4f + kInvS2 * 0.3f;
    CHECK(std::fabs(st.channels[0][0] - exp_l) < 1e-5f, "ITU-R downmix L mismatch");
    CHECK(std::fabs(st.channels[1][0] - exp_r) < 1e-5f, "ITU-R downmix R mismatch");

    // 4. Exact 5.1 -> 5.1 passthrough preserves independent channels
    AudioBuffer dst51;
    dst51.allocate(6, N, 48000, ChannelLayout::Surround51, kMask51);
    SurroundPanner::mixIntoBus(src51, N, dst51, PanParams{0.0f, 0.0f, 1.0f, -120.0f});
    for (uint32_t c = 0; c < 6; ++c) {
        CHECK(std::fabs(dst51.channels[c][0] - src51.channels[c][0]) < 1e-6f, "5.1 passthrough mismatch");
    }

    passTest("SurroundPanner (2D 5.1/7.1 panning, LFE, passthrough) & ITU-R Stereo Downmixer");
}

void testMultitrackMixResamplingSoloMuteAndBounce() {
    const std::string proj_dir = "build/test_proj_step2";
    std::error_code ec;
    fs::remove_all(proj_dir, ec);
    fs::create_directories(proj_dir + "/assets/midi");
    fs::create_directories(proj_dir + "/assets/audio");

    const uint32_t sr = 48000;

    // 1. SMF with tempo change (120 BPM -> 160 BPM) and 2 channels:
    //    CH1: A4 (440 Hz) from tick 0..480 (0.0s .. 0.5s)
    //    CH2: A3 (220 Hz) from tick 480..960 (0.5s .. 0.875s @ 160 BPM)
    SmfFile smf;
    smf.format = 1;
    smf.ppqn = 480;
    SmfTrack cond;
    cond.events.push_back({0, MidiEventKind::Meta, 0, 0, 0, 0x51, {0x07, 0xA1, 0x20}});   // 500000us (120 BPM)
    cond.events.push_back({480, MidiEventKind::Meta, 0, 0, 0, 0x51, {0x05, 0xB8, 0xD8}}); // 375000us (160 BPM)
    smf.tracks.push_back(cond);

    SmfTrack t_ch1;
    t_ch1.events.push_back({0, MidiEventKind::NoteOn, 0, 69, 100, 0, {}});
    t_ch1.events.push_back({480, MidiEventKind::NoteOff, 0, 69, 0, 0, {}});
    smf.tracks.push_back(t_ch1);

    SmfTrack t_ch2;
    t_ch2.events.push_back({480, MidiEventKind::NoteOn, 1, 57, 100, 0, {}});
    t_ch2.events.push_back({960, MidiEventKind::NoteOff, 1, 57, 0, 0, {}});
    smf.tracks.push_back(t_ch2);
    CHECK(SmfIO::writeFile(proj_dir + "/assets/midi/test.mid", smf).ok, "Write SMF failed");

    // 2. 44.1 kHz Stereo WAV (1000 Hz sine, 0.5s) -> tests automatic 44.1kHz -> 48kHz resampling!
    AudioBuffer wav441;
    wav441.allocate(2, 22050, 44100, ChannelLayout::Stereo, kMaskStereo);
    for (size_t f = 0; f < 22050; ++f) {
        float s = static_cast<float>(0.3 * std::sin(2.0 * 3.141592653589793 * 1000.0 * f / 44100.0));
        wav441.channels[0][f] = s;
        wav441.channels[1][f] = s;
    }
    CHECK(AudioIO::writeFile(proj_dir + "/assets/audio/tone_44k1.wav", wav441, AudioFileFormat::WavPcm24).ok,
          "Write 44.1kHz WAV failed");

    // 3. 5.1ch 48 kHz FLAC with distinct frequency on Center (1500 Hz) and Rear-Ls (2000 Hz)
    AudioBuffer flac51;
    flac51.allocate(6, sr, sr, ChannelLayout::Surround51, kMask51);
    for (size_t f = 0; f < sr; ++f) {
        double t = static_cast<double>(f) / sr;
        flac51.channels[2][f] = static_cast<float>(0.25 * std::sin(2.0 * 3.141592653589793 * 1500.0 * t)); // Center
        flac51.channels[4][f] = static_cast<float>(0.25 * std::sin(2.0 * 3.141592653589793 * 2000.0 * t)); // Ls
    }
    CHECK(AudioIO::writeFile(proj_dir + "/assets/audio/surr_51.flac", flac51, AudioFileFormat::Flac24).ok,
          "Write 5.1 FLAC failed");

    // 4. Build 5.1ch Project
    Project proj;
    proj.name = "Step2 Mix Verify";
    proj.sample_rate = sr;
    proj.ppqn = 480;
    proj.master_bus = {ChannelLayout::Surround51, 6, kMask51, 0.0f};
    proj.conductor = SmfIO::extractTempoMap(smf);

    proj.instruments.push_back({"inst_1", "EP", InstrumentType::BuiltinSynth, "", "", "", 1});
    proj.instruments.push_back({"inst_2", "Bass", InstrumentType::BuiltinSynth, "", "", "", 2});

    Track tr1;
    tr1.id = "trk_m1"; tr1.kind = TrackKind::Midi; tr1.name = "MIDI CH1";
    tr1.midi_file = "assets/midi/test.mid"; tr1.midi_channel = 1; tr1.instrument_id = "inst_1";
    tr1.pan_x = -0.5f; tr1.pan_y = 1.0f; // Front
    proj.tracks.push_back(tr1);

    Track tr2;
    tr2.id = "trk_m2"; tr2.kind = TrackKind::Midi; tr2.name = "MIDI CH2";
    tr2.midi_file = "assets/midi/test.mid"; tr2.midi_channel = 2; tr2.instrument_id = "inst_2";
    tr2.pan_x = 0.5f; tr2.pan_y = 1.0f;
    proj.tracks.push_back(tr2);

    Track tr3;
    tr3.id = "trk_a1"; tr3.kind = TrackKind::Audio; tr3.name = "Resampled 44.1k";
    { AudioClip c; c.file = "assets/audio/tone_44k1.wav"; c.start_sample = 12000; // starts at 0.25s
      c.fade_in_samples = 480; c.fade_out_samples = 480; tr3.setSingleClip(c); }
    tr3.channels = 2; tr3.channel_layout = ChannelLayout::Stereo; tr3.channel_mask = kMaskStereo;
    proj.tracks.push_back(tr3);

    Track tr4;
    tr4.id = "trk_a2"; tr4.kind = TrackKind::Audio; tr4.name = "5.1 FLAC Bed";
    { AudioClip c; c.file = "assets/audio/surr_51.flac"; tr4.setSingleClip(c); }
    tr4.channels = 6; tr4.channel_layout = ChannelLayout::Surround51; tr4.channel_mask = kMask51;
    proj.tracks.push_back(tr4);

    CHECK(Project::saveFile(proj_dir + "/project.ethdaw", proj).ok, "Save project failed");
    Project loaded;
    CHECK(Project::loadFile(proj_dir + "/project.ethdaw", loaded).ok, "Reload project failed");

    MixerEngine engine;
    Result r = engine.loadProject(loaded);
    CHECK(r.ok, "MixerEngine::loadProject failed: " + r.error);

    // 5. Offline bounce full 5.1ch to WAV (24-bit) & FLAC (24-bit) + Stereo Downmix WAV
    ExportOptions opt51;
    opt51.start_sample = 0;
    opt51.end_sample = sr; // exactly 1.0s
    opt51.file_format = AudioFileFormat::WavPcm24;
    const std::string out_wav51 = proj_dir + "/mix_5_1.wav";
    CHECK(engine.exportToFile(out_wav51, opt51).ok, "5.1 WAV export failed");

    opt51.file_format = AudioFileFormat::Flac24;
    const std::string out_flac51 = proj_dir + "/mix_5_1.flac";
    CHECK(engine.exportToFile(out_flac51, opt51).ok, "5.1 FLAC export failed");

    ExportOptions opt_st = opt51;
    opt_st.downmix_to_stereo = true;
    opt_st.file_format = AudioFileFormat::WavFloat32;
    const std::string out_st = proj_dir + "/mix_stereo_downmix.wav";
    CHECK(engine.exportToFile(out_st, opt_st).ok, "Stereo downmix WAV export failed");

    // Verify bounced 5.1 WAV & FLAC match bit-exact (both quantized to 24-bit)
    AudioBuffer b_wav, b_flac, b_st;
    CHECK(AudioIO::readFile(out_wav51, b_wav).ok, "Read bounced 5.1 WAV failed");
    CHECK(AudioIO::readFile(out_flac51, b_flac).ok, "Read bounced 5.1 FLAC failed");
    CHECK(AudioIO::readFile(out_st, b_st).ok, "Read bounced Stereo WAV failed");

    CHECK(b_wav.numChannels() == 6 && b_wav.numFrames() == sr && b_wav.layout == ChannelLayout::Surround51,
          "Bounced 5.1 WAV dimensions mismatch");
    CHECK(b_flac.numChannels() == 6 && b_flac.numFrames() == sr && b_flac.layout == ChannelLayout::Surround51,
          "Bounced 5.1 FLAC dimensions mismatch");
    CHECK(b_st.numChannels() == 2 && b_st.numFrames() == sr && b_st.layout == ChannelLayout::Stereo,
          "Bounced Stereo downmix dimensions mismatch");

    for (uint32_t c = 0; c < 6; ++c) {
        for (size_t f = 0; f < sr; ++f) {
            CHECK(std::fabs(b_wav.channels[c][f] - b_flac.channels[c][f]) < 1e-6f,
                  "24-bit WAV vs 24-bit FLAC bounce diverged");
        }
    }

    // Spectral checks on bounced 5.1ch:
    // - Front-L (ch0) at 0.30s..0.38s must contain both MIDI 440 Hz AND resampled 44.1k->48k 1000 Hz!
    double m440  = dftMagnitudeAt(b_wav.channels[0], sr, 440.0, 14400, 4096);
    double m1000 = dftMagnitudeAt(b_wav.channels[0], sr, 1000.0, 14400, 4096);
    double m1500_c = dftMagnitudeAt(b_wav.channels[2], sr, 1500.0, 14400, 4096);
    double m2000_ls = dftMagnitudeAt(b_wav.channels[4], sr, 2000.0, 14400, 4096);
    CHECK(m440 > 0.01, "Missing MIDI 440 Hz on Front-L");
    CHECK(m1000 > 0.05, "Missing resampled 1000 Hz WAV on Front-L");
    CHECK(m1500_c > 0.05, "Missing 1500 Hz FLAC Center channel");
    CHECK(m2000_ls > 0.05, "Missing 2000 Hz FLAC Ls channel");

    // - Stereo downmix L must fold in Center (1500 Hz) and Ls (2000 Hz)
    double st_m1500 = dftMagnitudeAt(b_st.channels[0], sr, 1500.0, 14400, 4096);
    double st_m2000 = dftMagnitudeAt(b_st.channels[0], sr, 2000.0, 14400, 4096);
    CHECK(st_m1500 > 0.03 && st_m2000 > 0.03, "Stereo downmix missing folded C/Ls channels");

    // 6. Solo & Mute verification: Solo trk_a2 (5.1 bed) -> Front-L should become silent!
    engine.setTrackSolo("trk_a2", true);
    AudioBuffer solo_buf;
    CHECK(engine.renderOffline(solo_buf, opt51).ok, "Solo render failed");
    CHECK(solo_buf.peak(0) < 1e-6f && solo_buf.peak(2) > 0.2f, "Solo isolation failed");
    engine.setTrackSolo("trk_a2", false);

    // Mute trk_a2 -> Center channel should become silent!
    engine.setTrackMute("trk_a2", true);
    AudioBuffer mute_buf;
    CHECK(engine.renderOffline(mute_buf, opt51).ok, "Mute render failed");
    CHECK(mute_buf.peak(2) < 1e-6f && mute_buf.peak(0) > 0.1f, "Mute isolation failed");
    engine.setTrackMute("trk_a2", false);

    passTest("Multi-track 5.1ch MIX (SMF+TempoMap+44.1k Resample+5.1 FLAC), Solo/Mute, WAV/FLAC/Downmix bounce");
}

void testRealtimeVsOfflineBitExactness() {
    Project proj;
    CHECK(Project::loadFile("build/test_proj_step2/project.ethdaw", proj).ok, "Load test_proj_step2 failed");

    MixerEngine eng_off, eng_rt;
    CHECK(eng_off.loadProject(proj, 512).ok, "eng_off load failed");
    CHECK(eng_rt.loadProject(proj, 512).ok, "eng_rt load failed");

    // 1. Offline stereo downmix of 4096 samples (8 blocks x 512)
    ExportOptions opt;
    opt.start_sample = 0;
    opt.end_sample = 4096;
    opt.block_size = 512;
    opt.downmix_to_stereo = true;
    AudioBuffer off_stereo;
    CHECK(eng_off.renderOffline(off_stereo, opt).ok, "Offline stereo render failed");

    // 2. Pull exact same 8 blocks through AudioOutputDevice::pullInterleavedBlock()
    AudioOutputDevice dev;
    AudioOutputConfig cfg;
    cfg.sample_rate = proj.sample_rate;
    cfg.device_channels = 2;
    cfg.period_frames = 512;
    cfg.backend = AudioBackendPreference::Null;
    // Start Null backend just to initialize device buffers, then stop thread & pull deterministically
    CHECK(dev.start(&eng_rt, cfg).ok, "AudioOutputDevice Null start failed");
    std::string bname = dev.activeBackendName();
    dev.stop();
    CHECK(bname == "Null (Timed Clock)", "Unexpected backend name: " + bname);

    // Re-bind engine and pull deterministically with play() active
    eng_rt.stop();
    eng_rt.play();
    std::vector<float> inter(512 * 2, 0.0f);
    for (int b = 0; b < 8; ++b) {
        dev.pullInterleavedBlock(inter.data(), 512);
        for (int f = 0; f < 512; ++f) {
            size_t idx = static_cast<size_t>(b * 512 + f);
            float exp_l = std::clamp(off_stereo.channels[0][idx], -1.0f, 1.0f);
            float exp_r = std::clamp(off_stereo.channels[1][idx], -1.0f, 1.0f);
            CHECK(std::fabs(inter[f * 2 + 0] - exp_l) < 1e-6f, "RT vs Offline L diverged at frame " + std::to_string(idx));
            CHECK(std::fabs(inter[f * 2 + 1] - exp_r) < 1e-6f, "RT vs Offline R diverged at frame " + std::to_string(idx));
        }
    }

    // 3. Also test timed real-time thread delivery for 80 ms
    eng_rt.stop();
    CHECK(dev.start(&eng_rt, cfg).ok, "Timed playback start failed");
    eng_rt.play();
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    eng_rt.stop();
    uint64_t delivered = dev.framesDelivered();
    dev.stop();
    CHECK(delivered >= 1024, "Real-time playback thread did not deliver frames (got " + std::to_string(delivered) + ")");

    passTest("Real-time AudioOutputDevice callback vs Offline bounce bit-exactness + threaded playback");
}

} // namespace

int main() {
    testBuiltinSynthDspAndSampleAccuracy();
    testSurroundPannerAndDownmixer();
    testMultitrackMixResamplingSoloMuteAndBounce();
    testRealtimeVsOfflineBitExactness();

    std::cout << "\n=== Step 2 Test Summary: " << g_pass << " passed, " << g_fail << " failed ===\n";
    return (g_fail == 0) ? 0 : 1;
}
