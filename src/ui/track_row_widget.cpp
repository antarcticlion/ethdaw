#include "ui/track_row_widget.hpp"

#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QEvent>
#include <QMouseEvent>
#include <QSignalBlocker>
#include <QFileInfo>
#include <QMenu>
#include <QContextMenuEvent>
#include <QFrame>
#include <cmath>

namespace ethdaw {

TrackRowWidget::TrackRowWidget(const Track& track,
                               const std::vector<InstrumentSlot>& instruments,
                               QWidget* parent)
    : QWidget(parent), track_id_(track.id), instruments_(instruments),
      primary_inst_id_(track.instrument_id) {
    setFixedHeight(kRowHeight);
    setStyleSheet(
        "QWidget { background: #262A30; color: #E2E6EE; }"
        "QPushButton { background: #363C46; border: 1px solid #4A515E; border-radius: 3px; padding: 2px 6px; font-size: 10px; }"
        "QPushButton:hover { background: #454D5A; }"
        "QComboBox, QSpinBox { background: #1E2126; border: 1px solid #454C59; border-radius: 3px; padding: 1px 4px; font-size: 10px; }"
    );

    auto* outer = new QHBoxLayout(this);
    outer->setContentsMargins(0, 0, 4, 1);
    outer->setSpacing(6);

    // Color accent bar (drag vertically to reorder tracks)
    color_bar_ = new QFrame(this);
    color_bar_->setFixedWidth(9);
    color_bar_->setCursor(Qt::SizeVerCursor);
    color_bar_->setToolTip("ドラッグでトラックを並べ替え");
    color_bar_->installEventFilter(this);
    QString accent = (track.kind == TrackKind::Midi) ? "#4A90E2" : "#2ECC71";
    if (!track.color_hex.empty()) accent = QString::fromStdString(track.color_hex);
    color_bar_->setStyleSheet("background: " + accent + ";");
    outer->addWidget(color_bar_);

    auto* body = new QVBoxLayout();
    body->setContentsMargins(2, 4, 2, 4);
    body->setSpacing(3);

    // ---- Row 1: Badge + Track Name + M / S / Delete ----
    auto* r1 = new QHBoxLayout();
    r1->setSpacing(4);

    badge_ = new QLabel(this);
    if (track.kind == TrackKind::Midi) {
        badge_->setText("MIDI");
        badge_->setStyleSheet("background: #2C5E9E; color: white; font-weight: bold; font-size: 9px; padding: 1px 4px; border-radius: 2px;");
    } else {
        badge_->setText(QString::fromStdString("WAV " + channelLayoutToString(track.channel_layout)));
        badge_->setStyleSheet("background: #1F7A4C; color: white; font-weight: bold; font-size: 9px; padding: 1px 4px; border-radius: 2px;");
    }
    badge_->setToolTip(QStringLiteral("ダブルクリックでトラック行を折り畳み / 展開"));
    badge_->installEventFilter(this);
    r1->addWidget(badge_);

    if (track.kind == TrackKind::Midi) {
        ch_label_ = new QLabel(QString("CH%1").arg(static_cast<int>(track.midi_channel)), this);
        ch_label_->setStyleSheet("color: #7FD4C1; font-size: 10px; font-weight: bold;");
        ch_label_->setVisible(false); // shown only while collapsed
        r1->addWidget(ch_label_);
    }

    auto* name_lbl = new QLabel(QString::fromStdString(track.name), this);
    name_lbl->setStyleSheet("font-weight: bold; font-size: 11px;");
    name_lbl->setMinimumWidth(56);
    r1->addWidget(name_lbl, 1);

    if (track.kind == TrackKind::Midi) {
        bank_patch_label_ = new QLabel(this);
        bank_patch_label_->setMinimumWidth(0);
        bank_patch_label_->setStyleSheet("color: #7FD4C1; font-size: 10px;");
        bank_patch_label_->setToolTip("選択中のバンク / パッチ");
        r1->addWidget(bank_patch_label_);
    }

    mute_btn_ = new QPushButton("M", this);
    mute_btn_->setCheckable(true);
    mute_btn_->setChecked(track.mute);
    mute_btn_->setFixedSize(22, 20);
    mute_btn_->setStyleSheet(
        "QPushButton { background: #363C46; font-weight: bold; }"
        "QPushButton:checked { background: #D9534F; color: white; }"
    );
    r1->addWidget(mute_btn_);

    select_btn_ = new QPushButton("S", this);
    select_btn_->setCheckable(true);
    select_btn_->setChecked(track.selected);
    select_btn_->setToolTip("Select（書き出し・フリーズ対象。選択中は再生もこのトラックのみ。Ctrl/Shift+クリックでこのトラックだけ選択）");
    select_btn_->installEventFilter(this);
    select_btn_->setFixedSize(22, 20);
    select_btn_->setStyleSheet(
        "QPushButton { background: #363C46; font-weight: bold; }"
        "QPushButton:checked { background: #F0AD4E; color: #111; }"
    );
    r1->addWidget(select_btn_);

    single_btn_ = new QPushButton(QStringLiteral("\u25B61"), this);
    single_btn_->setCheckable(true);
    single_btn_->setToolTip("このトラックだけ選択して再生（単体再生）");
    single_btn_->setFixedSize(28, 20);
    single_btn_->setStyleSheet(
        "QPushButton { background: #363C46; font-weight: bold; }"
        "QPushButton:checked { background: #3FA46A; color: white; }"
    );
    connect(single_btn_, &QPushButton::clicked, this, [this]() {
        emit exclusiveSelectRequested(QString::fromStdString(track_id_));
    });
    r1->addWidget(single_btn_);

    del_btn_ = new QPushButton("x", this);
    del_btn_->setFixedSize(20, 20);
    del_btn_->setToolTip("Remove track");
    r1->addWidget(del_btn_);

    body->addLayout(r1);

    // ---- Row 2: Track-specific mapping (MIDI CH + Instrument / Audio File + Editor hook) ----
    r2_layout_ = new QHBoxLayout();
    auto* r2 = r2_layout_;
    r2->setSpacing(4);

    if (track.kind == TrackKind::Midi) {
        auto* ch_spin = new QSpinBox(this);
        ch_spin->setPrefix("CH");
        ch_spin->setRange(1, 16);
        ch_spin->setValue(track.midi_channel);
        ch_spin->setFixedWidth(50);
        r2->addWidget(ch_spin);

        auto* inst_combo = new QComboBox(this);
        int sel_idx = 0;
        for (size_t i = 0; i < instruments.size(); ++i) {
            QString label = QString::fromStdString(instruments[i].name);
            if (instruments[i].type == InstrumentType::Vst3) label = "[VST3] " + label;
            inst_combo->addItem(label, QString::fromStdString(instruments[i].id));
            if (instruments[i].id == track.instrument_id) sel_idx = static_cast<int>(i);
        }
        inst_combo->setCurrentIndex(sel_idx);
        inst_combo->setMinimumWidth(40);
        r2->addWidget(inst_combo, 1);

        auto* add_inst_btn = new QPushButton("+", this);
        add_inst_btn->setToolTip("楽器を追加（同じMIDIチャンネルにレイヤー）");
        add_inst_btn->setFixedWidth(20);
        r2->addWidget(add_inst_btn);

        auto* vst_btn = new QPushButton("VST", this);
        vst_btn->setToolTip("Open Instrument Parameters / .vststate");
        vst_btn->setFixedWidth(32);
        r2->addWidget(vst_btn);

        auto* ed_btn = new QPushButton("Edit", this);
        ed_btn->setToolTip("Open MIDI 3-View Editor (Piano Roll / Score / Event List)");
        ed_btn->setFixedWidth(32);
        r2->addWidget(ed_btn);

        fx_btn_ = new QPushButton("FX", this);
        fx_btn_->setToolTip("FXチェーン編集（インサートエフェクト）");
        fx_btn_->setFixedWidth(42);
        fx_btn_->setText(track.fx_slots.empty()
                             ? QString("FX")
                             : QString("FX(%1)").arg(static_cast<int>(track.fx_slots.size())));
        r2->addWidget(fx_btn_);
        connect(fx_btn_, &QPushButton::clicked, this, [this]() {
            emit openFxChainRequested(QString::fromStdString(track_id_));
        });
        auto* frz_btn = new QPushButton("FRZ", this);
        frz_btn->setToolTip("このトラックだけ書き出し（フリーズ）→ 下にミュートしたWAVEトラックを挿入");
        frz_btn->setFixedWidth(36);
        r2->addWidget(frz_btn);
        connect(frz_btn, &QPushButton::clicked, this, [this]() {
            emit freezeTrackRequested(QString::fromStdString(track_id_));
        });

        connect(add_inst_btn, &QPushButton::clicked, this, [this]() {
            addExtraInstrumentRow(QString());
            emitExtraInstrumentsChanged();
        });

        connect(vst_btn, &QPushButton::clicked, this, [this]() {
            emit openInstrumentRequested(QString::fromStdString(track_id_));
        });

        connect(ch_spin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int ch) {
            emit midiChannelChanged(QString::fromStdString(track_id_), ch);
        });
        connect(inst_combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this, inst_combo](int idx) {
            if (idx >= 0) {
                emit instrumentChanged(QString::fromStdString(track_id_), inst_combo->itemData(idx).toString());
            }
        });
        connect(ed_btn, &QPushButton::clicked, this, [this]() {
            emit openEditorRequested(QString::fromStdString(track_id_), "midi");
        });
    } else {
        const AudioClip* pc = track.primaryClip();
        QFileInfo fi(pc ? QString::fromStdString(pc->file) : QString());
        QString lbl = fi.fileName().isEmpty() ? QStringLiteral("(no file)") : fi.fileName();
        if (track.clips.size() > 1) lbl += QString(" (+%1 clips)").arg(track.clips.size());
        auto* file_lbl = new QLabel(lbl, this);
        file_lbl->setStyleSheet("color: #AEB6C4; font-size: 10px;");
        file_lbl->setToolTip(pc ? QString::fromStdString(pc->file) : QString());
        r2->addWidget(file_lbl, 1);

        fx_btn_ = new QPushButton("FX", this);
        fx_btn_->setToolTip("FXチェーン編集（インサートエフェクト）");
        fx_btn_->setFixedWidth(42);
        fx_btn_->setText(track.fx_slots.empty()
                             ? QString("FX")
                             : QString("FX(%1)").arg(static_cast<int>(track.fx_slots.size())));
        r2->addWidget(fx_btn_);
        connect(fx_btn_, &QPushButton::clicked, this, [this]() {
            emit openFxChainRequested(QString::fromStdString(track_id_));
        });

        auto* ed_btn = new QPushButton("Wave", this);
        ed_btn->setToolTip("Open Wave Editor (Step 5)");
        ed_btn->setFixedWidth(40);
        r2->addWidget(ed_btn);

        connect(ed_btn, &QPushButton::clicked, this, [this]() {
            emit openEditorRequested(QString::fromStdString(track_id_), "wave");
        });
    }
    body->addLayout(r2);

    if (track.kind == TrackKind::Midi) {
        extra_host_ = new QWidget(this);
        auto* extra_host = extra_host_;
        extra_layout_ = new QVBoxLayout(extra_host);
        extra_layout_->setContentsMargins(0, 0, 0, 0);
        extra_layout_->setSpacing(3);
        body->addWidget(extra_host);
        for (const auto& eid : track.instrument_ids_extra) {
            addExtraInstrumentRow(QString::fromStdString(eid));
        }
        refreshExtraHeight();
    }

    // ---- Row 3: Volume slider + Pan X/Y + Live Peak Meter ----
    r3_layout_ = new QHBoxLayout();
    auto* r3 = r3_layout_;
    r3->setSpacing(4);

    vol_slider_ = new QSlider(Qt::Horizontal, this);
    vol_slider_->setRange(-600, 60); // -60.0 .. +6.0 dB (x10)
    vol_slider_->setValue(static_cast<int>(std::round(track.volume_db * 10.0f)));
    vol_slider_->setFixedWidth(74);
    r3->addWidget(vol_slider_);

    vol_label_ = new QLabel(QString::number(track.volume_db, 'f', 1) + "dB", this);
    vol_label_->setFixedWidth(40);
    vol_label_->setStyleSheet("font-size: 9px; color: #BCC4D0;");
    r3->addWidget(vol_label_);

    pan_x_slider_ = new QSlider(Qt::Horizontal, this);
    pan_x_slider_->setRange(-100, 100);
    pan_x_slider_->setValue(static_cast<int>(std::round(track.pan_x * 100.0f)));
    pan_x_slider_->setFixedWidth(44);
    pan_x_slider_->setToolTip("Pan L/R");
    r3->addWidget(pan_x_slider_);

    pan_y_slider_ = new QSlider(Qt::Horizontal, this);
    pan_y_slider_->setRange(-100, 100);
    pan_y_slider_->setValue(static_cast<int>(std::round(track.pan_y * 100.0f)));
    pan_y_slider_->setFixedWidth(36);
    pan_y_slider_->setToolTip("Surround Pan Rear/Front");
    r3->addWidget(pan_y_slider_);

    meter_ = new MeterWidget(MeterWidget::Orientation::Horizontal, this);
    meter_->setChannels(1, {""});
    meter_->setFixedHeight(12);
    r3->addWidget(meter_, 1);

    body->addLayout(r3);
    outer->addLayout(body, 1);

    // Connections
    connect(vol_slider_, &QSlider::valueChanged, this, [this](int val) {
        float db = static_cast<float>(val) * 0.1f;
        vol_label_->setText(QString::number(db, 'f', 1) + "dB");
        emit volumeChanged(QString::fromStdString(track_id_), db);
    });
    auto emitPan = [this]() {
        emit panChanged(QString::fromStdString(track_id_),
                        static_cast<float>(pan_x_slider_->value()) / 100.0f,
                        static_cast<float>(pan_y_slider_->value()) / 100.0f);
    };
    connect(pan_x_slider_, &QSlider::valueChanged, this, emitPan);
    connect(pan_y_slider_, &QSlider::valueChanged, this, emitPan);
    connect(mute_btn_, &QPushButton::toggled, this, [this](bool on) {
        emit muteToggled(QString::fromStdString(track_id_), on);
    });
    connect(select_btn_, &QPushButton::toggled, this, [this](bool on) {
        emit selectToggled(QString::fromStdString(track_id_), on);
    });
    connect(del_btn_, &QPushButton::clicked, this, [this]() {
        emit removeTrackRequested(QString::fromStdString(track_id_));
    });

    if (track.collapsed) setCollapsed(true);
}

