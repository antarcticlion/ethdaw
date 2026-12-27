#include "ui/vst3_param_dialog.hpp"
#include "core/app_info.hpp"

#include <QFileDialog>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace ethdaw {

Vst3ParamDialog::Vst3ParamDialog(MixerEngine* engine,
                                 const InstrumentSlot& slot,
                                 const std::string& resolved_state_path,
                                 QWidget* parent)
    : QDialog(parent),
      engine_(engine),
      slot_(slot),
      resolved_state_path_(resolved_state_path) {
    bool is_live_vst3 = (engine_ && engine_->isInstrumentVst3(slot_.id));
    setWindowTitle(QString::fromUtf8(kAppDisplayName) + " — Instrument: " + QString::fromStdString(slot_.name));
    resize(560, 400);
    setStyleSheet(
        "QDialog { background: #22262C; color: #E2E6EE; }"
        "QPushButton { background: #343A44; color: #E8ECF2; border: 1px solid #4A5260; border-radius: 3px; padding: 4px 10px; font-size: 11px; }"
        "QPushButton:hover { background: #434B58; }"
    );

    auto* main_lay = new QVBoxLayout(this);
    main_lay->setContentsMargins(10, 10, 10, 10);
    main_lay->setSpacing(8);

    // ---- Header Metadata Card ----
    auto* hdr = new QFrame(this);
    hdr->setStyleSheet("QFrame { background: #1B1E24; border: 1px solid #3A404D; border-radius: 4px; padding: 6px; }");
    auto* hlay = new QVBoxLayout(hdr);
    hlay->setContentsMargins(8, 6, 8, 6);
    hlay->setSpacing(3);

    auto* title_row = new QHBoxLayout();
    auto* badge = new QLabel(is_live_vst3 ? "VST3 ACTIVE" : (slot_.type == InstrumentType::Vst3 ? "VST3 FALLBACK" : "BUILTIN"), hdr);
    badge->setStyleSheet(is_live_vst3
        ? "background: #2C5E9E; color: white; font-weight: bold; font-size: 10px; padding: 2px 6px; border-radius: 3px;"
        : "background: #6C5CE7; color: white; font-weight: bold; font-size: 10px; padding: 2px 6px; border-radius: 3px;");
    title_row->addWidget(badge);

    auto* name_lbl = new QLabel(QString::fromStdString(engine_ ? engine_->instrumentDisplayName(slot_.id) : slot_.name), hdr);
    name_lbl->setStyleSheet("font-weight: bold; font-size: 13px; color: #F0F4FA;");
    title_row->addWidget(name_lbl, 1);
    hlay->addLayout(title_row);

    if (slot_.type == InstrumentType::Vst3) {
        auto* path_lbl = new QLabel("Bundle: " + QString::fromStdString(slot_.plugin_path), hdr);
        path_lbl->setStyleSheet("color: #98A2B3; font-family: monospace; font-size: 10px;");
        hlay->addWidget(path_lbl);

        auto* cid_lbl = new QLabel("CID: " + QString::fromStdString(slot_.class_id) +
                                   "  |  State: " + QString::fromStdString(slot_.state_file.empty() ? "(none)" : slot_.state_file), hdr);
        cid_lbl->setStyleSheet("color: #8892A4; font-family: monospace; font-size: 10px;");
        hlay->addWidget(cid_lbl);
    }
    main_lay->addWidget(hdr);

    // ---- Scrollable Parameter List ----
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setStyleSheet("QScrollArea { background: #1B1E24; border: 1px solid #3A404D; border-radius: 4px; }");

    auto* container = new QWidget();
    auto* grid = new QGridLayout(container);
    grid->setContentsMargins(10, 10, 10, 10);
    grid->setHorizontalSpacing(10);
    grid->setVerticalSpacing(8);

    std::vector<InstrumentParamInfo> params = engine_ ? engine_->getInstrumentParameters(slot_.id) : std::vector<InstrumentParamInfo>{};
    int row_idx = 0;
    for (const auto& pi : params) {
        if (pi.is_hidden) continue;

        auto* lbl = new QLabel(QString::fromStdString(pi.title), container);
        lbl->setMinimumWidth(160);
        lbl->setStyleSheet("font-size: 11px; color: #DCE2EC;");

        auto* slider = new QSlider(Qt::Horizontal, container);
        int max_steps = (pi.step_count > 0 && pi.step_count <= 1000) ? pi.step_count : 1000;
        slider->setRange(0, max_steps);
        slider->setEnabled(!pi.read_only);

        auto* val_lbl = new QLabel(container);
        val_lbl->setMinimumWidth(86);
        val_lbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        val_lbl->setStyleSheet("font-family: monospace; font-size: 11px; color: #67E6DC;");

        ParamRow pr;
        pr.param_id = pi.id;
        pr.step_count = max_steps;
        pr.default_norm = pi.default_normalized;
        pr.slider = slider;
        pr.value_label = val_lbl;
        setRowSliderNormalized(pr, pi.current_normalized);
        rows_.push_back(pr);

        grid->addWidget(lbl, row_idx, 0);
        grid->addWidget(slider, row_idx, 1);
        grid->addWidget(val_lbl, row_idx, 2);
        ++row_idx;

        uint32_t pid = pi.id;
        connect(slider, &QSlider::valueChanged, this, [this, pid, max_steps, val_lbl](int v) {
            if (!engine_) return;
            double norm = static_cast<double>(v) / static_cast<double>(std::max(1, max_steps));
            engine_->setInstrumentParameter(slot_.id, pid, norm);
            val_lbl->setText(QString::fromStdString(engine_->formatInstrumentParameter(slot_.id, pid, norm)));
        });
    }

    if (row_idx == 0) {
        auto* empty_lbl = new QLabel(
            is_live_vst3
                ? "This VST3 plugin exposes no editable parameters."
                : "BuiltinSynth preset slot.\nUse the 'VST3' menu to scan or load a .vst3 instrument plugin and assign it to a MIDI track.",
            container);
        empty_lbl->setAlignment(Qt::AlignCenter);
        empty_lbl->setWordWrap(true);
        empty_lbl->setStyleSheet("color: #98A2B3; padding: 24px;");
        grid->addWidget(empty_lbl, 0, 0, 1, 3);
    } else {
        grid->setRowStretch(row_idx, 1);
    }

    scroll->setWidget(container);
    main_lay->addWidget(scroll, 1);

    // ---- Footer Buttons ----
    status_label_ = new QLabel(QString("Parameters: %1").arg(rows_.size()), this);
    status_label_->setStyleSheet("color: #98A2B3; font-size: 10px;");
    main_lay->addWidget(status_label_);

    auto* btns = new QHBoxLayout();
    auto* reset_btn = new QPushButton("Reset Defaults", this);
    auto* load_btn  = new QPushButton("Load .vststate...", this);
    auto* save_btn  = new QPushButton("Save .vststate", this);
    auto* close_btn = new QPushButton("Close", this);

    reset_btn->setEnabled(!rows_.empty());
    load_btn->setEnabled(is_live_vst3);
    save_btn->setEnabled(is_live_vst3);
    save_btn->setStyleSheet(
        "QPushButton { background: #2C5E9E; color: white; font-weight: bold; border: 1px solid #4A82C8; padding: 4px 10px; }"
        "QPushButton:hover { background: #3A72B8; }"
        "QPushButton:disabled { background: #2E333C; color: #666E7C; border-color: #3A404B; }"
    );

    btns->addWidget(reset_btn);
    btns->addWidget(load_btn);
    btns->addWidget(save_btn);
    btns->addStretch(1);
    btns->addWidget(close_btn);
    main_lay->addLayout(btns);

    connect(reset_btn, &QPushButton::clicked, this, &Vst3ParamDialog::onResetDefaults);
    connect(load_btn,  &QPushButton::clicked, this, &Vst3ParamDialog::onLoadState);
    connect(save_btn,  &QPushButton::clicked, this, &Vst3ParamDialog::onSaveState);
    connect(close_btn, &QPushButton::clicked, this, &QDialog::accept);
}

