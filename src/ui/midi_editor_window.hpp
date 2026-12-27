#pragma once

#include "ui/event_list_widget.hpp"
#include "ui/midi_session.hpp"
#include "ui/piano_roll_widget.hpp"
#include "ui/score_widget.hpp"

#include <QMainWindow>
#include <QAction>
#include <QComboBox>
#include <QLabel>
#include <QSplitter>

namespace ethdaw {

// Synchronized 3-View MIDI Editor Window:
//   - Piano Roll (top-left)
//   - Score / Five-line Staff (bottom-left)
//   - Event List (right)
// All 3 views bind to the exact same MidiEditSession + QUndoStack.
class MidiEditorWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MidiEditorWindow(MidiEditSession* session, QWidget* parent = nullptr);

    MidiEditSession* session() const { return session_; }
    PianoRollWidget* pianoRoll() const { return piano_roll_; }
    ScoreWidget* scoreView() const { return score_view_; }
    EventListWidget* eventList() const { return event_list_; }

    void setPlayheadTick(int64_t tick);

signals:
    void smfSaved(const QString& track_id, const QString& smf_path);

private slots:
    void onSaveSmf();
    void onLayoutModeChanged(int index);
    void onDirtyChanged(bool dirty);

private:
    MidiEditSession* session_ = nullptr;
    PianoRollWidget* piano_roll_ = nullptr;
    ScoreWidget* score_view_ = nullptr;
    EventListWidget* event_list_ = nullptr;
    QSplitter* main_splitter_ = nullptr;
    QSplitter* left_splitter_ = nullptr;
    QAction* undo_act_ = nullptr;
    QAction* redo_act_ = nullptr;
    QLabel* info_lbl_ = nullptr;

    void updateTitle();
};

} // namespace ethdaw
