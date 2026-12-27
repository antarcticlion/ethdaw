#include "ui/virtual_keyboard_widget.hpp"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QVBoxLayout>
#include <algorithm>

namespace ethdaw {
namespace {

constexpr int kWhiteSemitones[7] = {0, 2, 4, 5, 7, 9, 11};
// Black key after white key index within an octave (0=C->C#, 1=D->D#, 3=F->F#, 4=G->G#, 5=A->A#)
constexpr int kBlackAfterWhite[7] = {1, 3, -1, 6, 8, 10, -1};

} // namespace

// ======================== PianoKeyCanvas ========================

PianoKeyCanvas::PianoKeyCanvas(QWidget* parent) : QWidget(parent) {
    setFocusPolicy(Qt::StrongFocus);
    setMinimumHeight(78);
    setMaximumHeight(96);
    pressed_.fill(false);
}

void PianoKeyCanvas::setBaseOctave(int oct) {
    int clamped = std::clamp(oct, 0, 7);
    if (clamped != base_octave_) {
        releaseAllNotes();
        base_octave_ = clamped;
        update();
    }
}

void PianoKeyCanvas::setKeyPressedVisual(uint8_t pitch, bool down) {
    if (pitch < 128 && pressed_[pitch] != down) {
        pressed_[pitch] = down;
        update();
    }
}

void PianoKeyCanvas::triggerNoteOn(uint8_t pitch, uint8_t vel) {
    if (pitch >= 128) return;
    if (!pressed_[pitch]) {
        pressed_[pitch] = true;
        update();
        emit noteOn(pitch, vel);
    }
}

void PianoKeyCanvas::triggerNoteOff(uint8_t pitch) {
    if (pitch >= 128) return;
    if (pressed_[pitch]) {
        pressed_[pitch] = false;
        update();
        emit noteOff(pitch);
    }
}

void PianoKeyCanvas::releaseAllNotes() {
    for (int p = 0; p < 128; ++p) {
        if (pressed_[p]) {
            pressed_[p] = false;
            emit noteOff(static_cast<uint8_t>(p));
        }
    }
    mouse_pitch_ = -1;
    update();
}

int PianoKeyCanvas::hitTestPitch(const QPoint& pos) const {
    if (pos.x() < 0 || pos.x() >= width() || pos.y() < 0 || pos.y() >= height()) return -1;
    double kw = static_cast<double>(width()) / static_cast<double>(kNumWhiteKeys);
    int black_h = static_cast<int>(height() * 0.60);
    int base_midi = (base_octave_ + 1) * 12;

    // 1. Check black keys first (they sit on top of white keys)
    if (pos.y() <= black_h) {
        for (int i = 0; i < kNumWhiteKeys; ++i) {
            int deg = i % 7;
            int oct = i / 7;
            int semi = kBlackAfterWhite[deg];
            if (semi < 0) continue;
            int bx = static_cast<int>((i + 0.65) * kw);
            int bw = std::max(8, static_cast<int>(kw * 0.66));
            if (pos.x() >= bx && pos.x() <= bx + bw) {
                int p = base_midi + oct * 12 + semi;
                return (p >= 0 && p < 128) ? p : -1;
            }
        }
    }

    // 2. White keys
    int wi = std::clamp(static_cast<int>(pos.x() / kw), 0, kNumWhiteKeys - 1);
    int deg = wi % 7;
    int oct = wi / 7;
    int p = base_midi + oct * 12 + kWhiteSemitones[deg];
    return (p >= 0 && p < 128) ? p : -1;
}

int PianoKeyCanvas::qtKeyToPitch(int qt_key) const {
    int base_midi = (base_octave_ + 1) * 12;
    int off = -1;
    switch (qt_key) {
        case Qt::Key_A: off = 0;  break; // C
        case Qt::Key_W: off = 1;  break; // C#
        case Qt::Key_S: off = 2;  break; // D
        case Qt::Key_E: off = 3;  break; // D#
        case Qt::Key_D: off = 4;  break; // E
        case Qt::Key_F: off = 5;  break; // F
        case Qt::Key_T: off = 6;  break; // F#
        case Qt::Key_G: off = 7;  break; // G
        case Qt::Key_Y: off = 8;  break; // G#
        case Qt::Key_H: off = 9;  break; // A
        case Qt::Key_U: off = 10; break; // A#
        case Qt::Key_J: off = 11; break; // B
        case Qt::Key_K: off = 12; break; // C+1
        case Qt::Key_O: off = 13; break; // C#+1
        case Qt::Key_L: off = 14; break; // D+1
        case Qt::Key_P: off = 15; break; // D#+1
        case Qt::Key_Semicolon: off = 16; break; // E+1
        default: return -1;
    }
    int p = base_midi + off;
    return (p >= 0 && p < 128) ? p : -1;
}

void PianoKeyCanvas::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(24, 27, 32));

    double kw = static_cast<double>(width()) / static_cast<double>(kNumWhiteKeys);
    int black_h = static_cast<int>(height() * 0.60);
    int base_midi = (base_octave_ + 1) * 12;

    static const char* kPcWhiteHint[18] = {
        "A", "S", "D", "F", "G", "H", "J", "K", "L", ";", "", "", "", "", "", "", "", ""
    };

    // 1. White keys
    QFont f = font();
    f.setPointSize(8);
    p.setFont(f);

    for (int i = 0; i < kNumWhiteKeys; ++i) {
        int deg = i % 7;
        int oct = i / 7;
        int pitch = base_midi + oct * 12 + kWhiteSemitones[deg];
        bool down = (pitch >= 0 && pitch < 128) ? pressed_[pitch] : false;

        int x0 = static_cast<int>(i * kw);
        int x1 = static_cast<int>((i + 1) * kw);
        QRect r(x0, 0, std::max(1, x1 - x0 - 1), height() - 1);

        p.fillRect(r, down ? QColor(74, 168, 255) : QColor(238, 240, 244));
        p.setPen(QColor(68, 74, 84));
        p.drawRect(r);

        if (deg == 0) {
            p.setPen(down ? Qt::white : QColor(60, 68, 80));
            p.drawText(r.adjusted(2, 0, -2, -4), Qt::AlignBottom | Qt::AlignHCenter,
                       QString("C%1").arg(base_octave_ + oct));
        } else if (kPcWhiteHint[i][0] != '\0') {
            p.setPen(down ? Qt::white : QColor(125, 134, 148));
            p.drawText(r.adjusted(2, 0, -2, -4), Qt::AlignBottom | Qt::AlignHCenter, kPcWhiteHint[i]);
        }
    }

    // 2. Black keys
    for (int i = 0; i < kNumWhiteKeys; ++i) {
        int deg = i % 7;
        int oct = i / 7;
        int semi = kBlackAfterWhite[deg];
        if (semi < 0) continue;
        int pitch = base_midi + oct * 12 + semi;
        if (pitch < 0 || pitch >= 128) continue;
        bool down = pressed_[pitch];

        int bx = static_cast<int>((i + 0.65) * kw);
        int bw = std::max(8, static_cast<int>(kw * 0.66));
        QRect br(bx, 0, bw, black_h);

        p.fillRect(br, down ? QColor(46, 134, 222) : QColor(28, 31, 38));
        p.setPen(QColor(15, 17, 22));
        p.drawRect(br);
    }
}

