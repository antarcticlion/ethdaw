#include "ui/piano_roll_widget.hpp"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace ethdaw {

PianoRollWidget::PianoRollWidget(MidiEditSession* session, QWidget* parent)
    : QWidget(parent), session_(session) {
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setMinimumSize(420, 320);

    // Default scroll around C4 (MIDI 60)
    scroll_y_ = (127 - 72) * kRowHeight;

    if (session_) {
        connect(session_, &MidiEditSession::documentChanged, this, [this]() {
            if (selected_note_ >= static_cast<int>(session_->document().notes.size())) {
                selected_note_ = -1;
            }
            update();
        });
        centerOnNotes();
    }
}

bool PianoRollWidget::isBlackKey(int pitch) {
    int m = pitch % 12;
    return m == 1 || m == 3 || m == 6 || m == 8 || m == 10;
}

void PianoRollWidget::setPixelsPerBeat(double ppb) {
    pixels_per_beat_ = std::clamp(ppb, 30.0, 400.0);
    update();
}

void PianoRollWidget::setPlayheadTick(int64_t tick) {
    tick = std::max<int64_t>(0, tick);
    if (playhead_tick_ == tick) return;
    const int old_x = tickToX(playhead_tick_);
    playhead_tick_ = tick;
    const int new_x = tickToX(tick);
    if (old_x == new_x) return; // sub-pixel move: nothing visible changed
    if (old_x >= 0 && old_x < width()) update(QRect(old_x - 2, 0, 5, height()));
    if (new_x >= 0 && new_x < width()) update(QRect(new_x - 2, 0, 5, height()));
}

void PianoRollWidget::centerOnNotes() {
    if (!session_ || session_->document().notes.empty()) {
        scroll_y_ = (127 - 72) * kRowHeight;
        return;
    }
    int sum = 0;
    for (const auto& n : session_->document().notes) sum += n.pitch;
    int avg = sum / static_cast<int>(session_->document().notes.size());
    int top_pitch = std::clamp(avg + 12, 20, 127);
    scroll_y_ = (127 - top_pitch) * kRowHeight;
    update();
}

int64_t PianoRollWidget::snapStepTicks() const {
    uint16_t ppqn = (session_ && session_->document().ppqn > 0) ? session_->document().ppqn : 480;
    if (snap_divisor_ <= 0) return 1;
    return std::max<int64_t>(1, (static_cast<int64_t>(ppqn) * 4) / snap_divisor_);
}

int64_t PianoRollWidget::snapTick(int64_t tick) const {
    if (tick < 0) tick = 0;
    int64_t step = snapStepTicks();
    if (step <= 1) return tick;
    return ((tick + step / 2) / step) * step;
}

int PianoRollWidget::tickToX(int64_t tick) const {
    double ppqn = (session_ && session_->document().ppqn > 0) ? static_cast<double>(session_->document().ppqn) : 480.0;
    return kKeyboardWidth + static_cast<int>(std::llround((static_cast<double>(tick) / ppqn) * pixels_per_beat_)) - scroll_x_;
}

int64_t PianoRollWidget::xToTick(int x) const {
    double ppqn = (session_ && session_->document().ppqn > 0) ? static_cast<double>(session_->document().ppqn) : 480.0;
    double beats = static_cast<double>(x - kKeyboardWidth + scroll_x_) / pixels_per_beat_;
    return std::max<int64_t>(0, static_cast<int64_t>(std::llround(beats * ppqn)));
}

int PianoRollWidget::pitchToY(int pitch) const {
    return gridTop() + (127 - pitch) * kRowHeight - scroll_y_;
}

int PianoRollWidget::yToPitch(int y) const {
    int row = (y - gridTop() + scroll_y_) / kRowHeight;
    return std::clamp(127 - row, 0, 127);
}

int PianoRollWidget::hitTestNote(const QPoint& pos, bool& out_on_right_edge) const {
    out_on_right_edge = false;
    if (!session_) return -1;
    if (pos.x() < kKeyboardWidth || pos.y() < gridTop() || pos.y() >= gridBottom()) return -1;

    const auto& notes = session_->document().notes;
    for (int i = static_cast<int>(notes.size()) - 1; i >= 0; --i) {
        const auto& n = notes[static_cast<size_t>(i)];
        int x0 = tickToX(n.start_tick);
        int x1 = std::max(x0 + 6, tickToX(n.start_tick + n.duration_ticks));
        int y0 = pitchToY(n.pitch);
        QRect r(x0, y0 + 1, x1 - x0, kRowHeight - 2);
        if (r.contains(pos)) {
            out_on_right_edge = (pos.x() >= x1 - 7);
            return i;
        }
    }
    return -1;
}

