#include "ui/timeline_widget.hpp"

#include <QMouseEvent>
#include <QPainter>
#include <algorithm>
#include <cmath>

namespace ethdaw {

TimelineWidget::TimelineWidget(QWidget* parent) : QWidget(parent) {
    setMinimumSize(600, 300);
    setAutoFillBackground(false);
}

void TimelineWidget::setEngine(MixerEngine* engine) {
    engine_ = engine;
    rebuildCache();
}

void TimelineWidget::setPlayheadSample(int64_t sample) {
    if (playhead_sample_ != sample) {
        playhead_sample_ = sample;
        update();
    }
}

void TimelineWidget::setPixelsPerSecond(double pps) {
    pixels_per_sec_ = std::clamp(pps, 20.0, 600.0);
    updateContentSize();
    update();
}

void TimelineWidget::rebuildCache() {
    lanes_.clear();
    if (!engine_) {
        updateContentSize();
        update();
        return;
    }

    const Project& proj = engine_->project();
    double sr = static_cast<double>(proj.sample_rate > 0 ? proj.sample_rate : 48000);

    for (const auto& trk : proj.tracks) {
        TrackLaneCache lane;
        lane.kind = trk.kind;
        lane.color = (trk.kind == TrackKind::Midi) ? QColor(74, 144, 226) : QColor(46, 204, 113);
        if (!trk.color_hex.empty()) {
            QColor c(QString::fromStdString(trk.color_hex));
            if (c.isValid()) lane.color = c;
        }

        if (trk.kind == TrackKind::Midi) {
            MidiDocument doc;
            if (engine_->getMidiDocument(trk.id, doc)) {
                double max_end = 0.0;
                for (const auto& n : doc.notes) {
                    // Position notes with the SMF tempo map (doc conductor),
                    // matching the engine's audio scheduling.
                    const TempoMap& lane_map = !doc.conductor.tempos.empty()
                                                   ? doc.conductor
                                                   : proj.conductor;
                    double s0 = lane_map.tickToSeconds(n.start_tick);
                    double s1 = lane_map.tickToSeconds(n.start_tick + n.duration_ticks);
                    lane.midi_notes.push_back({s0, s1, n.pitch});
                    max_end = std::max(max_end, s1);
                }
                lane.start_sec = 0.0;
                lane.duration_sec = max_end;
            }
        } else {
            AudioBuffer buf;
            if (engine_->getAudioBuffer(trk.id, buf) && !buf.empty()) {
                int64_t src_len = static_cast<int64_t>(buf.numFrames());
                int64_t t0 = std::clamp<int64_t>(trk.trim_start_sample, 0, src_len);
                int64_t t1 = (trk.trim_end_sample >= 0) ? std::min<int64_t>(trk.trim_end_sample, src_len) : src_len;
                int64_t clip_len = std::max<int64_t>(0, t1 - t0);
                lane.start_sec = static_cast<double>(trk.start_sample) / sr;
                lane.duration_sec = static_cast<double>(clip_len) / sr;
                lane.audio_channels = static_cast<uint32_t>(buf.numChannels());

                // Build 200 bins/sec peak envelope
                constexpr double kBinsPerSec = 200.0;
                size_t num_bins = static_cast<size_t>(std::ceil(lane.duration_sec * kBinsPerSec));
                lane.wave_peaks.assign(num_bins, 0.0f);
                size_t spb = std::max<size_t>(1, static_cast<size_t>(sr / kBinsPerSec));
                for (size_t b = 0; b < num_bins; ++b) {
                    size_t f0 = static_cast<size_t>(t0) + b * spb;
                    size_t f1 = std::min<size_t>(static_cast<size_t>(t1), f0 + spb);
                    float pk = 0.0f;
                    for (size_t c = 0; c < buf.numChannels(); ++c) {
                        const float* ch = buf.channels[c].data();
                        for (size_t f = f0; f < f1; ++f) {
                            pk = std::max(pk, std::fabs(ch[f]));
                        }
                    }
                    lane.wave_peaks[b] = pk;
                }
            }
        }
        lanes_.push_back(std::move(lane));
    }

    updateContentSize();
    update();
}

void TimelineWidget::updateContentSize() {
    double dur = 16.0;
    if (engine_ && engine_->sampleRate() > 0) {
        dur = std::max(dur, static_cast<double>(engine_->totalLengthSamples()) / engine_->sampleRate() + 4.0);
    }
    int w = std::max(700, static_cast<int>(std::ceil(dur * pixels_per_sec_)) + 40);
    int h = kRulerHeight + std::max(4, static_cast<int>(lanes_.size())) * TrackRowWidget::kRowHeight + 20;
    setMinimumSize(w, h);
    resize(w, h);
}

void TimelineWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(28, 31, 36));

    // ---- 1. Top Ruler ----
    p.fillRect(0, 0, width(), kRulerHeight, QColor(36, 40, 48));
    p.setPen(QColor(70, 76, 88));
    p.drawLine(0, kRulerHeight - 1, width(), kRulerHeight - 1);

    double sec_step = (pixels_per_sec_ >= 80.0) ? 0.5 : 1.0;
    QFont rf = font();
    rf.setPointSize(8);
    p.setFont(rf);

    for (double s = 0.0; s * pixels_per_sec_ < width(); s += sec_step) {
        int x = static_cast<int>(std::round(s * pixels_per_sec_));
        bool major = (std::fabs(s - std::round(s)) < 1e-4);
        p.setPen(major ? QColor(62, 68, 78) : QColor(42, 46, 54));
        p.drawLine(x, kRulerHeight, x, height());
        p.setPen(QColor(150, 158, 170));
        p.drawLine(x, major ? 6 : 14, x, kRulerHeight - 1);
        if (major) {
            p.drawText(x + 3, 14, QString::number(s, 'f', 0) + "s");
        }
    }

    // ---- 2. Track Lanes ----
    for (size_t i = 0; i < lanes_.size(); ++i) {
        int y0 = kRulerHeight + static_cast<int>(i) * TrackRowWidget::kRowHeight;
        int rh = TrackRowWidget::kRowHeight;
        const auto& lane = lanes_[i];

        // Alternating lane background
        p.fillRect(0, y0, width(), rh, (i % 2 == 0) ? QColor(30, 33, 39) : QColor(26, 29, 34));
        p.setPen(QColor(46, 50, 58));
        p.drawLine(0, y0 + rh - 1, width(), y0 + rh - 1);

        if (lane.duration_sec <= 0.0) continue;

        int clip_x = static_cast<int>(std::round(lane.start_sec * pixels_per_sec_));
        int clip_w = std::max(4, static_cast<int>(std::round(lane.duration_sec * pixels_per_sec_)));
        QRect clip_rect(clip_x, y0 + 5, clip_w, rh - 10);

        QColor fill = lane.color;
        fill.setAlpha(55);
        p.fillRect(clip_rect, fill);
        p.setPen(lane.color);
        p.drawRect(clip_rect);

        if (lane.kind == TrackKind::Midi) {
            // Draw mini MIDI note bars
            if (!lane.midi_notes.empty()) {
                uint8_t min_p = 127, max_p = 0;
                for (const auto& n : lane.midi_notes) {
                    min_p = std::min(min_p, n.pitch);
                    max_p = std::max(max_p, n.pitch);
                }
                int span = std::max(12, static_cast<int>(max_p) - static_cast<int>(min_p) + 2);
                QColor note_col = lane.color.lighter(135);
                for (const auto& n : lane.midi_notes) {
                    int nx0 = static_cast<int>(std::round(n.start_sec * pixels_per_sec_));
                    int nx1 = static_cast<int>(std::round(n.end_sec * pixels_per_sec_));
                    int nw = std::max(2, nx1 - nx0);
                    double norm = static_cast<double>(n.pitch - min_p) / static_cast<double>(span);
                    int ny = clip_rect.bottom() - 4 - static_cast<int>(norm * (clip_rect.height() - 8));
                    p.fillRect(nx0, ny, nw, 3, note_col);
                }
            }
        } else {
            // Draw downsampled waveform envelope
            int mid_y = clip_rect.center().y();
            int half_h = (clip_rect.height() - 6) / 2;
            p.setPen(lane.color.lighter(130));
            constexpr double kBinsPerSec = 200.0;
            for (int px = 0; px < clip_w; ++px) {
                double sec = static_cast<double>(px) / pixels_per_sec_;
                size_t bin = static_cast<size_t>(sec * kBinsPerSec);
                if (bin < lane.wave_peaks.size()) {
                    int amp = static_cast<int>(std::clamp(lane.wave_peaks[bin], 0.0f, 1.0f) * half_h);
                    p.drawLine(clip_x + px, mid_y - amp, clip_x + px, mid_y + amp);
                }
            }
        }
    }

    // ---- 3. Playhead ----
    if (engine_ && engine_->sampleRate() > 0) {
        double ph_sec = static_cast<double>(playhead_sample_) / static_cast<double>(engine_->sampleRate());
        int px = static_cast<int>(std::round(ph_sec * pixels_per_sec_));
        p.setPen(QPen(QColor(235, 77, 75), 2));
        p.drawLine(px, 0, px, height());
    }
}

void TimelineWidget::seekAtX(int x) {
    if (!engine_ || engine_->sampleRate() == 0) return;
    double sec = std::max(0.0, static_cast<double>(x) / pixels_per_sec_);
    int64_t sample = static_cast<int64_t>(std::llround(sec * static_cast<double>(engine_->sampleRate())));
    setPlayheadSample(sample);
    emit seekRequested(sample);
}

void TimelineWidget::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        seekAtX(event->pos().x());
    }
}

void TimelineWidget::mouseMoveEvent(QMouseEvent* event) {
    if (event->buttons() & Qt::LeftButton) {
        seekAtX(event->pos().x());
    }
}

} // namespace ethdaw
