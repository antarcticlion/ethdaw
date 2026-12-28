#include "ui/score_widget.hpp"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace ethdaw {
namespace {

// Natural diatonic semitone offsets within an octave: C, D, E, F, G, A, B
constexpr int kDiatonicToSemitone[7] = {0, 2, 4, 5, 7, 9, 11};

} // namespace

ScoreWidget::ScoreWidget(MidiEditSession* session, QWidget* parent)
    : QWidget(parent), session_(session) {
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setMinimumSize(420, 195);

    if (session_) {
        connect(session_, &MidiEditSession::documentChanged, this, [this]() {
            if (selected_note_ >= static_cast<int>(session_->document().notes.size())) {
                selected_note_ = -1;
            }
            update();
        });
    }
}

void ScoreWidget::setClefMode(ClefMode mode) {
    clef_mode_ = mode;
    update();
}

void ScoreWidget::setPixelsPerBeat(double ppb) {
    pixels_per_beat_ = std::clamp(ppb, 36.0, 260.0);
    update();
}

void ScoreWidget::setSelectedNoteIndex(int idx) {
    if (selected_note_ != idx) {
        selected_note_ = idx;
        update();
    }
}

void ScoreWidget::setPlayheadTick(int64_t tick) {
    tick = std::max<int64_t>(0, tick);
    if (playhead_tick_ == tick) return;
    const int old_x = tickToX(playhead_tick_);
    playhead_tick_ = tick;
    const int new_x = tickToX(tick);
    if (old_x == new_x) return; // sub-pixel move: nothing visible changed
    if (old_x >= 0 && old_x < width()) update(QRect(old_x - 2, 0, 5, height()));
    if (new_x >= 0 && new_x < width()) update(QRect(new_x - 2, 0, 5, height()));
}

int ScoreWidget::trebleTopY() const {
    if (clef_mode_ == ClefMode::Grand) {
        int center = kRulerHeight + (height() - kRulerHeight) / 2;
        return std::max(kRulerHeight + 28, center - 70);
    }
    return std::max(kRulerHeight + 36, kRulerHeight + (height() - kRulerHeight) / 2 - 2 * kLineSpacing);
}

int ScoreWidget::bassTopY() const {
    if (clef_mode_ == ClefMode::Grand) {
        return trebleTopY() + 4 * kLineSpacing + 46;
    }
    return trebleTopY();
}

int ScoreWidget::tickToX(int64_t tick) const {
    double ppqn = (session_ && session_->document().ppqn > 0)
                      ? static_cast<double>(session_->document().ppqn)
                      : 480.0;
    return kHeaderWidth + 16 + static_cast<int>(std::llround((static_cast<double>(tick) / ppqn) * pixels_per_beat_)) - scroll_x_;
}

int64_t ScoreWidget::xToTick(int x) const {
    double ppqn = (session_ && session_->document().ppqn > 0)
                      ? static_cast<double>(session_->document().ppqn)
                      : 480.0;
    double beats = static_cast<double>(x - kHeaderWidth - 16 + scroll_x_) / pixels_per_beat_;
    return std::max<int64_t>(0, static_cast<int64_t>(std::llround(beats * ppqn)));
}

int64_t ScoreWidget::snapTick(int64_t tick) const {
    if (tick < 0) tick = 0;
    uint16_t ppqn = (session_ && session_->document().ppqn > 0) ? session_->document().ppqn : 480;
    if (snap_divisor_ <= 0) return tick;
    int64_t step = std::max<int64_t>(1, (static_cast<int64_t>(ppqn) * 4) / snap_divisor_);
    return ((tick + step / 2) / step) * step;
}

bool ScoreWidget::usesBassStaff(uint8_t pitch) const {
    if (clef_mode_ == ClefMode::Treble) return false;
    if (clef_mode_ == ClefMode::Bass) return true;
    return pitch < 60; // Split Grand Staff at Middle C (C4 = 60)
}

