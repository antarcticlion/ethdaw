#include "core/audio_io.hpp"
#include "core/project.hpp"
#include "core/smf_io.hpp"
#include "engine/mixer_engine.hpp"
#include "ui/midi_editor_window.hpp"
#include "ui/midi_session.hpp"
#include "ui/score_widget.hpp"
#include "ui/wave_editor_window.hpp"
#include "ui/wave_session.hpp"

#include <QApplication>
#include <QPixmap>
#include <QTableWidget>
#include <cmath>
#include <filesystem>
#include <iostream>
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

void testThreeWayMidiViewSync() {
    MidiDocument doc;
    doc.ppqn = 480;
    doc.channel = 1;
    doc.track_name = "Piano CH1";
    doc.conductor.ppqn = 480;
    doc.conductor.key_signatures.push_back({0, 2, 0}); // D major (2 sharps)
    doc.conductor.ensureDefaults();
    // Add chord spanning Bass + Treble (Grand Staff): D3(50), A3(57), D4(62), F#4(66), A4(69)
    doc.notes = {
        {0,   960, 50, 100, 0},
        {0,   960, 57, 100, 0},
        {0,   480, 62, 105, 0},
        {480, 240, 66, 105, 0},
        {720, 120, 69, 105, 0}
    };
    doc.syncEventsFromNotes();

    MidiEditSession session("trk_piano", "Piano CH1", doc);
    MidiEditorWindow win(&session);
    win.show();
    QApplication::processEvents();

    // All 3 views must be visible simultaneously in default 3-View mode
    CHECK(win.pianoRoll()->isVisible(), "Piano Roll should be visible in 3-View mode");
    CHECK(win.scoreView()->isVisible(), "Score View should be visible in 3-View mode");
    CHECK(win.eventList()->isVisible(), "Event List should be visible in 3-View mode");
    CHECK(win.eventList()->table()->rowCount() == 10, "Event List should show 10 events for 5 notes");

    // Edit via session (as Score/Piano Roll does): add high D5 (74) whole note
    session.addNote({960, 1920, 74, 112, 0});
    QApplication::processEvents();
    CHECK(session.document().notes.size() == 6, "Notes count should be 6");
    CHECK(win.eventList()->table()->rowCount() == 12, "Event List should immediately sync to 12 events");

    // Selection sync: selecting note 2 in Piano Roll updates Score selection
    emit win.pianoRoll()->noteSelectionChanged(2);
    QApplication::processEvents();
    CHECK(win.scoreView()->selectedNoteIndex() == 2, "Score selection did not sync from Piano Roll");

    // Exercise all Clef modes & grab ScoreWidget offscreen to verify no paint crash
    for (auto cm : {ScoreWidget::ClefMode::Grand, ScoreWidget::ClefMode::Treble, ScoreWidget::ClefMode::Bass}) {
        win.scoreView()->setClefMode(cm);
        QApplication::processEvents();
        QPixmap pm = win.scoreView()->grab();
        CHECK(!pm.isNull() && pm.width() > 0 && pm.height() > 0, "ScoreWidget grab failed");
    }

    // Undo / Redo across all 3 views
    session.undoStack()->undo();
    QApplication::processEvents();
    CHECK(session.document().notes.size() == 5 && win.eventList()->table()->rowCount() == 10,
          "3-view Undo failed");

    session.undoStack()->redo();
    QApplication::processEvents();
    CHECK(session.document().notes.size() == 6 && win.eventList()->table()->rowCount() == 12,
          "3-view Redo failed");

    passTest("MIDI 3-View (Piano Roll + Score Grand/Treble/Bass + Event List) sync & Undo/Redo");
}

