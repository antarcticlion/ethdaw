#include "ui/wave_editor_widget.hpp"
#include "ui/spectrogram_util.hpp"

#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QTimer>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace ethdaw {

WaveEditorWidget::WaveEditorWidget(WaveEditSession* session, QWidget* parent)
    : QWidget(parent), session_(session) {
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setMinimumSize(540, 320);

    if (session_) {
        connect(session_, &WaveEditSession::bufferChanged, this, [this]() {
            size_t n = session_->buffer().numFrames();
            if (sel_start_ > n) sel_start_ = 0;
            if (sel_end_ > n) sel_end_ = n;
            if (sel_end_ <= sel_start_) { sel_start_ = 0; sel_end_ = 0; }
            rebuildPeakPyramid();
            wave_cache_valid_ = false;
            spectro_dirty_ = true;
            clampScroll();
            emit selectionChanged(sel_start_, sel_end_);
            update();
        });
        rebuildPeakPyramid();
        zoomFit();
    }
}

void WaveEditorWidget::rebuildPeakPyramid() {
    pyramid_.clear();
    if (!session_ || session_->buffer().empty()) return;

    const AudioBuffer& buf = session_->buffer();
    size_t nch = buf.numChannels();
    size_t nf = buf.numFrames();

    const size_t kBlocks[3] = {64, 512, 4096};
    for (size_t bs : kBlocks) {
        PeakLevel lvl;
        lvl.block_size = bs;
        size_t bins = (nf + bs - 1) / bs;
        lvl.ch_bins.assign(nch, std::vector<PeakPair>(bins));
        for (size_t c = 0; c < nch; ++c) {
            const float* src = buf.channels[c].data();
            for (size_t b = 0; b < bins; ++b) {
                size_t f0 = b * bs;
                size_t f1 = std::min(nf, f0 + bs);
                float mn = 1.0f, mx = -1.0f;
                for (size_t f = f0; f < f1; ++f) {
                    float s = src[f];
                    if (s < mn) mn = s;
                    if (s > mx) mx = s;
                }
                lvl.ch_bins[c][b] = {mn, mx};
            }
        }
        pyramid_.push_back(std::move(lvl));
    }
}

void WaveEditorWidget::setSamplesPerPixel(double spp) {
    if (!session_) return;
    double max_spp = std::max(1.0, static_cast<double>(session_->buffer().numFrames()) /
                                       std::max(100.0, static_cast<double>(width() - kChannelLabelWidth)));
    samples_per_px_ = std::clamp(spp, 0.25, std::max(max_spp * 1.2, 64.0));
    wave_cache_valid_ = false;
    clampScroll();
    update();
}

void WaveEditorWidget::zoomIn() {
    setSamplesPerPixel(samples_per_px_ * 0.65);
}

void WaveEditorWidget::zoomOut() {
    setSamplesPerPixel(samples_per_px_ * 1.5);
}

void WaveEditorWidget::zoomFit() {
    if (!session_ || session_->buffer().empty()) return;
    int view_w = std::max(200, width() - kChannelLabelWidth - 8);
    samples_per_px_ = std::max(0.25, static_cast<double>(session_->buffer().numFrames()) / static_cast<double>(view_w));
    scroll_frame_ = 0.0;
    wave_cache_valid_ = false;
    update();
}

void WaveEditorWidget::clampScroll() {
    if (!session_) { scroll_frame_ = 0.0; return; }
    double view_frames = std::max(1, width() - kChannelLabelWidth) * samples_per_px_;
    double max_scroll = std::max(0.0, static_cast<double>(session_->buffer().numFrames()) - view_frames);
    scroll_frame_ = std::clamp(scroll_frame_, 0.0, max_scroll);
}

void WaveEditorWidget::setSelection(size_t start_frame, size_t end_frame) {
    if (!session_) return;
    size_t n = session_->buffer().numFrames();
    if (start_frame > end_frame) std::swap(start_frame, end_frame);
    sel_start_ = std::min(start_frame, n);
    sel_end_ = std::min(end_frame, n);
    emit selectionChanged(sel_start_, sel_end_);
    update();
}