void Vst3ParamDialog::setRowSliderNormalized(const ParamRow& row, double norm) {
    double c = std::clamp(norm, 0.0, 1.0);
    row.slider->blockSignals(true);
    row.slider->setValue(static_cast<int>(std::llround(c * static_cast<double>(row.step_count))));
    row.slider->blockSignals(false);
    if (engine_) {
        row.value_label->setText(QString::fromStdString(engine_->formatInstrumentParameter(slot_.id, row.param_id, c)));
    }
}

void Vst3ParamDialog::refreshValuesFromEngine() {
    if (!engine_) return;
    for (const auto& row : rows_) {
        double v = engine_->getInstrumentParameter(slot_.id, row.param_id);
        setRowSliderNormalized(row, v);
    }
}

void Vst3ParamDialog::onResetDefaults() {
    if (!engine_) return;
    for (const auto& row : rows_) {
        engine_->setInstrumentParameter(slot_.id, row.param_id, row.default_norm);
        setRowSliderNormalized(row, row.default_norm);
    }
    status_label_->setText("Parameters reset to defaults.");
}

void Vst3ParamDialog::onSaveState() {
    if (!engine_) return;
    std::string target = resolved_state_path_;
    if (target.empty()) {
        QString p = QFileDialog::getSaveFileName(this, "Save VST3 State",
                                                 QString::fromStdString(slot_.id + ".vststate"),
                                                 "VST3 State (*.vststate)");
        if (p.isEmpty()) return;
        if (!p.endsWith(".vststate", Qt::CaseInsensitive)) p += ".vststate";
        target = p.toStdString();
    }
    Result r = engine_->saveInstrumentState(slot_.id, target);
    if (!r) {
        QMessageBox::critical(this, "Save State Failed", QString::fromStdString(r.error));
    } else {
        resolved_state_path_ = target;
        status_label_->setText("Saved state: " + QString::fromStdString(target));
        emit stateSaved(QString::fromStdString(slot_.id), QString::fromStdString(target));
    }
}

void Vst3ParamDialog::onLoadState() {
    if (!engine_) return;
    QString p = QFileDialog::getOpenFileName(this, "Load VST3 State",
                                             QString::fromStdString(resolved_state_path_),
                                             "VST3 State (*.vststate);;All Files (*)");
    if (p.isEmpty()) return;
    Result r = engine_->loadInstrumentState(slot_.id, p.toStdString());
    if (!r) {
        QMessageBox::critical(this, "Load State Failed", QString::fromStdString(r.error));
    } else {
        refreshValuesFromEngine();
        status_label_->setText("Loaded state: " + p);
        emit stateLoaded(QString::fromStdString(slot_.id), p);
    }
}

} // namespace ethdaw
