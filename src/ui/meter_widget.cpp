#include "ui/meter_widget.hpp"
#include "core/types.hpp"

#include <QPainter>
#include <QLinearGradient>
#include <algorithm>
#include <cmath>

namespace ethdaw {

MeterWidget::MeterWidget(Orientation orient, QWidget* parent)
    : QWidget(parent), orient_(orient) {
    setChannels(1, {""});
    if (orient_ == Orientation::Horizontal) {
        setMinimumHeight(14);
        setMinimumWidth(80);
    } else {
        setMinimumWidth(24);
        setMinimumHeight(120);
    }
}

void MeterWidget::setChannels(int count, const std::vector<std::string>& labels) {
    count = std::clamp(count, 1, 8);
    levels_.assign(static_cast<size_t>(count), 0.0f);
    peak_holds_.assign(static_cast<size_t>(count), 0.0f);
    hold_timers_.assign(static_cast<size_t>(count), 0);
    labels_.clear();
    for (int i = 0; i < count; ++i) {
        if (static_cast<size_t>(i) < labels.size()) {
            labels_.push_back(QString::fromStdString(labels[static_cast<size_t>(i)]));
        } else {
            labels_.push_back(QString::number(i + 1));
        }
    }
    update();
}

float MeterWidget::linearToNorm(float lin) {
    if (lin <= 1e-4f) return 0.0f;
    float db = linearToDb(lin);
    // Map -60 dB .. +3 dB -> 0.0 .. 1.0
    return std::clamp((db + 60.0f) / 63.0f, 0.0f, 1.0f);
}

void MeterWidget::setPeakLinear(int channel, float linear_peak) {
    if (channel < 0 || static_cast<size_t>(channel) >= levels_.size()) return;
    float norm = linearToNorm(linear_peak);
    size_t idx = static_cast<size_t>(channel);
    if (norm >= levels_[idx]) {
        levels_[idx] = norm;
    }
    if (norm >= peak_holds_[idx]) {
        peak_holds_[idx] = norm;
        hold_timers_[idx] = 24;
    }
    update();
}

void MeterWidget::decayAll(float factor) {
    bool changed = false;
    for (size_t i = 0; i < levels_.size(); ++i) {
        if (levels_[i] > 0.001f) {
            levels_[i] *= factor;
            if (levels_[i] < 0.002f) levels_[i] = 0.0f;
            changed = true;
        }
        if (hold_timers_[i] > 0) {
            --hold_timers_[i];
        } else if (peak_holds_[i] > 0.001f) {
            peak_holds_[i] = std::max(0.0f, peak_holds_[i] - 0.025f);
            changed = true;
        }
    }
    if (changed) update();
}

void MeterWidget::reset() {
    std::fill(levels_.begin(), levels_.end(), 0.0f);
    std::fill(peak_holds_.begin(), peak_holds_.end(), 0.0f);
    std::fill(hold_timers_.begin(), hold_timers_.end(), 0);
    update();
}

void MeterWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, false);
    p.fillRect(rect(), QColor(24, 26, 30));

    int n = static_cast<int>(levels_.size());
    if (n <= 0) return;

    if (orient_ == Orientation::Horizontal) {
        int gap = 2;
        int h = std::max(4, (height() - gap * (n + 1)) / n);
        int w = width() - 4;
        QLinearGradient grad(2, 0, 2 + w, 0);
        grad.setColorAt(0.0, QColor(46, 204, 113));
        grad.setColorAt(0.72, QColor(241, 196, 15));
        grad.setColorAt(0.95, QColor(231, 76, 60));

        for (int i = 0; i < n; ++i) {
            int y = gap + i * (h + gap);
            p.fillRect(2, y, w, h, QColor(38, 42, 48));
            int fill_w = static_cast<int>(std::round(levels_[static_cast<size_t>(i)] * w));
            if (fill_w > 0) {
                p.fillRect(2, y, fill_w, h, grad);
            }
            int hold_x = 2 + static_cast<int>(std::round(peak_holds_[static_cast<size_t>(i)] * (w - 2)));
            if (peak_holds_[static_cast<size_t>(i)] > 0.01f) {
                p.fillRect(hold_x, y, 2, h, QColor(255, 255, 255));
            }
        }
    } else {
        int label_h = 16;
        int meter_h = std::max(20, height() - label_h - 6);
        int gap = 3;
        int bar_w = std::max(6, (width() - gap * (n + 1)) / n);

        QLinearGradient grad(0, 3 + meter_h, 0, 3);
        grad.setColorAt(0.0, QColor(46, 204, 113));
        grad.setColorAt(0.72, QColor(241, 196, 15));
        grad.setColorAt(0.95, QColor(231, 76, 60));

        QFont f = font();
        f.setPointSize(7);
        p.setFont(f);

        for (int i = 0; i < n; ++i) {
            int x = gap + i * (bar_w + gap);
            p.fillRect(x, 3, bar_w, meter_h, QColor(38, 42, 48));
            int fill_h = static_cast<int>(std::round(levels_[static_cast<size_t>(i)] * meter_h));
            if (fill_h > 0) {
                p.fillRect(x, 3 + meter_h - fill_h, bar_w, fill_h, grad);
            }
            if (peak_holds_[static_cast<size_t>(i)] > 0.01f) {
                int hold_y = 3 + meter_h - static_cast<int>(std::round(peak_holds_[static_cast<size_t>(i)] * meter_h));
                p.fillRect(x, hold_y, bar_w, 2, QColor(255, 255, 255));
            }
            p.setPen(QColor(180, 186, 196));
            p.drawText(QRect(x - 2, height() - label_h, bar_w + 4, label_h),
                       Qt::AlignCenter, labels_[static_cast<size_t>(i)]);
        }
    }
}

} // namespace ethdaw
