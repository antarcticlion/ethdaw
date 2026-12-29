#include "core/audio_io.hpp"
#include "core/project.hpp"
#include "core/smf_io.hpp"
#include "core/utf8_path.hpp"
#include "engine/mixer_engine.hpp"
#include "vst3/vst3_abi.hpp"
#include "vst3/vst3_scanner.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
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

// Verify Windows COM-compatible (little-endian l1, swapped l2) vs POSIX big-endian FUID math
void testWindowsComFuidLayoutAndRoundTrip() {
    // kIComponentIID = {0xE831FF31, 0xF2D54301, 0x928EBBEE, 0x25697802}
    const vst3::uint32 l1 = 0xE831FF31u;
    const vst3::uint32 l2 = 0xF2D54301u;
    const vst3::uint32 l3 = 0x928EBBEEu;
    const vst3::uint32 l4 = 0x25697802u;

    // Expected COM GUID byte layout for Windows (_WIN32):
    // Data1 (LE 32): 31 FF 31 E8
    // Data2 (LE 16 of high 16 of l2 = 0xF2D5): D5 F2
    // Data3 (LE 16 of low  16 of l2 = 0x4301): 01 43
    // Data4 (BE 64): 92 8E BB EE 25 69 78 02
    const uint8_t expected_com[16] = {
        0x31, 0xFF, 0x31, 0xE8,
        0xD5, 0xF2, 0x01, 0x43,
        0x92, 0x8E, 0xBB, 0xEE,
        0x25, 0x69, 0x78, 0x02
    };
    const uint8_t expected_posix[16] = {
        0xE8, 0x31, 0xFF, 0x31,
        0xF2, 0xD5, 0x43, 0x01,
        0x92, 0x8E, 0xBB, 0xEE,
        0x25, 0x69, 0x78, 0x02
    };

    // Explicitly check the COM byte-pack formula used in vst3_abi.hpp under _WIN32
    uint8_t com_bytes[16] = {
        static_cast<uint8_t>((l1 & 0x000000FFu)      ), static_cast<uint8_t>((l1 & 0x0000FF00u) >>  8),
        static_cast<uint8_t>((l1 & 0x00FF0000u) >> 16), static_cast<uint8_t>((l1 & 0xFF000000u) >> 24),
        static_cast<uint8_t>((l2 & 0x00FF0000u) >> 16), static_cast<uint8_t>((l2 & 0xFF000000u) >> 24),
        static_cast<uint8_t>((l2 & 0x000000FFu)      ), static_cast<uint8_t>((l2 & 0x0000FF00u) >>  8),
        static_cast<uint8_t>((l3 & 0xFF000000u) >> 24), static_cast<uint8_t>((l3 & 0x00FF0000u) >> 16),
        static_cast<uint8_t>((l3 & 0x0000FF00u) >>  8), static_cast<uint8_t>((l3 & 0x000000FFu)      ),
        static_cast<uint8_t>((l4 & 0xFF000000u) >> 24), static_cast<uint8_t>((l4 & 0x00FF0000u) >> 16),
        static_cast<uint8_t>((l4 & 0x0000FF00u) >>  8), static_cast<uint8_t>((l4 & 0x000000FFu)      )
    };
    CHECK(std::memcmp(com_bytes, expected_com, 16) == 0, "Win32 COM FUID byte layout mismatch");

#if defined(_WIN32)
    CHECK(std::memcmp(vst3::kIComponentIID.data, expected_com, 16) == 0, "Active Win32 kIComponentIID mismatch");
#else
    CHECK(std::memcmp(vst3::kIComponentIID.data, expected_posix, 16) == 0, "Active POSIX kIComponentIID mismatch");
#endif

    // Verify hexToUid <-> uidToHex round-trip
    std::string hex = vst3::uidToHex(vst3::kIPlugViewIID.data);
    vst3::TUID back{};
    CHECK(vst3::hexToUid(hex, back) && vst3::uidEqual(back, vst3::kIPlugViewIID.data), "TUID hex round-trip failed");

    // Verify UTF-8 <-> UTF-16 conversion with Japanese characters ("地 (Earth) シンセ")
    const std::string ja = "\xe5\x9c\xb0 (Earth) \xe3\x82\xb7\xe3\x83\xb3\xe3\x82\xbb";
    vst3::String128 u16{};
    vst3::utf8ToUtf16(ja, u16, 128);
    std::string round = vst3::utf16ToUtf8(u16, 128);
    CHECK(round == ja, "VST3 UTF-8 <-> UTF-16 Japanese string round-trip failed: " + round);

    passTest("Windows COM FUID byte layout, TUID hex round-trip & VST3 UTF-16 Japanese string conversion");
}