void TrackRowWidget::setCollapsed(bool on) {
    collapsed_ = on;
    auto set_layout_visible = [](QLayout* lay, bool vis) {
        if (!lay) return;
        for (int i = 0; i < lay->count(); ++i) {
            if (QWidget* w = lay->itemAt(i)->widget()) w->setVisible(vis);
        }
    };
    const bool vis = !on;
    if (bank_patch_label_) bank_patch_label_->setVisible(vis);
    if (mute_btn_) mute_btn_->setVisible(vis);
    if (select_btn_) select_btn_->setVisible(vis);
    if (single_btn_) single_btn_->setVisible(vis);
    if (del_btn_) del_btn_->setVisible(vis);
    set_layout_visible(r2_layout_, vis);
    set_layout_visible(r3_layout_, vis);
    if (extra_host_) extra_host_->setVisible(vis);
    if (ch_label_) ch_label_->setVisible(on);
    if (on) {
        setFixedHeight(kCollapsedRowHeight);
    } else {
        refreshExtraHeight();
    }
}

void TrackRowWidget::setSelectChecked(bool on) {
    if (!select_btn_) return;
    const QSignalBlocker blocker(select_btn_);
    select_btn_->setChecked(on);
}

void TrackRowWidget::setSingleChecked(bool on) {
    if (!single_btn_) return;
    const QSignalBlocker blocker(single_btn_);
    single_btn_->setChecked(on);
}

