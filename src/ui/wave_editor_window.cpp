#include "ui/wave_editor_window.hpp"
#include "core/app_info.hpp"

#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QPushButton>
#include <QStatusBar>
#include <QToolBar>

namespace ethdaw {

WaveEditorWindow::WaveEditorWindow(WaveEditSession* session, QWidget* parent)
    : QMainWindow(parent), session_(session) {
    resize(1120, 620);

    auto* tb = addToolBar("Wave Tools");
    tb->setMovable(false);
    tb->setStyleSheet(
        "QToolBar { background: #202328; border-bottom: 1px solid #3A3F4B; spacing: 4px; padding: 4px 6px; }"
        "QPushButton, QToolButton { background: #343A44; color: #E8ECF2; border: 1px solid #4A5260; border-radius: 3px; padding: 3px 7px; font-size: 11px; }"
        "QPushButton:hover, QToolButton:hover { background: #434B58; }"
    );

    auto* play_btn = new QPushButton("Play", this);
    auto* pause_btn = new QPushButton("Pause", this);
    auto* stop_btn = new QPushButton("Stop", this);
    tb->addWidget(play_btn);
    tb->addWidget(pause_btn);
    tb->addWidget(stop_btn);
    tb->addSeparator();
    connect(play_btn, &QPushButton::clicked, this, [this]() {
        if (wave_widget_ && wave_widget_->hasSelection()) {
            emit playRangeRequested(static_cast<qint64>(wave_widget_->selectionStart()),
                                    static_cast<qint64>(wave_widget_->selectionEnd()), true);
        } else {
            emit playRequested();
        }
    });
    connect(pause_btn, &QPushButton::clicked, this, &WaveEditorWindow::pauseRequested);
    connect(stop_btn, &QPushButton::clicked, this, &WaveEditorWindow::stopRequested);

    undo_act_ = session_->undoStack()->createUndoAction(this, "Undo");
    undo_act_->setShortcut(QKeySequence::Undo);
    redo_act_ = session_->undoStack()->createRedoAction(this, "Redo");
    redo_act_->setShortcut(QKeySequence::Redo);
    tb->addAction(undo_act_);
    tb->addAction(redo_act_);
    tb->addSeparator();

    auto* trim_btn = new QPushButton("Trim", this);
    auto* del_btn  = new QPushButton("Delete", this);
    auto* sil_btn  = new QPushButton("Silence", this);
    auto* fi_btn   = new QPushButton("Fade In", this);
    auto* fo_btn   = new QPushButton("Fade Out", this);
    auto* norm_btn = new QPushButton("Norm -0.3dB", this);
    auto* gup_btn  = new QPushButton("+3 dB", this);
    auto* gdn_btn  = new QPushButton("-3 dB", this);
    auto* rev_btn  = new QPushButton("Reverse", this);
    auto* dc_btn   = new QPushButton("DC Fix", this);
    for (auto* b : {trim_btn, del_btn, sil_btn, fi_btn, fo_btn, norm_btn, gup_btn, gdn_btn, rev_btn, dc_btn}) {
        tb->addWidget(b);
    }
    tb->addSeparator();

    auto* zout_btn = new QPushButton("-", this);
    zout_btn->setFixedWidth(24);
    auto* zin_btn  = new QPushButton("+", this);
    zin_btn->setFixedWidth(24);
    auto* zfit_btn = new QPushButton("Fit", this);
    tb->addWidget(zout_btn);
    tb->addWidget(zin_btn);
    tb->addWidget(zfit_btn);

    auto* spectro_btn = new QPushButton("Spectrogram", this);
    spectro_btn->setCheckable(true);
    spectro_btn->setToolTip("スペクトログラム表示（波形表示に戻すには再クリック）");
    tb->addWidget(spectro_btn);
    tb->addSeparator();

    auto* save_btn = new QPushButton("Save WAV/FLAC", this);
    save_btn->setStyleSheet(
        "QPushButton { background: #1F7A4C; color: white; font-weight: bold; border: 1px solid #35A06B; "
        "border-radius: 3px; padding: 3px 9px; }"
        "QPushButton:hover { background: #29935E; }"
    );
    tb->addWidget(save_btn);

    auto* save_as_btn = new QPushButton("Save As...", this);
    save_as_btn->setToolTip("編集後の波形を別名で保存（元のファイルはそのまま残ります）");
    save_as_btn->setStyleSheet(
        "QPushButton { background: #343A44; color: #E8ECF2; border: 1px solid #4A515E; "
        "border-radius: 3px; padding: 3px 9px; }"
        "QPushButton:hover { background: #454D5A; }"
    );
    tb->addWidget(save_as_btn);
    connect(save_as_btn, &QPushButton::clicked, this, &WaveEditorWindow::onSaveAssetAs);

    wave_widget_ = new WaveEditorWidget(session_, this);
    setCentralWidget(wave_widget_);

    info_lbl_ = new QLabel(this);
    info_lbl_->setStyleSheet("color: #9AA4B2; font-family: monospace; font-size: 11px;");
    statusBar()->addPermanentWidget(info_lbl_);

    auto selRange = [this](size_t& s, size_t& e) {
        s = wave_widget_->selectionStart();
        e = wave_widget_->selectionEnd();
    };

    connect(trim_btn, &QPushButton::clicked, this, [=]() {
        size_t s = 0, e = 0; selRange(s, e);
        if (e > s) { session_->trim(s, e); wave_widget_->clearSelection(); wave_widget_->zoomFit(); }
    });
    connect(del_btn, &QPushButton::clicked, this, [=]() {
        size_t s = 0, e = 0; selRange(s, e);
        if (e > s) { session_->deleteRange(s, e); wave_widget_->clearSelection(); }
    });
    connect(sil_btn, &QPushButton::clicked, this, [=]() {
        size_t s = 0, e = 0; selRange(s, e); session_->silenceRange(s, e);
    });
    connect(fi_btn, &QPushButton::clicked, this, [=]() {
        size_t s = 0, e = 0; selRange(s, e); session_->fadeIn(s, e);
    });
    connect(fo_btn, &QPushButton::clicked, this, [=]() {
        size_t s = 0, e = 0; selRange(s, e); session_->fadeOut(s, e);
    });
    connect(norm_btn, &QPushButton::clicked, this, [=]() {
        size_t s = 0, e = 0; selRange(s, e); session_->normalize(s, e, -0.3f);
    });
    connect(gup_btn, &QPushButton::clicked, this, [=]() {
        size_t s = 0, e = 0; selRange(s, e); session_->applyGainDb(s, e, 3.0f);
    });
    connect(gdn_btn, &QPushButton::clicked, this, [=]() {
        size_t s = 0, e = 0; selRange(s, e); session_->applyGainDb(s, e, -3.0f);
    });
    connect(rev_btn, &QPushButton::clicked, this, [=]() {
        size_t s = 0, e = 0; selRange(s, e); session_->reverseRange(s, e);
    });
    connect(dc_btn, &QPushButton::clicked, this, [=]() {
        size_t s = 0, e = 0; selRange(s, e); session_->removeDcOffset(s, e);
    });

    connect(zout_btn, &QPushButton::clicked, wave_widget_, &WaveEditorWidget::zoomOut);
    connect(zin_btn,  &QPushButton::clicked, wave_widget_, &WaveEditorWidget::zoomIn);
    connect(zfit_btn, &QPushButton::clicked, wave_widget_, &WaveEditorWidget::zoomFit);
    connect(spectro_btn, &QPushButton::toggled, this, [this](bool on) {
        wave_widget_->setSpectrogramMode(on);
    });
    connect(save_btn, &QPushButton::clicked, this, &WaveEditorWindow::onSaveAsset);

    connect(session_, &WaveEditSession::bufferChanged, this, &WaveEditorWindow::refreshStatus);
    connect(session_, &WaveEditSession::dirtyChanged, this, &WaveEditorWindow::onDirtyChanged);
    connect(wave_widget_, &WaveEditorWidget::selectionChanged, this, &WaveEditorWindow::refreshStatus);

    refreshStatus();
    updateTitle();
}

void WaveEditorWindow::setPlayheadFrame(int64_t local_frame) {
    if (wave_widget_) wave_widget_->setPlayheadFrame(local_frame);
}

void WaveEditorWindow::onSaveAssetAs() {
    if (!session_) return;
    const QFileInfo fi(QString::fromStdString(session_->filePath()));
    const QString suffix = fi.suffix().isEmpty() ? QStringLiteral("wav") : fi.suffix();
    const QString def = fi.absolutePath() + "/" + fi.completeBaseName() +
                        QStringLiteral("_edit.") + suffix;
    const QString p = QFileDialog::getSaveFileName(
        this, QStringLiteral("Save Audio As (元のファイルは残ります)"), def,
        "Audio (*.wav *.flac)");
    if (p.isEmpty()) return;
    Result r = session_->saveToFile(p.toStdString());
    if (!r) {
        QMessageBox::critical(this, "Save Audio As Failed", QString::fromStdString(r.error));
    } else {
        statusBar()->showMessage("Saved copy: " + p, 3500);
        emit audioSaved(QString::fromStdString(session_->trackId()), session_->clipIndex(), p);
    }
}

void WaveEditorWindow::onSaveAsset() {
    std::string target = session_->filePath();
    if (target.empty()) {
        QString p = QFileDialog::getSaveFileName(this, "Save Audio Asset", "audio.wav", "Audio (*.wav *.flac)");
        if (p.isEmpty()) return;
        target = p.toStdString();
    }
    Result r = session_->saveToFile(target);
    if (!r) {
        QMessageBox::critical(this, "Save Audio Failed", QString::fromStdString(r.error));
    } else {
        statusBar()->showMessage("Saved audio asset: " + QString::fromStdString(target), 3500);
        emit audioSaved(QString::fromStdString(session_->trackId()), session_->clipIndex(), QString::fromStdString(target));
    }
}

void WaveEditorWindow::onDirtyChanged(bool) {
    updateTitle();
}

void WaveEditorWindow::refreshStatus() {
    const auto& buf = session_->buffer();
    double sr = static_cast<double>(buf.sample_rate > 0 ? buf.sample_rate : 48000);
    QString sel_str = "Sel: All";
    if (wave_widget_->hasSelection()) {
        size_t s = wave_widget_->selectionStart();
        size_t e = wave_widget_->selectionEnd();
        sel_str = QString("Sel: %1..%2 (%3s)")
                      .arg(s)
                      .arg(e)
                      .arg(static_cast<double>(e - s) / sr, 0, 'f', 3);
    }
    info_lbl_->setText(QString("%1 (%2ch) | %3 Hz | %4 frames (%5s) | Peak: %6 dBFS | %7")
                           .arg(QString::fromStdString(channelLayoutToString(buf.layout)))
                           .arg(buf.numChannels())
                           .arg(buf.sample_rate)
                           .arg(buf.numFrames())
                           .arg(buf.durationSeconds(), 0, 'f', 3)
                           .arg(linearToDb(buf.peakAll()), 0, 'f', 1)
                           .arg(sel_str));
}

void WaveEditorWindow::updateTitle() {
    QString t = QString::fromUtf8(kAppDisplayName)
                + " — Wave Editor: "
                + QString::fromStdString(session_->trackName())
                + QString(" [%1, %2ch]")
                      .arg(QString::fromStdString(channelLayoutToString(session_->buffer().layout)))
                      .arg(session_->buffer().numChannels());
    if (session_->isDirty()) t += " *";
    setWindowTitle(t);
}

} // namespace ethdaw