void testJapaneseUtf8PathsEndToEnd() {
    // Full Japanese UTF-8 directory and filenames ("build/地_テスト_日本語/...")
    const std::string dir = "build/\xe5\x9c\xb0_\xe3\x83\x86\xe3\x82\xb9\xe3\x83\x88_\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e";
    std::error_code ec;
    fs::remove_all(fsPathFromUtf8(dir), ec);
    fs::create_directories(fsPathFromUtf8(dir + "/\xe9\x9f\xb3\xe6\xba\x90/MIDI"), ec);
    fs::create_directories(fsPathFromUtf8(dir + "/\xe9\x9f\xb3\xe6\xba\x90/\xe9\x9f\xb3\xe5\xa3\xb0"), ec);
    fs::create_directories(fsPathFromUtf8(dir + "/\xe9\x9f\xb3\xe6\xba\x90/\xe7\x8a\xb6\xe6\x85\x8b"), ec);

    const uint32_t sr = 48000;

    // 1. Write SMF to Japanese path
    const std::string rel_mid = "\xe9\x9f\xb3\xe6\xba\x90/MIDI/\xe3\x83\xa1\xe3\x83\xad\xe3\x83\x87\xe3\x82\xa3.mid";
    SmfFile smf;
    smf.format = 1;
    smf.ppqn = 480;
    SmfTrack cond;
    cond.events.push_back({0, MidiEventKind::Meta, 0, 0, 0, 0x51, {0x07, 0xA1, 0x20}});
    smf.tracks.push_back(cond);
    SmfTrack lead;
    lead.name = "\xe3\x83\xaa\xe3\x83\xbc\xe3\x83\x89";
    lead.events.push_back({0, MidiEventKind::NoteOn, 0, 69, 110, 0, {}});
    lead.events.push_back({480, MidiEventKind::NoteOff, 0, 69, 0, 0, {}});
    smf.tracks.push_back(lead);
    CHECK(SmfIO::writeFile(dir + "/" + rel_mid, smf).ok, "Write SMF to Japanese UTF-8 path failed");

    // 2. Write 5.1ch FLAC to Japanese path
    const std::string rel_flac = "\xe9\x9f\xb3\xe6\xba\x90/\xe9\x9f\xb3\xe5\xa3\xb0/\xe3\x82\xb5\xe3\x83\xa9\xe3\x82\xa6\xe3\x83\xb3\xe3\x83\x89_5_1.flac";
    AudioBuffer bed;
    bed.allocate(6, sr / 2, sr, ChannelLayout::Surround51, kMask51);
    for (size_t f = 0; f < sr / 2; ++f) {
        bed.channels[0][f] = static_cast<float>(0.25 * std::sin(2.0 * 3.141592653589793 * 440.0 * f / sr));
    }
    CHECK(AudioIO::writeFile(dir + "/" + rel_flac, bed, AudioFileFormat::Flac24).ok,
          "Write 5.1 FLAC to Japanese UTF-8 path failed");

    // 3. Build .ethdaw project referencing Japanese SMF, FLAC, and .vststate + EarthTestSynth.vst3
    auto found = Vst3Scanner::scanDirectory("build/plugins", true);
    CHECK(!found.empty(), "EarthTestSynth.vst3 not found");
    std::string abs_bundle = utf8FromFsPath(fs::absolute(fsPathFromUtf8(found[0].bundle_path)).lexically_normal());
    const std::string rel_state = "\xe9\x9f\xb3\xe6\xba\x90/\xe7\x8a\xb6\xe6\x85\x8b/\xe3\x82\xb7\xe3\x83\xb3\xe3\x82\xbb.vststate";

    Project proj;
    proj.name = "\xe5\x9c\xb0 (Earth) \xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e\xe3\x83\x97\xe3\x83\xad\xe3\x82\xb8\xe3\x82\xa7\xe3\x82\xaf\xe3\x83\x88";
    proj.sample_rate = sr;
    proj.ppqn = 480;
    proj.master_bus = {ChannelLayout::Surround51, 6, kMask51, 0.0f};
    proj.conductor.ensureDefaults();
    proj.instruments.push_back({
        "inst_ja", "\xe5\x9c\xb0\xe3\x82\xb7\xe3\x83\xb3\xe3\x82\xbb", InstrumentType::Vst3,
        abs_bundle, found[0].class_id, rel_state, 0
    });

    Track t1; t1.id = "trk_ja_midi"; t1.kind = TrackKind::Midi; t1.name = "\xe3\x83\xa1\xe3\x83\xad\xe3\x83\x87\xe3\x82\xa3 CH1";
    t1.midi_file = rel_mid; t1.midi_channel = 1; t1.instrument_id = "inst_ja";
    proj.tracks.push_back(t1);

    Track t2; t2.id = "trk_ja_wav"; t2.kind = TrackKind::Audio; t2.name = "5.1 \xe8\x83\x8c\xe6\x99\xaf";
    { AudioClip c; c.file = rel_flac; t2.setSingleClip(c); } t2.channels = 6; t2.channel_layout = ChannelLayout::Surround51; t2.channel_mask = kMask51;
    proj.tracks.push_back(t2);

    const std::string proj_path = dir + "/\xe3\x83\x86\xe3\x82\xb9\xe3\x83\x88.ethdaw";
    CHECK(Project::saveFile(proj_path, proj).ok, "Save Japanese .ethdaw failed");

    // 4. Reload project, set param, save Japanese .vststate, reload again, and export Japanese WAV
    Project loaded;
    CHECK(Project::loadFile(proj_path, loaded).ok, "Load Japanese .ethdaw failed");
    MixerEngine eng;
    CHECK(eng.loadProject(loaded).ok && eng.isInstrumentVst3("inst_ja"), "Load Japanese project into MixerEngine failed");
    CHECK(eng.setInstrumentParameter("inst_ja", 2, 0.75), "Set VST3 param failed");
    AudioBuffer tmp;
    eng.processBlock(tmp, 512, true);
    CHECK(eng.saveAllVst3States().ok, "saveAllVst3States to Japanese path failed");
    CHECK(fs::exists(fsPathFromUtf8(dir + "/" + rel_state)), "Japanese .vststate file not created");

    // Reload fresh engine and bounce 5.1ch WAV to Japanese path
    MixerEngine eng2;
    CHECK(eng2.loadProject(loaded).ok, "Reload Japanese project into eng2 failed");
    CHECK(std::fabs(eng2.getInstrumentParameter("inst_ja", 2) - 0.75) < 1e-6,
          "Japanese .vststate parameter restore failed");

    const std::string out_wav = dir + "/\xe5\x87\xba\xe5\x8a\x9b_\xe3\x83\x9f\xe3\x83\x83\xe3\x82\xaf\xe3\x82\xb9.wav";
    ExportOptions opt;
    opt.start_sample = 0;
    opt.end_sample = sr / 2;
    opt.file_format = AudioFileFormat::WavPcm24;
    CHECK(eng2.exportToFile(out_wav, opt).ok, "Export 5.1 WAV to Japanese UTF-8 path failed");

    AudioBuffer verify;
    CHECK(AudioIO::readFile(out_wav, verify).ok && verify.numChannels() == 6 && verify.peakAll() > 0.1f,
          "Read back exported Japanese WAV failed");

    passTest("Japanese UTF-8 paths end-to-end (.ethdaw, SMF, 5.1 FLAC, .vststate, VST3, 5.1 WAV export)");
}

} // namespace

int main() {
    testWindowsComFuidLayoutAndRoundTrip();
    testJapaneseUtf8PathsEndToEnd();
    std::cout << "\n=== Step 8a Windows/UTF-8 Compatibility Test Summary: "
              << g_pass << " passed, " << g_fail << " failed ===\n";
    return (g_fail == 0) ? 0 : 1;
}