void TrackRowWidget::setBankPatchText(const QString& text) {
    if (!bank_patch_label_ || text == bank_patch_cache_) return;
    bank_patch_cache_ = text;
    bank_patch_label_->setText(text);
}

void TrackRowWidget::setMuteChecked(bool on) {
    if (!mute_btn_) return;
    const QSignalBlocker blocker(mute_btn_);
    mute_btn_->setChecked(on);
}

void TrackRowWidget::setFxCount(int n) {
    if (fx_btn_) fx_btn_->setText(n > 0 ? QString("FX(%1)").arg(n) : QString("FX"));
}

void TrackRowWidget::refreshExtraHeight() {
    if (collapsed_) {
        setFixedHeight(kCollapsedRowHeight);
    } else {
        setFixedHeight(kRowHeight + static_cast<int>(extra_combos_.size()) * 26);
    }
}

void TrackRowWidget::emitExtraInstrumentsChanged() {
    QStringList ids;
    for (QComboBox* c : extra_combos_) {
        if (c && c->currentIndex() >= 0) ids << c->itemData(c->currentIndex()).toString();
    }
    emit extraInstrumentsChanged(QString::fromStdString(track_id_), ids);
}

void TrackRowWidget::addExtraInstrumentRow(const QString& selected_id) {
    if (!extra_layout_) return;
    auto* row_w = new QWidget(this);
    auto* hl = new QHBoxLayout(row_w);
    hl->setContentsMargins(0, 0, 0, 0);
    hl->setSpacing(4);
    hl->addSpacing(58); // align under the primary instrument combo

    auto* combo = new QComboBox(row_w);
    for (const auto& inst : instruments_) {
        QString label = QString::fromStdString(inst.name);
        if (inst.type == InstrumentType::Vst3) label = "[VST3] " + label;
        combo->addItem(label, QString::fromStdString(inst.id));
    }
    int sel = -1;
    if (!selected_id.isEmpty()) {
        sel = combo->findData(selected_id);
    }
    if (sel < 0) {
        // Default: first instrument that is neither primary nor already added
        for (int i = 0; i < combo->count(); ++i) {
            const QString id = combo->itemData(i).toString();
            if (id.toStdString() == primary_inst_id_) continue;
            bool used = false;
            for (QComboBox* c : extra_combos_) {
                if (c && c->currentIndex() >= 0 && c->itemData(c->currentIndex()).toString() == id) used = true;
            }
            if (!used) { sel = i; break; }
        }
        if (sel < 0) sel = 0;
    }
    if (combo->count() > 0) combo->setCurrentIndex(sel);
    hl->addWidget(combo, 1);

    auto* ep_btn = new QPushButton("EP", row_w);
    ep_btn->setFixedSize(28, 20);
    ep_btn->setToolTip("この楽器のパネルを開く");
    ep_btn->setStyleSheet(
        "QPushButton { background: #232A33; color: #C7D0DC; border: 1px solid #3A4552; "
        "border-radius: 3px; font-size: 10px; }"
        "QPushButton:hover { background: #2E3A47; }");
    connect(ep_btn, &QPushButton::clicked, this, [this, combo]() {
        if (combo->currentIndex() >= 0) {
            emit openInstrumentByIdRequested(combo->itemData(combo->currentIndex()).toString());
        }
    });
    hl->addWidget(ep_btn);

    auto* rm_btn = new QPushButton("x", row_w);
    rm_btn->setFixedSize(20, 20);
    rm_btn->setToolTip("この楽器を外す");
    hl->addWidget(rm_btn);

    extra_layout_->addWidget(row_w);
    extra_combos_.push_back(combo);
    refreshExtraHeight();

    connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int) { emitExtraInstrumentsChanged(); });
    connect(rm_btn, &QPushButton::clicked, this, [this, combo, row_w]() {
        extra_combos_.erase(std::remove(extra_combos_.begin(), extra_combos_.end(), combo),
                            extra_combos_.end());
        row_w->deleteLater();
        refreshExtraHeight();
        emitExtraInstrumentsChanged();
    });
}

