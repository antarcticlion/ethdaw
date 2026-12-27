#include "wav_io.hpp"
#include "utf8_path.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

namespace ethdaw {
namespace {

uint16_t readLE16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

uint32_t readLE32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

void writeLE16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}

void writeLE32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}

// KSDATAFORMAT_SUBTYPE_PCM:        00000001-0000-0010-8000-00aa00389b71
// KSDATAFORMAT_SUBTYPE_IEEE_FLOAT: 00000003-0000-0010-8000-00aa00389b71
constexpr uint8_t kGuidPcm[16] = {
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
    0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71
};

constexpr uint8_t kGuidFloat[16] = {
    0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
    0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71
};

} // namespace

Result WavIO::readFile(const std::string& path, AudioBuffer& out) {
    std::ifstream ifs = openInputFileUtf8(path, std::ios::binary);
    if (!ifs) return Result::fail("Cannot open WAV file: " + path);
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    return decodeBytes(data, out);
}

Result WavIO::writeFile(const std::string& path, const AudioBuffer& buf, WavSampleFormat fmt) {
    std::vector<uint8_t> data;
    Result r = encodeBytes(buf, fmt, data);
    if (!r) return r;
    std::ofstream ofs = openOutputFileUtf8(path, std::ios::binary);
    if (!ofs) return Result::fail("Cannot open WAV file for writing: " + path);
    ofs.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    if (!ofs) return Result::fail("Failed to write WAV file: " + path);
    return Result::success();
}