void WaveEditorWidget::clearSelection() {
    sel_start_ = 0;
    sel_end_ = 0;
    emit selectionChanged(0, 0);
    update();
}

void WaveEditorWidget::selectAll() {
    if (!session_) return;
    setSelection(0, session_->buffer().numFrames());
}

void WaveEditorWidget::setPlayheadFrame(int64_t local_frame) {
    if (playhead_frame_ == local_frame) return;
    const int old_x = frameToX(static_cast<double>(playhead_frame_));
    playhead_frame_ = local_frame;
    const int new_x = frameToX(static_cast<double>(local_frame));
    if (old_x == new_x) return; // sub-pixel move: nothing visible changed
    if (old_x >= 0 && old_x < width()) update(QRect(old_x - 2, 0, 5, height()));
    if (new_x >= 0 && new_x < width()) update(QRect(new_x - 2, 0, 5, height()));
}

void WaveEditorWidget::setLoading(bool loading) {
    if (loading_ == loading) return;
    loading_ = loading;
    if (loading) loading_painted_ = false;
    wave_cache_valid_ = false;
    update();
}

int WaveEditorWidget::frameToX(double frame) const {
    return kChannelLabelWidth + static_cast<int>(std::llround((frame - scroll_frame_) / samples_per_px_));
}

size_t WaveEditorWidget::xToFrame(int x) const {
    if (!session_) return 0;
    double f = scroll_frame_ + static_cast<double>(x - kChannelLabelWidth) * samples_per_px_;
    return static_cast<size_t>(std::clamp(f, 0.0, static_cast<double>(session_->buffer().numFrames())));
}

WaveEditorWidget::PeakPair WaveEditorWidget::queryPeak(size_t ch, size_t f0, size_t f1) const {
    const AudioBuffer& buf = session_->buffer();
    if (f1 <= f0) f1 = std::min(buf.numFrames(), f0 + 1);
    size_t span = f1 - f0;

    // Pick coarsest pyramid level whose block_size <= span / 2
    for (int lvl_idx = static_cast<int>(pyramid_.size()) - 1; lvl_idx >= 0; --lvl_idx) {
        const auto& lvl = pyramid_[static_cast<size_t>(lvl_idx)];
        if (span >= lvl.block_size * 2 && ch < lvl.ch_bins.size()) {
            size_t b0 = f0 / lvl.block_size;
            size_t b1 = std::min(lvl.ch_bins[ch].size(), (f1 + lvl.block_size - 1) / lvl.block_size);
            float mn = 1.0f, mx = -1.0f;
            for (size_t b = b0; b < b1; ++b) {
                mn = std::min(mn, lvl.ch_bins[ch][b].mn);
                mx = std::max(mx, lvl.ch_bins[ch][b].mx);
            }
            return {mn, mx};
        }
    }

    const float* s = buf.channels[ch].data();
    float mn = 1.0f, mx = -1.0f;
    for (size_t f = f0; f < f1 && f < buf.numFrames(); ++f) {
        if (s[f] < mn) mn = s[f];
        if (s[f] > mx) mx = s[f];
    }
    return {mn, mx};
}

void WaveEditorWidget::setSpectrogramMode(bool on) {
    if (spectro_mode_ == on) return;
    spectro_mode_ = on;
    spectro_dirty_ = true;
    update();
}