int PianoRollWidget::hitTestVelocityBar(const QPoint& pos) const {
    if (!session_ || pos.x() < kKeyboardWidth || pos.y() < velTop()) return -1;
    const auto& notes = session_->document().notes;
    int best = -1;
    int best_dist = 10;
    for (int i = 0; i < static_cast<int>(notes.size()); ++i) {
        int x = tickToX(notes[static_cast<size_t>(i)].start_tick);
        int d = std::abs(pos.x() - x);
        if (d < best_dist) {
            best_dist = d;
            best = i;
        }
    }
    return best;
}

void PianoRollWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(24, 27, 32));
    if (!session_) return;

    const auto& doc = session_->document();
    int ppqn = doc.ppqn > 0 ? doc.ppqn : 480;
    int g_top = gridTop();
    int g_bot = gridBottom();

    // ---- 1. Pitch rows background ----
    p.save();
    p.setClipRect(kKeyboardWidth, g_top, width() - kKeyboardWidth, g_bot - g_top);

    for (int pitch = 0; pitch <= 127; ++pitch) {
        int y = pitchToY(pitch);
        if (y + kRowHeight < g_top || y > g_bot) continue;
        QColor row_bg = isBlackKey(pitch) ? QColor(26, 29, 35) : QColor(34, 38, 46);
        if (pitch % 12 == 0) row_bg = QColor(40, 45, 56); // Highlight C rows slightly
        p.fillRect(kKeyboardWidth, y, width() - kKeyboardWidth, kRowHeight, row_bg);
        p.setPen(QColor(46, 51, 60));
        p.drawLine(kKeyboardWidth, y + kRowHeight - 1, width(), y + kRowHeight - 1);
    }

    // ---- 2. Vertical beat / bar / snap grid lines ----
    int64_t step = snapStepTicks();
    int64_t first_tick = (xToTick(kKeyboardWidth) / step) * step;
    int64_t last_tick = xToTick(width()) + step;
    int64_t bar_ticks = static_cast<int64_t>(ppqn) * 4;
    if (!doc.conductor.time_signatures.empty()) {
        int num = doc.conductor.time_signatures.front().numerator;
        int den = std::max(1, static_cast<int>(doc.conductor.time_signatures.front().denominator));
        bar_ticks = std::max<int64_t>(ppqn, (static_cast<int64_t>(ppqn) * 4 * num) / den);
    }

    for (int64_t t = std::max<int64_t>(0, first_tick); t <= last_tick; t += step) {
        int x = tickToX(t);
        if (x < kKeyboardWidth) continue;
        bool is_bar = (t % bar_ticks) == 0;
        bool is_beat = (t % ppqn) == 0;
        if (is_bar) p.setPen(QColor(92, 102, 118));
        else if (is_beat) p.setPen(QColor(60, 67, 79));
        else p.setPen(QColor(42, 47, 56));
        p.drawLine(x, g_top, x, g_bot);
    }

    // ---- 3. Draw MIDI Notes ----
    auto drawNoteRect = [&](const MidiNote& n, bool selected, bool is_preview) {
        int x0 = tickToX(n.start_tick);
        int x1 = std::max(x0 + 6, tickToX(n.start_tick + n.duration_ticks));
        int y0 = pitchToY(n.pitch);
        if (x1 < kKeyboardWidth || x0 > width() || y0 + kRowHeight < g_top || y0 > g_bot) return;

        QRect r(x0, y0 + 1, x1 - x0, kRowHeight - 2);
        // Color brightness reflects velocity
        int v_bright = 90 + (n.velocity * 145) / 127;
        QColor fill = selected ? QColor(245, 166, 35) : QColor(64, std::min(255, v_bright), 235);
        if (is_preview) fill.setAlpha(185);
        p.fillRect(r, fill);
        p.setPen(selected ? QColor(255, 240, 190) : QColor(24, 52, 92));
        p.drawRect(r);

        if (r.width() >= 26) {
            QFont nf = font();
            nf.setPointSize(7);
            p.setFont(nf);
            p.setPen(selected ? QColor(20, 20, 20) : QColor(245, 248, 255));
            p.drawText(r.adjusted(3, 0, -2, 0), Qt::AlignVCenter | Qt::AlignLeft,
                       QString::fromStdString(midiPitchToName(n.pitch)));
        }
    };

    const auto& notes = doc.notes;
    for (int i = 0; i < static_cast<int>(notes.size()); ++i) {
        if ((drag_mode_ == DragMode::MoveNote || drag_mode_ == DragMode::ResizeNote) && i == selected_note_) {
            continue;
        }
        drawNoteRect(notes[static_cast<size_t>(i)], i == selected_note_, false);
    }
    if (drag_mode_ == DragMode::MoveNote || drag_mode_ == DragMode::ResizeNote || drag_mode_ == DragMode::DrawNewNote) {
        drawNoteRect(drag_preview_, true, true);
    }

    // Playhead inside grid
    int ph_x = tickToX(playhead_tick_);
    if (ph_x >= kKeyboardWidth) {
        p.setPen(QPen(QColor(235, 77, 75), 2));
        p.drawLine(ph_x, g_top, ph_x, g_bot);
    }
    p.restore();

    // ---- 4. Left Piano Keyboard ----
    p.save();
    p.setClipRect(0, g_top, kKeyboardWidth, g_bot - g_top);
    QFont kf = font();
    kf.setPointSize(7);
    p.setFont(kf);
    for (int pitch = 0; pitch <= 127; ++pitch) {
        int y = pitchToY(pitch);
        if (y + kRowHeight < g_top || y > g_bot) continue;
        bool blk = isBlackKey(pitch);
        p.fillRect(0, y, kKeyboardWidth - 1, kRowHeight, blk ? QColor(36, 40, 48) : QColor(218, 223, 232));
        p.setPen(QColor(80, 86, 98));
        p.drawLine(0, y + kRowHeight - 1, kKeyboardWidth - 1, y + kRowHeight - 1);
        if (pitch % 12 == 0) {
            p.setPen(QColor(30, 34, 42));
            p.drawText(QRect(4, y, kKeyboardWidth - 8, kRowHeight), Qt::AlignVCenter | Qt::AlignRight,
                       QString::fromStdString(midiPitchToName(static_cast<uint8_t>(pitch))));
        }
    }
    p.setPen(QColor(72, 78, 90));
    p.drawLine(kKeyboardWidth - 1, g_top, kKeyboardWidth - 1, g_bot);
    p.restore();

    // ---- 5. Top Bar / Beat Ruler ----
    p.fillRect(0, 0, width(), kRulerHeight, QColor(36, 40, 48));
    p.setPen(QColor(72, 78, 90));
    p.drawLine(0, kRulerHeight - 1, width(), kRulerHeight - 1);
    p.setPen(QColor(175, 184, 198));
    p.drawText(QRect(4, 0, kKeyboardWidth - 6, kRulerHeight), Qt::AlignVCenter | Qt::AlignLeft,
               QString("CH%1").arg(doc.channel));

    QFont rf = font();
    rf.setPointSize(8);
    p.setFont(rf);
    int64_t first_beat = (xToTick(kKeyboardWidth) / ppqn) * ppqn;
    for (int64_t t = std::max<int64_t>(0, first_beat); t <= last_tick; t += ppqn) {
        int x = tickToX(t);
        if (x < kKeyboardWidth) continue;
        bool is_bar = (t % bar_ticks) == 0;
        p.setPen(QColor(145, 155, 170));
        p.drawLine(x, is_bar ? 4 : 15, x, kRulerHeight - 1);
        if (is_bar) {
            int64_t bar_num = (t / bar_ticks) + 1;
            p.drawText(x + 3, 15, QString("Bar %1").arg(bar_num));
        }
    }
    if (ph_x >= kKeyboardWidth) {
        p.setPen(QPen(QColor(235, 77, 75), 2));
        p.drawLine(ph_x, 0, ph_x, kRulerHeight);
    }

    // ---- 6. Bottom Velocity Lane ----
    int v_top = velTop();
    p.fillRect(0, v_top, width(), height() - v_top, QColor(22, 25, 30));
    p.setPen(QColor(76, 84, 98));
    p.drawLine(0, v_top, width(), v_top);
    p.drawLine(kKeyboardWidth - 1, v_top, kKeyboardWidth - 1, height());
    p.setPen(QColor(160, 168, 182));
    p.drawText(QRect(4, v_top + 4, kKeyboardWidth - 8, 24), Qt::AlignTop | Qt::AlignLeft, "Vel");

    p.save();
    p.setClipRect(kKeyboardWidth, v_top + 1, width() - kKeyboardWidth, height() - v_top - 1);
    int lane_h = std::max(10, height() - v_top - 8);
    for (int i = 0; i < static_cast<int>(notes.size()); ++i) {
        const auto& n = (drag_mode_ == DragMode::EditVelocity && i == selected_note_)
                            ? drag_preview_
                            : notes[static_cast<size_t>(i)];
        int x = tickToX(n.start_tick);
        if (x < kKeyboardWidth - 6 || x > width() + 6) continue;
        int bh = std::max(2, (static_cast<int>(n.velocity) * lane_h) / 127);
        int y = height() - 4 - bh;
        QColor col = (i == selected_note_) ? QColor(245, 166, 35) : QColor(74, 168, 240);
        p.fillRect(x, y, 6, bh, col);
        p.fillRect(x - 1, y, 8, 3, col.lighter(135));
    }
    p.restore();
}

