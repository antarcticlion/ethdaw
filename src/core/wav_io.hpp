#pragma once

#include "audio_buffer.hpp"
#include "types.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace ethdaw {

enum class WavSampleFormat {
    Pcm16,
    Pcm24,
    Float32
};

class WavIO {
public:
    static Result readFile(const std::string& path, AudioBuffer& out);
    static Result writeFile(const std::string& path, const AudioBuffer& buf,
                            WavSampleFormat fmt = WavSampleFormat::Pcm24);

    static Result decodeBytes(const std::vector<uint8_t>& data, AudioBuffer& out);
    static Result encodeBytes(const AudioBuffer& buf, WavSampleFormat fmt, std::vector<uint8_t>& out);
};

} // namespace ethdaw