Result WavIO::decodeBytes(const std::vector<uint8_t>& data, AudioBuffer& out) {
    out = AudioBuffer{};
    if (data.size() < 12) return Result::fail("WAV data too small");
    if (std::memcmp(&data[0], "RIFF", 4) != 0 || std::memcmp(&data[8], "WAVE", 4) != 0) {
        return Result::fail("Not a RIFF/WAVE file");
    }

    bool has_fmt = false;
    bool has_data = false;
    uint16_t format_tag = 0;
    uint16_t channels = 0;
    uint32_t sample_rate = 0;
    uint16_t block_align = 0;
    uint16_t bits_per_sample = 0;
    uint32_t channel_mask = 0;
    bool is_float = false;

    size_t data_offset = 0;
    size_t data_size = 0;

    size_t pos = 12;
    while (pos + 8 <= data.size()) {
        const uint8_t* cid = &data[pos];
        uint32_t csize = readLE32(&data[pos + 4]);
        pos += 8;
        if (pos + csize > data.size()) {
            // Allow slightly truncated data chunk if RIFF header is imprecise
            if (std::memcmp(cid, "data", 4) == 0) {
                csize = static_cast<uint32_t>(data.size() - pos);
            } else {
                return Result::fail("Truncated WAV chunk");
            }
        }

        if (std::memcmp(cid, "fmt ", 4) == 0) {
            if (csize < 16) return Result::fail("WAV fmt chunk too small");
            format_tag = readLE16(&data[pos + 0]);
            channels = readLE16(&data[pos + 2]);
            sample_rate = readLE32(&data[pos + 4]);
            block_align = readLE16(&data[pos + 12]);
            bits_per_sample = readLE16(&data[pos + 14]);
            if (format_tag == 0x0001u) {
                is_float = false;
            } else if (format_tag == 0x0003u) {
                is_float = true;
            } else if (format_tag == 0xFFFEu) {
                if (csize < 40) return Result::fail("WAVE_FORMAT_EXTENSIBLE fmt chunk < 40 bytes");
                channel_mask = readLE32(&data[pos + 20]);
                const uint8_t* sub = &data[pos + 24];
                if (std::memcmp(sub, kGuidPcm, 16) == 0) {
                    is_float = false;
                } else if (std::memcmp(sub, kGuidFloat, 16) == 0) {
                    is_float = true;
                } else {
                    return Result::fail("Unsupported WAVE_FORMAT_EXTENSIBLE SubFormat GUID");
                }
            } else {
                return Result::fail("Unsupported WAV format tag: " + std::to_string(format_tag));
            }
            has_fmt = true;
        } else if (std::memcmp(cid, "data", 4) == 0) {
            data_offset = pos;
            data_size = csize;
            has_data = true;
        }

        pos += csize + (csize & 1u);
    }

    if (!has_fmt || !has_data) {
        return Result::fail("WAV missing fmt or data chunk");
    }
    if (channels == 0 || channels > 8) {
        return Result::fail("WAV channel count must be 1..8 (got " + std::to_string(channels) + ")");
    }
    if (sample_rate == 0) return Result::fail("WAV sample_rate is 0");

    uint32_t bytes_per_sample = bits_per_sample / 8;
    if (bytes_per_sample == 0 || block_align < channels * bytes_per_sample) {
        return Result::fail("Invalid WAV bits_per_sample or block_align");
    }

    size_t num_frames = data_size / block_align;
    ChannelLayout layout = inferChannelLayout(channels, channel_mask);
    out.allocate(channels, num_frames, sample_rate, layout, channel_mask);
    out.source_bits_per_sample = bits_per_sample;

    const uint8_t* base = &data[data_offset];
    for (size_t f = 0; f < num_frames; ++f) {
        const uint8_t* frame_ptr = base + f * block_align;
        for (uint16_t c = 0; c < channels; ++c) {
            const uint8_t* sp = frame_ptr + c * bytes_per_sample;
            float val = 0.0f;
            if (!is_float) {
                if (bits_per_sample == 8) {
                    val = (static_cast<int>(sp[0]) - 128) / 128.0f;
                } else if (bits_per_sample == 16) {
                    int16_t s = static_cast<int16_t>(readLE16(sp));
                    val = static_cast<float>(s) / 32768.0f;
                } else if (bits_per_sample == 24) {
                    int32_t s = static_cast<int32_t>(sp[0]) |
                                (static_cast<int32_t>(sp[1]) << 8) |
                                (static_cast<int32_t>(sp[2]) << 16);
                    if (s & 0x800000) s |= ~0xFFFFFF;
                    val = static_cast<float>(s) / 8388608.0f;
                } else if (bits_per_sample == 32) {
                    int32_t s = static_cast<int32_t>(readLE32(sp));
                    val = static_cast<float>(static_cast<double>(s) / 2147483648.0);
                } else {
                    return Result::fail("Unsupported PCM bit depth: " + std::to_string(bits_per_sample));
                }
            } else {
                if (bits_per_sample == 32) {
                    std::memcpy(&val, sp, sizeof(float));
                } else if (bits_per_sample == 64) {
                    double d = 0.0;
                    std::memcpy(&d, sp, sizeof(double));
                    val = static_cast<float>(d);
                } else {
                    return Result::fail("Unsupported IEEE float bit depth: " + std::to_string(bits_per_sample));
                }
            }
            out.channels[c][f] = val;
        }
    }

    return Result::success();
}

