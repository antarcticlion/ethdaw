#pragma once

#include "core/audio_buffer.hpp"
#include "core/types.hpp"
#include "engine/mixer_engine.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace ethdaw {

enum class AudioBackendPreference {
    Auto,       // miniaudio (if compiled in) -> PulseAudio (WSL2/Linux) / WinMM (Windows) -> ALSA -> Null
    Miniaudio,  // Requires ETHDAW_HAS_MINIAUDIO
    PulseAudio, // Linux/WSL2 libpulse-simple.so.0 via dlopen
    Alsa,       // Linux libasound.so.2 via dlopen
    WinMM,      // Windows waveOut
    Null        // Headless timed / deterministic test backend
};

struct AudioOutputConfig {
    uint32_t sample_rate = 48000;
    uint32_t device_channels = 2;  // 2ch Stereo monitor default (auto-downmixes 5.1/7.1 master bus)
    uint32_t period_frames = 512;
    AudioBackendPreference backend = AudioBackendPreference::Auto;
    DownmixOptions downmix_options;
};

// Cross-platform real-time audio output device driving MixerEngine.
// Supports miniaudio.h automatically when present in third_party/miniaudio.h,
// plus built-in zero-dependency PulseAudio/ALSA (dlopen) on Linux/WSL2 and WinMM on Windows.
class AudioOutputDevice {
public:
    AudioOutputDevice();
    ~AudioOutputDevice();

    Result start(MixerEngine* engine, const AudioOutputConfig& cfg = AudioOutputConfig{});
    void stop();

    bool isRunning() const { return running_.load(std::memory_order_acquire); }
    std::string activeBackendName() const { return active_backend_name_; }
    uint32_t deviceChannels() const { return config_.device_channels; }
    uint64_t framesDelivered() const { return frames_delivered_.load(std::memory_order_acquire); }
    // Frames already rendered by the engine but not yet audible (device/server
    // buffering). UI cursors should lag the engine playhead by this amount so
    // the cursor matches the sound actually heard.
    uint64_t outputLatencyFrames() const { return output_latency_frames_.load(std::memory_order_acquire); }

    // Pulls one interleaved float block (device_channels * num_frames) from engine with real-time downmix.
    // Exposed publicly for deterministic callback verification in tests.
    void pullInterleavedBlock(float* interleaved_out, uint32_t num_frames);

private:
    MixerEngine* engine_ = nullptr;
    AudioOutputConfig config_;
    std::string active_backend_name_ = "None";

    std::atomic<bool> running_{false};
    std::atomic<uint64_t> frames_delivered_{0};
    std::atomic<uint64_t> output_latency_frames_{0};

    AudioBuffer block_master_;
    std::vector<float> downmix_l_;
    std::vector<float> downmix_r_;

    // Platform backend state (pimpl)
    struct BackendImpl;
    std::unique_ptr<BackendImpl> impl_;
};

} // namespace ethdaw