void WaveEditorWidget::paintEvent(QPaintEvent* event) {
    QPainter p(this);
    if (!session_ || session_->buffer().empty()) {
        p.fillRect(rect(), QColor(22, 25, 30));
        p.setPen(QColor(150, 158, 170));
        p.drawText(rect(), Qt::AlignCenter, loading_ ? "Loading..." : "(No audio data)");
        if (loading_ && !loading_painted_) {
            loading_painted_ = true;
            QTimer::singleShot(0, this, [this]() { emit firstPaintDone(); });
        }
        return;
    }

    if (spectro_mode_) {
        const AudioBuffer& sbuf = session_->buffer();
        const size_t snf = sbuf.numFrames();
        const int wave_x0 = kChannelLabelWidth;
        const int wave_w = std::max(1, width() - wave_x0);
        const int wave_h = std::max(1, height() - kRulerHeight);
        if (spectro_dirty_ || spectro_image_.size() != QSize(wave_w, wave_h)) {
            auto sd = computeSpectrogram(sbuf);
            spectro_image_ = renderSpectrogramImage(sd, 0.0, sd.durationSeconds(),
                                                    wave_w, wave_h);
            spectro_dirty_ = false;
        }
        p.fillRect(rect(), QColor(10, 10, 16));
        p.drawImage(QRect(wave_x0, kRulerHeight, wave_w, wave_h), spectro_image_);
        auto frameX = [&](double f) {
            return wave_x0 + static_cast<int>(f / static_cast<double>(std::max<size_t>(1, snf)) *
                                             static_cast<double>(wave_w));
        };
        if (hasSelection()) {
            const int sx0 = std::max(wave_x0, frameX(static_cast<double>(sel_start_)));
            const int sx1 = std::min(width(), frameX(static_cast<double>(sel_end_)));
            if (sx1 > sx0) {
                p.fillRect(sx0, kRulerHeight, sx1 - sx0, wave_h, QColor(74, 144, 226, 65));
                p.setPen(QColor(110, 180, 255));
                p.drawLine(sx0, kRulerHeight, sx0, height());
                p.drawLine(sx1, kRulerHeight, sx1, height());
            }
        }
        if (playhead_frame_ >= 0 && playhead_frame_ <= static_cast<int64_t>(snf)) {
            const int px = frameX(static_cast<double>(playhead_frame_));
            if (px >= wave_x0 && px <= width()) {
                p.setPen(QPen(QColor(235, 77, 75), 2));
                p.drawLine(px, 0, px, height());
            }
        }
        return;
    }

    if (!wave_cache_valid_ || wave_cache_.size() != size()) {
        wave_cache_ = QPixmap(size());
        wave_cache_valid_ = !wave_cache_.isNull();
        if (wave_cache_valid_) {
            QPainter cp(&wave_cache_);
            renderStaticLayer(cp);
        }
    }
    if (wave_cache_valid_) {
        p.drawPixmap(event->rect(), wave_cache_, event->rect());
    } else {
        renderStaticLayer(p);
    }

    const AudioBuffer& buf = session_->buffer();
    const size_t nf = buf.numFrames();
    const int wave_x0 = kChannelLabelWidth;

    // ---- 3. Selection Overlay ----
    if (hasSelection()) {
        int sx0 = std::max(wave_x0, frameToX(static_cast<double>(sel_start_)));
        int sx1 = std::min(width(), frameToX(static_cast<double>(sel_end_)));
        if (sx1 > sx0) {
            p.fillRect(sx0, kRulerHeight, sx1 - sx0, height() - kRulerHeight, QColor(74, 144, 226, 65));
            p.setPen(QColor(110, 180, 255));
            p.drawLine(sx0, kRulerHeight, sx0, height());
            p.drawLine(sx1, kRulerHeight, sx1, height());
        }
    }

    // ---- 4. Playhead ----
    if (playhead_frame_ >= 0 && playhead_frame_ <= static_cast<int64_t>(nf)) {
        int px = frameToX(static_cast<double>(playhead_frame_));
        if (px >= wave_x0 && px <= width()) {
            p.setPen(QPen(QColor(235, 77, 75), 2));
            p.drawLine(px, 0, px, height());
        }
    }
}