void PianoKeyCanvas::mousePressEvent(QMouseEvent* event) {
    setFocus();
    if (event->button() == Qt::LeftButton) {
        int p = hitTestPitch(event->pos());
        if (p >= 0) {
            mouse_pitch_ = p;
            triggerNoteOn(static_cast<uint8_t>(p), velocity_);
        }
    }
}

void PianoKeyCanvas::mouseMoveEvent(QMouseEvent* event) {
    if (!(event->buttons() & Qt::LeftButton)) return;
    int p = hitTestPitch(event->pos());
    if (p != mouse_pitch_) {
        if (mouse_pitch_ >= 0) triggerNoteOff(static_cast<uint8_t>(mouse_pitch_));
        mouse_pitch_ = p;
        if (mouse_pitch_ >= 0) triggerNoteOn(static_cast<uint8_t>(mouse_pitch_), velocity_);
    }
}

void PianoKeyCanvas::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && mouse_pitch_ >= 0) {
        triggerNoteOff(static_cast<uint8_t>(mouse_pitch_));
        mouse_pitch_ = -1;
    }
}

void PianoKeyCanvas::keyPressEvent(QKeyEvent* event) {
    if (event->isAutoRepeat()) return;
    int p = qtKeyToPitch(event->key());
    if (p >= 0) {
        triggerNoteOn(static_cast<uint8_t>(p), velocity_);
        return;
    }
    QWidget::keyPressEvent(event);
}