void PianoRollWidget::mousePressEvent(QMouseEvent* event) {
    if (!session_) return;
    setFocus();

    // Velocity lane click
    if (event->pos().y() >= velTop() && event->button() == Qt::LeftButton) {
        int idx = hitTestVelocityBar(event->pos());
        if (idx >= 0) {
            selected_note_ = idx;
            drag_mode_ = DragMode::EditVelocity;
            drag_original_ = session_->document().notes[static_cast<size_t>(idx)];
            drag_preview_ = drag_original_;
            int lane_h = std::max(10, height() - velTop() - 8);
            int vel = std::clamp(((height() - 4 - event->pos().y()) * 127) / lane_h, 1, 127);
            drag_preview_.velocity = static_cast<uint8_t>(vel);
            emit noteSelectionChanged(selected_note_);
            update();
        }
        return;
    }

    if (event->pos().x() < kKeyboardWidth || event->pos().y() < gridTop() || event->pos().y() >= gridBottom()) {
        return;
    }

    bool on_edge = false;
    int hit = hitTestNote(event->pos(), on_edge);

    if (event->button() == Qt::RightButton) {
        if (hit >= 0) {
            selected_note_ = -1;
            session_->removeNote(hit);
            emit noteSelectionChanged(-1);
        }
        return;
    }

    if (event->button() == Qt::LeftButton) {
        if (hit >= 0) {
            selected_note_ = hit;
            drag_original_ = session_->document().notes[static_cast<size_t>(hit)];
            drag_preview_ = drag_original_;
            drag_anchor_tick_ = xToTick(event->pos().x());
            drag_anchor_pitch_ = yToPitch(event->pos().y());
            drag_mode_ = on_edge ? DragMode::ResizeNote : DragMode::MoveNote;
            emit noteSelectionChanged(selected_note_);
            update();
        } else if (tool_ == Tool::Draw) {
            int64_t t = snapTick(xToTick(event->pos().x()));
            int pitch = yToPitch(event->pos().y());
            drag_preview_ = {t, std::max<int64_t>(snapStepTicks(), 120), static_cast<uint8_t>(pitch), 100, 0};
            drag_mode_ = DragMode::DrawNewNote;
            selected_note_ = -1;
            update();
        } else {
            selected_note_ = -1;
            emit noteSelectionChanged(-1);
            update();
        }
    }
}

