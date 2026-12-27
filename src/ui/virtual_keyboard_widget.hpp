#pragma once

#include "core/midi_types.hpp"
#include "core/project.hpp"
#include "engine/midi_input.hpp"

#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QWidget>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace ethdaw {

// Clickable & PC-keyboard-playable virtual piano keyboard with MIDI input port selector.
class PianoKeyCanvas : public QWidget {
    Q_OBJECT
public:
    explicit PianoKeyCanvas(QWidget* parent = nullptr);

    void setBaseOctave(int oct); // Default 3 (C3 = MIDI 48)
    int baseOctave() const { return base_octave_; }
    void setVelocity(uint8_t vel) { velocity_ = vel; }
    uint8_t velocity() const { return velocity_; }

    void setKeyPressedVisual(uint8_t pitch, bool down);
    bool isKeyPressed(uint8_t pitch) const { return pitch < 128 ? pressed_[pitch] : false; }

    void triggerNoteOn(uint8_t pitch, uint8_t vel);
    void triggerNoteOff(uint8_t pitch);
    void releaseAllNotes();

signals:
    void noteOn(uint8_t pitch, uint8_t velocity);
    void noteOff(uint8_t pitch);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;

private:
    static constexpr int kNumWhiteKeys = 18; // 2.5 octaves (C .. F)
    int base_octave_ = 3;                    // C3 = 48
    uint8_t velocity_ = 105;
    int mouse_pitch_ = -1;
    std::array<bool, 128> pressed_{};

    int hitTestPitch(const QPoint& pos) const;
    int qtKeyToPitch(int qt_key) const;
};

class VirtualKeyboardWidget : public QWidget {
    Q_OBJECT
public:
    explicit VirtualKeyboardWidget(QWidget* parent = nullptr);

    void setMidiTracks(const std::vector<Track>& tracks, const std::string& active_track_id);
    void setMidiPorts(const std::vector<MidiInputPortInfo>& ports, const std::string& active_port_id);
    void setMidiStatusText(const QString& text);

    QString selectedTrackId() const;
    QString selectedMidiPortId() const;
    PianoKeyCanvas* keyboardCanvas() const { return canvas_; }

    // Mirror external hardware MIDI NoteOn/Off onto visual keys
    void mirrorExternalMidi(const MidiEvent& ev);

signals:
    void liveMidiEvent(const QString& track_id, const MidiEvent& ev);
    void targetTrackChanged(const QString& track_id);
    void midiPortConnectRequested(const QString& port_id);
    void midiPortDisconnectRequested();
    void midiPortsRefreshRequested();

private:
    QComboBox* track_combo_ = nullptr;
    QComboBox* midi_port_combo_ = nullptr;
    QPushButton* connect_btn_ = nullptr;
    QLabel* oct_label_ = nullptr;
    QSlider* vel_slider_ = nullptr;
    QLabel* vel_label_ = nullptr;
    QLabel* status_label_ = nullptr;
    PianoKeyCanvas* canvas_ = nullptr;
    bool port_connected_ = false;
};

} // namespace ethdaw
