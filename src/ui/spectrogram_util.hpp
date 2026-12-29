#pragma once

#include "core/audio_buffer.hpp"

#include <QColor>
#include <QImage>

#include <vector>

namespace ethdaw {

// STFT magnitude spectrogram (Hann window, radix-2 FFT), dB-normalized
// against the global peak and clamped to [0,1] (0 = -90 dBFS rel. peak).
struct SpectrogramData {
    int fft_size = 2048;
    int hop = 512;
    int sample_rate = 48000;
    int frames = 0;
    int bins = 0;                 // fft_size / 2
    std::vector<float> db;        // frames * bins, row-major per frame

    double frameSeconds(int f) const {
        return sample_rate > 0 ? static_cast<double>(f) * hop / sample_rate : 0.0;
    }
    double durationSeconds() const {
        return frames > 0 ? frameSeconds(frames - 1) : 0.0;
    }
};

// Mono mixdown (channel average) of the whole buffer.
SpectrogramData computeSpectrogram(const AudioBuffer& buf, int fft_size = 2048, int hop = 512);
// Spectrogram of an already-mono signal.
SpectrogramData computeSpectrogramFromMono(const std::vector<float>& mono, int sample_rate,
                                           int fft_size = 2048, int hop = 512);

// Inferno-like gradient lookup for a normalized magnitude in [0,1].
QColor spectrogramColor(float v);

// Mono peak waveform thumbnail (used by export/freeze progress dialogs).
QImage renderMonoWaveformImage(const AudioBuffer& buf, int w, int h);

// Render the spectrogram for [start_sec, end_sec] into a w x h RGB888 image
// (log-frequency axis, 20 Hz .. Nyquist).
QImage renderSpectrogramImage(const SpectrogramData& d, double start_sec, double end_sec,
                              int w, int h);

} // namespace ethdaw
