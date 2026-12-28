#include "ui/wave_session.hpp"

#include <QUndoCommand>
#include <algorithm>
#include <cmath>

namespace ethdaw {

class WaveSnapshotCommand : public QUndoCommand {
public:
    WaveSnapshotCommand(WaveEditSession* session,
                        AudioBuffer before,
                        AudioBuffer after,
                        const QString& text)
        : QUndoCommand(text),
          session_(session),
          before_(std::move(before)),
          after_(std::move(after)) {}

    void undo() override {
        session_->applySnapshotInternal(before_);
    }

    void redo() override {
        session_->applySnapshotInternal(after_);
    }

private:
    WaveEditSession* session_;
    AudioBuffer before_;
    AudioBuffer after_;
};

WaveEditSession::WaveEditSession(const std::string& track_id,
                                 const std::string& track_name,
                                 const AudioBuffer& initial_buf,
                                 const std::string& file_path,
                                 QObject* parent)
    : QObject(parent),
      track_id_(track_id),
      track_name_(track_name),
      file_path_(file_path),
      buf_(initial_buf) {
    undo_stack_.setUndoLimit(40);
}

void WaveEditSession::applySnapshotInternal(const AudioBuffer& snap) {
    buf_ = snap;
    setDirty(!undo_stack_.isClean());
    emit bufferChanged();
}

void WaveEditSession::setDirty(bool d) {
    if (dirty_ != d) {
        dirty_ = d;
        emit dirtyChanged(dirty_);
    }
}

void WaveEditSession::setInitialBuffer(AudioBuffer buf) {
    buf_ = std::move(buf);
    emit bufferChanged();
}

void WaveEditSession::commitBuffer(AudioBuffer next, const QString& description) {
    AudioBuffer before = buf_;
    undo_stack_.push(new WaveSnapshotCommand(this, std::move(before), std::move(next), description));
}

void WaveEditSession::resolveRange(size_t& s, size_t& e) const {
    size_t n = buf_.numFrames();
    if (e <= s || s >= n) {
        s = 0;
        e = n;
    } else {
        e = std::min(e, n);
    }
}

void WaveEditSession::trim(size_t start_frame, size_t end_frame) {
    size_t n = buf_.numFrames();
    if (buf_.empty() || end_frame <= start_frame || start_frame >= n) return;
    end_frame = std::min(end_frame, n);
    size_t new_len = end_frame - start_frame;
    if (new_len == 0 || (start_frame == 0 && end_frame == n)) return;

    AudioBuffer next;
    next.allocate(static_cast<uint32_t>(buf_.numChannels()), new_len,
                  buf_.sample_rate, buf_.layout, buf_.channel_mask);
    next.source_bits_per_sample = buf_.source_bits_per_sample;
    for (size_t c = 0; c < buf_.numChannels(); ++c) {
        std::copy(buf_.channels[c].begin() + static_cast<ptrdiff_t>(start_frame),
                  buf_.channels[c].begin() + static_cast<ptrdiff_t>(end_frame),
                  next.channels[c].begin());
    }
    commitBuffer(std::move(next), "Trim Selection");
}

void WaveEditSession::deleteRange(size_t start_frame, size_t end_frame) {
    size_t n = buf_.numFrames();
    if (buf_.empty() || end_frame <= start_frame || start_frame >= n) return;
    end_frame = std::min(end_frame, n);
    size_t del_len = end_frame - start_frame;
    if (del_len == 0 || del_len >= n) return; // keep at least 1 frame

    size_t new_len = n - del_len;
    AudioBuffer next;
    next.allocate(static_cast<uint32_t>(buf_.numChannels()), new_len,
                  buf_.sample_rate, buf_.layout, buf_.channel_mask);
    next.source_bits_per_sample = buf_.source_bits_per_sample;
    for (size_t c = 0; c < buf_.numChannels(); ++c) {
        auto out_it = std::copy(buf_.channels[c].begin(),
                                buf_.channels[c].begin() + static_cast<ptrdiff_t>(start_frame),
                                next.channels[c].begin());
        std::copy(buf_.channels[c].begin() + static_cast<ptrdiff_t>(end_frame),
                  buf_.channels[c].end(),
                  out_it);
    }
    commitBuffer(std::move(next), "Delete Selection");
}

void WaveEditSession::silenceRange(size_t start_frame, size_t end_frame) {
    if (buf_.empty()) return;
    resolveRange(start_frame, end_frame);
    AudioBuffer next = buf_;
    for (size_t c = 0; c < next.numChannels(); ++c) {
        std::fill(next.channels[c].begin() + static_cast<ptrdiff_t>(start_frame),
                  next.channels[c].begin() + static_cast<ptrdiff_t>(end_frame), 0.0f);
    }
    commitBuffer(std::move(next), "Silence");
}

void WaveEditSession::fadeIn(size_t start_frame, size_t end_frame) {
    if (buf_.empty()) return;
    resolveRange(start_frame, end_frame);
    size_t len = end_frame - start_frame;
    if (len < 2) return;

    AudioBuffer next = buf_;
    for (size_t i = 0; i < len; ++i) {
        float g = static_cast<float>(i) / static_cast<float>(len - 1);
        for (size_t c = 0; c < next.numChannels(); ++c) {
            next.channels[c][start_frame + i] *= g;
        }
    }
    commitBuffer(std::move(next), "Fade In");
}

void WaveEditSession::fadeOut(size_t start_frame, size_t end_frame) {
    if (buf_.empty()) return;
    resolveRange(start_frame, end_frame);
    size_t len = end_frame - start_frame;
    if (len < 2) return;

    AudioBuffer next = buf_;
    for (size_t i = 0; i < len; ++i) {
        float g = static_cast<float>(len - 1 - i) / static_cast<float>(len - 1);
        for (size_t c = 0; c < next.numChannels(); ++c) {
            next.channels[c][start_frame + i] *= g;
        }
    }
    commitBuffer(std::move(next), "Fade Out");
}

void WaveEditSession::normalize(size_t start_frame, size_t end_frame, float target_db) {
    if (buf_.empty()) return;
    resolveRange(start_frame, end_frame);
    float pk = 0.0f;
    for (size_t c = 0; c < buf_.numChannels(); ++c) {
        for (size_t i = start_frame; i < end_frame; ++i) {
            pk = std::max(pk, std::fabs(buf_.channels[c][i]));
        }
    }
    if (pk < 1e-6f) return;

    // Linked gain across all 1..8 channels preserves spatial surround balance
    float scale = dbToLinear(target_db) / pk;
    AudioBuffer next = buf_;
    for (size_t c = 0; c < next.numChannels(); ++c) {
        for (size_t i = start_frame; i < end_frame; ++i) {
            next.channels[c][i] = std::clamp(next.channels[c][i] * scale, -1.0f, 1.0f);
        }
    }
    commitBuffer(std::move(next), QString("Normalize (%1 dBFS)").arg(target_db, 0, 'f', 1));
}

void WaveEditSession::applyGainDb(size_t start_frame, size_t end_frame, float gain_db) {
    if (buf_.empty() || std::fabs(gain_db) < 1e-4f) return;
    resolveRange(start_frame, end_frame);
    float scale = dbToLinear(gain_db);
    AudioBuffer next = buf_;
    for (size_t c = 0; c < next.numChannels(); ++c) {
        for (size_t i = start_frame; i < end_frame; ++i) {
            next.channels[c][i] = std::clamp(next.channels[c][i] * scale, -1.0f, 1.0f);
        }
    }
    commitBuffer(std::move(next), QString("Gain %1%2 dB").arg(gain_db > 0 ? "+" : "").arg(gain_db, 0, 'f', 1));
}

void WaveEditSession::reverseRange(size_t start_frame, size_t end_frame) {
    if (buf_.empty()) return;
    resolveRange(start_frame, end_frame);
    if (end_frame - start_frame < 2) return;
    AudioBuffer next = buf_;
    for (size_t c = 0; c < next.numChannels(); ++c) {
        std::reverse(next.channels[c].begin() + static_cast<ptrdiff_t>(start_frame),
                     next.channels[c].begin() + static_cast<ptrdiff_t>(end_frame));
    }
    commitBuffer(std::move(next), "Reverse");
}

void WaveEditSession::removeDcOffset(size_t start_frame, size_t end_frame) {
    if (buf_.empty()) return;
    resolveRange(start_frame, end_frame);
    size_t len = end_frame - start_frame;
    if (len == 0) return;
    AudioBuffer next = buf_;
    for (size_t c = 0; c < next.numChannels(); ++c) {
        double sum = 0.0;
        for (size_t i = start_frame; i < end_frame; ++i) sum += next.channels[c][i];
        float mean = static_cast<float>(sum / static_cast<double>(len));
        for (size_t i = start_frame; i < end_frame; ++i) {
            next.channels[c][i] = std::clamp(next.channels[c][i] - mean, -1.0f, 1.0f);
        }
    }
    commitBuffer(std::move(next), "Remove DC Offset");
}

Result WaveEditSession::saveToFile(const std::string& override_path, AudioFileFormat fmt) {
    std::string target = override_path.empty() ? file_path_ : override_path;
    if (target.empty()) {
        return Result::fail("No audio file path assigned to this wave track");
    }
    Result r = AudioIO::writeFile(target, buf_, fmt);
    if (r) {
        file_path_ = target;
        undo_stack_.setClean();
        setDirty(false);
    }
    return r;
}

} // namespace ethdaw
