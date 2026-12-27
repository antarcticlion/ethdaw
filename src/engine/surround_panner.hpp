#pragma once

#include "core/audio_buffer.hpp"
#include "core/types.hpp"

#include <array>
#include <cstdint>

namespace ethdaw {

struct PanParams {
    float volume_db = 0.0f;
    float pan_x = 0.0f;       // -1.0 (Left) .. +1.0 (Right)
    float pan_y = 1.0f;       // -1.0 (Rear) .. +1.0 (Front)
    float lfe_send_db = -120.0f;
};

struct DownmixOptions {
    bool include_lfe = false;  // ITU-R BS.775-3 recommends omitting LFE by default, optional fold-in
    float center_gain = 0.70710678f;   // -3 dB
    float surround_gain = 0.70710678f; // -3 dB
    float lfe_gain = 0.5f;             // -6 dB when included
};

class SurroundPanner {
public:
    // Compute per-channel speaker gains (up to 8ch) for a mono source placed at (pan_x, pan_y)
    static std::array<float, 8> computeMonoGains(ChannelLayout dest_layout, uint32_t dest_channels,
                                                 const PanParams& params);

    // Accumulate `src` (1..8ch) into `dest` (master bus 1..8ch) for `num_frames` samples.
    // Returns post-fader peak amplitude across channels contributed by this track.
    static float mixIntoBus(const AudioBuffer& src, uint32_t num_frames,
                            AudioBuffer& dest, const PanParams& params);
};

class Downmixer {
public:
    // ITU-R BS.775-3 compliant downmix from any 1..8ch layout to 2ch Stereo (`out_l`, `out_r`)
    static void downmixToStereo(const AudioBuffer& src, uint32_t num_frames,
                                float* out_l, float* out_r,
                                const DownmixOptions& opt = DownmixOptions{});

    // Convenience buffer-to-buffer stereo downmix
    static AudioBuffer downmixBufferToStereo(const AudioBuffer& src,
                                             const DownmixOptions& opt = DownmixOptions{});
};

} // namespace ethdaw
