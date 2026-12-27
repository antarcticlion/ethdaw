#include "ui/midi_session.hpp"
#include "core/smf_io.hpp"

#include <QUndoCommand>
#include <algorithm>

namespace ethdaw {

class MidiSnapshotCommand : public QUndoCommand {
public:
    MidiSnapshotCommand(MidiEditSession* session,
                        MidiDocument before,
                        MidiDocument after,
                        const QString& text)
        : QUndoCommand(text),
          session_(session),
          before_(std::move(before)),
          after_(std::move(after)) {}

    void undo() override {
        session_->applySnapshotInternal(before_);
    }

    void redo() override {
        session_->applySnapshotInternal(after_);
    }

private:
    MidiEditSession* session_;
    MidiDocument before_;
    MidiDocument after_;
};

MidiEditSession::MidiEditSession(const std::string& track_id,
                                 const std::string& track_name,
                                 const MidiDocument& initial_doc,
                                 const std::string& smf_path,
                                 QObject* parent)
    : QObject(parent),
      track_id_(track_id),
      track_name_(track_name),
      smf_path_(smf_path),
      doc_(initial_doc) {
    doc_.channel = static_cast<uint8_t>(std::clamp<int>(doc_.channel, 1, 16));
    if (doc_.ppqn == 0) doc_.ppqn = 480;
    doc_.conductor.ppqn = doc_.ppqn;
    doc_.conductor.ensureDefaults();
    if (doc_.notes.empty() && !doc_.events.empty()) {
        doc_.syncNotesFromEvents();
    } else if (doc_.events.empty() && !doc_.notes.empty()) {
        doc_.syncEventsFromNotes();
    }
    undo_stack_.setUndoLimit(200);
}

void MidiEditSession::applySnapshotInternal(const MidiDocument& snap) {
    doc_ = snap;
    setDirty(!undo_stack_.isClean());
    emit documentChanged();
}

void MidiEditSession::setDirty(bool d) {
    if (dirty_ != d) {
        dirty_ = d;
        emit dirtyChanged(dirty_);
    }
}

void MidiEditSession::commitNotes(const std::vector<MidiNote>& new_notes, const QString& description) {
    MidiDocument before = doc_;
    MidiDocument after = doc_;
    after.notes = new_notes;
    std::stable_sort(after.notes.begin(), after.notes.end(), [](const MidiNote& a, const MidiNote& b) {
        if (a.start_tick != b.start_tick) return a.start_tick < b.start_tick;
        return a.pitch < b.pitch;
    });
    after.syncEventsFromNotes();
    undo_stack_.push(new MidiSnapshotCommand(this, std::move(before), std::move(after), description));
}

void MidiEditSession::commitEvents(const std::vector<MidiEvent>& new_events, const QString& description) {
    MidiDocument before = doc_;
    MidiDocument after = doc_;
    uint8_t ch0 = static_cast<uint8_t>(std::clamp<int>(after.channel, 1, 16) - 1);
    after.events = new_events;
    for (auto& ev : after.events) {
        if (ev.tick < 0) ev.tick = 0;
        if (ev.isChannelEvent()) ev.channel = ch0;
    }
    std::stable_sort(after.events.begin(), after.events.end(), [](const MidiEvent& a, const MidiEvent& b) {
        return a.tick < b.tick;
    });
    after.syncNotesFromEvents();
    undo_stack_.push(new MidiSnapshotCommand(this, std::move(before), std::move(after), description));
}

void MidiEditSession::addNote(const MidiNote& note) {
    auto next = doc_.notes;
    MidiNote n = note;
    n.start_tick = std::max<int64_t>(0, n.start_tick);
    n.duration_ticks = std::max<int64_t>(1, n.duration_ticks);
    n.pitch = static_cast<uint8_t>(std::clamp<int>(n.pitch, 0, 127));
    n.velocity = static_cast<uint8_t>(std::clamp<int>(n.velocity, 1, 127));
    next.push_back(n);
    commitNotes(next, QString("Add Note %1").arg(QString::fromStdString(midiPitchToName(n.pitch))));
}

void MidiEditSession::updateNote(int index, const MidiNote& note, const QString& description) {
    if (index < 0 || static_cast<size_t>(index) >= doc_.notes.size()) return;
    auto next = doc_.notes;
    MidiNote n = note;
    n.start_tick = std::max<int64_t>(0, n.start_tick);
    n.duration_ticks = std::max<int64_t>(1, n.duration_ticks);
    n.pitch = static_cast<uint8_t>(std::clamp<int>(n.pitch, 0, 127));
    n.velocity = static_cast<uint8_t>(std::clamp<int>(n.velocity, 1, 127));
    next[static_cast<size_t>(index)] = n;
    commitNotes(next, description);
}

void MidiEditSession::removeNote(int index) {
    if (index < 0 || static_cast<size_t>(index) >= doc_.notes.size()) return;
    auto next = doc_.notes;
    next.erase(next.begin() + index);
    commitNotes(next, "Delete Note");
}

void MidiEditSession::addEvent(const MidiEvent& ev, const QString& description) {
    auto next = doc_.events;
    next.push_back(ev);
    commitEvents(next, description);
}

void MidiEditSession::updateEvent(int index, const MidiEvent& ev, const QString& description) {
    if (index < 0 || static_cast<size_t>(index) >= doc_.events.size()) return;
    auto next = doc_.events;
    next[static_cast<size_t>(index)] = ev;
    commitEvents(next, description);
}

void MidiEditSession::removeEvent(int index) {
    if (index < 0 || static_cast<size_t>(index) >= doc_.events.size()) return;
    auto next = doc_.events;
    next.erase(next.begin() + index);
    commitEvents(next, "Delete Event");
}

Result MidiEditSession::saveToSmf(const std::string& override_path) {
    std::string target = override_path.empty() ? smf_path_ : override_path;
    if (target.empty()) {
        return Result::fail("No SMF file path assigned to this MIDI track");
    }
    Result r = SmfIO::saveChannelToFile(target, doc_);
    if (r) {
        smf_path_ = target;
        undo_stack_.setClean();
        setDirty(false);
    }
    return r;
}

} // namespace ethdaw
