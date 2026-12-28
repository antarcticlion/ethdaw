#include "engine/audio_output.hpp"
#include "core/app_info.hpp"

#if defined(__linux__)
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

// Auto-detect miniaudio.h if user placed it in third_party/miniaudio.h or include path
#if defined(ETHDAW_USE_MINIAUDIO)
    #define ETHDAW_HAS_MINIAUDIO 1
#elif defined(__has_include)
    #if __has_include("miniaudio.h")
        #define ETHDAW_HAS_MINIAUDIO 1
    #elif __has_include("third_party/miniaudio.h")
        #define ETHDAW_HAS_MINIAUDIO 1
        #define ETHDAW_MINIAUDIO_THIRD_PARTY 1
    #endif
#endif

#if defined(ETHDAW_HAS_MINIAUDIO)
    #define MINIAUDIO_IMPLEMENTATION
    #define MA_NO_DECODING
    #define MA_NO_ENCODING
    #if defined(ETHDAW_MINIAUDIO_THIRD_PARTY)
        #include "third_party/miniaudio.h"
    #else
        #include "miniaudio.h"
    #endif
#endif

#if defined(__linux__)
    #include <dlfcn.h>
#elif defined(_WIN32)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
    #include <mmsystem.h>
#endif

namespace ethdaw {

struct AudioOutputDevice::BackendImpl {
    std::thread worker;
#if defined(ETHDAW_HAS_MINIAUDIO)
    ma_device ma_dev{};
    bool ma_active = false;
#endif
#if defined(__linux__)
    void* dl_handle = nullptr;
    void* pa_conn = nullptr;
    void* alsa_pcm = nullptr;
#endif
};

AudioOutputDevice::AudioOutputDevice() : impl_(std::make_unique<BackendImpl>()) {}

AudioOutputDevice::~AudioOutputDevice() {
    stop();
}

void AudioOutputDevice::pullInterleavedBlock(float* interleaved_out, uint32_t num_frames) {
    uint32_t dev_ch = config_.device_channels;
    if (!engine_ || num_frames == 0 || dev_ch == 0) {
        if (interleaved_out) std::fill(interleaved_out, interleaved_out + num_frames * dev_ch, 0.0f);
        return;
    }

    engine_->processBlock(block_master_, num_frames, /*force_active=*/false);
    uint32_t m_ch = static_cast<uint32_t>(block_master_.numChannels());

    if (dev_ch == 2 && m_ch != 2) {
        if (downmix_l_.size() < num_frames) {
            downmix_l_.resize(num_frames);
            downmix_r_.resize(num_frames);
        }
        Downmixer::downmixToStereo(block_master_, num_frames,
                                   downmix_l_.data(), downmix_r_.data(), config_.downmix_options);
        for (uint32_t f = 0; f < num_frames; ++f) {
            interleaved_out[f * 2 + 0] = std::clamp(downmix_l_[f], -1.0f, 1.0f);
            interleaved_out[f * 2 + 1] = std::clamp(downmix_r_[f], -1.0f, 1.0f);
        }
    } else if (dev_ch == 1 && m_ch > 1) {
        if (downmix_l_.size() < num_frames) {
            downmix_l_.resize(num_frames);
            downmix_r_.resize(num_frames);
        }
        Downmixer::downmixToStereo(block_master_, num_frames,
                                   downmix_l_.data(), downmix_r_.data(), config_.downmix_options);
        for (uint32_t f = 0; f < num_frames; ++f) {
            interleaved_out[f] = std::clamp(0.5f * (downmix_l_[f] + downmix_r_[f]), -1.0f, 1.0f);
        }
    } else {
        uint32_t copy_ch = std::min(dev_ch, m_ch);
        for (uint32_t f = 0; f < num_frames; ++f) {
            for (uint32_t c = 0; c < copy_ch; ++c) {
                interleaved_out[f * dev_ch + c] = std::clamp(block_master_.channels[c][f], -1.0f, 1.0f);
            }
            for (uint32_t c = copy_ch; c < dev_ch; ++c) {
                interleaved_out[f * dev_ch + c] = 0.0f;
            }
        }
    }
    frames_delivered_.fetch_add(num_frames, std::memory_order_release);
}

#if defined(ETHDAW_HAS_MINIAUDIO)
static void maDataCallback(ma_device* pDevice, void* pOutput, const void* pInput, ma_uint32 frameCount) {
    (void)pInput;
    auto* self = static_cast<AudioOutputDevice*>(pDevice->pUserData);
    self->pullInterleavedBlock(static_cast<float*>(pOutput), static_cast<uint32_t>(frameCount));
}
#endif

Result AudioOutputDevice::start(MixerEngine* engine, const AudioOutputConfig& cfg) {
    if (!engine) return Result::fail("Null MixerEngine");
    stop();

    engine_ = engine;
    config_ = cfg;
    if (config_.sample_rate == 0) config_.sample_rate = engine->sampleRate();
    if (config_.device_channels == 0) config_.device_channels = 2;
    if (config_.period_frames < 64) config_.period_frames = 512;

    block_master_.allocate(engine->masterChannels(), config_.period_frames,
                           engine->sampleRate(), engine->masterLayout(),
                           engine->project().master_bus.channel_mask);
    downmix_l_.assign(config_.period_frames, 0.0f);
    downmix_r_.assign(config_.period_frames, 0.0f);
    frames_delivered_.store(0, std::memory_order_release);
    output_latency_frames_.store(0, std::memory_order_release);

    // 1. miniaudio backend (preferred when third_party/miniaudio.h is available)
#if defined(ETHDAW_HAS_MINIAUDIO)
    if (config_.backend == AudioBackendPreference::Auto ||
        config_.backend == AudioBackendPreference::Miniaudio) {
        ma_device_config mcfg = ma_device_config_init(ma_device_type_playback);
        mcfg.playback.format = ma_format_f32;
        mcfg.playback.channels = config_.device_channels;
        mcfg.sampleRate = config_.sample_rate;
        mcfg.periodSizeInFrames = config_.period_frames;
        mcfg.dataCallback = maDataCallback;
        mcfg.pUserData = this;

        if (ma_device_init(nullptr, &mcfg, &impl_->ma_dev) == MA_SUCCESS) {
            if (ma_device_start(&impl_->ma_dev) == MA_SUCCESS) {
                impl_->ma_active = true;
                running_.store(true, std::memory_order_release);
                active_backend_name_ = "miniaudio";
                return Result::success();
            }
            ma_device_uninit(&impl_->ma_dev);
        }
        if (config_.backend == AudioBackendPreference::Miniaudio) {
            return Result::fail("miniaudio device failed to start");
        }
    }
#else
    if (config_.backend == AudioBackendPreference::Miniaudio) {
        return Result::fail("Built without miniaudio.h (place miniaudio.h in third_party/ and rebuild)");
    }
#endif

    // 2. Linux / WSL2 native dynamic PulseAudio (libpulse-simple.so.0) via dlopen
#if defined(__linux__)
    if (config_.backend == AudioBackendPreference::Auto ||
        config_.backend == AudioBackendPreference::PulseAudio) {
        struct PaSampleSpec { int format; uint32_t rate; uint8_t channels; };
        struct PaBufferAttr {
            uint32_t maxlength; uint32_t tlength; uint32_t prebuf;
            uint32_t minreq; uint32_t fragsize;
        };
        using FnPaNew = void* (*)(const char*, const char*, int, const char*, const char*,
                                  const PaSampleSpec*, const void*, const PaBufferAttr*, int*);
        using FnPaWrite = int (*)(void*, const void*, size_t, int*);
        using FnPaFree = void (*)(void*);
        using FnPaGetLatency = uint64_t (*)(void*, int*); // pa_usec_t

        void* h = dlopen("libpulse-simple.so.0", RTLD_LAZY);
        if (h) {
            auto p_new   = reinterpret_cast<FnPaNew>(dlsym(h, "pa_simple_new"));
            auto p_write = reinterpret_cast<FnPaWrite>(dlsym(h, "pa_simple_write"));
            auto p_free  = reinterpret_cast<FnPaFree>(dlsym(h, "pa_simple_free"));
            auto p_latency = reinterpret_cast<FnPaGetLatency>(dlsym(h, "pa_simple_get_latency"));
            if (p_new && p_write && p_free) {
                PaSampleSpec ss{};
                ss.format = 5; // PA_SAMPLE_FLOAT32LE
                ss.rate = config_.sample_rate;
                ss.channels = static_cast<uint8_t>(config_.device_channels);

                PaBufferAttr ba{};
                uint32_t bytes_per_period = config_.period_frames * config_.device_channels * sizeof(float);
                // Server buffer ~340 ms @48k: measured block render spikes
                // (p99 > one 512-frame period in dense sections) drained the
                // old 43 ms buffer and caused audible dropouts. The worker
                // additionally paces pulls by wall clock (below) so audio can
                // never pile up seconds-deep in downstream sink queues, and
                // pa_simple_write blocks once this buffer is full.
                // Remaining lag is compensated in the UI via
                // pa_simple_get_latency (see outputLatencyFrames()).
                uint32_t tlength_frames = std::max<uint32_t>(config_.period_frames * 32u, 16384u);
                ba.maxlength = 0xFFFFFFFFu;
                ba.tlength   = tlength_frames * config_.device_channels * sizeof(float);
                ba.prebuf    = 0xFFFFFFFFu;
                ba.minreq    = bytes_per_period;
                ba.fragsize  = bytes_per_period;

                int pa_err = 0;
                // PA_STREAM_PLAYBACK = 1
                void* conn = p_new(nullptr, kAudioClient, 1, nullptr, "Master Out", &ss, nullptr, &ba, &pa_err);
                if (conn) {
                    impl_->dl_handle = h;
                    impl_->pa_conn = conn;
                    running_.store(true, std::memory_order_release);
                    active_backend_name_ = "PulseAudio (dlopen)";
                    impl_->worker = std::thread([this, p_write, p_free, p_latency]() {
                        // Best effort: raise this worker's priority so a busy
                        // GUI/XWayland main thread cannot delay block pulls.
                        // (May be denied without privileges; harmless then.)
                        setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), -10);
                        std::vector<float> inter(config_.period_frames * config_.device_channels, 0.0f);
                        int err = 0;
                        uint64_t block_no = 0;
                        // Realtime pacing: pull/render one block per period by
                        // wall clock. Some sinks (e.g. WSLg RDPSink) accept
                        // audio into deep queues without blocking, so an
                        // unpaced worker renders ahead at CPU pace and the
                        // audible lag grows by seconds. Never burst to catch
                        // up when behind; reset the deadline instead.
                        const auto period = std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                            std::chrono::duration<double>(static_cast<double>(config_.period_frames) /
                                                          static_cast<double>(config_.sample_rate)));
                        auto deadline = std::chrono::steady_clock::now() + period;
                        while (running_.load(std::memory_order_acquire)) {
                            pullInterleavedBlock(inter.data(), config_.period_frames);
                            if (p_write(impl_->pa_conn, inter.data(),
                                        inter.size() * sizeof(float), &err) < 0) {
                                break;
                            }
                            if (p_latency && (block_no++ % 4u) == 0u) {
                                const uint64_t usec = p_latency(impl_->pa_conn, &err);
                                if (usec != UINT64_MAX && config_.sample_rate > 0) {
                                    const uint64_t frames = usec * config_.sample_rate / 1000000ull;
                                    output_latency_frames_.store(frames, std::memory_order_release);
                                }
                            }
                            deadline += period;
                            const auto now = std::chrono::steady_clock::now();
                            if (deadline > now) {
                                std::this_thread::sleep_until(deadline);
                            } else if (now > deadline + period) {
                                deadline = now + period; // behind: reset, never burst
                            }
                        }
                        p_free(impl_->pa_conn);
                        impl_->pa_conn = nullptr;
                    });
                    return Result::success();
                }
            }
            dlclose(h);
        }
        if (config_.backend == AudioBackendPreference::PulseAudio) {
            return Result::fail("PulseAudio (libpulse-simple.so.0) unavailable");
        }
    }

    // 3. Linux native dynamic ALSA (libasound.so.2) via dlopen
    if (config_.backend == AudioBackendPreference::Auto ||
        config_.backend == AudioBackendPreference::Alsa) {
        using FnOpen = int (*)(void**, const char*, int, int);
        using FnSetParams = int (*)(void*, int, int, unsigned int, unsigned int, int, unsigned int);
        using FnWriteI = long (*)(void*, const void*, unsigned long);
        using FnPrepare = int (*)(void*);
        using FnClose = int (*)(void*);
        using FnDelay = int (*)(void*, long*);

        void* h = dlopen("libasound.so.2", RTLD_LAZY);
        if (h) {
            auto f_open = reinterpret_cast<FnOpen>(dlsym(h, "snd_pcm_open"));
            auto f_set  = reinterpret_cast<FnSetParams>(dlsym(h, "snd_pcm_set_params"));
            auto f_wr   = reinterpret_cast<FnWriteI>(dlsym(h, "snd_pcm_writei"));
            auto f_prep = reinterpret_cast<FnPrepare>(dlsym(h, "snd_pcm_prepare"));
            auto f_cls  = reinterpret_cast<FnClose>(dlsym(h, "snd_pcm_close"));
            auto f_delay = reinterpret_cast<FnDelay>(dlsym(h, "snd_pcm_delay"));
            if (f_open && f_set && f_wr && f_prep && f_cls) {
                void* pcm = nullptr;
                // SND_PCM_STREAM_PLAYBACK = 0
                if (f_open(&pcm, "default", 0, 0) >= 0) {
                    // SND_PCM_FORMAT_FLOAT_LE = 14, SND_PCM_ACCESS_RW_INTERLEAVED = 3
                    if (f_set(pcm, 14, 3, config_.device_channels, config_.sample_rate, 1, 50000) >= 0) {
                        impl_->dl_handle = h;
                        impl_->alsa_pcm = pcm;
                        running_.store(true, std::memory_order_release);
                        active_backend_name_ = "ALSA (dlopen)";
                        impl_->worker = std::thread([this, f_wr, f_prep, f_cls, f_delay]() {
                            std::vector<float> inter(config_.period_frames * config_.device_channels, 0.0f);
                            uint64_t block_no = 0;
                            while (running_.load(std::memory_order_acquire)) {
                                pullInterleavedBlock(inter.data(), config_.period_frames);
                                long r = f_wr(impl_->alsa_pcm, inter.data(), config_.period_frames);
                                if (r < 0) f_prep(impl_->alsa_pcm);
                                if (f_delay && (block_no++ % 4u) == 0u) {
                                    long delay_frames = 0;
                                    if (f_delay(impl_->alsa_pcm, &delay_frames) == 0 && delay_frames > 0)
                                        output_latency_frames_.store(static_cast<uint64_t>(delay_frames),
                                                                      std::memory_order_release);
                                }
                            }
                            f_cls(impl_->alsa_pcm);
                            impl_->alsa_pcm = nullptr;
                        });
                        return Result::success();
                    }
                    f_cls(pcm);
                }
            }
            dlclose(h);
        }
        if (config_.backend == AudioBackendPreference::Alsa) {
            return Result::fail("ALSA (libasound.so.2) unavailable");
        }
    }
