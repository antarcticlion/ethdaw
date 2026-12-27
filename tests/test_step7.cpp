#include "core/project.hpp"
#include "engine/midi_input.hpp"
#include "engine/mixer_engine.hpp"
#include "ui/main_window.hpp"
#include "ui/virtual_keyboard_widget.hpp"
#include "ui/vst3_editor_window.hpp"
#include "ui/vst3_param_dialog.hpp"
#include "vst3/vst3_scanner.hpp"

#include <QApplication>
#include <QElapsedTimer>
#include <QPixmap>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <unistd.h>
#endif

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

void pumpEventsMs(int ms) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        QApplication::processEvents(QEventLoop::AllEvents, 10);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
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

void testVst3NativeEditorAttachRunLoopResizeAndReopen() {
    auto found = Vst3Scanner::scanDirectory("build/plugins", true);
    CHECK(!found.empty(), "EarthTestSynth.vst3 not found in build/plugins");

    Project proj;
    proj.name = "Step7a Native View Test";
    proj.sample_rate = 48000;
    proj.ppqn = 480;
    proj.master_bus = {ChannelLayout::Stereo, 2, kMaskStereo, 0.0f};
    proj.conductor.ensureDefaults();

    InstrumentSlot slot;
    slot.id = "inst_vst_gui";
    slot.name = found[0].name;
    slot.type = InstrumentType::Vst3;
    slot.plugin_path = fs::absolute(found[0].bundle_path).lexically_normal().generic_string();
    slot.class_id = found[0].class_id;
    slot.state_file = "build/test_proj_step7/inst_vst_gui.vststate";
    proj.instruments.push_back(slot);

    Track trk;
    trk.id = "trk_1";
    trk.kind = TrackKind::Midi;
    trk.name = "VST3 Synth";
    trk.midi_channel = 1;
    trk.instrument_id = slot.id;
    proj.tracks.push_back(trk);

    MixerEngine engine;
    Result r = engine.loadProject(proj);
    CHECK(r.ok, "MixerEngine::loadProject failed: " + r.error);
    CHECK(engine.isInstrumentVst3(slot.id), "Expected live VST3 instrument");

    vst3::IPlugView* view = engine.createInstrumentPlugView(slot.id);
    CHECK(view != nullptr, "EarthTestSynth::createView('editor') returned null");

    auto* win = new Vst3EditorWindow(&engine, slot, slot.state_file);
    bool ok = win->attachView(view);
    view->release();
    CHECK(ok && win->isAttached(), "Vst3EditorWindow::attachView failed");
    CHECK(win->embeddedViewSize() == QSize(480, 300), "Expected initial view size 480x300");
    CHECK(win->activeTimerCount() == 1, "Expected 1 IRunLoop timer registered");
#if !defined(_WIN32)
    CHECK(win->activeFdHandlerCount() == 1, "Expected 1 IRunLoop FD handler registered on Linux");
#endif

    win->show();
    pumpEventsMs(120);

    CHECK(win->timerCallbackCount() >= 2, "Expected >= 2 IRunLoop timer callbacks");
#if !defined(_WIN32)
    CHECK(win->fdCallbackCount() >= 1, "Expected >= 1 IRunLoop FD callbacks from POSIX pipe");
#endif
    CHECK(win->embeddedViewSize() == QSize(560, 340), "Expected plugin-initiated resize to 560x340");

    win->requestContainerResize(200, 100);
    QApplication::processEvents();
    CHECK(win->embeddedViewSize() == QSize(320, 200), "Expected checkSizeConstraint clamp to 320x200");

    win->requestContainerResize(640, 420);
    QApplication::processEvents();
    CHECK(win->embeddedViewSize() == QSize(640, 420), "Expected host resize to 640x420");

    QPixmap pm = win->grab();
    CHECK(!pm.isNull() && pm.width() >= 640, "Vst3EditorWindow offscreen grab failed");

    win->close();
    QApplication::processEvents();
    CHECK(!win->isAttached() && win->activeTimerCount() == 0 && win->activeFdHandlerCount() == 0,
          "IRunLoop timers/FDs leaked after window close");
    delete win;

    // Reopen on same live instance
    vst3::IPlugView* view2 = engine.createInstrumentPlugView(slot.id);
    CHECK(view2 != nullptr, "Reopen createView returned null");
    auto* win2 = new Vst3EditorWindow(&engine, slot, slot.state_file);
    bool ok2 = win2->attachView(view2);
    view2->release();
    CHECK(ok2 && win2->isAttached(), "Reopen attachView failed");
    win2->show();
    pumpEventsMs(70);
    CHECK(win2->timerCallbackCount() >= 2, "Reopened view IRunLoop timer did not fire");
    win2->close();
    QApplication::processEvents();
    delete win2;

    passTest("VST3 Native IPlugView + IPlugFrame + Linux::IRunLoop (Timer/FD/PluginResize/HostClamp/Close/Reopen)");
}