void PianoRollWidget::mouseMoveEvent(QMouseEvent* event) {
    if (!session_) return;

    if (drag_mode_ == DragMode::None) {
        bool on_edge = false;
        int hit = hitTestNote(event->pos(), on_edge);
        setCursor((hit >= 0 && on_edge) ? Qt::SizeHorCursor : Qt::ArrowCursor);
        return;
    }

    if (drag_mode_ == DragMode::MoveNote) {
        int64_t dt = xToTick(event->pos().x()) - drag_anchor_tick_;
        int dp = yToPitch(event->pos().y()) - drag_anchor_pitch_;
        drag_preview_.start_tick = snapTick(std::max<int64_t>(0, drag_original_.start_tick + dt));
        drag_preview_.pitch = static_cast<uint8_t>(std::clamp(static_cast<int>(drag_original_.pitch) + dp, 0, 127));
        update();
    } else if (drag_mode_ == DragMode::ResizeNote) {
        int64_t new_end = snapTick(xToTick(event->pos().x()));
        int64_t min_len = std::max<int64_t>(snapStepTicks(), 30);
        drag_preview_.duration_ticks = std::max(min_len, new_end - drag_original_.start_tick);
        update();
    } else if (drag_mode_ == DragMode::DrawNewNote) {
        int64_t end_tick = snapTick(xToTick(event->pos().x()));
        int64_t min_len = std::max<int64_t>(snapStepTicks(), 60);
        drag_preview_.duration_ticks = std::max(min_len, end_tick - drag_preview_.start_tick);
        drag_preview_.pitch = static_cast<uint8_t>(yToPitch(event->pos().y()));
        update();
    } else if (drag_mode_ == DragMode::EditVelocity) {
        int lane_h = std::max(10, height() - velTop() - 8);
        int vel = std::clamp(((height() - 4 - event->pos().y()) * 127) / lane_h, 1, 127);
        drag_preview_.velocity = static_cast<uint8_t>(vel);
        update();
    }
}

