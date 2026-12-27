#pragma once

#include "ui/midi_session.hpp"

#include <QWidget>
#include <cstdint>

namespace ethdaw {

// Custom QPainter Piano Roll with left keyboard, beat ruler, grid snap, note move/resize/draw/delete,
// and bottom velocity lane. Bound directly to MidiEditSession.
class PianoRollWidget : public QWidget {
    Q_OBJECT
public:
    enum class Tool { Select, Draw };

    static constexpr int kKeyboardWidth = 56;
    static constexpr int kRulerHeight = 26;
    static constexpr int kVelocityLaneHeight = 76;
    static constexpr int kRowHeight = 14;

    explicit PianoRollWidget(MidiEditSession* session, QWidget* parent = nullptr);

    void setTool(Tool t) { tool_ = t; update(); }
    Tool tool() const { return tool_; }

    // Grid snap divisor per whole note: 4=1/4, 8=1/8, 16=1/16, 32=1/32, 0=Free
    void setSnapDivisor(int div) { snap_divisor_ = div; update(); }
    int snapDivisor() const { return snap_divisor_; }

    void setPixelsPerBeat(double ppb);
    double pixelsPerBeat() const { return pixels_per_beat_; }

    void setPlayheadTick(int64_t tick);
    int selectedNoteIndex() const { return selected_note_; }
    void centerOnNotes();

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
    enum class DragMode { None, MoveNote, ResizeNote, DrawNewNote, EditVelocity };

    MidiEditSession* session_ = nullptr;
    Tool tool_ = Tool::Select;
    int snap_divisor_ = 16; // 1/16 default
    double pixels_per_beat_ = 110.0;
    int scroll_x_ = 0;
    int scroll_y_ = 0;      // Vertical pixel offset into 128 * kRowHeight
    int64_t playhead_tick_ = 0;

    int selected_note_ = -1;
    DragMode drag_mode_ = DragMode::None;
    MidiNote drag_original_{};
    MidiNote drag_preview_{};
    int64_t drag_anchor_tick_ = 0;
    int drag_anchor_pitch_ = 60;

    int gridTop() const { return kRulerHeight; }
    int gridBottom() const { return std::max(kRulerHeight + 40, height() - kVelocityLaneHeight); }
    int velTop() const { return gridBottom(); }

    int64_t snapTick(int64_t tick) const;
    int64_t snapStepTicks() const;
    int tickToX(int64_t tick) const;
    int64_t xToTick(int x) const;
    int pitchToY(int pitch) const;
    int yToPitch(int y) const;
    int hitTestNote(const QPoint& pos, bool& out_on_right_edge) const;
    int hitTestVelocityBar(const QPoint& pos) const;
    static bool isBlackKey(int pitch);
};

} // namespace ethdaw
