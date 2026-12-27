#pragma once

#include "ui/midi_session.hpp"

#include <QWidget>
#include <cstdint>

namespace ethdaw {

// Sheet-music Score View (Five-line Staff / Grand Staff) bound to MidiEditSession.
// Supports Treble, Bass, and Grand Staff clefs, key/time signatures, ledger lines,
// accidentals, noteheads/stems/flags, interactive pitch/time editing, and playhead sync.
class ScoreWidget : public QWidget {
    Q_OBJECT
public:
    enum class ClefMode { Grand, Treble, Bass };
    enum class Tool { Select, Draw };

    static constexpr int kHeaderWidth = 96;
    static constexpr int kRulerHeight = 22;
    static constexpr int kLineSpacing = 10; // Distance between adjacent staff lines

    explicit ScoreWidget(MidiEditSession* session, QWidget* parent = nullptr);

    void setClefMode(ClefMode mode);
    ClefMode clefMode() const { return clef_mode_; }

    void setTool(Tool t) { tool_ = t; update(); }
    Tool tool() const { return tool_; }

    // Default inserted note duration divisor: 1=Whole, 2=Half, 4=Quarter, 8=8th, 16=16th
    void setNoteValueDivisor(int div) { note_div_ = div; }
    int noteValueDivisor() const { return note_div_; }

    void setSnapDivisor(int div) { snap_divisor_ = div; }
    void setPixelsPerBeat(double ppb);
    double pixelsPerBeat() const { return pixels_per_beat_; }

    void setSelectedNoteIndex(int idx);
    int selectedNoteIndex() const { return selected_note_; }
    void setPlayheadTick(int64_t tick);

signals:
    void noteSelectionChanged(int note_index);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    enum class DragMode { None, MoveNote };

    struct DiatonicPitch {
        int diatonic_step = 28; // C4 = 4*7 + 0 = 28 (C0 = 0)
        int accidental = 0;     // -1 flat, 0 natural, +1 sharp
    };

    MidiEditSession* session_ = nullptr;
    ClefMode clef_mode_ = ClefMode::Grand;
    Tool tool_ = Tool::Select;
    int note_div_ = 4;      // Quarter note default for draw/double-click
    int snap_divisor_ = 8;  // 1/8 snap default for score
    double pixels_per_beat_ = 88.0;
    int scroll_x_ = 0;
    int64_t playhead_tick_ = 0;

    int selected_note_ = -1;
    DragMode drag_mode_ = DragMode::None;
    MidiNote drag_original_{};
    MidiNote drag_preview_{};
    int64_t drag_anchor_tick_ = 0;
    int drag_anchor_step_ = 28;

    int trebleTopY() const;
    int bassTopY() const;
    int tickToX(int64_t tick) const;
    int64_t xToTick(int x) const;
    int64_t snapTick(int64_t tick) const;

    bool usesBassStaff(uint8_t pitch) const;
    int diatonicStepToY(int diatonic_step, bool bass_staff) const;
    int yToDiatonicStep(int y, bool& out_bass_staff) const;
    static DiatonicPitch midiToDiatonic(uint8_t pitch, bool prefer_flats);
    static uint8_t diatonicToMidi(int diatonic_step, int accidental);

    int hitTestNote(const QPoint& pos) const;
    void drawTrebleClef(QPainter& p, int x, int staff_top) const;
    void drawBassClef(QPainter& p, int x, int staff_top) const;
    void drawKeySignature(QPainter& p, int x, int staff_top, bool bass_staff, int sharps_flats) const;
    void drawTimeSignature(QPainter& p, int x, int staff_top, int num, int den) const;
    void drawNote(QPainter& p, const MidiNote& n, int ppqn, bool prefer_flats, bool selected, bool preview) const;
};

} // namespace ethdaw
