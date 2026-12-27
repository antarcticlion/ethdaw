#pragma once

#include <QWidget>
#include <QString>
#include <vector>

namespace ethdaw {

// Multi-channel (1..8ch) peak meter widget with peak-hold & decay
class MeterWidget : public QWidget {
    Q_OBJECT
public:
    enum class Orientation { Horizontal, Vertical };

    explicit MeterWidget(Orientation orient = Orientation::Horizontal, QWidget* parent = nullptr);

    void setChannels(int count, const std::vector<std::string>& labels = {});
    void setPeakLinear(int channel, float linear_peak);
    void decayAll(float factor = 0.85f);
    void reset();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    Orientation orient_;
    std::vector<float> levels_;      // 0..1 normalized dB (-60..0 dB)
    std::vector<float> peak_holds_;  // 0..1
    std::vector<int> hold_timers_;
    std::vector<QString> labels_;

    static float linearToNorm(float lin);
};

} // namespace ethdaw
