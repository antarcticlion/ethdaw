#include "ui/timeline_widget.hpp"
#include "ui/spectrogram_util.hpp"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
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
    if (playhead_sample_ == sample) return;
    // Repaint only the old/new playhead columns instead of the whole widget.
    auto colOf = [this](int64_t s) {
        if (!engine_ || engine_->sampleRate() == 0) return -1;
        double sec = static_cast<double>(s) / static_cast<double>(engine_->sampleRate());
        return static_cast<int>(std::round(sec * pixels_per_sec_));
    };
    const int old_x = colOf(playhead_sample_);
    playhead_sample_ = sample;
    const int new_x = colOf(sample);
    if (old_x >= 0) update(QRect(old_x - 2, 0, 5, height()));
    if (new_x >= 0 && new_x != old_x) update(QRect(new_x - 2, 0, 5, height()));
    if (old_x < 0 && new_x < 0) update();
}

void TimelineWidget::setSpectrogramMode(bool on) {
    if (spectrogram_mode_ == on) return;
    spectrogram_mode_ = on;
    rebuildCache();
}

void TimelineWidget::setVerticalScrollOffset(int px) {
    px = std::max(0, px);
    if (v_scroll_offset_ == px) return;
    v_scroll_offset_ = px;
    update();
}

void TimelineWidget::setPixelsPerSecond(double pps) {
    pixels_per_sec_ = std::clamp(pps, 20.0, 600.0);
    updateContentSize();
    update();
}

void TimelineWidget::rebuildCache() {
    lanes_.clear();
    if (engine_) conductor_ = engine_->effectiveConductor();
    if (!engine_) {
        updateContentSize();
        update();
        return;
    }

    const Project& proj = engine_->project();
    double sr = static_cast<double>(proj.sample_rate > 0 ? proj.sample_rate : 48000);

    for (const auto& trk : proj.tracks) {
        TrackLaneCache lane;
        lane.track_id = trk.id;
        lane.kind = trk.kind;
        lane.color = (trk.kind == TrackKind::Midi) ? QColor(74, 144, 226) : QColor(46, 204, 113);
        lane.height_px = trk.collapsed ? TrackRowWidget::kCollapsedRowHeight
                                       : TrackRowWidget::kRowHeight +
                                             static_cast<int>(trk.instrument_ids_extra.size()) * 26;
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
                if (!doc.notes.empty()) {
                    lane.pitch_min = 127;
                    lane.pitch_max = 0;
                    for (const auto& n : doc.notes) {
                        lane.pitch_min = std::min(lane.pitch_min, n.pitch);
                        lane.pitch_max = std::max(lane.pitch_max, n.pitch);
                    }
                }
                lane.start_sec = 0.0;
                lane.duration_sec = max_end;
            }
        } else {
            lane.clips.clear();
            for (size_t ci = 0; ci < trk.clips.size(); ++ci) {
                const AudioClip& clip = trk.clips[ci];
                TrackLaneCache::ClipCache cc;
                AudioBuffer buf;
                if (engine_->getAudioClipBuffer(trk.id, ci, buf) && !buf.empty()) {
                    int64_t src_len = static_cast<int64_t>(buf.numFrames());
                    int64_t t0 = std::clamp<int64_t>(clip.trim_start_sample, 0, src_len);
                    int64_t t1 = (clip.trim_end_sample >= 0)
                                     ? std::min<int64_t>(clip.trim_end_sample, src_len)
                                     : src_len;
                    int64_t clip_len = std::max<int64_t>(0, t1 - t0);
                    cc.start_sec = static_cast<double>(clip.start_sample) / sr;
                    cc.duration_sec = static_cast<double>(clip_len) / sr;
                    cc.start_sample = clip.start_sample;
                    cc.length_samples = clip_len;
                    cc.fade_in_samples = clip.fade_in_samples;
                    cc.fade_out_samples = clip.fade_out_samples;

                    // Build 200 bins/sec peak envelope
                    constexpr double kBinsPerSec = 200.0;
                    size_t num_bins = static_cast<size_t>(std::ceil(cc.duration_sec * kBinsPerSec));
                    cc.wave_peaks.assign(num_bins, 0.0f);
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
                        cc.wave_peaks[b] = pk;
                    }
                    if (spectrogram_mode_) {
                        std::vector<float> mono(static_cast<size_t>(clip_len), 0.0f);
                        const float inv_ch = 1.0f / static_cast<float>(buf.numChannels());
                        for (uint32_t c = 0; c < buf.numChannels(); ++c) {
                            const float* ch = buf.channels[c].data();
                            for (int64_t i = t0; i < t1; ++i) {
                                mono[static_cast<size_t>(i - t0)] += ch[i] * inv_ch;
                            }
                        }
                        auto sd = computeSpectrogramFromMono(mono, buf.sample_rate);
                        const int iw = std::clamp(static_cast<int>(cc.duration_sec * 24.0),
                                                  64, 1600);
                        cc.spec_image = renderSpectrogramImage(sd, 0.0, cc.duration_sec, iw, 72);
                    }
                }
                lane.clips.push_back(std::move(cc));
            }
        }
        lanes_.push_back(std::move(lane));
    }

    updateContentSize();
    update();
}