void testMainWindowNativeGuiPriorityAndFallback() {
    auto found = Vst3Scanner::scanDirectory("build/plugins", true);
    CHECK(!found.empty(), "EarthTestSynth.vst3 not found");

    const std::string dir = "build/test_proj_step7";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);

    Project proj;
    proj.name = "Step7b Priority & Fallback";
    proj.sample_rate = 48000;
    proj.ppqn = 480;
    proj.master_bus = {ChannelLayout::Stereo, 2, kMaskStereo, 0.0f};
    proj.conductor.ensureDefaults();

    proj.instruments.push_back({
        "inst_vst_native", found[0].name, InstrumentType::Vst3,
        fs::absolute(found[0].bundle_path).lexically_normal().generic_string(),
        found[0].class_id, "assets/states/inst_vst_native.vststate", 0
    });
    proj.instruments.push_back({
        "inst_builtin", "Warm Poly Saw", InstrumentType::BuiltinSynth, "", "", "", 0
    });

    Track t1; t1.id = "trk_vst"; t1.kind = TrackKind::Midi; t1.name = "VST3 Native";
    t1.midi_channel = 1; t1.instrument_id = "inst_vst_native";
    proj.tracks.push_back(t1);

    Track t2; t2.id = "trk_builtin"; t2.kind = TrackKind::Midi; t2.name = "Builtin Fallback";
    t2.midi_channel = 2; t2.instrument_id = "inst_builtin";
    proj.tracks.push_back(t2);

    const std::string ppath = dir + "/project.ethdaw";
    CHECK(Project::saveFile(ppath, proj).ok, "Save test_proj_step7 failed");

    MainWindow mw;
    CHECK(mw.openProjectFile(QString::fromStdString(ppath)), "MainWindow::openProjectFile failed");
    mw.show();
    QApplication::processEvents();

    // Track 1 (VST3 with IPlugView) -> MUST open native Vst3EditorWindow
    QWidget* w1 = mw.openInstrumentEditor("trk_vst");
    auto* native_ed = qobject_cast<Vst3EditorWindow*>(w1);
    CHECK(native_ed != nullptr && native_ed->isAttached(),
          "openInstrumentEditor should prefer Vst3EditorWindow for native VST3");

    // Track 2 (BuiltinSynth, no IPlugView) -> MUST gracefully fallback to Vst3ParamDialog
    QWidget* w2 = mw.openInstrumentEditor("trk_builtin");
    auto* param_dlg = qobject_cast<Vst3ParamDialog*>(w2);
    CHECK(param_dlg != nullptr,
          "openInstrumentEditor should fall back to Vst3ParamDialog when no native IPlugView exists");

    // Verify VirtualKeyboardWidget is visible and bound to trk_vst
    CHECK(mw.virtualKeyboard() != nullptr && mw.virtualKeyboard()->isVisible(),
          "VirtualKeyboardWidget should be visible");
    CHECK(mw.virtualKeyboard()->selectedTrackId() == "trk_vst",
          "VirtualKeyboardWidget should default to first MIDI track");

    QApplication::processEvents();
    mw.close();
    QApplication::processEvents();

    passTest("MainWindow VST3 Native GUI priority + Vst3ParamDialog fallback + VirtualKeyboard binding");
}

