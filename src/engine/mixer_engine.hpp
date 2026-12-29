#pragma once

#include "core/audio_buffer.hpp"
#include "core/audio_io.hpp"
#include "core/midi_types.hpp"
#include "core/project.hpp"
#include "core/types.hpp"
#include "engine/instrument.hpp"
#include "engine/surround_panner.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace ethdaw {

namespace vst3 {
class IPlugView;
}

struct ExportOptions {
    int64_t start_sample = 0;
    int64_t end_sample = -1;            // -1 = auto project length + tail_seconds
    double tail_seconds = 1.0;          // Extra tail for synth release when end_sample < 0
    uint32_t block_size = 512;
    AudioFileFormat file_format = AudioFileFormat::Auto;
    bool downmix_to_stereo = false;     // If true, bounce ITU-R stereo downmix instead of master bus layout
    DownmixOptions downmix_options;
    std::string only_track_id;          // If non-empty, render only this track (others muted for the bounce)
    std::vector<std::string> only_track_ids; // If non-empty, render only these tracks
    bool normalize_peak = false;        // Optional peak normalization
    float normalize_target_db = -0.3f;
    bool soft_limiter = false;          // Optional tanh soft-clip safety limiter
};

struct RuntimeMidiTrack {
    std::string track_id;
    MidiDocument document;
    struct TimedEvent {
        int64_t sample = 0;
        MidiEvent event;
    };
    std::vector<TimedEvent> timeline; // Precomputed sample positions sorted ascending
};

struct RuntimeAudioTrack {
    static constexpr size_t kNoBuffer = ~size_t(0);
    std::string track_id;
    std::vector<AudioBuffer> buffers;   // Distinct clip files, resampled to project rate
    std::vector<size_t> clip_buffer;    // Parallel to Track::clips (kNoBuffer = missing)

    const AudioBuffer* primaryBuffer() const {
        if (clip_buffer.empty() || clip_buffer.front() == kNoBuffer ||
            clip_buffer.front() >= buffers.size()) return nullptr;
        return &buffers[clip_buffer.front()];
    }
    const AudioBuffer* clipBuffer(size_t idx) const {
        if (idx >= clip_buffer.size() || clip_buffer[idx] == kNoBuffer ||
            clip_buffer[idx] >= buffers.size()) return nullptr;
        return &buffers[clip_buffer[idx]];
    }
};

// Unified real-time & offline multichannel DAW mixing engine
class MixerEngine {
public:
    MixerEngine();
    ~MixerEngine();

    // Load project and all external SMF, WAV/FLAC, VST3 plugins, and .vststate files
    Result loadProject(const Project& project, uint32_t max_block_size = 512);

    // Non-fatal warnings from last loadProject() (e.g. missing VST3 fallback to BuiltinSynth)
    std::vector<std::string> loadWarnings() const;

    // Replace an instrument instance programmatically
    Result setInstrumentInstance(const std::string& instrument_id, std::unique_ptr<IInstrument> inst);

    // Thread-safe instrument inspection, parameter editing & VST3 state persistence
    bool isInstrumentVst3(const std::string& instrument_id) const;
    std::string instrumentDisplayName(const std::string& instrument_id) const;
    std::string instrumentChannelLabel(const std::string& instrument_id, int channel) const;
    std::vector<InstrumentParamInfo> getInstrumentParameters(const std::string& instrument_id) const;
    double getInstrumentParameter(const std::string& instrument_id, uint32_t param_id) const;
    bool setInstrumentParameter(const std::string& instrument_id, uint32_t param_id, double norm_value);
    std::string formatInstrumentParameter(const std::string& instrument_id, uint32_t param_id, double norm_value) const;
    Result saveInstrumentState(const std::string& instrument_id, const std::string& state_path) const;
    Result loadInstrumentState(const std::string& instrument_id, const std::string& state_path);
    Result saveAllVst3States();