void WaveEditorWidget::renderStaticLayer(QPainter& p) const {
    p.fillRect(rect(), QColor(22, 25, 30));
    const AudioBuffer& buf = session_->buffer();
    uint32_t nch = static_cast<uint32_t>(buf.numChannels());
    size_t nf = buf.numFrames();
    double sr = static_cast<double>(buf.sample_rate > 0 ? buf.sample_rate : 48000);
    auto ch_names = channelNames(buf.layout, nch);

    int wave_x0 = kChannelLabelWidth;
    int wave_w = std::max(1, width() - wave_x0);

    // ---- 1. Top Time Ruler ----
    p.fillRect(0, 0, width(), kRulerHeight, QColor(34, 38, 46));
    p.setPen(QColor(72, 78, 90));
    p.drawLine(0, kRulerHeight - 1, width(), kRulerHeight - 1);

    QFont rf = font();
    rf.setPointSize(8);
    p.setFont(rf);
    p.setPen(QColor(110, 224, 180));
    p.drawText(QRect(4, 0, kChannelLabelWidth - 6, kRulerHeight), Qt::AlignVCenter | Qt::AlignLeft,
               QString::fromStdString(channelLayoutToString(buf.layout)));

    double view_sec = (static_cast<double>(wave_w) * samples_per_px_) / sr;
    double tick_sec = 0.001;
    const double steps[] = {0.001, 0.005, 0.01, 0.05, 0.1, 0.25, 0.5, 1.0, 2.0, 5.0, 10.0, 30.0};
    for (double st : steps) {
        if (view_sec / st <= 14.0) { tick_sec = st; break; }
    }

    double start_sec = scroll_frame_ / sr;
    double first_t = std::floor(start_sec / tick_sec) * tick_sec;
    for (double t = first_t; t <= start_sec + view_sec + tick_sec; t += tick_sec) {
        if (t < 0.0) continue;
        int x = frameToX(t * sr);
        if (x < wave_x0 || x > width()) continue;
        p.setPen(QColor(150, 158, 170));
        p.drawLine(x, 12, x, kRulerHeight - 1);
        int dec = (tick_sec < 0.01) ? 3 : (tick_sec < 0.1 ? 2 : (tick_sec < 1.0 ? 1 : 0));
        p.drawText(x + 3, 14, QString::number(t, 'f', dec) + "s");
    }

    // ---- 2. Stacked Channel Lanes (1..8ch) ----
    int avail_h = std::max(40, height() - kRulerHeight);
    double lane_h = static_cast<double>(avail_h) / static_cast<double>(nch);

    static const QColor kChColors[8] = {
        QColor(46, 204, 113),  // L / C
        QColor(52, 152, 219),  // R
        QColor(241, 196, 15),  // C
        QColor(231, 76, 60),   // LFE
        QColor(26, 188, 156),  // Ls
        QColor(155, 89, 182),  // Rs
        QColor(230, 126, 34),  // Lrs
        QColor(236, 112, 166)  // Rrs
    };

    for (uint32_t c = 0; c < nch; ++c) {
        int y0 = kRulerHeight + static_cast<int>(std::round(c * lane_h));
        int y1 = kRulerHeight + static_cast<int>(std::round((c + 1) * lane_h));
        int lh = std::max(16, y1 - y0);
        int mid_y = y0 + lh / 2;
        int half_h = std::max(4, (lh - 8) / 2);

        // Channel header box
        p.fillRect(0, y0, kChannelLabelWidth - 1, lh, QColor(30, 34, 42));
        p.setPen(QColor(64, 70, 82));
        p.drawLine(0, y1 - 1, width(), y1 - 1);
        p.drawLine(kChannelLabelWidth - 1, y0, kChannelLabelWidth - 1, y1);

        QColor col = kChColors[c % 8];
        p.fillRect(0, y0, 4, lh - 1, col);
        QFont cf = font();
        cf.setPointSize(9);
        cf.setBold(true);
        p.setFont(cf);
        p.setPen(QColor(226, 230, 238));
        QString cname = (c < ch_names.size()) ? QString::fromStdString(ch_names[c]) : QString("Ch%1").arg(c + 1);
        p.drawText(QRect(6, y0, kChannelLabelWidth - 10, lh), Qt::AlignCenter, cname);

        // Waveform background & center 0.0 / +-0.5 guide lines
        p.fillRect(wave_x0, y0, wave_w, lh - 1, (c % 2 == 0) ? QColor(24, 27, 33) : QColor(21, 24, 29));
        p.setPen(QColor(46, 52, 62));
        p.drawLine(wave_x0, mid_y, width(), mid_y);
        p.setPen(QPen(QColor(34, 38, 46), 1, Qt::DotLine));
        p.drawLine(wave_x0, mid_y - half_h / 2, width(), mid_y - half_h / 2);
        p.drawLine(wave_x0, mid_y + half_h / 2, width(), mid_y + half_h / 2);

        // Waveform drawing (sample-accurate polyline when zoomed in, fast min/max bars when zoomed out)
        p.save();
        p.setClipRect(wave_x0, y0, wave_w, lh - 1);
        p.setPen(col);
        if (samples_per_px_ <= 1.5) {
            size_t f_start = static_cast<size_t>(std::max(0.0, std::floor(scroll_frame_)));
            size_t f_end = std::min(nf, static_cast<size_t>(std::ceil(scroll_frame_ + wave_w * samples_per_px_)) + 1);
            int prev_x = 0, prev_y = mid_y;
            bool first = true;
            for (size_t f = f_start; f < f_end; ++f) {
                int x = frameToX(static_cast<double>(f));
                int y = mid_y - static_cast<int>(std::round(std::clamp(buf.channels[c][f], -1.0f, 1.0f) * half_h));
                if (!first) p.drawLine(prev_x, prev_y, x, y);
                prev_x = x;
                prev_y = y;
                first = false;
            }
        } else {
            for (int px = 0; px < wave_w; ++px) {
                double df0 = scroll_frame_ + static_cast<double>(px) * samples_per_px_;
                double df1 = df0 + samples_per_px_;
                if (df0 >= static_cast<double>(nf)) break;
                size_t f0 = static_cast<size_t>(std::max(0.0, df0));
                size_t f1 = std::min(nf, std::max(f0 + 1, static_cast<size_t>(std::ceil(df1))));
                PeakPair pk = queryPeak(c, f0, f1);
                int y_top = mid_y - static_cast<int>(std::round(std::clamp(pk.mx, -1.0f, 1.0f) * half_h));
                int y_bot = mid_y - static_cast<int>(std::round(std::clamp(pk.mn, -1.0f, 1.0f) * half_h));
                if (y_top == y_bot) p.drawPoint(wave_x0 + px, y_top);
                else p.drawLine(wave_x0 + px, y_top, wave_x0 + px, y_bot);
            }
        }
        p.restore();
    }

}