bool TrackRowWidget::eventFilter(QObject* watched, QEvent* event) {
    if (watched == badge_ && event->type() == QEvent::MouseButtonDblClick) {
        setCollapsed(!collapsed_);
        emit collapsedToggled(QString::fromStdString(track_id_), collapsed_);
        return true;
    }
    if (watched == color_bar_) {
        auto* me = static_cast<QMouseEvent*>(event);
        auto globalY = [&me]() {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            return static_cast<int>(me->globalPosition().y());
#else
            return me->globalPos().y();
#endif
        };
        if (event->type() == QEvent::MouseButtonPress && me->button() == Qt::LeftButton) {
            drag_press_global_y_ = globalY();
            return true;
        }
        if (event->type() == QEvent::MouseButtonRelease && drag_press_global_y_ >= 0) {
            const int dy = globalY() - drag_press_global_y_;
            drag_press_global_y_ = -1;
            const int h = qMax(10, height());
            const int rows = static_cast<int>(std::round(static_cast<double>(dy) / static_cast<double>(h)));
            if (rows != 0) {
                emit trackReorderRequested(QString::fromStdString(track_id_), rows);
            }
            return true;
        }
        if (event->type() == QEvent::MouseMove || event->type() == QEvent::MouseButtonPress) {
            return true; // swallow while dragging the color bar
        }
    }
    if (watched == select_btn_ && event->type() == QEvent::MouseButtonPress) {
        auto* me = static_cast<QMouseEvent*>(event);
        if (me->button() == Qt::LeftButton &&
            (me->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier))) {
            emit exclusiveSelectRequested(QString::fromStdString(track_id_));
            return true; // swallow: exclusive select replaces the normal toggle
        }
    }
    return QWidget::eventFilter(watched, event);
}

void TrackRowWidget::contextMenuEvent(QContextMenuEvent* event) {
    QMenu menu(this);
    QAction* dup = menu.addAction(QStringLiteral("トラックを複製"));
    QAction* chosen = menu.exec(event->globalPos());
    if (chosen == dup) {
        emit duplicateTrackRequested(QString::fromStdString(track_id_));
    }
    event->accept();
}

} // namespace ethdaw
