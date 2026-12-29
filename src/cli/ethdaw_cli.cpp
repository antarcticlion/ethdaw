#include "core/app_info.hpp"
#include "core/audio_io.hpp"
#include "core/project.hpp"
#include "core/smf_io.hpp"
#include "engine/audio_output.hpp"
#include "engine/mixer_engine.hpp"
#include "vst3/vst3_instrument.hpp"
#include "vst3/vst3_scanner.hpp"

#include <chrono>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace ethdaw;

namespace {

void printUsage() {
    std::cout
        << kAppDisplayName << " CLI v" << kAppVersion << "\n"
        << "Usage:\n"
        << "  ethdaw_cli info <project.ethdaw>\n"
        << "  ethdaw_cli create-demo <output_dir> [--layout=stereo|5.1|7.1]\n"
        << "  ethdaw_cli export <project.ethdaw> -o <out.wav|out.flac>\n"
        << "                   [--format=auto|wav16|wav24|wav32f|flac16|flac24]\n"
        << "                   [--stereo-downmix] [--tail=1.0] [--normalize] [--limiter]\n"
        << "  ethdaw_cli play <project.ethdaw> [--backend=auto|miniaudio|pulse|alsa|winmm|null]\n"
        << "                 [--seconds=0]\n"
        << "  ethdaw_cli scan-vst3 [directory] [--instruments-only]\n"
        << "  ethdaw_cli vst3-info <plugin.vst3> [--class-id=<hex>]\n";
}

void printWarnings(const MixerEngine& eng) {
    for (const auto& w : eng.loadWarnings()) {
        std::cerr << "  [WARN] " << w << "\n";
    }
}

int cmdInfo(const std::string& path) {
    Project proj;
    Result r = Project::loadFile(path, proj);
    if (!r) {
        std::cerr << "Error loading project: " << r.error << "\n";
        return 1;
    }
    MixerEngine eng;
    r = eng.loadProject(proj);
    if (!r) {
        std::cerr << "Error initializing engine: " << r.error << "\n";
        return 1;
    }
    printWarnings(eng);

    int64_t len = eng.totalLengthSamples();
    double sec = (proj.sample_rate > 0) ? static_cast<double>(len) / proj.sample_rate : 0.0;
    std::cout << "Project: " << proj.name << "\n"
              << "  Sample Rate : " << proj.sample_rate << " Hz\n"
              << "  PPQN        : " << proj.ppqn << "\n"
              << "  Master Bus  : " << channelLayoutToString(proj.master_bus.layout)
              << " (" << proj.master_bus.channels << " ch, vol " << proj.master_bus.volume_db << " dB)\n"
              << "  Duration    : " << std::fixed << std::setprecision(3) << sec << " s (" << len << " samples)\n"
              << "  Instruments : " << proj.instruments.size() << "\n";
    for (const auto& inst : proj.instruments) {
        std::cout << "    - [" << inst.id << "] " << inst.name
                  << " (" << (inst.type == InstrumentType::Vst3 ? "VST3" : "BuiltinSynth");
        if (inst.type == InstrumentType::Vst3) {
            std::cout << ", active=" << (eng.isInstrumentVst3(inst.id) ? "VST3" : "Fallback")
                      << ", path=" << inst.plugin_path;
            if (!inst.state_file.empty()) std::cout << ", state=" << inst.state_file;
        } else {
            std::cout << ", preset=" << inst.preset_index;
        }
        std::cout << ")\n";
    }
    std::cout << "  Tracks      : " << proj.tracks.size() << "\n";
    for (const auto& trk : proj.tracks) {
        std::cout << "    - [" << trk.id << "] " << trk.name << " | ";
        if (trk.kind == TrackKind::Midi) {
            std::cout << "MIDI CH" << static_cast<int>(trk.midi_channel)
                      << " -> " << trk.instrument_id
                      << " (" << trk.midi_file << ")";
        } else {
            std::cout << "AUDIO " << channelLayoutToString(trk.channel_layout)
                      << " (" << trk.channels << "ch, "
                      << (trk.primaryClip() ? trk.primaryClip()->file : std::string("(no clip)"))
                      << ", " << trk.clips.size() << " clip(s))";
        }
        std::cout << " | vol=" << trk.volume_db << "dB pan=(" << trk.pan_x << "," << trk.pan_y << ")"
                  << (trk.mute ? " [M]" : "") << (trk.selected ? " [S]" : "") << "\n";
    }
    return 0;
}

int cmdCreateDemo(const std::string& dir, ChannelLayout master_layout) {
    std::error_code ec;
    fs::create_directories(dir + "/assets/midi", ec);
    fs::create_directories(dir + "/assets/audio", ec);
    fs::create_directories(dir + "/assets/states", ec);

    SmfFile smf;
    smf.format = 1;
    smf.ppqn = 480;

    SmfTrack cond;
    cond.name = "Conductor";
    cond.events.push_back({0, MidiEventKind::Meta, 0, 0, 0, 0x51, {0x07, 0xA1, 0x20}});
    cond.events.push_back({0, MidiEventKind::Meta, 0, 0, 0, 0x58, {4, 2, 24, 8}});
    smf.tracks.push_back(cond);

    SmfTrack lead;
    lead.name = "Lead";
    const uint8_t melody[8] = {60, 64, 67, 71, 72, 71, 67, 64};
    for (int i = 0; i < 8; ++i) {
        int64_t t0 = i * 240;
        lead.events.push_back({t0, MidiEventKind::NoteOn, 0, melody[i], 105, 0, {}});
        lead.events.push_back({t0 + 210, MidiEventKind::NoteOff, 0, melody[i], 0, 0, {}});
    }
    smf.tracks.push_back(lead);

    SmfTrack bass;
    bass.name = "Bass";
    bass.events.push_back({0, MidiEventKind::NoteOn, 1, 36, 115, 0, {}});
    bass.events.push_back({940, MidiEventKind::NoteOff, 1, 36, 0, 0, {}});
    bass.events.push_back({960, MidiEventKind::NoteOn, 1, 43, 115, 0, {}});
    bass.events.push_back({1900, MidiEventKind::NoteOff, 1, 43, 0, 0, {}});
    smf.tracks.push_back(bass);

    SmfTrack drums;
    drums.name = "Drums";
    for (int beat = 0; beat < 4; ++beat) {
        int64_t t = beat * 480;
        drums.events.push_back({t, MidiEventKind::NoteOn, 9, 36, 120, 0, {}});
        drums.events.push_back({t + 60, MidiEventKind::NoteOff, 9, 36, 0, 0, {}});
        if (beat == 1 || beat == 3) {
            drums.events.push_back({t, MidiEventKind::NoteOn, 9, 38, 110, 0, {}});
            drums.events.push_back({t + 60, MidiEventKind::NoteOff, 9, 38, 0, 0, {}});
        }
        drums.events.push_back({t + 240, MidiEventKind::NoteOn, 9, 42, 85, 0, {}});
        drums.events.push_back({t + 280, MidiEventKind::NoteOff, 9, 42, 0, 0, {}});
    }
    smf.tracks.push_back(drums);

    Result r = SmfIO::writeFile(dir + "/assets/midi/demo.mid", smf);
    if (!r) { std::cerr << "Failed to write SMF: " << r.error << "\n"; return 1; }

    const uint32_t sr = 48000;
    AudioBuffer mono_chime;
    mono_chime.allocate(1, sr, sr, ChannelLayout::Mono, kMaskMono);
    for (size_t f = 0; f < sr; ++f) {
        double t = static_cast<double>(f) / sr;
        double env = std::exp(-3.5 * t);
        mono_chime.channels[0][f] = static_cast<float>(0.35 * env * std::sin(2.0 * 3.141592653589793 * 880.0 * t));
    }
    r = AudioIO::writeFile(dir + "/assets/audio/chime_mono.wav", mono_chime, AudioFileFormat::WavPcm24);
    if (!r) { std::cerr << "Failed to write mono WAV: " << r.error << "\n"; return 1; }

    AudioBuffer bed_51;
    bed_51.allocate(6, sr * 2, sr, ChannelLayout::Surround51, kMask51);
    const double freqs[6] = {130.81, 196.00, 261.63, 65.41, 329.63, 392.00};
    for (uint32_t c = 0; c < 6; ++c) {
        for (size_t f = 0; f < sr * 2; ++f) {
            double t = static_cast<double>(f) / sr;
            double fade = std::min(1.0, t * 4.0) * std::min(1.0, (2.0 - t) * 4.0);
            bed_51.channels[c][f] = static_cast<float>(0.12 * fade * std::sin(2.0 * 3.141592653589793 * freqs[c] * t));
        }
    }
    r = AudioIO::writeFile(dir + "/assets/audio/bed_5_1.flac", bed_51, AudioFileFormat::Flac24);
    if (!r) { std::cerr << "Failed to write 5.1 FLAC: " << r.error << "\n"; return 1; }

    Project proj;
    proj.name = "Earth (ETHDAW_R1) Demo (" + channelLayoutToString(master_layout) + ")";
    proj.sample_rate = sr;
    proj.ppqn = 480;
    proj.master_bus.layout = master_layout;
    proj.master_bus.channels = defaultChannelCount(master_layout);
    proj.master_bus.channel_mask = defaultChannelMask(master_layout);
    proj.master_bus.volume_db = -1.0f;
    proj.conductor.ppqn = 480;
    proj.conductor.ensureDefaults();

    proj.instruments.push_back({"inst_lead", "Pluck Lead", InstrumentType::BuiltinSynth, "", "", "", 4});
    proj.instruments.push_back({"inst_bass", "Sub Bass",   InstrumentType::BuiltinSynth, "", "", "", 2});
    proj.instruments.push_back({"inst_drum", "Drum Kit",   InstrumentType::BuiltinSynth, "", "", "", 5});

    Track t1;
    t1.id = "trk_lead"; t1.kind = TrackKind::Midi; t1.name = "Lead CH1";
    t1.midi_file = "assets/midi/demo.mid"; t1.midi_channel = 1; t1.instrument_id = "inst_lead";
    t1.volume_db = -2.0f; t1.pan_x = -0.35f; t1.pan_y = 0.8f;
    proj.tracks.push_back(t1);

    Track t2;
    t2.id = "trk_bass"; t2.kind = TrackKind::Midi; t2.name = "Bass CH2";
    t2.midi_file = "assets/midi/demo.mid"; t2.midi_channel = 2; t2.instrument_id = "inst_bass";
    t2.volume_db = -1.0f; t2.pan_x = 0.0f; t2.pan_y = 1.0f; t2.lfe_send_db = -6.0f;
    proj.tracks.push_back(t2);

    Track t3;
    t3.id = "trk_drum"; t3.kind = TrackKind::Midi; t3.name = "Drums CH10";
    t3.midi_file = "assets/midi/demo.mid"; t3.midi_channel = 10; t3.instrument_id = "inst_drum";
    t3.volume_db = 0.0f;
    proj.tracks.push_back(t3);

    Track t4;
    t4.id = "trk_chime"; t4.kind = TrackKind::Audio; t4.name = "Mono Chime";
    { AudioClip c; c.file = "assets/audio/chime_mono.wav"; c.start_sample = sr / 2; t4.setSingleClip(c); }
    t4.channels = 1; t4.channel_layout = ChannelLayout::Mono; t4.channel_mask = kMaskMono;
    t4.pan_x = 0.6f; t4.pan_y = -0.5f; t4.volume_db = -3.0f;
    proj.tracks.push_back(t4);

    Track t5;
    t5.id = "trk_bed"; t5.kind = TrackKind::Audio; t5.name = "Surround 5.1 Bed";
    { AudioClip c; c.file = "assets/audio/bed_5_1.flac"; t5.setSingleClip(c); }
    t5.channels = 6; t5.channel_layout = ChannelLayout::Surround51; t5.channel_mask = kMask51;
    t5.volume_db = -4.0f;
    proj.tracks.push_back(t5);

    std::string ethdaw_path = dir + "/project.ethdaw";
    r = Project::saveFile(ethdaw_path, proj);
    if (!r) { std::cerr << "Failed to save project: " << r.error << "\n"; return 1; }

    std::cout << "Created demo project: " << ethdaw_path << "\n";
    return 0;
}

int cmdExport(const std::string& proj_path, const std::string& out_path, const ExportOptions& opt) {
    Project proj;
    Result r = Project::loadFile(proj_path, proj);
    if (!r) { std::cerr << "Load failed: " << r.error << "\n"; return 1; }
    MixerEngine eng;
    r = eng.loadProject(proj);
    if (!r) { std::cerr << "Engine load failed: " << r.error << "\n"; return 1; }
    printWarnings(eng);

    auto t0 = std::chrono::steady_clock::now();
    r = eng.exportToFile(out_path, opt);
    auto t1 = std::chrono::steady_clock::now();
    if (!r) { std::cerr << "Export failed: " << r.error << "\n"; return 1; }

    double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    AudioBuffer verify;
    AudioIO::readFile(out_path, verify);
    std::cout << "Exported: " << out_path << " ("
              << verify.numChannels() << "ch " << channelLayoutToString(verify.layout) << ", "
              << verify.sample_rate << " Hz, " << verify.numFrames() << " frames, "
              << std::fixed << std::setprecision(2) << verify.durationSeconds() << " s, "
              << "peak=" << linearToDb(verify.peakAll()) << " dBFS, "
              << "render=" << ms << " ms)\n";
    return 0;
}

int cmdPlay(const std::string& proj_path, AudioBackendPreference backend, double limit_sec) {
    Project proj;
    Result r = Project::loadFile(proj_path, proj);
    if (!r) { std::cerr << "Load failed: " << r.error << "\n"; return 1; }
    MixerEngine eng;
    r = eng.loadProject(proj);
    if (!r) { std::cerr << "Engine load failed: " << r.error << "\n"; return 1; }
    printWarnings(eng);

    AudioOutputDevice out;
    AudioOutputConfig cfg;
    cfg.sample_rate = proj.sample_rate;
    cfg.device_channels = 2;
    cfg.period_frames = 512;
    cfg.backend = backend;

    r = out.start(&eng, cfg);
    if (!r) { std::cerr << "AudioOutputDevice start failed: " << r.error << "\n"; return 1; }

    int64_t end_samples = eng.totalLengthSamples() + static_cast<int64_t>(proj.sample_rate);
    if (limit_sec > 0.0) {
        end_samples = std::min(end_samples, static_cast<int64_t>(limit_sec * proj.sample_rate));
    }

    std::cout << "Playing [" << proj.name << "] via " << out.activeBackendName()
              << " (master=" << channelLayoutToString(proj.master_bus.layout)
              << " -> monitor=" << out.deviceChannels() << "ch)...\n";

    eng.play();
    while (eng.playheadSample() < end_samples) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    eng.stop();
    out.stop();
    std::cout << "Playback finished. Delivered frames: " << out.framesDelivered() << "\n";
    return 0;
}

int cmdScanVst3(const std::string& dir, bool instruments_only) {
    std::vector<Vst3PluginInfo> found;
    std::vector<std::string> scan_errors;
    if (dir.empty()) {
        std::cout << "Scanning default VST3 paths:\n";
        for (const auto& p : Vst3Scanner::defaultSearchPaths()) {
            std::cout << "  - " << p << "\n";
        }
        found = Vst3Scanner::scanDefaultPaths(instruments_only, &scan_errors);
    } else {
        std::cout << "Scanning VST3 directory: " << dir << "\n";
        found = Vst3Scanner::scanDirectory(dir, instruments_only, &scan_errors);
    }
    for (const auto& e : scan_errors) {
        std::cerr << "  [FAIL] " << e << "\n";
    }

    std::cout << "Found " << found.size() << " VST3 plugin(s):\n";
    for (const auto& pi : found) {
        std::cout << "  - " << pi.name
                  << " | vendor=" << (pi.vendor.empty() ? "-" : pi.vendor)
                  << " | ver=" << (pi.version.empty() ? "-" : pi.version)
                  << " | sub=" << (pi.sub_categories.empty() ? "-" : pi.sub_categories)
                  << (pi.is_instrument ? " [Instrument]" : "")
                  << "\n    CID=" << pi.class_id
                  << "\n    Path=" << pi.bundle_path << "\n";
    }
    return 0;
}

int cmdVst3Info(const std::string& path, const std::string& class_id) {
    Vst3Instrument inst;
    Result r = inst.load(path, class_id);
    if (!r) {
        std::cerr << "VST3 load failed: " << r.error << "\n";
        return 1;
    }
    const auto& pi = inst.pluginInfo();
    std::cout << "VST3 Plugin: " << pi.name << "\n"
              << "  Vendor     : " << pi.vendor << "\n"
              << "  Version    : " << pi.version << "\n"
              << "  SubCat     : " << pi.sub_categories << "\n"
              << "  Class ID   : " << pi.class_id << "\n"
              << "  Binary     : " << pi.binary_path << "\n"
              << "  Out Ch     : " << inst.outputChannels() << "\n";

    auto params = inst.getParameters();
    std::cout << "  Parameters : " << params.size() << "\n";
    for (const auto& p : params) {
        std::cout << "    [" << p.id << "] " << p.title
                  << " = " << inst.formatParameterValue(p.id, p.current_normalized)
                  << " (norm=" << std::fixed << std::setprecision(3) << p.current_normalized
                  << ", def=" << p.default_normalized
                  << ", steps=" << p.step_count << ")"
                  << (p.read_only ? " [RO]" : "")
                  << (p.is_hidden ? " [Hidden]" : "") << "\n";
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        printUsage();
        return 1;
    }

    std::string cmd = argv[1];
    if (cmd == "scan-vst3") {
        std::string dir;
        bool inst_only = false;
        for (int i = 2; i < argc; ++i) {
            std::string a = argv[i];
            if (a == "--instruments-only") inst_only = true;
            else if (a[0] != '-' && dir.empty()) dir = a;
        }
        return cmdScanVst3(dir, inst_only);
    }
    if (argc < 3) {
        printUsage();
        return 1;
    }
    if (cmd == "vst3-info") {
        std::string path = argv[2];
        std::string cid;
        for (int i = 3; i < argc; ++i) {
            std::string a = argv[i];
            if (a.rfind("--class-id=", 0) == 0) cid = a.substr(11);
        }
        return cmdVst3Info(path, cid);
    }
    if (cmd == "info") {
        return cmdInfo(argv[2]);
    }
    if (cmd == "create-demo") {
        std::string dir = argv[2];
        ChannelLayout layout = ChannelLayout::Surround51;
        for (int i = 3; i < argc; ++i) {
            std::string a = argv[i];
            if (a.rfind("--layout=", 0) == 0) {
                layout = channelLayoutFromString(a.substr(9));
            }
        }
        return cmdCreateDemo(dir, layout);
    }
    if (cmd == "export") {
        std::string proj_path = argv[2];
        std::string out_path;
        ExportOptions opt;
        for (int i = 3; i < argc; ++i) {
            std::string a = argv[i];
            if ((a == "-o" || a == "--output") && i + 1 < argc) {
                out_path = argv[++i];
            } else if (a == "--stereo-downmix") {
                opt.downmix_to_stereo = true;
            } else if (a == "--normalize") {
                opt.normalize_peak = true;
            } else if (a == "--limiter") {
                opt.soft_limiter = true;
            } else if (a.rfind("--tail=", 0) == 0) {
                opt.tail_seconds = std::stod(a.substr(7));
            } else if (a.rfind("--format=", 0) == 0) {
                std::string f = a.substr(9);
                if (f == "wav16") opt.file_format = AudioFileFormat::WavPcm16;
                else if (f == "wav24") opt.file_format = AudioFileFormat::WavPcm24;
                else if (f == "wav32f") opt.file_format = AudioFileFormat::WavFloat32;
                else if (f == "flac16") opt.file_format = AudioFileFormat::Flac16;
                else if (f == "flac24") opt.file_format = AudioFileFormat::Flac24;
                else opt.file_format = AudioFileFormat::Auto;
            }
        }
        if (out_path.empty()) {
            std::cerr << "Missing -o <output_path>\n";
            return 1;
        }
        return cmdExport(proj_path, out_path, opt);
    }
    if (cmd == "play") {
        std::string proj_path = argv[2];
        AudioBackendPreference backend = AudioBackendPreference::Auto;
        double sec = 0.0;
        for (int i = 3; i < argc; ++i) {
            std::string a = argv[i];
            if (a.rfind("--backend=", 0) == 0) {
                std::string b = a.substr(10);
                if (b == "miniaudio") backend = AudioBackendPreference::Miniaudio;
                else if (b == "pulse") backend = AudioBackendPreference::PulseAudio;
                else if (b == "alsa") backend = AudioBackendPreference::Alsa;
                else if (b == "winmm") backend = AudioBackendPreference::WinMM;
                else if (b == "null") backend = AudioBackendPreference::Null;
                else backend = AudioBackendPreference::Auto;
            } else if (a.rfind("--seconds=", 0) == 0) {
                sec = std::stod(a.substr(10));
            }
        }
        return cmdPlay(proj_path, backend, sec);
    }

    printUsage();
    return 1;
}
