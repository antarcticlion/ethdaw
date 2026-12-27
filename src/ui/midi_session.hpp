#pragma once

#include "core/midi_types.hpp"
#include "core/types.hpp"

#include <QObject>
#include <QString>
#include <QUndoStack>
#include <string>
#include <vector>

namespace ethdaw {

// Unified 1-Track = 1-CH MIDI editing model shared by Piano Roll, Event List, and Score (Step 5).
// All edits flow through QUndoStack so every view, the audio engine, and SMF export stay 100% synchronized.
class MidiEditSession : public QObject {
    Q_OBJECT
public:
    explicit MidiEditSession(const std::string& track_id,
                             const std::string& track_name,
                             const MidiDocument& initial_doc,
                             const std::string& smf_path = "",
                             QObject* parent = nullptr);

    const std::string& trackId() const { return track_id_; }
    const std::string& trackName() const { return track_name_; }
    const std::string& smfPath() const { return smf_path_; }
    void setSmfPath(const std::string& path) { smf_path_ = path; }

    const MidiDocument& document() const { return doc_; }
    QUndoStack* undoStack() { return &undo_stack_; }
    bool isDirty() const { return dirty_; }

    // Replace notes[] and automatically sync NoteOn/NoteOff in events[] (preserving CC/PB/PC)
    void commitNotes(const std::vector<MidiNote>& new_notes, const QString& description);

    // Replace events[] and automatically sync notes[] via FIFO note pairing
    void commitEvents(const std::vector<MidiEvent>& new_events, const QString& description);

    // High-level note helpers (Piano Roll & Score)
    void addNote(const MidiNote& note);
    void updateNote(int index, const MidiNote& note, const QString& description = "Edit Note");
    void removeNote(int index);

    // High-level event helpers (Event List)
    void addEvent(const MidiEvent& ev, const QString& description = "Add Event");
    void updateEvent(int index, const MidiEvent& ev, const QString& description = "Edit Event");
    void removeEvent(int index);

    // Surgically save this channel back to its external SMF (.mid) without touching other channels/meta
    Result saveToSmf(const std::string& override_path = "");

signals:
    void documentChanged();
    void dirtyChanged(bool dirty);

private:
    friend class MidiSnapshotCommand;

    std::string track_id_;
    std::string track_name_;
    std::string smf_path_;
    MidiDocument doc_;
    QUndoStack undo_stack_;
    bool dirty_ = false;

    void applySnapshotInternal(const MidiDocument& snap);
    void setDirty(bool d);
};

} // namespace ethdaw
