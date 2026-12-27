#include "core/app_info.hpp"
#include "core/project.hpp"
#include "core/smf_io.hpp"
#include "engine/mixer_engine.hpp"
#include "ui/event_list_widget.hpp"
#include "ui/midi_editor_window.hpp"
#include "ui/midi_session.hpp"
#include "ui/piano_roll_widget.hpp"

#include <QApplication>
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

void testSimultaneousSyncUndoRedoAudioAndSmfWriteback() {
    const std::string dir = "build/test_proj_step4";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir + "/assets/midi");

    // 1. Create a 3-channel SMF (CH1: C4, CH2: C2 Bass, CH10: Kick)
    SmfFile orig_smf;
    orig_smf.format = 1;
    orig_smf.ppqn = 480;
    SmfTrack cond;
    cond.events.push_back({0, MidiEventKind::Meta, 0, 0, 0, 0x51, {0x07, 0xA1, 0x20}}); // 120 BPM
    cond.events.push_back({0, MidiEventKind::Meta, 0, 0, 0, 0x58, {4, 2, 24, 8}});      // 4/4
    orig_smf.tracks.push_back(cond);

    SmfTrack trk1;
    trk1.name = "Lead CH1";
    trk1.events.push_back({0, MidiEventKind::NoteOn, 0, 60, 100, 0, {}});
    trk1.events.push_back({480, MidiEventKind::NoteOff, 0, 60, 0, 0, {}});
    orig_smf.tracks.push_back(trk1);

    SmfTrack trk2;
    trk2.name = "Bass CH2";
    trk2.events.push_back({0, MidiEventKind::NoteOn, 1, 36, 115, 0, {}});
    trk2.events.push_back({960, MidiEventKind::NoteOff, 1, 36, 0, 0, {}});
    orig_smf.tracks.push_back(trk2);

    SmfTrack trk10;
    trk10.name = "Drums CH10";
    trk10.events.push_back({0, MidiEventKind::NoteOn, 9, 36, 127, 0, {}});
    trk10.events.push_back({120, MidiEventKind::NoteOff, 9, 36, 0, 0, {}});
    orig_smf.tracks.push_back(trk10);

    const std::string smf_path = dir + "/assets/midi/song.mid";
    CHECK(SmfIO::writeFile(smf_path, orig_smf).ok, "Write test SMF failed");

    // 2. Build project & MixerEngine using FM EP (clean harmonic peak for DFT check)
    Project proj;
    proj.name = "Step4 Sync Test";
    proj.sample_rate = 48000;
    proj.ppqn = 480;
    proj.master_bus = {ChannelLayout::Stereo, 2, kMaskStereo, 0.0f};
    proj.conductor = SmfIO::extractTempoMap(orig_smf);
    proj.instruments.push_back({"inst_ep", "FM EP", InstrumentType::BuiltinSynth, "", "", "", 1});

    Track t1;
    t1.id = "trk_lead";
    t1.kind = TrackKind::Midi;
    t1.name = "Lead CH1";
    t1.midi_file = "assets/midi/song.mid";
    t1.midi_channel = 1;
    t1.instrument_id = "inst_ep";
    proj.tracks.push_back(t1);

    const std::string proj_path = dir + "/project.ethdaw";
    CHECK(Project::saveFile(proj_path, proj).ok, "Save .ethdaw failed");
    Project loaded;
    CHECK(Project::loadFile(proj_path, loaded).ok, "Reload .ethdaw failed");

    MixerEngine engine;
    CHECK(engine.loadProject(loaded).ok, "Engine load failed");

    MidiDocument ch1_doc;
    CHECK(engine.getMidiDocument("trk_lead", ch1_doc), "getMidiDocument failed");
    CHECK(ch1_doc.notes.size() == 1 && ch1_doc.notes[0].pitch == 60, "Initial CH1 note mismatch");

    // 3. Instantiate MidiEditSession + MidiEditorWindow (PianoRoll + EventList simultaneously open)
    MidiEditSession session("trk_lead", "Lead CH1", ch1_doc, loaded.resolveAssetPath(t1.midi_file));
    QObject::connect(&session, &MidiEditSession::documentChanged, [&]() {
        engine.updateMidiDocument("trk_lead", session.document());
    });

    MidiEditorWindow win(&session);
    win.show();
    QApplication::processEvents();

    QTableWidget* tbl = win.eventList()->table();
    CHECK(tbl->rowCount() == 2, "Initial EventList should have 2 rows (NoteOn + NoteOff)");

    // ---- Test A: Piano Roll adds A4 (69 = 440 Hz) at tick 480..960 ----
    session.addNote({480, 480, 69, 110, 0});
    QApplication::processEvents();

    CHECK(session.document().notes.size() == 2, "Session should now have 2 notes");
    CHECK(tbl->rowCount() == 4, "EventList must immediately reflect 4 events after Piano Roll addNote");

    // Verify 440 Hz appears in MixerEngine audio output during 0.55s..0.75s (tick 480..960 @ 120 BPM = 0.5s..1.0s)
    ExportOptions opt;
    opt.start_sample = 0;
    opt.end_sample = 48000;
    AudioBuffer rendered_with_a4;
    CHECK(engine.renderOffline(rendered_with_a4, opt).ok, "Offline render after addNote failed");
    double mag440_after = dftMagnitudeAt(rendered_with_a4.channels[0], 48000, 440.0, 26000, 4096);
    CHECK(mag440_after > 0.01, "440 Hz A4 peak missing from engine after Piano Roll edit");

    // ---- Test B: Undo removes A4 from BOTH views and Audio Engine immediately ----
    session.undoStack()->undo();
    QApplication::processEvents();
    CHECK(session.document().notes.size() == 1, "Undo should restore 1 note");
    CHECK(tbl->rowCount() == 2, "EventList must immediately revert to 2 rows on Undo");

    AudioBuffer rendered_undone;
    CHECK(engine.renderOffline(rendered_undone, opt).ok, "Offline render after Undo failed");
    double mag440_undone = dftMagnitudeAt(rendered_undone.channels[0], 48000, 440.0, 26000, 4096);
    CHECK(mag440_undone < mag440_after * 0.05, "440 Hz should disappear from engine after Undo");

    // ---- Test C: Redo restores A4 ----
    session.undoStack()->redo();
    QApplication::processEvents();
    CHECK(session.document().notes.size() == 2 && tbl->rowCount() == 4, "Redo failed to restore A4");

    // ---- Test D: Edit directly inside EventList table cells -> reflects immediately in Piano Roll ----
    // Row 0 is NoteOn pitch=60, Row 1 is NoteOff pitch=60 (at tick 480). Let's edit Row 0 Data1 -> 72 & Row 1 Data1 -> 72
    int noteon_row = -1, noteoff_row = -1;
    for (int r = 0; r < tbl->rowCount(); ++r) {
        if (tbl->item(r, 3)->text() == "NoteOn" && tbl->item(r, 5)->text() == "60") noteon_row = r;
        if (tbl->item(r, 3)->text() == "NoteOff" && tbl->item(r, 5)->text() == "60") noteoff_row = r;
    }
    CHECK(noteon_row >= 0 && noteoff_row >= 0, "Could not locate C4 NoteOn/NoteOff in EventList");

    tbl->item(noteon_row, 5)->setText("72");
    QApplication::processEvents();
    // Find the remaining pitch=60 NoteOff row and update it to 72 as well
    for (int r = 0; r < tbl->rowCount(); ++r) {
        if (tbl->item(r, 3)->text() == "NoteOff" && tbl->item(r, 5)->text() == "60") {
            tbl->item(r, 5)->setText("72");
            break;
        }
    }
    QApplication::processEvents();

    // Piano Roll's note 0 must now be C5 (72)
    CHECK(session.document().notes[0].pitch == 72, "EventList inline edit did not sync to Piano Roll notes[0]");

    // Add CC#74 and PitchBend via session (like EventList toolbar buttons) and edit PitchBend value in table
    session.addEvent({240, MidiEventKind::ControlChange, 0, 74, 112, 0, {}}, "Add CC74");
    MidiEvent pb{360, MidiEventKind::PitchBend, 0, 0, 0, 0, {}};
    pb.setPitchBendValue(3000);
    session.addEvent(pb, "Add PitchBend");
    QApplication::processEvents();
    CHECK(tbl->rowCount() == 6, "EventList should have 6 rows (4 note events + CC + PitchBend)");

    // Undo PitchBend -> 5 rows, Redo -> 6 rows
    session.undoStack()->undo();
    QApplication::processEvents();
    CHECK(tbl->rowCount() == 5, "Undo PitchBend failed");
    session.undoStack()->redo();
    QApplication::processEvents();
    CHECK(tbl->rowCount() == 6, "Redo PitchBend failed");

    // ---- Test E: Surgical SMF save preserves CH2 & CH10 untouched ----
    CHECK(session.isDirty(), "Session should be dirty before SMF save");
    CHECK(session.saveToSmf().ok, "saveToSmf failed");
    CHECK(!session.isDirty(), "Session should be clean after SMF save");

    SmfFile reloaded;
    CHECK(SmfIO::readFile(smf_path, reloaded).ok, "Reload saved SMF failed");
    MidiDocument r_ch1 = SmfIO::extractChannel(reloaded, 1);
    MidiDocument r_ch2 = SmfIO::extractChannel(reloaded, 2);
    MidiDocument r_ch10 = SmfIO::extractChannel(reloaded, 10);

    CHECK(r_ch1.notes.size() == 2 && r_ch1.notes[0].pitch == 72 && r_ch1.notes[1].pitch == 69,
          "Saved CH1 notes mismatch");
    bool has_cc74 = false, has_pb3000 = false;
    for (const auto& e : r_ch1.events) {
        if (e.kind == MidiEventKind::ControlChange && e.data1 == 74 && e.data2 == 112) has_cc74 = true;
        if (e.kind == MidiEventKind::PitchBend && e.pitchBendValue() == 3000) has_pb3000 = true;
    }
    CHECK(has_cc74 && has_pb3000, "Saved CH1 CC74 / PitchBend missing");
    CHECK(r_ch2.notes.size() == 1 && r_ch2.notes[0].pitch == 36 && r_ch2.notes[0].duration_ticks == 960,
          "CH2 was corrupted by CH1 SMF writeback");
    CHECK(r_ch10.notes.size() == 1 && r_ch10.notes[0].pitch == 36 && r_ch10.notes[0].duration_ticks == 120,
          "CH10 was corrupted by CH1 SMF writeback");

    passTest("Piano Roll <-> Event List simultaneous sync, QUndoStack Undo/Redo, Live Audio & Surgical SMF Writeback");
}

} // namespace

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    testSimultaneousSyncUndoRedoAudioAndSmfWriteback();
    std::cout << "\n=== Step 4 Test Summary: " << g_pass << " passed, " << g_fail << " failed ===\n";
    return (g_fail == 0) ? 0 : 1;
}
