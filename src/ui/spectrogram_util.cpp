#include "ui/spectrogram_util.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>

namespace ethdaw {
namespace {

using Cplx = std::complex<float>;
constexpr float kPi = 3.14159265358979323846f;

// Iterative radix-2 FFT (size must be a power of two), in-place.
void fftInPlace(std::vector<Cplx>& a) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const float ang = -2.0f * kPi / static_cast<float>(len);
        const Cplx wn(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            Cplx w(1.0f, 0.0f);
            for (size_t k = 0; k < len / 2; ++k) {
                const Cplx u = a[i + k];
                const Cplx v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
                w *= wn;
            }
        }
    }
}

int nextPow2(int v) {
    int p = 1;
    while (p < v) p <<= 1;
    return p;
}

} // namespace

SpectrogramData computeSpectrogramFromMono(const std::vector<float>& mono, int sample_rate,
                                           int fft_size, int hop) {
    SpectrogramData d;
    d.sample_rate = sample_rate > 0 ? sample_rate : 48000;
    d.fft_size = nextPow2(std::max(64, fft_size));
    d.hop = std::max(16, hop);
    d.bins = d.fft_size / 2;
    if (mono.empty()) return d;
    d.frames = 1 + static_cast<int>(mono.size() / static_cast<size_t>(d.hop));
    d.db.assign(static_cast<size_t>(d.frames) * static_cast<size_t>(d.bins), 0.0f);

    std::vector<float> window(static_cast<size_t>(d.fft_size));
    for (int i = 0; i < d.fft_size; ++i) {
        window[static_cast<size_t>(i)] =
            0.5f * (1.0f - std::cos(2.0f * kPi * static_cast<float>(i) /
                                   static_cast<float>(d.fft_size - 1)));
    }

    std::vector<Cplx> buf(static_cast<size_t>(d.fft_size));
    std::vector<float> mag(static_cast<size_t>(d.frames) * static_cast<size_t>(d.bins));
    float peak = 0.0f;
    for (int f = 0; f < d.frames; ++f) {
        const size_t base = static_cast<size_t>(f) * static_cast<size_t>(d.hop);
        for (int i = 0; i < d.fft_size; ++i) {
            const size_t idx = base + static_cast<size_t>(i);
            const float s = (idx < mono.size()) ? mono[idx] : 0.0f;
            buf[static_cast<size_t>(i)] = Cplx(s * window[static_cast<size_t>(i)], 0.0f);
        }
        fftInPlace(buf);
        float* dst = &mag[static_cast<size_t>(f) * static_cast<size_t>(d.bins)];
        for (int b = 0; b < d.bins; ++b) {
            const float m = std::abs(buf[static_cast<size_t>(b)]) /
                            (0.5f * static_cast<float>(d.fft_size));
            dst[b] = m;
            peak = std::max(peak, m);
        }
    }
    if (peak <= 0.0f) return d;
    // -90 dB floor: most bins are quiet, skip the log10 for them entirely.
    const float thresh = peak * 3.1622776e-5f;
    for (size_t i = 0; i < mag.size(); ++i) {
        const float m = mag[i];
        if (m <= thresh) { d.db[i] = 0.0f; continue; }
        const float db = 20.0f * std::log10(m / peak);
        d.db[i] = std::clamp((db + 90.0f) / 90.0f, 0.0f, 1.0f);
    }
    return d;
}

SpectrogramData computeSpectrogram(const AudioBuffer& buf, int fft_size, int hop) {
    if (buf.empty() || buf.numChannels() == 0) return SpectrogramData{};
    const size_t nf = buf.numFrames();
    const float inv_ch = 1.0f / static_cast<float>(buf.numChannels());
    std::vector<float> mono(nf, 0.0f);
    for (uint32_t c = 0; c < buf.numChannels(); ++c) {
        const float* ch = buf.channels[c].data();
        for (size_t i = 0; i < nf; ++i) mono[i] += ch[i] * inv_ch;
    }
    return computeSpectrogramFromMono(mono, buf.sample_rate, fft_size, hop);
}

