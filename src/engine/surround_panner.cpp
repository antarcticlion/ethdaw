#include "engine/surround_panner.hpp"

#include <algorithm>
#include <cmath>

namespace ethdaw {
namespace {

constexpr float kHalfPi = 1.5707963267948966f;
constexpr float kInvSqrt2 = 0.7071067811865475f;

void computeConstantPowerLR(float pan_x, float& gl, float& gr) {
    float x = std::clamp(pan_x, -1.0f, 1.0f);
    float angle = (x + 1.0f) * 0.5f * kHalfPi;
    gl = std::cos(angle);
    gr = std::sin(angle);
}

} // namespace

std::array<float, 8> SurroundPanner::computeMonoGains(ChannelLayout dest_layout, uint32_t dest_channels,
                                                      const PanParams& params) {
    std::array<float, 8> g{};
    float vol = dbToLinear(params.volume_db);
    float x = std::clamp(params.pan_x, -1.0f, 1.0f);
    float y = std::clamp(params.pan_y, -1.0f, 1.0f); // +1 = Front, -1 = Rear
    float lfe_lin = dbToLinear(params.lfe_send_db) * vol;

    float gl = 0.0f, gr = 0.0f;
    computeConstantPowerLR(x, gl, gr);

    float fb_angle = (1.0f - y) * 0.5f * kHalfPi; // 0 when y=+1 (Front), pi/2 when y=-1 (Rear)
    float g_front = std::cos(fb_angle);
    float g_rear  = std::sin(fb_angle);

    switch (dest_layout) {
        case ChannelLayout::Mono:
            g[0] = vol;
            break;

        case ChannelLayout::Stereo:
            g[0] = vol * gl;
            g[1] = vol * gr;
            break;

        case ChannelLayout::Surround50:
            // L(0), R(1), C(2), Ls(3), Rs(4)
            g[0] = vol * g_front * gl;
            g[1] = vol * g_front * gr;
            g[2] = 0.0f;
            g[3] = vol * g_rear * gl;
            g[4] = vol * g_rear * gr;
            break;

        case ChannelLayout::Surround51:
            // L(0), R(1), C(2), LFE(3), Ls(4), Rs(5)
            g[0] = vol * g_front * gl;
            g[1] = vol * g_front * gr;
            g[2] = 0.0f;
            g[3] = lfe_lin;
            g[4] = vol * g_rear * gl;
            g[5] = vol * g_rear * gr;
            break;

        case ChannelLayout::Surround70: {
            // L(0), R(1), C(2), Lrs(3), Rrs(4), Ls(5), Rs(6)
            // Front (+1) -> L/R, Middle (0) -> Side Ls/Rs, Rear (-1) -> Back Lrs/Rrs
            float wf = 0.0f, ws = 0.0f, wb = 0.0f;
            if (y >= 0.0f) {
                float a = (1.0f - y) * kHalfPi;
                wf = std::cos(a);
                ws = std::sin(a);
            } else {
                float a = (-y) * kHalfPi;
                ws = std::cos(a);
                wb = std::sin(a);
            }
            g[0] = vol * wf * gl;
            g[1] = vol * wf * gr;
            g[2] = 0.0f;
            g[3] = vol * wb * gl;
            g[4] = vol * wb * gr;
            g[5] = vol * ws * gl;
            g[6] = vol * ws * gr;
            break;
        }

        case ChannelLayout::Surround71: {
            // L(0), R(1), C(2), LFE(3), Lrs(4), Rrs(5), Ls(6), Rs(7)
            float wf = 0.0f, ws = 0.0f, wb = 0.0f;
            if (y >= 0.0f) {
                float a = (1.0f - y) * kHalfPi;
                wf = std::cos(a);
                ws = std::sin(a);
            } else {
                float a = (-y) * kHalfPi;
                ws = std::cos(a);
                wb = std::sin(a);
            }
            g[0] = vol * wf * gl;
            g[1] = vol * wf * gr;
            g[2] = 0.0f;
            g[3] = lfe_lin;
            g[4] = vol * wb * gl;
            g[5] = vol * wb * gr;
            g[6] = vol * ws * gl;
            g[7] = vol * ws * gr;
            break;
        }

        case ChannelLayout::Custom:
        default: {
            uint32_t n = std::min<uint32_t>(dest_channels, 8);
            if (n == 1) {
                g[0] = vol;
            } else if (n >= 2) {
                g[0] = vol * gl;
                g[1] = vol * gr;
            }
            break;
        }
    }

    return g;
}

float SurroundPanner::mixIntoBus(const AudioBuffer& src, uint32_t num_frames,
                                 AudioBuffer& dest, const PanParams& params) {
    uint32_t src_ch = static_cast<uint32_t>(src.numChannels());
    uint32_t dst_ch = static_cast<uint32_t>(dest.numChannels());
    if (src_ch == 0 || dst_ch == 0 || num_frames == 0) return 0.0f;

    float vol = dbToLinear(params.volume_db);
    if (vol <= 0.0f) return 0.0f;

    float track_peak = 0.0f;

    // Case 1: Mono source -> pan into any master bus layout
    if (src_ch == 1) {
        auto gains = computeMonoGains(dest.layout, dst_ch, params);
        const float* s = src.channels[0].data();
        for (uint32_t f = 0; f < num_frames; ++f) {
            float v = s[f];
            float p = std::fabs(v * vol);
            if (p > track_peak) track_peak = p;
            for (uint32_t c = 0; c < dst_ch && c < 8; ++c) {
                if (gains[c] != 0.0f) {
                    dest.channels[c][f] += v * gains[c];
                }
            }
        }
        return track_peak;
    }

    // Case 2: Stereo source -> Mono / Stereo / Surround (5.0 / 5.1 / 7.0 / 7.1)
    if (src_ch == 2) {
        const float* sl = src.channels[0].data();
        const float* sr = src.channels[1].data();
        float x = std::clamp(params.pan_x, -1.0f, 1.0f);
        float y = std::clamp(params.pan_y, -1.0f, 1.0f);
        // Balance control for stereo (at pan_x=0: L=1, R=1; panning left attenuates R and vice versa)
        float bal_l = (x > 0.0f) ? std::cos(x * kHalfPi) : 1.0f;
        float bal_r = (x < 0.0f) ? std::cos((-x) * kHalfPi) : 1.0f;
        float lfe_lin = dbToLinear(params.lfe_send_db) * vol;

        if (dest.layout == ChannelLayout::Mono || dst_ch == 1) {
            float g = vol * 0.5f;
            for (uint32_t f = 0; f < num_frames; ++f) {
                float m = (sl[f] * bal_l + sr[f] * bal_r) * g;
                dest.channels[0][f] += m;
                track_peak = std::max(track_peak, std::fabs(m));
            }
            return track_peak;
        }
        if (dest.layout == ChannelLayout::Stereo || dst_ch == 2) {
            float gl = vol * bal_l;
            float gr = vol * bal_r;
            for (uint32_t f = 0; f < num_frames; ++f) {
                float vl = sl[f] * gl;
                float vr = sr[f] * gr;
                dest.channels[0][f] += vl;
                dest.channels[1][f] += vr;
                track_peak = std::max(track_peak, std::max(std::fabs(vl), std::fabs(vr)));
            }
            return track_peak;
        }
        if (dest.layout == ChannelLayout::Surround50 || dest.layout == ChannelLayout::Surround51) {
            float fb_angle = (1.0f - y) * 0.5f * kHalfPi;
            float gf = std::cos(fb_angle);
            float gr_fb = std::sin(fb_angle);
            uint32_t idx_ls = (dest.layout == ChannelLayout::Surround51) ? 4 : 3;
            uint32_t idx_rs = (dest.layout == ChannelLayout::Surround51) ? 5 : 4;
            bool has_lfe = (dest.layout == ChannelLayout::Surround51);
            for (uint32_t f = 0; f < num_frames; ++f) {
                float vl = sl[f] * vol * bal_l;
                float vr = sr[f] * vol * bal_r;
                dest.channels[0][f] += vl * gf;
                dest.channels[1][f] += vr * gf;
                dest.channels[idx_ls][f] += vl * gr_fb;
                dest.channels[idx_rs][f] += vr * gr_fb;
                if (has_lfe && lfe_lin > 0.0f) {
                    dest.channels[3][f] += 0.5f * (sl[f] + sr[f]) * lfe_lin;
                }
                track_peak = std::max(track_peak, std::max(std::fabs(vl), std::fabs(vr)));
            }
            return track_peak;
        }
        if (dest.layout == ChannelLayout::Surround70 || dest.layout == ChannelLayout::Surround71) {
            float wf = 0.0f, ws = 0.0f, wb = 0.0f;
            if (y >= 0.0f) {
                float a = (1.0f - y) * kHalfPi;
                wf = std::cos(a);
                ws = std::sin(a);
            } else {
                float a = (-y) * kHalfPi;
                ws = std::cos(a);
                wb = std::sin(a);
            }
            bool has_lfe = (dest.layout == ChannelLayout::Surround71);
            uint32_t idx_lrs = has_lfe ? 4 : 3;
            uint32_t idx_rrs = has_lfe ? 5 : 4;
            uint32_t idx_ls  = has_lfe ? 6 : 5;
            uint32_t idx_rs  = has_lfe ? 7 : 6;
            for (uint32_t f = 0; f < num_frames; ++f) {
                float vl = sl[f] * vol * bal_l;
                float vr = sr[f] * vol * bal_r;
                dest.channels[0][f] += vl * wf;
                dest.channels[1][f] += vr * wf;
                dest.channels[idx_ls][f]  += vl * ws;
                dest.channels[idx_rs][f]  += vr * ws;
                dest.channels[idx_lrs][f] += vl * wb;
                dest.channels[idx_rrs][f] += vr * wb;
                if (has_lfe && lfe_lin > 0.0f) {
                    dest.channels[3][f] += 0.5f * (sl[f] + sr[f]) * lfe_lin;
                }
                track_peak = std::max(track_peak, std::max(std::fabs(vl), std::fabs(vr)));
            }
            return track_peak;
        }
    }

    // Case 3: Multichannel (>2ch) source -> exact 1:1 passthrough when counts match
    if (src_ch == dst_ch) {
        for (uint32_t c = 0; c < src_ch; ++c) {
            const float* s = src.channels[c].data();
            float* d = dest.channels[c].data();
            for (uint32_t f = 0; f < num_frames; ++f) {
                float v = s[f] * vol;
                d[f] += v;
                track_peak = std::max(track_peak, std::fabs(v));
            }
        }
        return track_peak;
    }

    // Case 4: Multichannel (>2ch) source -> Stereo or Mono master bus (ITU-R downmix)
    if (dst_ch == 2 || dst_ch == 1) {
        std::vector<float> tmp_l(num_frames, 0.0f);
        std::vector<float> tmp_r(num_frames, 0.0f);
        Downmixer::downmixToStereo(src, num_frames, tmp_l.data(), tmp_r.data());
        if (dst_ch == 2) {
            for (uint32_t f = 0; f < num_frames; ++f) {
                float vl = tmp_l[f] * vol;
                float vr = tmp_r[f] * vol;
                dest.channels[0][f] += vl;
                dest.channels[1][f] += vr;
                track_peak = std::max(track_peak, std::max(std::fabs(vl), std::fabs(vr)));
            }
        } else {
            for (uint32_t f = 0; f < num_frames; ++f) {
                float m = 0.5f * (tmp_l[f] + tmp_r[f]) * vol;
                dest.channels[0][f] += m;
                track_peak = std::max(track_peak, std::fabs(m));
            }
        }
        return track_peak;
    }

    // Case 5: Surround-to-Surround channel mapping (e.g. 5.0 -> 5.1, 5.1 -> 7.1, 7.0 -> 7.1)
    auto mapChannel = [&](uint32_t sc, uint32_t dc) {
        if (sc >= src_ch || dc >= dst_ch) return;
        const float* s = src.channels[sc].data();
        float* d = dest.channels[dc].data();
        for (uint32_t f = 0; f < num_frames; ++f) {
            float v = s[f] * vol;
            d[f] += v;
            track_peak = std::max(track_peak, std::fabs(v));
        }
    };

    // Always map L, R, C (0, 1, 2)
    mapChannel(0, 0);
    mapChannel(1, 1);
    mapChannel(2, 2);

    bool src_has_lfe = (src.layout == ChannelLayout::Surround51 || src.layout == ChannelLayout::Surround71);
    bool dst_has_lfe = (dest.layout == ChannelLayout::Surround51 || dest.layout == ChannelLayout::Surround71);
    if (src_has_lfe && dst_has_lfe) {
        mapChannel(3, 3);
    }

    if (src.layout == ChannelLayout::Surround50 || src.layout == ChannelLayout::Surround51) {
        uint32_t s_ls = src_has_lfe ? 4 : 3;
        uint32_t s_rs = src_has_lfe ? 5 : 4;
        if (dest.layout == ChannelLayout::Surround50 || dest.layout == ChannelLayout::Surround51) {
            mapChannel(s_ls, dst_has_lfe ? 4 : 3);
            mapChannel(s_rs, dst_has_lfe ? 5 : 4);
        } else if (dest.layout == ChannelLayout::Surround70 || dest.layout == ChannelLayout::Surround71) {
            // Map 5.x surrounds into 7.x side channels (Ls, Rs)
            mapChannel(s_ls, dst_has_lfe ? 6 : 5);
            mapChannel(s_rs, dst_has_lfe ? 7 : 6);
        }
    } else if (src.layout == ChannelLayout::Surround70 || src.layout == ChannelLayout::Surround71) {
        uint32_t s_lrs = src_has_lfe ? 4 : 3;
        uint32_t s_rrs = src_has_lfe ? 5 : 4;
        uint32_t s_ls  = src_has_lfe ? 6 : 5;
        uint32_t s_rs  = src_has_lfe ? 7 : 6;
        if (dest.layout == ChannelLayout::Surround70 || dest.layout == ChannelLayout::Surround71) {
            mapChannel(s_lrs, dst_has_lfe ? 4 : 3);
            mapChannel(s_rrs, dst_has_lfe ? 5 : 4);
            mapChannel(s_ls,  dst_has_lfe ? 6 : 5);
            mapChannel(s_rs,  dst_has_lfe ? 7 : 6);
        } else if (dest.layout == ChannelLayout::Surround50 || dest.layout == ChannelLayout::Surround51) {
            // Fold 7.x back + side into 5.x Ls/Rs with -3dB scaling
            uint32_t d_ls = dst_has_lfe ? 4 : 3;
            uint32_t d_rs = dst_has_lfe ? 5 : 4;
            for (uint32_t f = 0; f < num_frames; ++f) {
                float ls = (src.channels[s_ls][f] + src.channels[s_lrs][f]) * kInvSqrt2 * vol;
                float rs = (src.channels[s_rs][f] + src.channels[s_rrs][f]) * kInvSqrt2 * vol;
                dest.channels[d_ls][f] += ls;
                dest.channels[d_rs][f] += rs;
                track_peak = std::max(track_peak, std::max(std::fabs(ls), std::fabs(rs)));
            }
        }
    } else {
        // Fallback: copy min(src_ch, dst_ch)
        for (uint32_t c = 3; c < std::min(src_ch, dst_ch); ++c) {
            mapChannel(c, c);
        }
    }

    return track_peak;
}

void Downmixer::downmixToStereo(const AudioBuffer& src, uint32_t num_frames,
                                float* out_l, float* out_r,
                                const DownmixOptions& opt) {
    uint32_t nch = static_cast<uint32_t>(src.numChannels());
    if (nch == 0 || num_frames == 0) return;

    if (nch == 1) {
        const float* c = src.channels[0].data();
        for (uint32_t f = 0; f < num_frames; ++f) {
            float v = c[f] * kInvSqrt2;
            out_l[f] = v;
            out_r[f] = v;
        }
        return;
    }

    if (nch == 2) {
        const float* l = src.channels[0].data();
        const float* r = src.channels[1].data();
        std::copy(l, l + num_frames, out_l);
        std::copy(r, r + num_frames, out_r);
        return;
    }

    // Surround 5.0 / 5.1 / 7.0 / 7.1 (ITU-R BS.775-3)
    const float cg = opt.center_gain;
    const float sg = opt.surround_gain;
    const float lg = opt.include_lfe ? opt.lfe_gain : 0.0f;

    if (src.layout == ChannelLayout::Surround50 || nch == 5) {
        const float* L  = src.channels[0].data();
        const float* R  = src.channels[1].data();
        const float* C  = src.channels[2].data();
        const float* Ls = src.channels[3].data();
        const float* Rs = src.channels[4].data();
        for (uint32_t f = 0; f < num_frames; ++f) {
            out_l[f] = L[f] + cg * C[f] + sg * Ls[f];
            out_r[f] = R[f] + cg * C[f] + sg * Rs[f];
        }
        return;
    }

    if (src.layout == ChannelLayout::Surround51 || nch == 6) {
        const float* L   = src.channels[0].data();
        const float* R   = src.channels[1].data();
        const float* C   = src.channels[2].data();
        const float* LFE = src.channels[3].data();
        const float* Ls  = src.channels[4].data();
        const float* Rs  = src.channels[5].data();
        for (uint32_t f = 0; f < num_frames; ++f) {
            float common = cg * C[f] + lg * LFE[f];
            out_l[f] = L[f] + common + sg * Ls[f];
            out_r[f] = R[f] + common + sg * Rs[f];
        }
        return;
    }

    if (src.layout == ChannelLayout::Surround70 || nch == 7) {
        const float* L   = src.channels[0].data();
        const float* R   = src.channels[1].data();
        const float* C   = src.channels[2].data();
        const float* Lrs = src.channels[3].data();
        const float* Rrs = src.channels[4].data();
        const float* Ls  = src.channels[5].data();
        const float* Rs  = src.channels[6].data();
        for (uint32_t f = 0; f < num_frames; ++f) {
            out_l[f] = L[f] + cg * C[f] + sg * (Ls[f] + Lrs[f]);
            out_r[f] = R[f] + cg * C[f] + sg * (Rs[f] + Rrs[f]);
        }
        return;
    }

    if (src.layout == ChannelLayout::Surround71 || nch == 8) {
        const float* L   = src.channels[0].data();
        const float* R   = src.channels[1].data();
        const float* C   = src.channels[2].data();
        const float* LFE = src.channels[3].data();
        const float* Lrs = src.channels[4].data();
        const float* Rrs = src.channels[5].data();
        const float* Ls  = src.channels[6].data();
        const float* Rs  = src.channels[7].data();
        for (uint32_t f = 0; f < num_frames; ++f) {
            float common = cg * C[f] + lg * LFE[f];
            out_l[f] = L[f] + common + sg * (Ls[f] + Lrs[f]);
            out_r[f] = R[f] + common + sg * (Rs[f] + Rrs[f]);
        }
        return;
    }

    // Generic custom N-ch fallback (even -> L, odd -> R)
    std::fill(out_l, out_l + num_frames, 0.0f);
    std::fill(out_r, out_r + num_frames, 0.0f);
    float scale = 1.0f / std::sqrt(static_cast<float>(nch) * 0.5f);
    for (uint32_t c = 0; c < nch; ++c) {
        float* dst = (c % 2 == 0) ? out_l : out_r;
        const float* s = src.channels[c].data();
        for (uint32_t f = 0; f < num_frames; ++f) {
            dst[f] += s[f] * scale;
        }
    }
}

AudioBuffer Downmixer::downmixBufferToStereo(const AudioBuffer& src, const DownmixOptions& opt) {
    AudioBuffer out;
    out.allocate(2, src.numFrames(), src.sample_rate, ChannelLayout::Stereo, kMaskStereo);
    out.source_bits_per_sample = src.source_bits_per_sample;
    if (src.numFrames() > 0) {
        downmixToStereo(src, static_cast<uint32_t>(src.numFrames()),
                        out.channels[0].data(), out.channels[1].data(), opt);
    }
    return out;
}

} // namespace ethdaw