void PianoKeyCanvas::keyReleaseEvent(QKeyEvent* event) {
    if (event->isAutoRepeat()) return;
    int p = qtKeyToPitch(event->key());
    if (p >= 0) {
        triggerNoteOff(static_cast<uint8_t>(p));
        return;
    }
    QWidget::keyReleaseEvent(event);
}

// ======================== VirtualKeyboardWidget ========================

VirtualKeyboardWidget::VirtualKeyboardWidget(QWidget* parent) : QWidget(parent) {
    setStyleSheet(
        "QWidget { background: #1D2026; color: #E2E6EE; }"
        "QPushButton { background: #343A44; color: #E8ECF2; border: 1px solid #4A5260; border-radius: 3px; padding: 2px 7px; font-size: 10px; }"
        "QPushButton:hover { background: #434B58; }"
        "QComboBox { background: #16191E; color: #E8ECF2; border: 1px solid #454C59; border-radius: 3px; padding: 2px 5px; font-size: 10px; }"
    );

    auto* vlay = new QVBoxLayout(this);
    vlay->setContentsMargins(6, 4, 6, 4);
    vlay->setSpacing(4);

    // ---- Control strip ----
    auto* ctrl = new QHBoxLayout();
    ctrl->setSpacing(6);

    auto* title = new QLabel("MIDI IN & VIRTUAL KEYBOARD", this);
    title->setStyleSheet("color: #67E6DC; font-weight: bold; font-size: 10px;");
    ctrl->addWidget(title);

    ctrl->addWidget(new QLabel("Target:", this));
    track_combo_ = new QComboBox(this);
    track_combo_->setMinimumWidth(140);
    ctrl->addWidget(track_combo_);

    auto* oct_dn = new QPushButton("Oct -", this);
    oct_label_ = new QLabel("C3", this);
    oct_label_->setStyleSheet("font-family: monospace; font-weight: bold; color: #F5B041;");
    oct_label_->setFixedWidth(24);
    oct_label_->setAlignment(Qt::AlignCenter);
    auto* oct_up = new QPushButton("Oct +", this);
    ctrl->addWidget(oct_dn);
    ctrl->addWidget(oct_label_);
    ctrl->addWidget(oct_up);

    ctrl->addWidget(new QLabel("Vel:", this));
    vel_slider_ = new QSlider(Qt::Horizontal, this);
    vel_slider_->setRange(1, 127);
    vel_slider_->setValue(105);
    vel_slider_->setFixedWidth(68);
    vel_label_ = new QLabel("105", this);
    vel_label_->setFixedWidth(26);
    vel_label_->setStyleSheet("font-family: monospace; font-size: 10px;");
    ctrl->addWidget(vel_slider_);
    ctrl->addWidget(vel_label_);

    ctrl->addSpacing(8);
    ctrl->addWidget(new QLabel("HW MIDI:", this));
    midi_port_combo_ = new QComboBox(this);
    midi_port_combo_->setMinimumWidth(170);
    ctrl->addWidget(midi_port_combo_);

    auto* refresh_btn = new QPushButton("Scan", this);
    connect_btn_ = new QPushButton("Connect", this);
    auto* panic_btn = new QPushButton("Panic", this);
    ctrl->addWidget(refresh_btn);
    ctrl->addWidget(connect_btn_);
    ctrl->addWidget(panic_btn);

    status_label_ = new QLabel("PC Keys: A-K / W-P", this);
    status_label_->setStyleSheet("color: #9AA4B2; font-size: 10px;");
    ctrl->addWidget(status_label_, 1);

    vlay->addLayout(ctrl);

    canvas_ = new PianoKeyCanvas(this);
    vlay->addWidget(canvas_);

    // Wire signals
    connect(oct_dn, &QPushButton::clicked, this, [this]() {
        canvas_->setBaseOctave(canvas_->baseOctave() - 1);
        oct_label_->setText(QString("C%1").arg(canvas_->baseOctave()));
    });
    connect(oct_up, &QPushButton::clicked, this, [this]() {
        canvas_->setBaseOctave(canvas_->baseOctave() + 1);
        oct_label_->setText(QString("C%1").arg(canvas_->baseOctave()));
    });
    connect(vel_slider_, &QSlider::valueChanged, this, [this](int v) {
        canvas_->setVelocity(static_cast<uint8_t>(v));
        vel_label_->setText(QString::number(v));
    });
    connect(track_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (idx >= 0) emit targetTrackChanged(track_combo_->itemData(idx).toString());
    });
    connect(refresh_btn, &QPushButton::clicked, this, &VirtualKeyboardWidget::midiPortsRefreshRequested);
    connect(connect_btn_, &QPushButton::clicked, this, [this]() {
        if (port_connected_) {
            emit midiPortDisconnectRequested();
        } else {
            QString pid = selectedMidiPortId();
            if (!pid.isEmpty()) emit midiPortConnectRequested(pid);
        }
    });
    connect(panic_btn, &QPushButton::clicked, this, [this]() {
        canvas_->releaseAllNotes();
    });

    connect(canvas_, &PianoKeyCanvas::noteOn, this, [this](uint8_t pitch, uint8_t vel) {
        MidiEvent ev;
        ev.kind = MidiEventKind::NoteOn;
        ev.data1 = pitch;
        ev.data2 = vel;
        emit liveMidiEvent(selectedTrackId(), ev);
    });
    connect(canvas_, &PianoKeyCanvas::noteOff, this, [this](uint8_t pitch) {
        MidiEvent ev;
        ev.kind = MidiEventKind::NoteOff;
        ev.data1 = pitch;
        ev.data2 = 0;
        emit liveMidiEvent(selectedTrackId(), ev);
    });
}