void testLiveMidiParserPipeInputAndStoppedAudition() {
    MidiStreamParser parser;
    std::vector<MidiEvent> parsed;
    const uint8_t stream[] = {
        0x90, 0x3C, 0x64,        // NoteOn CH1 C4 vel=100
        0xF8,                    // Interleaved MIDI Clock (must not break Running Status)
        0x40, 0x50,              // Running Status NoteOn CH1 E4 vel=80
        0x3C, 0x00,              // Running Status NoteOn vel=0 -> NoteOff C4
        0xB1, 0x4A, 0x7F,        // CC#74 = 127 on CH2
        0xE0, 0x00, 0x60,        // PitchBend on CH1
        0xF0, 0x7E, 0x7F, 0x09, 0x01, 0xF7 // GM System On SysEx
    };
    parser.feed(stream, sizeof(stream), [&](const MidiEvent& ev) { parsed.push_back(ev); });
    CHECK(parsed.size() == 6, "Expected 6 parsed MIDI events, got " + std::to_string(parsed.size()));
    CHECK(parsed[0].kind == MidiEventKind::NoteOn && parsed[0].data1 == 60 && parsed[0].data2 == 100, "Event 0 mismatch");
    CHECK(parsed[1].kind == MidiEventKind::NoteOn && parsed[1].data1 == 64 && parsed[1].data2 == 80, "Running status failed");
    CHECK(parsed[2].kind == MidiEventKind::NoteOff && parsed[2].data1 == 60, "NoteOn vel=0 -> NoteOff failed");
    CHECK(parsed[3].kind == MidiEventKind::ControlChange && parsed[3].channel == 1 && parsed[3].data1 == 74, "CC mismatch");
    CHECK(parsed[4].kind == MidiEventKind::PitchBend && parsed[4].pitchBendValue() > 0, "PitchBend mismatch");
    CHECK(parsed[5].kind == MidiEventKind::SysEx && parsed[5].bytes.size() == 6, "SysEx mismatch");

    auto found = Vst3Scanner::scanDirectory("build/plugins", true);
    CHECK(!found.empty(), "EarthTestSynth.vst3 not found");

    const uint32_t sr = 48000;
    Project proj;
    proj.name = "Step7b Live MIDI Audition";
    proj.sample_rate = sr;
    proj.ppqn = 480;
    proj.master_bus = {ChannelLayout::Stereo, 2, kMaskStereo, 0.0f};
    proj.conductor.ensureDefaults();
    proj.instruments.push_back({
        "inst_vst", found[0].name, InstrumentType::Vst3,
        fs::absolute(found[0].bundle_path).lexically_normal().generic_string(),
        found[0].class_id, "", 0
    });
    Track trk; trk.id = "trk_live"; trk.kind = TrackKind::Midi; trk.name = "Live VST3";
    trk.midi_channel = 1; trk.instrument_id = "inst_vst";
    proj.tracks.push_back(trk);

    MixerEngine engine;
    CHECK(engine.loadProject(proj).ok, "Engine load failed");
    CHECK(!engine.isPlaying() && engine.playheadSample() == 0, "Transport must start stopped at 0");

    MidiInputManager midi_in;
    std::atomic<int> rx_count{0};
    midi_in.setCallback([&](const MidiEvent& ev) {
        engine.pushLiveMidiToMonitored(ev);
        rx_count.fetch_add(1, std::memory_order_release);
    });

#if !defined(_WIN32)
    int pipe_fds[2] = {-1, -1};
    CHECK(::pipe(pipe_fds) == 0, "pipe() failed");
    CHECK(midi_in.openRawFd(pipe_fds[0], "TestMidiPipe", true).ok, "openRawFd failed");

    const uint8_t note_a4[3] = {0x90, 0x45, 0x7F};
    ssize_t wr = ::write(pipe_fds[1], note_a4, 3);
    CHECK(wr == 3, "pipe write failed");

    for (int w = 0; w < 50 && rx_count.load(std::memory_order_acquire) == 0; ++w) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(rx_count.load() == 1, "MidiInputManager failed to receive NoteOn from pipe FD");

    AudioBuffer blk;
    blk.allocate(2, 512, sr, ChannelLayout::Stereo, kMaskStereo);
    std::vector<float> cap;
    cap.reserve(4096);
    for (int b = 0; b < 8; ++b) {
        engine.processBlock(blk, 512, /*force_active=*/false);
        cap.insert(cap.end(), blk.channels[0].begin(), blk.channels[0].end());
    }
    CHECK(engine.playheadSample() == 0, "Stopped live audition must not advance transport playhead");
    double m440 = dftMagnitudeAt(cap, sr, 440.0, 0, 4096);
    double m880 = dftMagnitudeAt(cap, sr, 880.0, 0, 4096);
    CHECK(m440 > 0.04 && m440 > m880 * 10.0,
          "Live MIDI pipe -> stopped VST3 audition DFT 440 Hz failed (m440=" + std::to_string(m440) + ")");

    const uint8_t note_off[3] = {0x80, 0x45, 0x00};
    wr = ::write(pipe_fds[1], note_off, 3);
    CHECK(wr == 3, "pipe write NoteOff failed");
    for (int w = 0; w < 50 && rx_count.load(std::memory_order_acquire) < 2; ++w) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    engine.processBlock(blk, 512, false);
    CHECK(blk.peakAll() < 1e-5f, "Expected silence after NoteOff on EarthTestSynth");

    ::close(pipe_fds[1]);
    midi_in.close();
#endif

    VirtualKeyboardWidget vk;
    vk.setMidiTracks(proj.tracks, "trk_live");
    int vk_events = 0;
    QObject::connect(&vk, &VirtualKeyboardWidget::liveMidiEvent, [&](const QString& tid, const MidiEvent& ev) {
        if (tid == "trk_live" && ev.data1 == 60) ++vk_events;
    });
    vk.keyboardCanvas()->triggerNoteOn(60, 100);
    CHECK(vk.keyboardCanvas()->isKeyPressed(60), "Key 60 should be visually pressed");
    vk.keyboardCanvas()->triggerNoteOff(60);
    CHECK(!vk.keyboardCanvas()->isKeyPressed(60), "Key 60 should be released");
    CHECK(vk_events == 2, "Expected 2 liveMidiEvent emissions (NoteOn + NoteOff)");

    passTest("MidiStreamParser + MidiInputManager (POSIX pipe FD) + Stopped-Transport VST3 Audition (440Hz DFT) + VirtualKeyboard");
}

} // namespace

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    testVst3NativeEditorAttachRunLoopResizeAndReopen();
    testMainWindowNativeGuiPriorityAndFallback();
    testLiveMidiParserPipeInputAndStoppedAudition();
    std::cout << "\n=== Step 7 Full Test Summary: " << g_pass << " passed, " << g_fail << " failed ===\n";
    return (g_fail == 0) ? 0 : 1;
}
