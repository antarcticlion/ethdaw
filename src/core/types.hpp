#pragma once

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace ethdaw {

// Standard WAVE_FORMAT_EXTENSIBLE / FLAC speaker position bitmask
enum SpeakerMask : uint32_t {
    kSpeakerFrontLeft          = 0x00000001u,
    kSpeakerFrontRight         = 0x00000002u,
    kSpeakerFrontCenter        = 0x00000004u,
    kSpeakerLowFrequency       = 0x00000008u,
    kSpeakerBackLeft           = 0x00000010u,
    kSpeakerBackRight          = 0x00000020u,
    kSpeakerSideLeft           = 0x00000200u,
    kSpeakerSideRight          = 0x00000400u,

    kMaskMono       = kSpeakerFrontCenter,
    kMaskStereo     = kSpeakerFrontLeft | kSpeakerFrontRight,
    kMask50         = kSpeakerFrontLeft | kSpeakerFrontRight | kSpeakerFrontCenter |
                      kSpeakerBackLeft | kSpeakerBackRight,
    kMask50Side     = kSpeakerFrontLeft | kSpeakerFrontRight | kSpeakerFrontCenter |
                      kSpeakerSideLeft | kSpeakerSideRight,
    kMask51         = kMask50 | kSpeakerLowFrequency,
    kMask51Side     = kMask50Side | kSpeakerLowFrequency,
    kMask70         = kMask50 | kSpeakerSideLeft | kSpeakerSideRight,
    kMask71         = kMask51 | kSpeakerSideLeft | kSpeakerSideRight
};

enum class ChannelLayout {
    Mono,       // 1ch: C
    Stereo,     // 2ch: L, R
    Surround50, // 5ch: L, R, C, Ls, Rs
    Surround51, // 6ch: L, R, C, LFE, Ls, Rs
    Surround70, // 7ch: L, R, C, Lrs, Rrs, Ls, Rs
    Surround71, // 8ch: L, R, C, LFE, Lrs, Rrs, Ls, Rs
    Custom
};

inline uint32_t defaultChannelCount(ChannelLayout layout) {
    switch (layout) {
        case ChannelLayout::Mono:       return 1;
        case ChannelLayout::Stereo:     return 2;
        case ChannelLayout::Surround50: return 5;
        case ChannelLayout::Surround51: return 6;
        case ChannelLayout::Surround70: return 7;
        case ChannelLayout::Surround71: return 8;
        case ChannelLayout::Custom:     return 2;
    }
    return 2;
}

inline uint32_t defaultChannelMask(ChannelLayout layout) {
    switch (layout) {
        case ChannelLayout::Mono:       return kMaskMono;
        case ChannelLayout::Stereo:     return kMaskStereo;
        case ChannelLayout::Surround50: return kMask50;
        case ChannelLayout::Surround51: return kMask51;
        case ChannelLayout::Surround70: return kMask70;
        case ChannelLayout::Surround71: return kMask71;
        case ChannelLayout::Custom:     return 0;
    }
    return kMaskStereo;
}

inline ChannelLayout inferChannelLayout(uint32_t channels, uint32_t mask = 0) {
    if (mask != 0) {
        if (channels == 1 && mask == kMaskMono) return ChannelLayout::Mono;
        if (channels == 2 && mask == kMaskStereo) return ChannelLayout::Stereo;
        if (channels == 5 && (mask == kMask50 || mask == kMask50Side)) return ChannelLayout::Surround50;
        if (channels == 6 && (mask == kMask51 || mask == kMask51Side)) return ChannelLayout::Surround51;
        if (channels == 7 && mask == kMask70) return ChannelLayout::Surround70;
        if (channels == 8 && mask == kMask71) return ChannelLayout::Surround71;
    }
    switch (channels) {
        case 1: return ChannelLayout::Mono;
        case 2: return ChannelLayout::Stereo;
        case 5: return ChannelLayout::Surround50;
        case 6: return ChannelLayout::Surround51;
        case 7: return ChannelLayout::Surround70;
        case 8: return ChannelLayout::Surround71;
        default: return ChannelLayout::Custom;
    }
}

inline std::string channelLayoutToString(ChannelLayout layout) {
    switch (layout) {
        case ChannelLayout::Mono:       return "mono";
        case ChannelLayout::Stereo:     return "stereo";
        case ChannelLayout::Surround50: return "5.0";
        case ChannelLayout::Surround51: return "5.1";
        case ChannelLayout::Surround70: return "7.0";
        case ChannelLayout::Surround71: return "7.1";
        case ChannelLayout::Custom:     return "custom";
    }
    return "stereo";
}

inline ChannelLayout channelLayoutFromString(const std::string& s) {
    if (s == "mono" || s == "1.0") return ChannelLayout::Mono;
    if (s == "stereo" || s == "2.0") return ChannelLayout::Stereo;
    if (s == "5.0" || s == "5ch") return ChannelLayout::Surround50;
    if (s == "5.1" || s == "6ch") return ChannelLayout::Surround51;
    if (s == "7.0" || s == "7ch") return ChannelLayout::Surround70;
    if (s == "7.1" || s == "8ch") return ChannelLayout::Surround71;
    return ChannelLayout::Custom;
}

inline std::vector<std::string> channelNames(ChannelLayout layout, uint32_t channels) {
    switch (layout) {
        case ChannelLayout::Mono:       return {"C"};
        case ChannelLayout::Stereo:     return {"L", "R"};
        case ChannelLayout::Surround50: return {"L", "R", "C", "Ls", "Rs"};
        case ChannelLayout::Surround51: return {"L", "R", "C", "LFE", "Ls", "Rs"};
        case ChannelLayout::Surround70: return {"L", "R", "C", "Lrs", "Rrs", "Ls", "Rs"};
        case ChannelLayout::Surround71: return {"L", "R", "C", "LFE", "Lrs", "Rrs", "Ls", "Rs"};
        case ChannelLayout::Custom:
        default: {
            std::vector<std::string> names;
            for (uint32_t i = 0; i < channels; ++i) {
                names.push_back("Ch" + std::to_string(i + 1));
            }
            return names;
        }
    }
}

inline float dbToLinear(float db) {
    if (db <= -120.0f) return 0.0f;
    return std::pow(10.0f, db / 20.0f);
}

inline float linearToDb(float lin) {
    if (lin <= 1e-6f) return -120.0f;
    return 20.0f * std::log10(lin);
}

struct Result {
    bool ok = true;
    std::string error;

    static Result success() { return {true, ""}; }
    static Result fail(const std::string& msg) { return {false, msg}; }
    explicit operator bool() const { return ok; }
};

} // namespace ethdaw