#endif

    // 4. Windows native WinMM fallback
#if defined(_WIN32)
    if (config_.backend == AudioBackendPreference::Auto ||
        config_.backend == AudioBackendPreference::WinMM) {
        WAVEFORMATEX wfx{};
        wfx.wFormatTag = WAVE_FORMAT_PCM;
        wfx.nChannels = static_cast<WORD>(config_.device_channels);
        wfx.nSamplesPerSec = config_.sample_rate;
        wfx.wBitsPerSample = 16;
        wfx.nBlockAlign = static_cast<WORD>(wfx.nChannels * 2);
        wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;

        HWAVEOUT hwo = nullptr;
        if (waveOutOpen(&hwo, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL) == MMSYSERR_NOERROR) {
            running_.store(true, std::memory_order_release);
            active_backend_name_ = "WinMM (waveOut)";
            impl_->worker = std::thread([this, hwo]() {
                constexpr int kNumBufs = 4;
                size_t samples_per_buf = config_.period_frames * config_.device_channels;
                std::vector<float> fbuf(samples_per_buf);
                std::vector<std::vector<int16_t>> ibufs(kNumBufs, std::vector<int16_t>(samples_per_buf));
                std::vector<WAVEHDR> hdrs(kNumBufs);
                for (int i = 0; i < kNumBufs; ++i) {
                    std::memset(&hdrs[i], 0, sizeof(WAVEHDR));
                    hdrs[i].lpData = reinterpret_cast<LPSTR>(ibufs[i].data());
                    hdrs[i].dwBufferLength = static_cast<DWORD>(samples_per_buf * sizeof(int16_t));
                    waveOutPrepareHeader(hwo, &hdrs[i], sizeof(WAVEHDR));
                    hdrs[i].dwFlags |= WHDR_DONE;
                }
                int idx = 0;
                while (running_.load(std::memory_order_acquire)) {
                    if (hdrs[idx].dwFlags & WHDR_DONE) {
                        pullInterleavedBlock(fbuf.data(), config_.period_frames);
                        for (size_t s = 0; s < samples_per_buf; ++s) {
                            int32_t v = static_cast<int32_t>(std::lrint(std::clamp(fbuf[s], -1.0f, 1.0f) * 32767.0f));
                            ibufs[idx][s] = static_cast<int16_t>(std::clamp(v, -32768, 32767));
                        }
                        hdrs[idx].dwFlags &= ~WHDR_DONE;
                        waveOutWrite(hwo, &hdrs[idx], sizeof(WAVEHDR));
                        idx = (idx + 1) % kNumBufs;
                    } else {
                        std::this_thread::sleep_for(std::chrono::milliseconds(2));
                    }
                }
                waveOutReset(hwo);
                for (int i = 0; i < kNumBufs; ++i) {
                    waveOutUnprepareHeader(hwo, &hdrs[i], sizeof(WAVEHDR));
                }
                waveOutClose(hwo);
            });
            return Result::success();
        }
        if (config_.backend == AudioBackendPreference::WinMM) {
            return Result::fail("WinMM waveOutOpen failed");
        }
    }
