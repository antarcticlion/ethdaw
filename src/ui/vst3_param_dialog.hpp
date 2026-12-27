#pragma once

#include "core/project.hpp"
#include "engine/mixer_engine.hpp"

#include <QDialog>
#include <QLabel>
#include <QSlider>
#include <string>
#include <vector>

namespace ethdaw {

// Generic parameter & .vststate control dialog for VST3 instruments (also serves as Step 7 fallback UI).
class Vst3ParamDialog : public QDialog {
    Q_OBJECT
public:
    Vst3ParamDialog(MixerEngine* engine,
                    const InstrumentSlot& slot,
                    const std::string& resolved_state_path,
                    QWidget* parent = nullptr);

    const std::string& instrumentId() const { return slot_.id; }
    void refreshValuesFromEngine();

signals:
    void stateSaved(const QString& inst_id, const QString& state_path);
    void stateLoaded(const QString& inst_id, const QString& state_path);

private slots:
    void onResetDefaults();
    void onSaveState();
    void onLoadState();

private:
    struct ParamRow {
        uint32_t param_id = 0;
        int32_t step_count = 0;
        double default_norm = 0.0;
        QSlider* slider = nullptr;
        QLabel* value_label = nullptr;
    };

    MixerEngine* engine_ = nullptr;
    InstrumentSlot slot_;
    std::string resolved_state_path_;
    std::vector<ParamRow> rows_;
    QLabel* status_label_ = nullptr;

    void setRowSliderNormalized(const ParamRow& row, double norm);
};

} // namespace ethdaw
