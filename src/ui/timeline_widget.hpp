#pragma once

#include "engine/mixer_engine.hpp"
#include "ui/track_row_widget.hpp"

#include <QImage>
#include <QWidget>
#include <cstdint>
#include <vector>

namespace ethdaw {

// Custom QPainter timeline aligned with TrackRowWidget rows
class TimelineWidget : public QWidget {
    Q_OBJECT
public:
    // Two stacked ruler rows: bar numbers (top) and seconds (bottom)
    static constexpr int kRulerHeight = 42;

    explicit TimelineWidget(QWidget* parent = nullptr);

    void setEngine(MixerEngine* engine);
    void rebuildCache();
    void setPlayheadSample(int64_t sample);
    // Vertical scroll offset of the enclosing QScrollArea; the ruler is
    // painted pinned to the viewport top instead of scrolling away.
    void setVerticalScrollOffset(int px);
    void setSpectrogramMode(bool on);
    bool spectrogramMode() const { return spectrogram_mode_; }
    void setPixelsPerSecond(double pps);
    double pixelsPerSecond() const { return pixels_per_sec_; }

signals:
    void seekRequested(int64_t sample);
    // lane_idx/clip_idx may be -1 when the click hits no track/clip
    void laneContextMenuRequested(int lane_idx, int clip_idx,
                                  const QPoint& global_pos, int64_t timeline_sample);
    void clipFadeChanged(const QString& track_id, int clip_idx,
                         int64_t fade_in_samples, int64_t fade_out_samples);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    int laneTopY(int idx) const;
    int laneAtY(int y) const;
    struct MidiPreviewNote {
        double start_sec = 0.0;
        double end_sec = 0.0;
        uint8_t pitch = 60;
    };
    struct TrackLaneCache {
        struct ClipCache {
            double start_sec = 0.0;
            double duration_sec = 0.0;
            int64_t start_sample = 0;
            int64_t length_samples = 0;
            int64_t fade_in_samples = 0;
            int64_t fade_out_samples = 0;
            // Downsampled mono peak envelope (0..1) at 200 bins/sec
            std::vector<float> wave_peaks;
            QImage spec_image; // spectrogram-mode rendering (when enabled)
        };
        std::string track_id;
        TrackKind kind = TrackKind::Midi;
        int height_px = TrackRowWidget::kRowHeight; // collapsed rows are shorter
        QColor color;
        double start_sec = 0.0;      // MIDI lane only
        double duration_sec = 0.0;   // MIDI lane only
        std::vector<MidiPreviewNote> midi_notes;
        uint8_t pitch_min = 0;
        uint8_t pitch_max = 127;
        std::vector<ClipCache> clips; // audio lanes; index-aligned with Track::clips
    };

    MixerEngine* engine_ = nullptr;
    TempoMap conductor_; // cached at rebuildCache() for bar/beat grid drawing
    int64_t playhead_sample_ = 0;
    double pixels_per_sec_ = 120.0;
    int v_scroll_offset_ = 0;
    bool spectrogram_mode_ = false;
    // Selected waveform clip (highlight + fade handles)
    int selected_lane_ = -1;
    int selected_clip_ = -1;
    bool fade_dragging_ = false;
    bool fade_drag_tail_ = false;
    int64_t fade_drag_override_ = -1;
    std::vector<TrackLaneCache> lanes_;

    void seekAtX(int x);
    void updateContentSize();
};

} // namespace ethdaw
