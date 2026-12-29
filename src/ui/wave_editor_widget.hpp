#pragma once

#include "ui/wave_session.hpp"

#include <QImage>
#include <QPainter>
#include <QPixmap>
#include <QWidget>
#include <cstdint>
#include <utility>
#include <vector>

namespace ethdaw {

// High-speed 1..8ch vertically stacked waveform editor widget with multi-level min/max peak cache,
// sample-level zoom, range selection, and synced playhead.
class WaveEditorWidget : public QWidget {
    Q_OBJECT
public:
    static constexpr int kChannelLabelWidth = 52;
    static constexpr int kRulerHeight = 26;

    explicit WaveEditorWidget(WaveEditSession* session, QWidget* parent = nullptr);

    void zoomIn();
    void zoomOut();
    void zoomFit();
    void setSamplesPerPixel(double spp);
    double samplesPerPixel() const { return samples_per_px_; }

    void setSelection(size_t start_frame, size_t end_frame);
    void clearSelection();
    void selectAll();
    bool hasSelection() const { return sel_end_ > sel_start_; }
    size_t selectionStart() const { return sel_start_; }
    size_t selectionEnd() const { return sel_end_; }

    void setPlayheadFrame(int64_t local_frame);
    void setSpectrogramMode(bool on);
    bool spectrogramMode() const { return spectro_mode_; }
    void setLoading(bool loading);

signals:
    void selectionChanged(size_t start_frame, size_t end_frame);
    void firstPaintDone();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    struct PeakPair {
        float mn = 0.0f;
        float mx = 0.0f;
    };
    struct PeakLevel {
        size_t block_size = 64;
        std::vector<std::vector<PeakPair>> ch_bins; // [ch][bin]
    };

    WaveEditSession* session_ = nullptr;
    std::vector<PeakLevel> pyramid_; // block sizes: 64, 512, 4096

    double samples_per_px_ = 128.0;
    double scroll_frame_ = 0.0;
    int64_t playhead_frame_ = 0;
    bool loading_ = false;
    bool loading_painted_ = false;
    bool spectro_mode_ = false;
    bool spectro_dirty_ = true;
    QImage spectro_image_;

    size_t sel_start_ = 0;
    size_t sel_end_ = 0;
    bool selecting_ = false;
    size_t drag_anchor_frame_ = 0;

    void rebuildPeakPyramid();
    void renderStaticLayer(QPainter& p) const;
    QPixmap wave_cache_;
    bool wave_cache_valid_ = false;
    void clampScroll();
    int frameToX(double frame) const;
    size_t xToFrame(int x) const;
    PeakPair queryPeak(size_t ch, size_t f0, size_t f1) const;
};

} // namespace ethdaw
