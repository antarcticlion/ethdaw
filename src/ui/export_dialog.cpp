#include "ui/export_dialog.hpp"
#include "core/audio_io.hpp"
#include "ui/spectrogram_util.hpp"
#include <QPixmap>
#include <QElapsedTimer>

#include <QApplication>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QVBoxLayout>

namespace ethdaw {

ExportDialog::ExportDialog(MixerEngine* engine, QWidget* parent)
    : QDialog(parent), engine_(engine) {
    setWindowTitle("Export Audio (WAV / FLAC)");
    setFixedSize(480, 339); // splash-screen size, same format as video export

    auto* main_lay = new QVBoxLayout(this);
    auto* form = new QFormLayout();

    // Output path
    auto* path_row = new QHBoxLayout();
    path_edit_ = new QLineEdit(this);
    path_edit_->setPlaceholderText("output.wav or output.flac");
    auto* browse_btn = new QPushButton("Browse...", this);
    path_row->addWidget(path_edit_, 1);
    path_row->addWidget(browse_btn);
    form->addRow("Output File:", path_row);

    // Format
    format_combo_ = new QComboBox(this);
    format_combo_->addItem("WAV 24-bit PCM (Extensible)", static_cast<int>(AudioFileFormat::WavPcm24));
    format_combo_->addItem("WAV 16-bit PCM",              static_cast<int>(AudioFileFormat::WavPcm16));
    format_combo_->addItem("WAV 32-bit IEEE Float",       static_cast<int>(AudioFileFormat::WavFloat32));
    format_combo_->addItem("FLAC 24-bit Lossless",        static_cast<int>(AudioFileFormat::Flac24));
    format_combo_->addItem("FLAC 16-bit Lossless",        static_cast<int>(AudioFileFormat::Flac16));
    form->addRow("Format:", format_combo_);

    // Master layout info + downmix option
    QString master_info = engine_
        ? QString::fromStdString(channelLayoutToString(engine_->masterLayout()) +
                                 " (" + std::to_string(engine_->masterChannels()) + " ch, " +
                                 std::to_string(engine_->sampleRate()) + " Hz)")
        : "N/A";
    form->addRow("Master Bus:", new QLabel(master_info, this));

    downmix_chk_ = new QCheckBox("Stereo Downmix (ITU-R BS.775-3)", this);
    downmix_chk_->setEnabled(engine_ && engine_->masterChannels() > 2);
    form->addRow("", downmix_chk_);

    // Track selection: all tracks, or a single track bounce
    track_combo_ = new QComboBox(this);
    track_combo_->addItem("All Tracks", QString());
    track_combo_->addItem("選択トラックのみ (S)", QStringLiteral("__selected__"));
    if (engine_) {
        for (const auto& t : engine_->project().tracks) {
            track_combo_->addItem(QString::fromStdString(t.name),
                                  QString::fromStdString(t.id));
        }
    }
    form->addRow("Track:", track_combo_);

    tail_spin_ = new QDoubleSpinBox(this);
    tail_spin_->setRange(0.0, 30.0);
    tail_spin_->setSingleStep(0.5);
    tail_spin_->setValue(1.0);
    tail_spin_->setSuffix(" s");
    form->addRow("Release Tail:", tail_spin_);

    limiter_chk_ = new QCheckBox("Soft Safety Limiter (tanh)", this);
    limiter_chk_->setChecked(true);
    form->addRow("", limiter_chk_);

    normalize_chk_ = new QCheckBox("Peak Normalize (-0.3 dBFS)", this);
    form->addRow("", normalize_chk_);

    main_lay->addLayout(form);

    // Preview thumbnail + progress (same format as the video export dialog)
    auto* preview_row = new QHBoxLayout();
    thumb_lbl_ = new QLabel(QStringLiteral("プレビュー"), this);
    thumb_lbl_->setFixedSize(160, 120);
    thumb_lbl_->setAlignment(Qt::AlignCenter);
    thumb_lbl_->setStyleSheet("QLabel { background: #10131A; border: 1px solid #4A515E; color: #9AA4B2; }");
    preview_row->addWidget(thumb_lbl_);
    auto* side_col = new QWidget(this);
    auto* side_lay = new QVBoxLayout(side_col);
    side_lay->setContentsMargins(0, 0, 0, 0);
    status_label_ = new QLabel("Export executing...", this);
    status_label_->setStyleSheet("color: #FF4444; font-weight: bold;");
    status_label_->setVisible(false);
    side_lay->addWidget(status_label_);
    progress_ = new QProgressBar(this);
    progress_->setRange(0, 100);
    progress_->setValue(0);
    side_lay->addWidget(progress_);
    side_lay->addStretch(1);
    preview_row->addWidget(side_col, 1);
    main_lay->addLayout(preview_row);

    auto* btns = new QHBoxLayout();
    btns->addStretch(1);
    export_btn_ = new QPushButton("Export", this);
    export_btn_->setDefault(true);
    auto* cancel_btn = new QPushButton("Close", this);
    btns->addWidget(export_btn_);
    btns->addWidget(cancel_btn);
    main_lay->addLayout(btns);

    connect(browse_btn, &QPushButton::clicked, this, &ExportDialog::onBrowse);
    connect(export_btn_, &QPushButton::clicked, this, &ExportDialog::onExport);
    connect(cancel_btn, &QPushButton::clicked, this, &QDialog::reject);
}

void ExportDialog::onBrowse() {
    QString filter = "Audio Files (*.wav *.flac);;WAV (*.wav);;FLAC (*.flac)";
    QString path = QFileDialog::getSaveFileName(this, "Export Audio", path_edit_->text(), filter);
    if (!path.isEmpty()) {
        path_edit_->setText(path);
        if (path.endsWith(".flac", Qt::CaseInsensitive)) {
            format_combo_->setCurrentIndex(3); // FLAC 24-bit
        }
    }
}

void ExportDialog::onExport() {
    if (!engine_) return;
    QString path = path_edit_->text().trimmed();
    if (path.isEmpty()) {
        QMessageBox::warning(this, "Export", "Please specify an output file path.");
        return;
    }

    ExportOptions opt;
    opt.file_format = static_cast<AudioFileFormat>(format_combo_->currentData().toInt());
    opt.downmix_to_stereo = downmix_chk_->isChecked();
    opt.tail_seconds = tail_spin_->value();
    {
        const QString sel_key = track_combo_ ? track_combo_->currentData().toString() : QString();
        if (sel_key == QStringLiteral("__selected__")) {
            if (engine_) {
                for (const auto& t : engine_->project().tracks) {
                    if (t.selected) opt.only_track_ids.push_back(t.id);
                }
            }
            if (opt.only_track_ids.empty()) {
                QMessageBox::warning(this, "Export",
                                     QStringLiteral("選択トラックがありません。トラックのSボタンで対象を選んでください。"));
                return;
            }
        } else {
            opt.only_track_id = sel_key.toStdString();
        }
    }
    opt.soft_limiter = limiter_chk_->isChecked();
    opt.normalize_peak = normalize_chk_->isChecked();

    export_btn_->setEnabled(false);
    progress_->setValue(0);
    if (thumb_lbl_) {
        thumb_lbl_->setPixmap(QPixmap());
        thumb_lbl_->setText(QStringLiteral("書き出し中..."));
    }
    if (status_label_) {
        status_label_->setVisible(true);
        QApplication::processEvents(); // paint before the blocking render
    }

    QElapsedTimer progTimer;
    progTimer.start();
    Result r = engine_->exportToFile(path.toStdString(), opt, [this, &progTimer](double p) {
        // Throttle GUI pumping (per-block callbacks + processEvents each
        // time starve/heavily churn the render).
        if (progTimer.elapsed() < 100) return;
        progTimer.restart();
        progress_->setValue(static_cast<int>(p * 100.0));
        QApplication::processEvents();
    });

    if (status_label_) status_label_->setVisible(false);
    export_btn_->setEnabled(true);
    if (!r) {
        QMessageBox::critical(this, "Export Failed", QString::fromStdString(r.error));
    } else {
        progress_->setValue(100);
        AudioBuffer rb;
        if (AudioIO::readFile(path.toStdString(), rb)) {
            thumb_lbl_->setPixmap(QPixmap::fromImage(renderMonoWaveformImage(rb, 160, 120)));
        }
        QMessageBox::information(this, "Export Complete", "Exported successfully:\n" + path);
        accept();
    }
}

} // namespace ethdaw