#endif

    // 5. Null / Timed-Clock Audio Backend (headless / CI / fallback)
    if (config_.backend == AudioBackendPreference::Auto ||
        config_.backend == AudioBackendPreference::Null) {
        running_.store(true, std::memory_order_release);
        active_backend_name_ = "Null (Timed Clock)";
        impl_->worker = std::thread([this]() {
            std::vector<float> inter(config_.period_frames * config_.device_channels, 0.0f);
            auto period_us = std::chrono::microseconds(
                static_cast<int64_t>((1000000.0 * config_.period_frames) / config_.sample_rate));
            auto next_tick = std::chrono::steady_clock::now();
            while (running_.load(std::memory_order_acquire)) {
                pullInterleavedBlock(inter.data(), config_.period_frames);
                next_tick += period_us;
                std::this_thread::sleep_until(next_tick);
            }
        });
        return Result::success();
    }

    return Result::fail("No audio output backend available");
}

void AudioOutputDevice::stop() {
    running_.store(false, std::memory_order_release);
#if defined(ETHDAW_HAS_MINIAUDIO)
    if (impl_->ma_active) {
        ma_device_uninit(&impl_->ma_dev);
        impl_->ma_active = false;
    }
#endif
    if (impl_->worker.joinable()) {
        impl_->worker.join();
    }
#if defined(__linux__)
    if (impl_->dl_handle) {
        dlclose(impl_->dl_handle);
        impl_->dl_handle = nullptr;
    }
#endif
    active_backend_name_ = "None";
}

} // namespace ethdaw