void WaveEditorWidget::mousePressEvent(QMouseEvent* event) {
    if (!session_ || event->pos().x() < kChannelLabelWidth) return;
    if (event->button() == Qt::LeftButton) {
        size_t f = xToFrame(event->pos().x());
        if ((event->modifiers() & Qt::ShiftModifier) && hasSelection()) {
            setSelection(std::min(sel_start_, f), std::max(sel_end_, f));
        } else {
            selecting_ = true;
            drag_anchor_frame_ = f;
            sel_start_ = f;
            sel_end_ = f;
            emit selectionChanged(sel_start_, sel_end_);
            update();
        }
    } else if (event->button() == Qt::RightButton) {
        clearSelection();
    }
}

void WaveEditorWidget::mouseMoveEvent(QMouseEvent* event) {
    if (!session_ || !selecting_) return;
    size_t f = xToFrame(event->pos().x());
    sel_start_ = std::min(drag_anchor_frame_, f);
    sel_end_ = std::max(drag_anchor_frame_, f);
    emit selectionChanged(sel_start_, sel_end_);
    update();
}

void WaveEditorWidget::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && selecting_) {
        selecting_ = false;
        update();
    }
}

void WaveEditorWidget::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && event->pos().x() >= kChannelLabelWidth) {
        selectAll();
    }
}

void WaveEditorWidget::wheelEvent(QWheelEvent* event) {
    if (!session_) return;
    int dy = event->angleDelta().y();
    int dx = event->angleDelta().x();
    if (event->modifiers() & Qt::ControlModifier) {
        int cur_x = event->position().toPoint().x();
        double anchor = scroll_frame_ + std::max(0, cur_x - kChannelLabelWidth) * samples_per_px_;
        double factor = (dy > 0) ? 0.72 : 1.38;
        setSamplesPerPixel(samples_per_px_ * factor);
        scroll_frame_ = anchor - std::max(0, cur_x - kChannelLabelWidth) * samples_per_px_;
        wave_cache_valid_ = false;
        clampScroll();
        update();
    } else {
        int delta = (dx != 0) ? dx : dy;
        scroll_frame_ -= (static_cast<double>(delta) * 0.4) * samples_per_px_;
        wave_cache_valid_ = false;
        clampScroll();
        update();
    }
}

void WaveEditorWidget::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    wave_cache_valid_ = false;
    clampScroll();
}

} // namespace ethdaw