QImage renderMonoWaveformImage(const AudioBuffer& buf, int w, int h) {
    QImage img(std::max(1, w), std::max(1, h), QImage::Format_RGB888);
    img.fill(QColor(16, 19, 26));
    if (buf.empty() || w <= 0 || h <= 0) return img;
    const size_t nf = buf.numFrames();
    const int mid = h / 2;
    std::vector<float> amps(static_cast<size_t>(w), 0.0f);
    float global = 0.0f;
    for (int x = 0; x < w; ++x) {
        const size_t f0 = nf * static_cast<size_t>(x) / static_cast<size_t>(w);
        const size_t f1 = std::max(f0 + 1, nf * static_cast<size_t>(x + 1) /
                                               static_cast<size_t>(w));
        float amp = 0.0f;
        for (uint32_t c = 0; c < buf.numChannels(); ++c) {
            const float* ch = buf.channels[c].data();
            for (size_t f = f0; f < std::min(f1, nf); ++f) {
                amp = std::max(amp, std::fabs(ch[f]));
            }
        }
        amps[static_cast<size_t>(x)] = amp;
        global = std::max(global, amp);
    }
    if (global <= 0.0f) return img;
    const QColor col(103, 230, 220);
    const QColor center_col(70, 76, 88);
    for (int x = 0; x < w; ++x) {
        unsigned char* line = img.scanLine(mid);
        line[x * 3 + 0] = static_cast<unsigned char>(center_col.red());
        line[x * 3 + 1] = static_cast<unsigned char>(center_col.green());
        line[x * 3 + 2] = static_cast<unsigned char>(center_col.blue());
        const float a = amps[static_cast<size_t>(x)] / global;
        const int half = static_cast<int>(a * (mid - 1));
        for (int y = mid - half; y <= mid + half; ++y) {
            unsigned char* ln = img.scanLine(y);
            ln[x * 3 + 0] = static_cast<unsigned char>(col.red());
            ln[x * 3 + 1] = static_cast<unsigned char>(col.green());
            ln[x * 3 + 2] = static_cast<unsigned char>(col.blue());
        }
    }
    return img;
}

QColor spectrogramColor(float v) {
    v = std::clamp(v, 0.0f, 1.0f);
    // Inferno-like stops: black -> purple -> magenta -> orange -> yellow-white
    static const float kStops[6] = {0.0f, 0.2f, 0.4f, 0.6f, 0.8f, 1.0f};
    static const uint8_t kRgb[6][3] = {
        {0, 0, 4}, {40, 11, 84}, {101, 21, 110}, {187, 55, 84}, {249, 142, 9}, {252, 255, 164}};
    int seg = 0;
    while (seg < 4 && v > kStops[seg + 1]) ++seg;
    const float t = (v - kStops[seg]) / std::max(1e-6f, kStops[seg + 1] - kStops[seg]);
    const uint8_t* a = kRgb[seg];
    const uint8_t* b = kRgb[seg + 1];
    return QColor(static_cast<int>(a[0] + (b[0] - a[0]) * t),
                  static_cast<int>(a[1] + (b[1] - a[1]) * t),
                  static_cast<int>(a[2] + (b[2] - a[2]) * t));
}

QImage renderSpectrogramImage(const SpectrogramData& d, double start_sec, double end_sec,
                              int w, int h) {
    QImage img(std::max(1, w), std::max(1, h), QImage::Format_RGB888);
    img.fill(QColor(0, 0, 4));
    if (d.frames <= 0 || d.bins <= 0 || d.sample_rate <= 0 || end_sec <= start_sec) return img;

    const double fmin = 20.0;
    const double fmax = 0.5 * static_cast<double>(d.sample_rate);
    // Precompute the FFT bin for each output row (log-frequency axis).
    std::vector<int> row_bin(static_cast<size_t>(h), 0);
    for (int y = 0; y < h; ++y) {
        const double frac = 1.0 - (static_cast<double>(y) + 0.5) / static_cast<double>(h);
        const double freq = fmin * std::pow(fmax / fmin, frac);
        const int bin = static_cast<int>(std::round(freq * d.fft_size / d.sample_rate));
        row_bin[static_cast<size_t>(y)] = std::clamp(bin, 1, d.bins - 1);
    }

    // 256-entry gradient LUT written straight into the scanlines:
    // QImage::setPixelColor per pixel is far too slow for segment images.
    static const std::array<std::array<unsigned char, 3>, 256> kLut = []() {
        std::array<std::array<unsigned char, 3>, 256> t{};
        for (int i = 0; i < 256; ++i) {
            const QColor c = spectrogramColor(static_cast<float>(i) / 255.0f);
            t[static_cast<size_t>(i)] = {static_cast<unsigned char>(c.red()),
                                         static_cast<unsigned char>(c.green()),
                                         static_cast<unsigned char>(c.blue())};
        }
        return t;
    }();
    const double span = end_sec - start_sec;
    for (int x = 0; x < w; ++x) {
        const double t = start_sec + (static_cast<double>(x) + 0.5) /
                                         static_cast<double>(w) * span;
        int frame = static_cast<int>(std::round(t * d.sample_rate / d.hop));
        frame = std::clamp(frame, 0, d.frames - 1);
        const float* row = &d.db[static_cast<size_t>(frame) * static_cast<size_t>(d.bins)];
        for (int y = 0; y < h; ++y) {
            const float v = row[row_bin[static_cast<size_t>(y)]];
            const int idx = std::clamp(static_cast<int>(v * 255.99f), 0, 255);
            unsigned char* line = img.scanLine(y);
            const auto& rgb = kLut[static_cast<size_t>(idx)];
            line[x * 3 + 0] = rgb[0];
            line[x * 3 + 1] = rgb[1];
            line[x * 3 + 2] = rgb[2];
        }
    }
    return img;
}

} // namespace ethdaw
