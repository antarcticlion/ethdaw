#pragma once

#include "audio_buffer.hpp"
#include "flac_io.hpp"
#include "types.hpp"
#include "wav_io.hpp"

#include <string>

namespace ethdaw {

enum class AudioFileFormat {
    Auto,
    WavPcm16,
    WavPcm24,
    WavFloat32,
    Flac16,
    Flac24
};

class AudioIO {
public:
    // Auto-detect WAV or FLAC by magic bytes (with extension fallback)
    static Result readFile(const std::string& path, AudioBuffer& out);
    static Result writeFile(const std::string& path, const AudioBuffer& buf,
                            AudioFileFormat format = AudioFileFormat::Auto);
};

} // namespace ethdaw