int TimelineWidget::laneTopY(int idx) const {
    int y = kRulerHeight;
    for (int i = 0; i < idx && i < static_cast<int>(lanes_.size()); ++i) {
        y += lanes_[static_cast<size_t>(i)].height_px;
    }
    return y;
}

int TimelineWidget::laneAtY(int y) const {
    int acc = kRulerHeight;
    for (size_t i = 0; i < lanes_.size(); ++i) {
        if (y < acc + lanes_[i].height_px) return static_cast<int>(i);
        acc += lanes_[i].height_px;
    }
    return -1;
}

void TimelineWidget::updateContentSize() {
    double dur = 16.0;
    if (engine_ && engine_->sampleRate() > 0) {
        dur = std::max(dur, static_cast<double>(engine_->totalLengthSamples()) / engine_->sampleRate() + 4.0);
    }
    int w = std::max(700, static_cast<int>(std::ceil(dur * pixels_per_sec_)) + 40);
    int lanes_h = 0;
    for (const auto& l : lanes_) lanes_h += l.height_px;
    lanes_h = std::max(lanes_h, 4 * TrackRowWidget::kRowHeight);
    int h = kRulerHeight + lanes_h + 20;
    setMinimumSize(w, h);
    resize(w, h);
}

void TimelineWidget::paintEvent(QPaintEvent* event) {
    QPainter p(this);
    const QRect vis = event ? event->rect() : rect();
    p.fillRect(vis, QColor(28, 31, 36));

    // ---- 1. Track Lanes ----
    int lane_y = kRulerHeight;
    for (size_t i = 0; i < lanes_.size(); ++i) {
        int y0 = lane_y;
        int rh = lanes_[i].height_px;
        lane_y += rh;
        if (y0 + rh < vis.y() || y0 > vis.bottom()) continue; // lane outside exposed rect
        const auto& lane = lanes_[i];

        // Alternating lane background
        p.fillRect(0, y0, width(), rh, (i % 2 == 0) ? QColor(30, 33, 39) : QColor(26, 29, 34));
        p.setPen(QColor(46, 50, 58));
        p.drawLine(0, y0 + rh - 1, width(), y0 + rh - 1);

        if (lane.kind == TrackKind::Midi) {
            if (lane.duration_sec <= 0.0) continue;
            int clip_x = static_cast<int>(std::round(lane.start_sec * pixels_per_sec_));
            int clip_w = std::max(4, static_cast<int>(std::round(lane.duration_sec * pixels_per_sec_)));
            QRect clip_rect(clip_x, y0 + 5, clip_w, rh - 10);
            QColor fill = lane.color;
            fill.setAlpha(55);
            p.fillRect(clip_rect, fill);
            p.setPen(lane.color);
            p.drawRect(clip_rect);
            // Draw mini MIDI note bars (only those intersecting the exposed rect)
            if (!lane.midi_notes.empty()) {
                const int span = std::max(12, static_cast<int>(lane.pitch_max) - static_cast<int>(lane.pitch_min) + 2);
                QColor note_col = lane.color.lighter(135);
                for (const auto& n : lane.midi_notes) {
                    int nx0 = static_cast<int>(std::round(n.start_sec * pixels_per_sec_));
                    if (nx0 > vis.right()) break; // notes are in start order
                    int nx1 = static_cast<int>(std::round(n.end_sec * pixels_per_sec_));
                    if (nx1 < vis.x()) continue;
                    int nw = std::max(2, nx1 - nx0);
                    double norm = static_cast<double>(n.pitch - lane.pitch_min) / static_cast<double>(span);
                    int ny = clip_rect.bottom() - 4 - static_cast<int>(norm * (clip_rect.height() - 8));
                    p.fillRect(nx0, ny, nw, 3, note_col);
                }
            }
        } else {
            // Draw each placed waveform clip on this lane
            for (size_t ci = 0; ci < lane.clips.size(); ++ci) {
                const auto& cc = lane.clips[ci];
                if (cc.duration_sec <= 0.0) continue;
                const int clip_x = static_cast<int>(std::round(cc.start_sec * pixels_per_sec_));
                const int clip_w = std::max(4, static_cast<int>(std::round(cc.duration_sec * pixels_per_sec_)));
                const QRect clip_rect(clip_x, y0 + 5, clip_w, rh - 10);
                if (clip_rect.right() < vis.x() || clip_rect.left() > vis.right()) continue;
                const bool is_selected =
                    (static_cast<int>(i) == selected_lane_ &&
                     static_cast<int>(ci) == selected_clip_);
                int64_t fin_s = cc.fade_in_samples;
                int64_t fout_s = cc.fade_out_samples;
                if (is_selected && fade_dragging_ && fade_drag_override_ >= 0) {
                    if (fade_drag_tail_) fout_s = fade_drag_override_;
                    else fin_s = fade_drag_override_;
                }
                const int fin_px = cc.length_samples > 0
                                       ? static_cast<int>(clip_w * fin_s / cc.length_samples)
                                       : 0;
                const int fout_px = cc.length_samples > 0
                                        ? static_cast<int>(clip_w * fout_s / cc.length_samples)
                                        : 0;
                auto draw_fade_and_handles = [&]() {
                    const int top = clip_rect.top();
                    const int mid = clip_rect.center().y();
                    if (fin_px > 1) {
                        QPolygonF tri;
                        tri << QPointF(clip_x, top) << QPointF(clip_x + fin_px, top)
                            << QPointF(clip_x, mid);
                        QPainterPath tri_path;
                        tri_path.addPolygon(tri);
                        p.fillPath(tri_path, QColor(0, 0, 0, 110));
                        p.setPen(QColor(255, 255, 255, 170));
                        p.drawLine(QPointF(clip_x, mid), QPointF(clip_x + fin_px, top));
                    }
                    if (fout_px > 1) {
                        QPolygonF tri;
                        tri << QPointF(clip_x + clip_w - fout_px, top)
                            << QPointF(clip_x + clip_w, top) << QPointF(clip_x + clip_w, mid);
                        QPainterPath tri_path;
                        tri_path.addPolygon(tri);
                        p.fillPath(tri_path, QColor(0, 0, 0, 110));
                        p.setPen(QColor(255, 255, 255, 170));
                        p.drawLine(QPointF(clip_x + clip_w - fout_px, top),
                                   QPointF(clip_x + clip_w, mid));
                    }
                    if (is_selected) {
                        const int hs = 9;
                        auto draw_handle = [&](int cx) {
                            const QRect hr(cx - hs / 2, top - hs / 2, hs, hs);
                            p.fillRect(hr, QColor(255, 255, 255));
                            p.setPen(QColor(20, 20, 20));
                            p.drawRect(hr);
                        };
                        draw_handle(clip_x + fin_px);
                        draw_handle(clip_x + clip_w - fout_px);
                    }
                };
                QColor fill = lane.color;
                fill.setAlpha(is_selected ? 120 : 55);
                p.fillRect(clip_rect, fill);
                const QPen border_pen = is_selected ? QPen(QColor(255, 215, 94), 2)
                                                    : QPen(lane.color, 1);
                if (spectrogram_mode_ && !cc.spec_image.isNull()) {
                    p.drawImage(clip_rect, cc.spec_image);
                    p.setPen(border_pen);
                    p.drawRect(clip_rect);
                    draw_fade_and_handles();
                    continue;
                }
                p.setPen(border_pen);
                p.drawRect(clip_rect);

                int mid_y = clip_rect.center().y();
                int half_h = (clip_rect.height() - 6) / 2;
                p.setPen(lane.color.lighter(130));
                constexpr double kBinsPerSec = 200.0;
                const int px0 = std::max(0, vis.x() - clip_x);
                const int px1 = std::min(clip_w, vis.right() - clip_x + 1);
                for (int px = px0; px < px1; ++px) {
                    double sec = static_cast<double>(px) / pixels_per_sec_;
                    size_t bin = static_cast<size_t>(sec * kBinsPerSec);
                    if (bin < cc.wave_peaks.size()) {
                        int amp = static_cast<int>(std::clamp(cc.wave_peaks[bin], 0.0f, 1.0f) * half_h);
                        p.drawLine(clip_x + px, mid_y - amp, clip_x + px, mid_y + amp);
                    }
                }
                draw_fade_and_handles();
            }
        }
    }

    // ---- 2b. Bar/beat grid (musical positions from the tempo map) ----
    std::vector<std::pair<int, int>> bar_numbers;
    if (engine_ && !conductor_.time_signatures.empty() && pixels_per_sec_ > 0) {
        const double sec1 = static_cast<double>(vis.right() + 1) / pixels_per_sec_;
        const int64_t ppqn = std::max<int64_t>(1, conductor_.ppqn);
        const auto& sigs = conductor_.time_signatures;
        int bar_num = 1;
        bool done = false;
        for (size_t si = 0; si < sigs.size() && !done; ++si) {
            const int64_t seg_start = sigs[si].tick;
            const int64_t seg_end = (si + 1 < sigs.size()) ? sigs[si + 1].tick : INT64_MAX / 4;
            const int64_t den = std::max<int64_t>(1, sigs[si].denominator);
            const int64_t beat_len = std::max<int64_t>(1, ppqn * 4 / den);
            const int64_t bar_len = beat_len * std::max<int64_t>(1, sigs[si].numerator);
            for (int64_t bt = seg_start; bt < seg_end; bt += bar_len, ++bar_num) {
                const double bsec = conductor_.tickToSeconds(bt);
                if (bsec > sec1) { done = true; break; }
                const int bx = static_cast<int>(std::round(bsec * pixels_per_sec_));
                // Beat lines inside this bar (faint)
                p.setPen(QColor(52, 58, 68));
                for (int64_t beat = bt + beat_len; beat < bt + bar_len; beat += beat_len) {
                    const int x = static_cast<int>(std::round(conductor_.tickToSeconds(beat) * pixels_per_sec_));
                    if (x >= vis.x() && x <= vis.right())
                        p.drawLine(x, kRulerHeight, x, height());
                }
                // Bar line (stronger). Bar numbers are collected here and
                // drawn in the pinned ruler overlay below (at the viewport
                // top strip), not at fixed widget y.
                if (bx >= vis.x() && bx <= vis.right()) {
                    p.setPen(QColor(105, 116, 132));
                    p.drawLine(bx, kRulerHeight, bx, height());
                }
                bar_numbers.push_back({bx, bar_num});
            }
        }
    }

    // ---- 2c. Pinned ruler overlay (fixed to the viewport top, aligned
    // with the MIX TRACK VIEW header; does not scroll with the lanes) ----
    {
        const int ry = v_scroll_offset_;
        p.fillRect(0, ry, width(), kRulerHeight, QColor(36, 40, 48));
        p.setPen(QColor(70, 76, 88));
        p.drawLine(0, ry + kRulerHeight - 1, width(), ry + kRulerHeight - 1);

        double sec_step = (pixels_per_sec_ >= 80.0) ? 0.5 : 1.0;
        QFont rf = font();
        rf.setPointSize(8);
        p.setFont(rf);

        // Seconds row (bottom strip row): ticks + labels every 5 s.
        p.setPen(QColor(52, 58, 68));
        p.drawLine(0, ry + 21, width(), ry + 21);
        const double s_begin = std::max(0.0, std::floor((vis.x() / pixels_per_sec_) / sec_step) * sec_step);
        for (double s = s_begin; s * pixels_per_sec_ < vis.right() + 1; s += sec_step) {
            int x = static_cast<int>(std::round(s * pixels_per_sec_));
            bool major = (std::fabs(s - std::round(s)) < 1e-4);
            p.setPen(QColor(150, 158, 170));
            p.drawLine(x, ry + (major ? 24 : 33), x, ry + kRulerHeight - 1);
            if (major && std::fmod(s, 5.0) < 1e-4) {
                p.drawText(x + 3, ry + 36, QString::number(s, 'f', 0) + "s");
            }
        }

        // Bar numbers (top strip row). Redrawn whenever their glyphs
        // intersect the exposed rect, even if the bar line itself is just
        // outside it (playhead column repaints would otherwise eat digits).
        p.setPen(QColor(190, 200, 215));
        for (const auto& [bx, bar_num] : bar_numbers) {
            const QString num = QString::number(bar_num);
            const int tw = p.fontMetrics().horizontalAdvance(num);
            if (bx + 3 > vis.right() || bx + 3 + tw < vis.x()) continue;
            p.drawText(bx + 3, ry + 14, num);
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
    if (event->button() == Qt::RightButton) {
        const int lane_idx = laneAtY(event->pos().y());
        int64_t sample = 0;
        int clip_idx = -1;
        const double sec = std::max(0.0, static_cast<double>(event->pos().x()) / pixels_per_sec_);
        if (engine_ && engine_->sampleRate() > 0) {
            sample = static_cast<int64_t>(std::llround(sec * static_cast<double>(engine_->sampleRate())));
        }
        if (lane_idx >= 0 && lane_idx < static_cast<int>(lanes_.size()) &&
            lanes_[static_cast<size_t>(lane_idx)].kind == TrackKind::Audio) {
            const auto& clips = lanes_[static_cast<size_t>(lane_idx)].clips;
            for (size_t ci = 0; ci < clips.size(); ++ci) {
                if (sec >= clips[ci].start_sec &&
                    sec < clips[ci].start_sec + clips[ci].duration_sec) {
                    clip_idx = static_cast<int>(ci);
                    break;
                }
            }
        }
        emit laneContextMenuRequested(lane_idx, clip_idx, event->globalPos(), sample);
        return;
    }
    if (event->button() == Qt::LeftButton) {
        // Dragging a selected clip's fade handle wins over seek/select:
        // the small squares on the clip's top corners are the fade-in end
        // (left) and fade-out start (right) points.
        if (selected_lane_ >= 0 && selected_lane_ < static_cast<int>(lanes_.size()) &&
            selected_clip_ >= 0) {
            const auto& lane = lanes_[static_cast<size_t>(selected_lane_)];
            if (lane.kind == TrackKind::Audio &&
                selected_clip_ < static_cast<int>(lane.clips.size())) {
                const auto& cc = lane.clips[static_cast<size_t>(selected_clip_)];
                if (cc.duration_sec > 0.0 && cc.length_samples > 0) {
                    const int y0 = laneTopY(selected_lane_);
                    const int clip_x = static_cast<int>(std::round(cc.start_sec * pixels_per_sec_));
                    const int clip_w = std::max(4, static_cast<int>(std::round(cc.duration_sec * pixels_per_sec_)));
                    const int top = y0 + 5;
                    const int fin_px = static_cast<int>(clip_w * cc.fade_in_samples / cc.length_samples);
                    const int fout_px = static_cast<int>(clip_w * cc.fade_out_samples / cc.length_samples);
                    const int hs = 9;
                    auto in_handle = [&](int cx) {
                        return QRect(cx - hs / 2 - 2, top - hs / 2 - 2, hs + 4, hs + 4)
                            .contains(event->pos());
                    };
                    if (in_handle(clip_x + fin_px)) {
                        fade_dragging_ = true;
                        fade_drag_tail_ = false;
                        fade_drag_override_ = cc.fade_in_samples;
                        event->accept();
                        return;
                    }
                    if (in_handle(clip_x + clip_w - fout_px)) {
                        fade_dragging_ = true;
                        fade_drag_tail_ = true;
                        fade_drag_override_ = cc.fade_out_samples;
                        event->accept();
                        return;
                    }
                }
            }
        }
        // Select the waveform clip under the cursor (for highlight and
        // fade handles), then seek as before.
        const int lane_idx = laneAtY(event->pos().y());
        selected_lane_ = -1;
        selected_clip_ = -1;
        if (lane_idx >= 0 && lane_idx < static_cast<int>(lanes_.size()) &&
            lanes_[static_cast<size_t>(lane_idx)].kind == TrackKind::Audio) {
            const double sec = std::max(0.0, static_cast<double>(event->pos().x()) / pixels_per_sec_);
            const auto& clips = lanes_[static_cast<size_t>(lane_idx)].clips;
            for (size_t ci = 0; ci < clips.size(); ++ci) {
                if (sec >= clips[ci].start_sec &&
                    sec < clips[ci].start_sec + clips[ci].duration_sec) {
                    selected_lane_ = lane_idx;
                    selected_clip_ = static_cast<int>(ci);
                    break;
                }
            }
        }
        update();
        seekAtX(event->pos().x());
    }
}

void TimelineWidget::mouseMoveEvent(QMouseEvent* event) {
    if (fade_dragging_) {
        if (selected_lane_ >= 0 && selected_lane_ < static_cast<int>(lanes_.size()) &&
            selected_clip_ >= 0 && engine_ && engine_->sampleRate() > 0) {
            const auto& lane = lanes_[static_cast<size_t>(selected_lane_)];
            if (selected_clip_ < static_cast<int>(lane.clips.size())) {
                const auto& cc = lane.clips[static_cast<size_t>(selected_clip_)];
                if (cc.length_samples > 0) {
                    const double sec = std::max(0.0, static_cast<double>(event->pos().x()) / pixels_per_sec_);
                    const int64_t sample = static_cast<int64_t>(
                        std::llround(sec * static_cast<double>(engine_->sampleRate())));
                    if (fade_drag_tail_) {
                        fade_drag_override_ = std::clamp<int64_t>(
                            cc.start_sample + cc.length_samples - sample, 0, cc.length_samples);
                    } else {
                        fade_drag_override_ = std::clamp<int64_t>(
                            sample - cc.start_sample, 0, cc.length_samples);
                    }
                }
            }
        }
        update();
        return;
    }
    if (event->buttons() & Qt::LeftButton) {
        seekAtX(event->pos().x());
    }
}

void TimelineWidget::mouseReleaseEvent(QMouseEvent* event) {
    if (fade_dragging_ && event->button() == Qt::LeftButton) {
        fade_dragging_ = false;
        if (selected_lane_ >= 0 && selected_lane_ < static_cast<int>(lanes_.size()) &&
            selected_clip_ >= 0) {
            const auto& lane = lanes_[static_cast<size_t>(selected_lane_)];
            if (selected_clip_ < static_cast<int>(lane.clips.size())) {
                const auto& cc = lane.clips[static_cast<size_t>(selected_clip_)];
                const int64_t fin = fade_drag_tail_ ? cc.fade_in_samples : fade_drag_override_;
                const int64_t fout = fade_drag_tail_ ? fade_drag_override_ : cc.fade_out_samples;
                emit clipFadeChanged(QString::fromStdString(lane.track_id), selected_clip_,
                                     std::max<int64_t>(0, fin), std::max<int64_t>(0, fout));
            }
        }
        fade_drag_override_ = -1;
        update();
    }
    QWidget::mouseReleaseEvent(event);
}

} // namespace ethdaw
