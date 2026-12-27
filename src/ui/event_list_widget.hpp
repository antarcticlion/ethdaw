#pragma once

#include "ui/midi_session.hpp"

#include <QWidget>
#include <QTableWidget>

namespace ethdaw {

// Numeric MIDI Event List view bound to the same MidiEditSession as PianoRollWidget.
// Supports direct inline editing of Tick, Kind, Data1/Pitch/Bend, Data2/Velocity, and Add/Delete.
class EventListWidget : public QWidget {
    Q_OBJECT
public:
    explicit EventListWidget(MidiEditSession* session, QWidget* parent = nullptr);

    QTableWidget* table() const { return table_; }
    void refreshFromSession();

private slots:
    void onItemChanged(QTableWidgetItem* item);
    void onAddNote();
    void onAddCC();
    void onAddProgram();
    void onAddPitchBend();
    void onDeleteSelected();

private:
    MidiEditSession* session_ = nullptr;
    QTableWidget* table_ = nullptr;
    bool updating_ = false;

    static QString describeEvent(const MidiEvent& ev);
    static bool parseKindString(const QString& text, MidiEventKind& out);
};

} // namespace ethdaw