Result WavIO::encodeBytes(const AudioBuffer& buf, WavSampleFormat fmt, std::vector<uint8_t>& out) {
    out.clear();
    uint32_t channels = static_cast<uint32_t>(buf.numChannels());
    size_t num_frames = buf.numFrames();
    if (channels == 0 || channels > 8) {
        return Result::fail("WAV encode requires 1..8 channels");
    }
    if (buf.sample_rate == 0) {
        return Result::fail("WAV encode requires sample_rate > 0");
    }

    uint16_t bps = 24;
    bool is_float = false;
    switch (fmt) {
        case WavSampleFormat::Pcm16:   bps = 16; is_float = false; break;
        case WavSampleFormat::Pcm24:   bps = 24; is_float = false; break;
        case WavSampleFormat::Float32: bps = 32; is_float = true;  break;
    }

    uint16_t bytes_per_sample = bps / 8;
    uint16_t block_align = static_cast<uint16_t>(channels * bytes_per_sample);
    uint32_t byte_rate = buf.sample_rate * block_align;
    uint64_t data_bytes_64 = static_cast<uint64_t>(num_frames) * block_align;
    if (data_bytes_64 > 0xE0000000ull) {
        return Result::fail("WAV data exceeds 32-bit RIFF size limit");
    }
    uint32_t data_bytes = static_cast<uint32_t>(data_bytes_64);

    // Use WAVE_FORMAT_EXTENSIBLE for multichannel (>2ch) or >16-bit PCM (Microsoft spec)
    bool use_extensible = (channels > 2) || (!is_float && bps > 16);
    bool write_fact = is_float || use_extensible;

    uint32_t fmt_chunk_size = use_extensible ? 40u : 16u;
    uint32_t fact_chunk_total = write_fact ? 12u : 0u;
    uint32_t data_pad = data_bytes & 1u;
    uint32_t riff_size = 4u + (8u + fmt_chunk_size) + fact_chunk_total + (8u + data_bytes + data_pad);

    out.reserve(riff_size + 8);
    // RIFF header
    out.insert(out.end(), {'R', 'I', 'F', 'F'});
    writeLE32(out, riff_size);
    out.insert(out.end(), {'W', 'A', 'V', 'E'});

    // fmt chunk
    out.insert(out.end(), {'f', 'm', 't', ' '});
    writeLE32(out, fmt_chunk_size);
    writeLE16(out, use_extensible ? 0xFFFEu : (is_float ? 0x0003u : 0x0001u));
    writeLE16(out, static_cast<uint16_t>(channels));
    writeLE32(out, buf.sample_rate);
    writeLE32(out, byte_rate);
    writeLE16(out, block_align);
    writeLE16(out, bps);

    if (use_extensible) {
        uint32_t mask = buf.channel_mask != 0 ? buf.channel_mask : defaultChannelMask(buf.layout);
        writeLE16(out, 22);   // cbSize
        writeLE16(out, bps);  // wValidBitsPerSample
        writeLE32(out, mask); // dwChannelMask
        const uint8_t* guid = is_float ? kGuidFloat : kGuidPcm;
        out.insert(out.end(), guid, guid + 16);
    }

    // fact chunk (required for non-PCM / extensible formats)
    if (write_fact) {
        out.insert(out.end(), {'f', 'a', 'c', 't'});
        writeLE32(out, 4);
        writeLE32(out, static_cast<uint32_t>(num_frames));
    }

    // data chunk
    out.insert(out.end(), {'d', 'a', 't', 'a'});
    writeLE32(out, data_bytes);

    for (size_t f = 0; f < num_frames; ++f) {
        for (uint32_t c = 0; c < channels; ++c) {
            float sample = buf.channels[c][f];
            if (!is_float) {
                sample = std::clamp(sample, -1.0f, 1.0f);
                if (bps == 16) {
                    int32_t s = static_cast<int32_t>(std::lrint(sample * 32768.0f));
                    s = std::clamp(s, -32768, 32767);
                    writeLE16(out, static_cast<uint16_t>(static_cast<int16_t>(s)));
                } else if (bps == 24) {
                    int32_t s = static_cast<int32_t>(std::llrint(static_cast<double>(sample) * 8388608.0));
                    s = std::clamp(s, -8388608, 8388607);
                    out.push_back(static_cast<uint8_t>(s & 0xFF));
                    out.push_back(static_cast<uint8_t>((s >> 8) & 0xFF));
                    out.push_back(static_cast<uint8_t>((s >> 16) & 0xFF));
                }
            } else {
                uint8_t bytes[4];
                std::memcpy(bytes, &sample, 4);
                out.insert(out.end(), bytes, bytes + 4);
            }
        }
    }
    if (data_pad) out.push_back(0);

    return Result::success();
}

} // namespace ethdaw