ScoreWidget::DiatonicPitch ScoreWidget::midiToDiatonic(uint8_t pitch, bool prefer_flats) {
    int p = static_cast<int>(pitch & 0x7Fu);
    int oct = (p / 12) - 1; // MIDI 60 -> oct 4
    int pc = p % 12;

    static constexpr int kSharpStep[12] = {0, 0, 1, 1, 2, 3, 3, 4, 4, 5, 5, 6};
    static constexpr int kSharpAcc[12]  = {0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 0};

    static constexpr int kFlatStep[12]  = {0, 1, 1, 2, 2, 3, 4, 4, 5, 5, 6, 6};
    static constexpr int kFlatAcc[12]   = {0,-1, 0,-1, 0, 0,-1, 0,-1, 0,-1, 0};

    int step = prefer_flats ? kFlatStep[pc] : kSharpStep[pc];
    int acc  = prefer_flats ? kFlatAcc[pc]  : kSharpAcc[pc];
    return {oct * 7 + step, acc};
}

uint8_t ScoreWidget::diatonicToMidi(int diatonic_step, int accidental) {
    int oct = (diatonic_step >= 0) ? (diatonic_step / 7) : ((diatonic_step - 6) / 7);
    int deg = diatonic_step - oct * 7;
    if (deg < 0) { deg += 7; --oct; }
    int midi = (oct + 1) * 12 + kDiatonicToSemitone[deg] + accidental;
    return static_cast<uint8_t>(std::clamp(midi, 0, 127));
}

int ScoreWidget::diatonicStepToY(int diatonic_step, bool bass_staff) const {
    // Treble bottom line = E4 (4*7 + 2 = 30), top line = F5 (38)
    // Bass bottom line   = G2 (2*7 + 4 = 18), top line = A3 (26)
    int bottom_line_step = bass_staff ? 18 : 30;
    int staff_bottom_y = (bass_staff ? bassTopY() : trebleTopY()) + 4 * kLineSpacing;
    int delta_steps = diatonic_step - bottom_line_step;
    return staff_bottom_y - (delta_steps * kLineSpacing) / 2;
}

int ScoreWidget::yToDiatonicStep(int y, bool& out_bass_staff) const {
    if (clef_mode_ == ClefMode::Treble) {
        out_bass_staff = false;
    } else if (clef_mode_ == ClefMode::Bass) {
        out_bass_staff = true;
    } else {
        int mid_between = (trebleTopY() + 4 * kLineSpacing + bassTopY()) / 2;
        out_bass_staff = (y > mid_between);
    }
    int bottom_line_step = out_bass_staff ? 18 : 30;
    int staff_bottom_y = (out_bass_staff ? bassTopY() : trebleTopY()) + 4 * kLineSpacing;
    double delta_steps = static_cast<double>(staff_bottom_y - y) / (static_cast<double>(kLineSpacing) * 0.5);
    return bottom_line_step + static_cast<int>(std::llround(delta_steps));
}

int ScoreWidget::hitTestNote(const QPoint& pos) const {
    if (!session_ || pos.x() < kHeaderWidth) return -1;
    const auto& doc = session_->document();
    bool prefer_flats = !doc.conductor.key_signatures.empty() && doc.conductor.key_signatures.front().sharps_flats < 0;

    for (int i = static_cast<int>(doc.notes.size()) - 1; i >= 0; --i) {
        const auto& n = doc.notes[static_cast<size_t>(i)];
        int nx = tickToX(n.start_tick);
        bool bass = usesBassStaff(n.pitch);
        auto dp = midiToDiatonic(n.pitch, prefer_flats);
        int ny = diatonicStepToY(dp.diatonic_step, bass);
        if (std::abs(pos.x() - nx) <= 9 && std::abs(pos.y() - ny) <= 8) {
            return i;
        }
    }
    return -1;
}