    // Native GUI view hook (returns addRef'd IPlugView* or nullptr)
    vst3::IPlugView* createInstrumentPlugView(const std::string& instrument_id);

    // FX insert slots (track chains + master chain), keyed by FxSlot::id
    bool isFxVst3(const std::string& fx_id) const;
    std::string fxDisplayName(const std::string& fx_id) const;
    std::vector<InstrumentParamInfo> getFxParameters(const std::string& fx_id) const;
    double getFxParameter(const std::string& fx_id, uint32_t param_id) const;
    bool setFxParameter(const std::string& fx_id, uint32_t param_id, double norm_value);
    std::string formatFxParameter(const std::string& fx_id, uint32_t param_id, double norm_value) const;
    Result saveFxState(const std::string& fx_id, const std::string& state_path) const;
    Result loadFxState(const std::string& fx_id, const std::string& state_path);
    vst3::IPlugView* createFxPlugView(const std::string& fx_id);
    bool hasFxInstance(const std::string& fx_id) const;

    // Real-time live MIDI input injection (virtual PC keyboard & hardware MIDI controllers)
    void setLiveMonitorTrack(const std::string& track_id);
    std::string liveMonitorTrack() const;
    void pushLiveMidiEvent(const std::string& track_id, const MidiEvent& ev);
    void pushLiveMidiToMonitored(const MidiEvent& ev);

    // Update a track's MidiDocument in memory (used by Piano Roll / Score / Event List)
    Result updateMidiDocument(const std::string& track_id, const MidiDocument& doc);

    // Update a track's AudioBuffer in memory (used by Wave Editor)
    Result updateAudioBuffer(const std::string& track_id, const AudioBuffer& buf, int clip_idx = -1);

    // Read-only snapshots for GUI timeline / editors
    bool getMidiDocument(const std::string& track_id, MidiDocument& out) const;
    bool getAudioBuffer(const std::string& track_id, AudioBuffer& out) const;
    bool getAudioClipBuffer(const std::string& track_id, size_t clip_idx, AudioBuffer& out) const;

    // Live track mixer control (thread-safe)
    void setTrackVolumeDb(const std::string& track_id, float db);
    void setTrackPan(const std::string& track_id, float pan_x, float pan_y);
    void setTrackMute(const std::string& track_id, bool mute);
    // Global mute layer, independent of per-track mute flags (thread-safe).
    // Per-track muted tracks stay muted even when this is released.
    void setMuteAll(bool on) { mute_all_.store(on, std::memory_order_relaxed); }
    bool muteAll() const { return mute_all_.load(std::memory_order_relaxed); }
    void setTrackSelected(const std::string& track_id, bool selected);
    void setTrackSolo(const std::string& track_id, bool solo) { setTrackSelected(track_id, solo); }
    void setMasterVolumeDb(float db);

    // Transport control
    void play();
    void pause();
    void stop();
    void seekSample(int64_t sample_pos);
    void seekTick(int64_t tick);
    // Effective playback conductor (SMF tempo map when loaded, else project)
    TempoMap effectiveConductor() const;
    void setLoop(bool enabled, int64_t start_sample, int64_t end_sample);

    bool isPlaying() const { return playing_.load(std::memory_order_acquire); }
    // When true (default), instrument/FX plugins keep processing while the
    // transport is stopped so in-plugin auditions (e.g. Millefeuille
    // AUDITION button) and release tails remain audible. SMF playback and
    // audio tracks stay gated by the transport either way.
    void setProcessWhileStopped(bool on) { process_while_stopped_.store(on, std::memory_order_release); }
    bool processWhileStopped() const { return process_while_stopped_.load(std::memory_order_acquire); }
    int64_t playheadSample() const { return playhead_sample_.load(std::memory_order_acquire); }
    int64_t totalLengthSamples() const;

    const Project& project() const { return project_; }
    uint32_t sampleRate() const { return project_.sample_rate; }
    uint32_t masterChannels() const { return project_.master_bus.channels; }
    ChannelLayout masterLayout() const { return project_.master_bus.layout; }

