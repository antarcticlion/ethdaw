#pragma once

#include "core/audio_buffer.hpp"
#include "core/audio_io.hpp"
#include "core/types.hpp"

#include <QObject>
#include <QString>
#include <QUndoStack>
#include <cstdint>
#include <string>

namespace ethdaw {

// Undoable multichannel (1..8ch) waveform editing session mapped to 1 Audio Track = 1 External File.
class WaveEditSession : public QObject {
    Q_OBJECT
public:
    WaveEditSession(const std::string& track_id,
                    const std::string& track_name,
                    const AudioBuffer& initial_buf,
                    const std::string& file_path = "",
                    QObject* parent = nullptr);

    const std::string& trackId() const { return track_id_; }
    const std::string& trackName() const { return track_name_; }
    const std::string& filePath() const { return file_path_; }
    int clipIndex() const { return clip_idx_; }
    void setClipIndex(int idx) { clip_idx_ = idx; }
    void setFilePath(const std::string& path) { file_path_ = path; }

    const AudioBuffer& buffer() const { return buf_; }
    void setInitialBuffer(AudioBuffer buf); // deferred load (window shown first)
    QUndoStack* undoStack() { return &undo_stack_; }
    bool isDirty() const { return dirty_; }

    // All editing ops act on [start_frame, end_frame); if invalid/empty, default to full buffer (except trim/delete)
    void trim(size_t start_frame, size_t end_frame);
    void deleteRange(size_t start_frame, size_t end_frame);
    void silenceRange(size_t start_frame, size_t end_frame);
    void fadeIn(size_t start_frame, size_t end_frame);
    void fadeOut(size_t start_frame, size_t end_frame);
    void normalize(size_t start_frame, size_t end_frame, float target_db = -0.3f);
    void applyGainDb(size_t start_frame, size_t end_frame, float gain_db);
    void reverseRange(size_t start_frame, size_t end_frame);
    void removeDcOffset(size_t start_frame, size_t end_frame);

    // Persist edited multichannel waveform back to external WAV / FLAC asset
    Result saveToFile(const std::string& override_path = "",
                      AudioFileFormat fmt = AudioFileFormat::Auto);

signals:
    void bufferChanged();
    void dirtyChanged(bool dirty);

private:
    friend class WaveSnapshotCommand;

    std::string track_id_;
    std::string track_name_;
    std::string file_path_;
    int clip_idx_ = 0;
    AudioBuffer buf_;
    QUndoStack undo_stack_;
    bool dirty_ = false;

    void commitBuffer(AudioBuffer next, const QString& description);
    void applySnapshotInternal(const AudioBuffer& snap);
    void setDirty(bool d);
    void resolveRange(size_t& s, size_t& e) const;
};

} // namespace ethdaw