void ScoreWidget::drawTrebleClef(QPainter& p, int x, int staff_top) const {
    // Clean stylized vector Treble (G) Clef centered on G4 line (staff_top + 3*kLineSpacing)
    int g_line_y = staff_top + 3 * kLineSpacing;
    QPainterPath path;
    path.moveTo(x + 6, staff_top + 4 * kLineSpacing + 12);
    path.cubicTo(x - 3, staff_top + 4 * kLineSpacing + 12,
                 x - 2, staff_top + 4 * kLineSpacing + 4,
                 x + 5, staff_top + 4 * kLineSpacing + 4);
    path.lineTo(x + 9, staff_top - 10);
    path.cubicTo(x + 15, staff_top - 14,
                 x + 17, staff_top - 4,
                 x + 9, staff_top + 8);
    path.cubicTo(x - 4, staff_top + 20,
                 x - 4, staff_top + 38,
                 x + 9, staff_top + 38);
    path.cubicTo(x + 19, staff_top + 38,
                 x + 19, g_line_y - 6,
                 x + 9, g_line_y - 6);
    path.cubicTo(x + 2, g_line_y - 6,
                 x + 2, g_line_y + 4,
                 x + 8, g_line_y + 5);

    p.save();
    p.setPen(QPen(QColor(24, 28, 36), 2.1, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
    p.setBrush(QColor(24, 28, 36));
    p.drawEllipse(QPointF(x + 4.5, staff_top + 4 * kLineSpacing + 9.0), 2.2, 2.2);
    p.restore();
}

void ScoreWidget::drawBassClef(QPainter& p, int x, int staff_top) const {
    // Vector Bass (F) Clef centered on F3 line (staff_top + 1*kLineSpacing)
    int f_line_y = staff_top + kLineSpacing;
    QPainterPath path;
    path.moveTo(x + 4, f_line_y);
    path.cubicTo(x + 4, staff_top - 3,
                 x + 17, staff_top - 2,
                 x + 17, f_line_y + 2);
    path.cubicTo(x + 17, staff_top + 22,
                 x + 9, staff_top + 32,
                 x + 2, staff_top + 36);

    p.save();
    p.setPen(QPen(QColor(24, 28, 36), 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
    p.setBrush(QColor(24, 28, 36));
    p.setPen(Qt::NoPen);
    p.drawEllipse(QPointF(x + 4.5, f_line_y + 0.5), 3.0, 3.0);
    p.drawEllipse(QPointF(x + 22.0, staff_top + 0.5 * kLineSpacing), 2.0, 2.0);
    p.drawEllipse(QPointF(x + 22.0, staff_top + 1.5 * kLineSpacing), 2.0, 2.0);
    p.restore();
}

void ScoreWidget::drawKeySignature(QPainter& p, int x, int staff_top, bool bass_staff, int sharps_flats) const {
    if (sharps_flats == 0) return;
    (void)staff_top;
    // Standard sharp order: F5, C5, G5, D5, A4, E5, B4 (treble) / F3, C3, G3, D3, A2, E3, B2 (bass)
    static constexpr int kSharpStepsTreble[7] = {38, 35, 39, 36, 33, 37, 34};
    static constexpr int kFlatStepsTreble[7]  = {34, 37, 33, 36, 32, 35, 31};
    int offset = bass_staff ? -14 : 0; // 2 octaves down in diatonic steps for bass clef F3/B2

    QFont af = font();
    af.setPointSize(9);
    af.setBold(true);
    p.setFont(af);
    p.setPen(QColor(28, 32, 42));

    int count = std::min(7, std::abs(sharps_flats));
    QString sym = (sharps_flats > 0) ? "#" : "b";
    for (int i = 0; i < count; ++i) {
        int step = (sharps_flats > 0 ? kSharpStepsTreble[i] : kFlatStepsTreble[i]) + offset;
        int y = diatonicStepToY(step, bass_staff);
        p.drawText(x + i * 7, y + 4, sym);
    }
}

void ScoreWidget::drawTimeSignature(QPainter& p, int x, int staff_top, int num, int den) const {
    QFont tf = font();
    tf.setPointSize(12);
    tf.setBold(true);
    p.setFont(tf);
    p.setPen(QColor(24, 28, 36));
    p.drawText(QRect(x, staff_top - 1, 20, 2 * kLineSpacing + 2), Qt::AlignCenter, QString::number(num));
    p.drawText(QRect(x, staff_top + 2 * kLineSpacing - 1, 20, 2 * kLineSpacing + 2), Qt::AlignCenter, QString::number(den));
}

void ScoreWidget::drawNote(QPainter& p, const MidiNote& n, int ppqn, bool prefer_flats,
                           bool selected, bool preview) const {
    int nx = tickToX(n.start_tick);
    if (nx < kHeaderWidth - 16 || nx > width() + 24) return;

    bool bass = usesBassStaff(n.pitch);
    auto dp = midiToDiatonic(n.pitch, prefer_flats);
    int ny = diatonicStepToY(dp.diatonic_step, bass);

    QColor ink = selected ? QColor(217, 119, 6) : QColor(22, 26, 34);
    if (preview) ink.setAlpha(185);

    // 1. Ledger lines (above top line or below bottom line)
    int bottom_step = bass ? 18 : 30;
    int top_step = bottom_step + 8; // 5 lines = +0, +2, +4, +6, +8
    p.setPen(QPen(QColor(82, 88, 100), 1.2));
    if (dp.diatonic_step <= bottom_step - 2) {
        for (int s = bottom_step - 2; s >= dp.diatonic_step; s -= 2) {
            int ly = diatonicStepToY(s, bass);
            p.drawLine(nx - 9, ly, nx + 9, ly);
        }
    }
    if (dp.diatonic_step >= top_step + 2) {
        for (int s = top_step + 2; s <= dp.diatonic_step; s += 2) {
            int ly = diatonicStepToY(s, bass);
            p.drawLine(nx - 9, ly, nx + 9, ly);
        }
    }

    // 2. Accidental (# or b)
    if (dp.accidental != 0) {
        QFont af = font();
        af.setPointSize(9);
        af.setBold(true);
        p.setFont(af);
        p.setPen(ink);
        p.drawText(nx - 15, ny + 4, (dp.accidental > 0) ? "#" : "b");
    }

    // 3. Classify rhythmic duration (in beats)
    double beats = static_cast<double>(n.duration_ticks) / static_cast<double>(std::max(1, ppqn));
    bool is_whole = (beats >= 3.5);
    bool is_half  = (!is_whole && beats >= 1.75);
    bool is_dotted = (!is_whole && ((beats >= 2.75 && beats < 3.5) ||
                                    (beats >= 1.35 && beats < 1.75) ||
                                    (beats >= 0.65 && beats < 0.80)));
    int flags = 0;
    if (!is_whole && !is_half) {
        if (beats < 0.38) flags = 2;      // 16th
        else if (beats < 0.72) flags = 1; // 8th
    }

    // 4. Notehead (tilted oval)
    p.save();
    p.translate(nx, ny);
    p.rotate(-18.0);
    if (is_whole || is_half) {
        p.setPen(QPen(ink, 1.8));
        p.setBrush(QColor(246, 244, 238));
        p.drawEllipse(QPointF(0, 0), is_whole ? 6.0 : 5.2, 3.8);
    } else {
        p.setPen(QPen(ink, 1.0));
        p.setBrush(ink);
        p.drawEllipse(QPointF(0, 0), 5.2, 3.8);
    }
    p.restore();

    // Augmentation dot
    if (is_dotted) {
        p.setPen(Qt::NoPen);
        p.setBrush(ink);
        p.drawEllipse(QPointF(nx + 9.0, ny - 1.5), 1.8, 1.8);
    }

    // 5. Stem & Flags
    if (!is_whole) {
        int mid_step = bottom_step + 4; // B4 (treble) or D3 (bass)
        bool stem_up = (dp.diatonic_step < mid_step);
        int stem_len = 28;
        int sx = stem_up ? (nx + 5) : (nx - 5);
        int sy_end = stem_up ? (ny - stem_len) : (ny + stem_len);
        p.setPen(QPen(ink, 1.5));
        p.drawLine(sx, ny, sx, sy_end);

        for (int f = 0; f < flags; ++f) {
            int fy = stem_up ? (sy_end + f * 6) : (sy_end - f * 6);
            QPainterPath fp;
            fp.moveTo(sx, fy);
            if (stem_up) {
                fp.cubicTo(sx + 8, fy + 4, sx + 9, fy + 10, sx + 5, fy + 15);
            } else {
                fp.cubicTo(sx + 8, fy - 4, sx + 9, fy - 10, sx + 5, fy - 15);
            }
            p.drawPath(fp);
        }
    }
}

void ScoreWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    // Warm score paper background
    p.fillRect(rect(), QColor(246, 244, 238));
    if (!session_) return;

    const auto& doc = session_->document();
    int ppqn = doc.ppqn > 0 ? doc.ppqn : 480;
    int num = 4, den = 4;
    if (!doc.conductor.time_signatures.empty()) {
        num = std::max<int>(1, doc.conductor.time_signatures.front().numerator);
        den = std::max<int>(1, doc.conductor.time_signatures.front().denominator);
    }
    int sharps_flats = doc.conductor.key_signatures.empty() ? 0 : doc.conductor.key_signatures.front().sharps_flats;
    bool prefer_flats = (sharps_flats < 0);

    // ---- 1. Top dark ruler strip ----
    p.fillRect(0, 0, width(), kRulerHeight, QColor(36, 40, 48));
    p.setPen(QColor(72, 78, 90));
    p.drawLine(0, kRulerHeight - 1, width(), kRulerHeight - 1);

    QFont rf = font();
    rf.setPointSize(8);
    p.setFont(rf);
    p.setPen(QColor(210, 216, 226));
    QString clef_str = (clef_mode_ == ClefMode::Grand) ? "Grand" : (clef_mode_ == ClefMode::Treble ? "Treble" : "Bass");
    p.drawText(QRect(6, 0, kHeaderWidth - 8, kRulerHeight), Qt::AlignVCenter | Qt::AlignLeft,
               QString("Score (%1)").arg(clef_str));

    // ---- 2. Five-line staves ----
    int t_top = trebleTopY();
    int b_top = bassTopY();
    bool show_treble = (clef_mode_ != ClefMode::Bass);
    bool show_bass   = (clef_mode_ != ClefMode::Treble);

    p.setPen(QPen(QColor(95, 102, 114), 1.0));
    if (show_treble) {
        for (int i = 0; i < 5; ++i) {
            int y = t_top + i * kLineSpacing;
            p.drawLine(12, y, width() - 8, y);
        }
    }
    if (show_bass) {
        for (int i = 0; i < 5; ++i) {
            int y = b_top + i * kLineSpacing;
            p.drawLine(12, y, width() - 8, y);
        }
    }

    // Left system barline & brace for Grand Staff
    int sys_top = show_treble ? t_top : b_top;
    int sys_bot = (show_bass ? b_top : t_top) + 4 * kLineSpacing;
    p.setPen(QPen(QColor(28, 32, 42), 2.0));
    p.drawLine(12, sys_top, 12, sys_bot);

    if (clef_mode_ == ClefMode::Grand) {
        int mid = (sys_top + sys_bot) / 2;
        QPainterPath brace;
        brace.moveTo(10, sys_top);
        brace.cubicTo(3, sys_top + 16, 11, mid - 12, 4, mid);
        brace.cubicTo(11, mid + 12, 3, sys_bot - 16, 10, sys_bot);
        p.setPen(QPen(QColor(28, 32, 42), 2.0));
        p.drawPath(brace);
    }

    // ---- 3. Barlines & Bar numbers ----
    int64_t bar_ticks = std::max<int64_t>(ppqn, (static_cast<int64_t>(ppqn) * 4 * num) / den);
    int64_t first_bar_tick = (xToTick(kHeaderWidth) / bar_ticks) * bar_ticks;
    int64_t last_tick = xToTick(width()) + bar_ticks;

    p.save();
    p.setClipRect(kHeaderWidth, 0, width() - kHeaderWidth, height());
    for (int64_t t = std::max<int64_t>(0, first_bar_tick); t <= last_tick; t += bar_ticks) {
        int x = tickToX(t);
        if (x < kHeaderWidth) continue;
        // Ruler tick & bar number
        p.setPen(QColor(155, 165, 180));
        p.drawLine(x, 5, x, kRulerHeight - 1);
        p.drawText(x + 3, 14, QString("Bar %1").arg((t / bar_ticks) + 1));

        // Measure barline across staff/grand staff
        if (t > 0) {
            p.setPen(QPen(QColor(68, 74, 86), 1.1));
            p.drawLine(x, sys_top, x, sys_bot);
        }
    }

    // ---- 4. Draw Notes ----
    const auto& notes = doc.notes;
    for (int i = 0; i < static_cast<int>(notes.size()); ++i) {
        if (drag_mode_ == DragMode::MoveNote && i == selected_note_) continue;
        drawNote(p, notes[static_cast<size_t>(i)], ppqn, prefer_flats, i == selected_note_, false);
    }
    if (drag_mode_ == DragMode::MoveNote) {
        drawNote(p, drag_preview_, ppqn, prefer_flats, true, true);
    }

    // ---- 5. Playhead ----
    int ph_x = tickToX(playhead_tick_);
    if (ph_x >= kHeaderWidth) {
        p.setPen(QPen(QColor(220, 48, 48), 2.0));
        p.drawLine(ph_x, 0, ph_x, height());
    }
    p.restore();

    // ---- 6. Left Clef / Key / Time Signature Header (opaque over scrolled notes) ----
    p.fillRect(0, kRulerHeight, kHeaderWidth, height() - kRulerHeight, QColor(246, 244, 238));
    p.setPen(QPen(QColor(95, 102, 114), 1.0));
    if (show_treble) {
        for (int i = 0; i < 5; ++i) p.drawLine(12, t_top + i * kLineSpacing, kHeaderWidth, t_top + i * kLineSpacing);
        drawTrebleClef(p, 18, t_top);
        drawKeySignature(p, 44, t_top, false, sharps_flats);
        drawTimeSignature(p, kHeaderWidth - 24, t_top, num, den);
    }
    if (show_bass) {
        for (int i = 0; i < 5; ++i) p.drawLine(12, b_top + i * kLineSpacing, kHeaderWidth, b_top + i * kLineSpacing);
        drawBassClef(p, 18, b_top);
        drawKeySignature(p, 44, b_top, true, sharps_flats);
        drawTimeSignature(p, kHeaderWidth - 24, b_top, num, den);
    }
    p.setPen(QPen(QColor(28, 32, 42), 2.0));
    p.drawLine(12, sys_top, 12, sys_bot);
}

void ScoreWidget::mousePressEvent(QMouseEvent* event) {
    if (!session_) return;
    setFocus();
    if (event->pos().x() < kHeaderWidth || event->pos().y() < kRulerHeight) return;

    int hit = hitTestNote(event->pos());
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
            bool bass = false;
            drag_anchor_step_ = yToDiatonicStep(event->pos().y(), bass);
            drag_mode_ = DragMode::MoveNote;
            emit noteSelectionChanged(selected_note_);
            update();
        } else if (tool_ == Tool::Draw) {
            bool bass = false;
            int step = yToDiatonicStep(event->pos().y(), bass);
            uint8_t pitch = diatonicToMidi(step, 0);
            int ppqn = session_->document().ppqn > 0 ? session_->document().ppqn : 480;
            int64_t dur = std::max<int64_t>(60, (static_cast<int64_t>(ppqn) * 4) / std::max(1, note_div_));
            session_->addNote({snapTick(xToTick(event->pos().x())), dur, pitch, 100, 0});
        } else {
            selected_note_ = -1;
            emit noteSelectionChanged(-1);
            update();
        }
    }
}

void ScoreWidget::mouseMoveEvent(QMouseEvent* event) {
    if (!session_ || drag_mode_ != DragMode::MoveNote) return;
    int64_t dt = xToTick(event->pos().x()) - drag_anchor_tick_;
    bool bass = false;
    int cur_step = yToDiatonicStep(event->pos().y(), bass);
    int dstep = cur_step - drag_anchor_step_;

    auto dp = midiToDiatonic(drag_original_.pitch, false);
    drag_preview_.start_tick = snapTick(std::max<int64_t>(0, drag_original_.start_tick + dt));
    drag_preview_.pitch = diatonicToMidi(dp.diatonic_step + dstep, 0);
    update();
}

void ScoreWidget::mouseReleaseEvent(QMouseEvent* event) {
    if (!session_ || event->button() != Qt::LeftButton || drag_mode_ != DragMode::MoveNote) return;
    drag_mode_ = DragMode::None;
    if (drag_preview_.start_tick != drag_original_.start_tick || drag_preview_.pitch != drag_original_.pitch) {
        session_->updateNote(selected_note_, drag_preview_, "Move Note (Score)");
    }
    update();
}

void ScoreWidget::mouseDoubleClickEvent(QMouseEvent* event) {
    if (!session_ || event->button() != Qt::LeftButton) return;
    if (event->pos().x() < kHeaderWidth || event->pos().y() < kRulerHeight) return;
    if (hitTestNote(event->pos()) >= 0) return;

    bool bass = false;
    int step = yToDiatonicStep(event->pos().y(), bass);
    uint8_t pitch = diatonicToMidi(step, 0);
    int ppqn = session_->document().ppqn > 0 ? session_->document().ppqn : 480;
    int64_t dur = std::max<int64_t>(60, (static_cast<int64_t>(ppqn) * 4) / std::max(1, note_div_));
    session_->addNote({snapTick(xToTick(event->pos().x())), dur, pitch, 100, 0});
}

void ScoreWidget::wheelEvent(QWheelEvent* event) {
    int dy = event->angleDelta().y();
    int dx = event->angleDelta().x();
    if (event->modifiers() & Qt::ControlModifier) {
        setPixelsPerBeat(pixels_per_beat_ * (dy > 0 ? 1.15 : 0.87));
    } else {
        int delta = (dx != 0) ? dx : dy;
        scroll_x_ = std::max(0, scroll_x_ - (delta / 2));
        update();
    }
}

void ScoreWidget::keyPressEvent(QKeyEvent* event) {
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
