#pragma once

#include "audio_buffer.hpp"
#include "types.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace ethdaw {

// Zero-dependency RFC 9639 compliant FLAC encoder & decoder (1..8ch, 16/24-bit)
class FlacIO {
public:
    static Result readFile(const std::string& path, AudioBuffer& out);
    static Result writeFile(const std::string& path, const AudioBuffer& buf, uint16_t bits_per_sample = 24);

    static Result decodeBytes(const std::vector<uint8_t>& data, AudioBuffer& out);
    static Result encodeBytes(const AudioBuffer& buf, uint16_t bits_per_sample, std::vector<uint8_t>& out);
};

} // namespace ethdaw