void PianoRollWidget::mouseReleaseEvent(QMouseEvent* event) {
    if (!session_ || event->button() != Qt::LeftButton || drag_mode_ == DragMode::None) return;

    DragMode finished = drag_mode_;
    drag_mode_ = DragMode::None;

    if (finished == DragMode::DrawNewNote) {
        session_->addNote(drag_preview_);
    } else if (finished == DragMode::MoveNote) {
        if (drag_preview_.start_tick != drag_original_.start_tick || drag_preview_.pitch != drag_original_.pitch) {
            session_->updateNote(selected_note_, drag_preview_, "Move Note");
        }
    } else if (finished == DragMode::ResizeNote) {
        if (drag_preview_.duration_ticks != drag_original_.duration_ticks) {
            session_->updateNote(selected_note_, drag_preview_, "Resize Note");
        }
    } else if (finished == DragMode::EditVelocity) {
        if (drag_preview_.velocity != drag_original_.velocity) {
            session_->updateNote(selected_note_, drag_preview_, "Edit Velocity");
        }
    }
    update();
}

void PianoRollWidget::mouseDoubleClickEvent(QMouseEvent* event) {
    if (!session_ || event->button() != Qt::LeftButton) return;
    if (event->pos().x() < kKeyboardWidth || event->pos().y() < gridTop() || event->pos().y() >= gridBottom()) return;

    bool edge = false;
    if (hitTestNote(event->pos(), edge) < 0) {
        MidiNote n;
        n.start_tick = snapTick(xToTick(event->pos().x()));
        n.duration_ticks = std::max<int64_t>(snapStepTicks(), 240);
        n.pitch = static_cast<uint8_t>(yToPitch(event->pos().y()));
        n.velocity = 100;
        session_->addNote(n);
    }
}

void PianoRollWidget::wheelEvent(QWheelEvent* event) {
    int dy = event->angleDelta().y();
    int dx = event->angleDelta().x();
    if (event->modifiers() & Qt::ControlModifier) {
        setPixelsPerBeat(pixels_per_beat_ * (dy > 0 ? 1.15 : 0.87));
    } else if (event->modifiers() & Qt::ShiftModifier) {
        scroll_x_ = std::max(0, scroll_x_ - (dy / 2));
        update();
    } else {
        int max_sy = std::max(0, 128 * kRowHeight - (gridBottom() - gridTop()));
        scroll_y_ = std::clamp(scroll_y_ - (dy / 3), 0, max_sy);
        if (dx != 0) scroll_x_ = std::max(0, scroll_x_ - (dx / 2));
        update();
    }
}

void PianoRollWidget::keyPressEvent(QKeyEvent* event) {
    if (!session_) return;
    if ((event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) && selected_note_ >= 0) {
        int del = selected_note_;
        selected_note_ = -1;
        session_->removeNote(del);
        emit noteSelectionChanged(-1);
        return;
    }
    QWidget::keyPressEvent(event);
}

} // namespace ethdaw