void VirtualKeyboardWidget::setMidiTracks(const std::vector<Track>& tracks, const std::string& active_track_id) {
    track_combo_->blockSignals(true);
    track_combo_->clear();
    int sel = 0;
    int idx = 0;
    for (const auto& t : tracks) {
        if (t.kind != TrackKind::Midi) continue;
        track_combo_->addItem(QString::fromStdString(t.name) + QString(" (CH%1)").arg(t.midi_channel),
                              QString::fromStdString(t.id));
        if (t.id == active_track_id) sel = idx;
        ++idx;
    }
    if (track_combo_->count() == 0) {
        track_combo_->addItem("(No MIDI Track)", "");
    } else {
        track_combo_->setCurrentIndex(sel);
    }
    track_combo_->blockSignals(false);
}

void VirtualKeyboardWidget::setMidiPorts(const std::vector<MidiInputPortInfo>& ports,
                                         const std::string& active_port_id) {
    midi_port_combo_->blockSignals(true);
    midi_port_combo_->clear();
    int sel = 0;
    for (size_t i = 0; i < ports.size(); ++i) {
        midi_port_combo_->addItem(QString::fromStdString(ports[i].name),
                                  QString::fromStdString(ports[i].id));
        if (ports[i].id == active_port_id) sel = static_cast<int>(i);
    }
    if (ports.empty()) {
        midi_port_combo_->addItem("(No HW MIDI Port)", "");
        connect_btn_->setEnabled(false);
        port_connected_ = false;
        connect_btn_->setText("Connect");
    } else {
        midi_port_combo_->setCurrentIndex(sel);
        connect_btn_->setEnabled(true);
        port_connected_ = !active_port_id.empty();
        connect_btn_->setText(port_connected_ ? "Disconnect" : "Connect");
    }
    midi_port_combo_->blockSignals(false);
}

void VirtualKeyboardWidget::setMidiStatusText(const QString& text) {
    if (status_label_) status_label_->setText(text);
}

QString VirtualKeyboardWidget::selectedTrackId() const {
    return track_combo_->currentData().toString();
}

QString VirtualKeyboardWidget::selectedMidiPortId() const {
    return midi_port_combo_->currentData().toString();
}

void VirtualKeyboardWidget::mirrorExternalMidi(const MidiEvent& ev) {
    if (ev.kind == MidiEventKind::NoteOn && ev.data2 > 0) {
        canvas_->setKeyPressedVisual(ev.data1, true);
    } else if (ev.kind == MidiEventKind::NoteOff ||
               (ev.kind == MidiEventKind::NoteOn && ev.data2 == 0)) {
        canvas_->setKeyPressedVisual(ev.data1, false);
    }
}

} // namespace ethdaw