    // Atomic peak metering (0.0 .. >1.0 linear)
    float getTrackPeak(size_t track_index) const;
    float getMasterPeak(uint32_t channel) const;
    void resetPeaks();

    // Process one audio block of `num_frames` into `master_out` (non-interleaved N-ch).
    void processBlock(AudioBuffer& master_out, uint32_t num_frames, bool force_active = false);

    // Offline rendering using the exact same processBlock() graph
    Result renderOffline(AudioBuffer& out_buffer, const ExportOptions& opt = ExportOptions{},
                         std::function<void(double progress_0_to_1)> progress_cb = nullptr);

    // Offline render + WAV/FLAC export
    Result exportToFile(const std::string& output_path, const ExportOptions& opt = ExportOptions{},
                        std::function<void(double progress_0_to_1)> progress_cb = nullptr);

    // Utility: linear-interpolated multichannel resampler
    static AudioBuffer resampleLinear(const AudioBuffer& src, uint32_t target_sr);

private:
    Project project_;
    uint32_t max_block_size_ = 512;

    mutable std::mutex mutex_;
    std::vector<std::string> load_warnings_;
    std::unordered_map<std::string, std::unique_ptr<IInstrument>> instruments_;
    std::unordered_map<std::string, std::unique_ptr<IInstrument>> fx_instances_;
    std::unordered_map<std::string, RuntimeMidiTrack> midi_tracks_;
    std::unordered_map<std::string, RuntimeAudioTrack> audio_tracks_;
    // Last sample at which each track had a note-on (for meter attribution
    // to tracks whose notes are still sounding, incl. between note-ons)
    std::map<size_t, int64_t> track_last_note_sample_;

    AudioBuffer scratch_synth_;
    AudioBuffer scratch_audio_;
    AudioBuffer scratch_fx_;

    // Per-block scratch (reused across blocks to avoid allocation in the
    // real-time path; only touched under mutex_)
    struct SlotGroupScratch {
        std::string instrument_id;
        std::vector<size_t> track_indices;
        std::vector<ScheduledMidiEvent> events;
    };
    std::vector<SlotGroupScratch> slot_scratch_;
    std::vector<char> contributed_scratch_;

    // Live MIDI input queue (drained during real-time processBlock, ignored during offline render)
    struct LiveMidiMsg {
        std::string track_id;
        MidiEvent event;
    };
    std::string live_monitor_track_id_;
    std::vector<LiveMidiMsg> live_midi_queue_;
    int64_t live_tail_samples_ = 0;
    int live_held_notes_ = 0;

    std::atomic<bool> mute_all_{false};
    std::atomic<bool> playing_{false};
    std::atomic<bool> process_while_stopped_{true};
    std::atomic<int64_t> playhead_sample_{0};
    std::atomic<bool> loop_enabled_{false};
    std::atomic<int64_t> loop_start_{0};
    std::atomic<int64_t> loop_end_{0};

    static constexpr size_t kMaxMeterTracks = 128;
    std::array<std::atomic<float>, kMaxMeterTracks> track_peaks_{};
    std::array<std::atomic<float>, 8> master_peaks_{};

    void rebuildMidiTimelineLocked(RuntimeMidiTrack& rmt);
    // totalLengthSamples() body without locking (caller must hold mutex_)
    int64_t totalLengthLocked() const;
    // Conductor governing playback timing: the SMF tempo map of the loaded
    // MIDI documents when present, otherwise the project conductor.
    const TempoMap& effectiveConductorLocked() const;
    void resetAllInstrumentsLocked();
    void allNotesOffLocked();
    void setAllInstrumentsOfflineLocked(bool offline);
    ProcessTransportInfo computeTransportInfoLocked(int64_t sample_pos, bool playing) const;
    void processBlockLocked(AudioBuffer& master_out, uint32_t num_frames, bool force_active);
};

} // namespace ethdaw
