#pragma once

#include "types.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ethdaw {

// Non-interleaved multichannel floating-point audio buffer: channels[ch][frame]
struct AudioBuffer {
    uint32_t sample_rate = 48000;
    ChannelLayout layout = ChannelLayout::Stereo;
    uint32_t channel_mask = kMaskStereo;
    uint16_t source_bits_per_sample = 24;
    std::vector<std::vector<float>> channels;

    size_t numChannels() const { return channels.size(); }
    size_t numFrames() const { return channels.empty() ? 0 : channels[0].size(); }
    bool empty() const { return numChannels() == 0 || numFrames() == 0; }

    double durationSeconds() const {
        if (sample_rate == 0) return 0.0;
        return static_cast<double>(numFrames()) / static_cast<double>(sample_rate);
    }

    void allocate(uint32_t num_ch, size_t num_frames, uint32_t sr = 48000,
                  ChannelLayout ch_layout = ChannelLayout::Custom, uint32_t mask = 0) {
        sample_rate = sr;
        if (ch_layout == ChannelLayout::Custom) {
            layout = inferChannelLayout(num_ch, mask);
        } else {
            layout = ch_layout;
        }
        channel_mask = (mask != 0) ? mask : defaultChannelMask(layout);
        channels.assign(num_ch, std::vector<float>(num_frames, 0.0f));
    }

    void clear() {
        for (auto& ch : channels) {
            std::fill(ch.begin(), ch.end(), 0.0f);
        }
    }

    float peak(size_t ch) const {
        if (ch >= channels.size()) return 0.0f;
        float p = 0.0f;
        for (float s : channels[ch]) {
            p = std::max(p, std::fabs(s));
        }
        return p;
    }

    float peakAll() const {
        float p = 0.0f;
        for (size_t c = 0; c < channels.size(); ++c) {
            p = std::max(p, peak(c));
        }
        return p;
    }
};

} // namespace ethdaw
