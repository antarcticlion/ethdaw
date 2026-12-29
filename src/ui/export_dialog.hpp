#pragma once

#include "engine/mixer_engine.hpp"

#include <QDialog>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>

namespace ethdaw {

class ExportDialog : public QDialog {
    Q_OBJECT
public:
    explicit ExportDialog(MixerEngine* engine, QWidget* parent = nullptr);

private slots:
    void onBrowse();
    void onExport();

private:
    MixerEngine* engine_ = nullptr;
    QLineEdit* path_edit_ = nullptr;
    QComboBox* format_combo_ = nullptr;
    QCheckBox* downmix_chk_ = nullptr;
    QCheckBox* normalize_chk_ = nullptr;
    QCheckBox* limiter_chk_ = nullptr;
    QDoubleSpinBox* tail_spin_ = nullptr;
    QComboBox* track_combo_ = nullptr;
    QProgressBar* progress_ = nullptr;
    QLabel* status_label_ = nullptr;
    QLabel* thumb_lbl_ = nullptr;
    QPushButton* export_btn_ = nullptr;
};

} // namespace ethdaw