void testMultichannelWaveEditorAndLiveEngineSync() {
    const std::string dir = "build/test_proj_step5";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir + "/assets/audio");

    const uint32_t sr = 48000;
    const size_t orig_frames = 24000; // 0.5 s @ 48 kHz

    // Build 5.1ch (6ch) test buffer with deliberate DC offset (+0.1 on ch0) & distinct channel amplitudes
    AudioBuffer orig;
    orig.allocate(6, orig_frames, sr, ChannelLayout::Surround51, kMask51);
    const float amps[6] = {0.20f, 0.40f, 0.10f, 0.15f, 0.25f, 0.30f};
    for (uint32_t c = 0; c < 6; ++c) {
        double freq = 200.0 + 100.0 * c;
        for (size_t f = 0; f < orig_frames; ++f) {
            float dc = (c == 0) ? 0.10f : 0.0f;
            orig.channels[c][f] = dc + amps[c] * static_cast<float>(std::sin(2.0 * 3.141592653589793 * freq * f / sr));
        }
    }

    const std::string flac_path = dir + "/assets/audio/bed_5_1.flac";
    CHECK(AudioIO::writeFile(flac_path, orig, AudioFileFormat::Flac24).ok, "Write 5.1 FLAC failed");

    // Set up Project & MixerEngine
    Project proj;
    proj.name = "Step5 Wave Test";
    proj.sample_rate = sr;
    proj.ppqn = 480;
    proj.master_bus = {ChannelLayout::Surround51, 6, kMask51, 0.0f};
    proj.conductor.ensureDefaults();

    Track ta;
    ta.id = "trk_bed";
    ta.kind = TrackKind::Audio;
    ta.name = "5.1 Bed";
    { AudioClip c; c.file = "assets/audio/bed_5_1.flac"; ta.setSingleClip(c); }
    ta.channels = 6;
    ta.channel_layout = ChannelLayout::Surround51;
    ta.channel_mask = kMask51;
    proj.tracks.push_back(ta);

    CHECK(Project::saveFile(dir + "/project.ethdaw", proj).ok, "Save .ethdaw failed");
    Project loaded;
    CHECK(Project::loadFile(dir + "/project.ethdaw", loaded).ok, "Load .ethdaw failed");

    MixerEngine engine;
    CHECK(engine.loadProject(loaded).ok, "Engine load failed");

    AudioBuffer eng_buf;
    CHECK(engine.getAudioBuffer("trk_bed", eng_buf) && eng_buf.numChannels() == 6, "getAudioBuffer 5.1 failed");

    WaveEditSession wsession("trk_bed", "5.1 Bed", eng_buf, loaded.resolveAssetPath(ta.clips[0].file));
    QObject::connect(&wsession, &WaveEditSession::bufferChanged, [&]() {
        engine.updateAudioBuffer("trk_bed", wsession.buffer());
    });

    WaveEditorWindow wwin(&wsession);
    wwin.show();
    QApplication::processEvents();

    // 1. DC Offset Remove on full buffer -> ch0 mean should drop near 0
    wsession.removeDcOffset(0, wsession.buffer().numFrames());
    double sum0 = 0.0;
    for (float s : wsession.buffer().channels[0]) sum0 += s;
    CHECK(std::fabs(sum0 / static_cast<double>(orig_frames)) < 1e-4, "DC offset removal failed");

    // 2. Linked Normalize to -0.3 dBFS -> peak across all 6ch becomes ~0.966, preserving ch1/ch0 ratio (2:1)
    wsession.normalize(0, wsession.buffer().numFrames(), -0.3f);
    float pk_all = wsession.buffer().peakAll();
    CHECK(std::fabs(pk_all - dbToLinear(-0.3f)) < 1e-3f, "Linked normalize peak mismatch");
    float ratio_1_to_0 = wsession.buffer().peak(1) / std::max(1e-6f, wsession.buffer().peak(0));
    CHECK(std::fabs(ratio_1_to_0 - 2.0f) < 0.05f, "Linked normalize broke surround channel ratio");

    // 3. Silence middle region [8000..12000) -> verify all 6ch are strictly 0.0 there
    wsession.silenceRange(8000, 12000);
    for (uint32_t c = 0; c < 6; ++c) {
        for (size_t f = 8000; f < 12000; ++f) {
            CHECK(wsession.buffer().channels[c][f] == 0.0f, "Silence range not zeroed");
        }
    }

    // 4. Trim to [4000..16000) -> length becomes 12000 frames (0.25s)
    wsession.trim(4000, 16000);
    CHECK(wsession.buffer().numFrames() == 12000, "Trim length mismatch");

    // 5. Fade In [0..2000) and Fade Out [10000..12000)
    wsession.fadeIn(0, 2000);
    wsession.fadeOut(10000, 12000);
    CHECK(std::fabs(wsession.buffer().channels[1][0]) < 1e-6f, "Fade-in start should be 0");
    CHECK(std::fabs(wsession.buffer().channels[1][11999]) < 1e-6f, "Fade-out end should be 0");

    // 6. Verify live sync to MixerEngine: engine length & offline render reflect 12000 frames & silence gap [4000..8000)
    CHECK(engine.totalLengthSamples() == 12000, "Engine length did not update after Wave Editor trim");
    ExportOptions opt;
    opt.start_sample = 0;
    opt.end_sample = 12000;
    AudioBuffer rendered;
    CHECK(engine.renderOffline(rendered, opt).ok, "Offline render after wave edit failed");
    CHECK(rendered.numChannels() == 6 && rendered.numFrames() == 12000, "Rendered 5.1 dims mismatch");
    CHECK(std::fabs(rendered.channels[1][5000]) < 1e-6f, "Silenced region not reflected in engine render");

    // 7. Undo Trim (undo FadeOut, FadeIn, Trim -> back to 24000 frames) then Redo back to 12000 frames
    wsession.undoStack()->undo(); // undo FadeOut
    wsession.undoStack()->undo(); // undo FadeIn
    wsession.undoStack()->undo(); // undo Trim
    CHECK(wsession.buffer().numFrames() == 24000 && engine.totalLengthSamples() == 24000, "Wave Undo failed");
    wsession.undoStack()->redo(); // redo Trim
    wsession.undoStack()->redo(); // redo FadeIn
    wsession.undoStack()->redo(); // redo FadeOut
    CHECK(wsession.buffer().numFrames() == 12000 && engine.totalLengthSamples() == 12000, "Wave Redo failed");

    // 8. Save edited 5.1ch buffer back to external FLAC and reload to verify lossless persistence
    CHECK(wsession.isDirty(), "Wave session should be dirty before save");
    CHECK(wsession.saveToFile().ok, "Save edited 5.1 FLAC failed");
    CHECK(!wsession.isDirty(), "Wave session should be clean after save");

    AudioBuffer reloaded;
    CHECK(AudioIO::readFile(flac_path, reloaded).ok, "Reload saved 5.1 FLAC failed");
    CHECK(reloaded.numChannels() == 6 && reloaded.numFrames() == 12000 &&
          reloaded.layout == ChannelLayout::Surround51 && reloaded.channel_mask == kMask51,
          "Reloaded edited 5.1 FLAC metadata mismatch");

    // Verify offscreen WaveEditorWidget render at both full fit and sample-level zoom
    wwin.waveWidget()->setSelection(1000, 4000);
    QApplication::processEvents();
    QPixmap pm1 = wwin.waveWidget()->grab();
    wwin.waveWidget()->setSamplesPerPixel(0.5);
    QApplication::processEvents();
    QPixmap pm2 = wwin.waveWidget()->grab();
    CHECK(!pm1.isNull() && !pm2.isNull(), "WaveEditorWidget offscreen paint failed");

    passTest("Multichannel 5.1ch Wave Editor (DC/Norm/Silence/Trim/Fade/Undo/Redo/Live Engine/FLAC Save)");
}

} // namespace

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    testThreeWayMidiViewSync();
    testMultichannelWaveEditorAndLiveEngineSync();
    std::cout << "\n=== Step 5 Test Summary: " << g_pass << " passed, " << g_fail << " failed ===\n";
    return (g_fail == 0) ? 0 : 1;
}
