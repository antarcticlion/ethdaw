#include "flac_io.hpp"
#include "utf8_path.hpp"
#include "app_info.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <sstream>

namespace ethdaw {
namespace {

// ---- CRC-8 (poly 0x07) & CRC-16 (poly 0x8005) per RFC 9639 ----
uint8_t crc8(const uint8_t* data, size_t len) {
    uint8_t crc = 0;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 0x80u) ? static_cast<uint8_t>((crc << 1) ^ 0x07u)
                                : static_cast<uint8_t>(crc << 1);
        }
    }
    return crc;
}

uint16_t crc16(const uint8_t* data, size_t len) {
    uint16_t crc = 0;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint16_t>(data[i]) << 8;
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 0x8000u) ? static_cast<uint16_t>((crc << 1) ^ 0x8005u)
                                  : static_cast<uint16_t>(crc << 1);
        }
    }
    return crc;
}

// ---- Standalone RFC 1321 MD5 for FLAC STREAMINFO integrity ----
class Md5 {
public:
    Md5() { reset(); }

    void reset() {
        state_[0] = 0x67452301u;
        state_[1] = 0xEFCDAB89u;
        state_[2] = 0x98BADCFEu;
        state_[3] = 0x10325476u;
        count_bytes_ = 0;
        buf_len_ = 0;
    }

    void update(const uint8_t* data, size_t len) {
        count_bytes_ += len;
        size_t i = 0;
        if (buf_len_ > 0) {
            while (i < len && buf_len_ < 64) {
                buf_[buf_len_++] = data[i++];
            }
            if (buf_len_ == 64) {
                transform(buf_);
                buf_len_ = 0;
            }
        }
        while (i + 64 <= len) {
            transform(data + i);
            i += 64;
        }
        while (i < len) {
            buf_[buf_len_++] = data[i++];
        }
    }

    std::array<uint8_t, 16> finalDigest() {
        uint64_t total_bits = count_bytes_ * 8ull;
        uint8_t pad = 0x80;
        update(&pad, 1);
        uint8_t zero = 0;
        while (buf_len_ != 56) {
            update(&zero, 1);
        }
        uint8_t len_bytes[8];
        for (int i = 0; i < 8; ++i) {
            len_bytes[i] = static_cast<uint8_t>((total_bits >> (8 * i)) & 0xFFu);
        }
        update(len_bytes, 8);

        std::array<uint8_t, 16> out{};
        for (int i = 0; i < 4; ++i) {
            out[i * 4 + 0] = static_cast<uint8_t>(state_[i] & 0xFFu);
            out[i * 4 + 1] = static_cast<uint8_t>((state_[i] >> 8) & 0xFFu);
            out[i * 4 + 2] = static_cast<uint8_t>((state_[i] >> 16) & 0xFFu);
            out[i * 4 + 3] = static_cast<uint8_t>((state_[i] >> 24) & 0xFFu);
        }
        return out;
    }

private:
    uint32_t state_[4];
    uint64_t count_bytes_ = 0;
    uint8_t buf_[64]{};
    size_t buf_len_ = 0;

    static uint32_t rotl(uint32_t x, uint32_t n) { return (x << n) | (x >> (32u - n)); }

    void transform(const uint8_t block[64]) {
        static constexpr uint32_t kS[64] = {
            7,12,17,22, 7,12,17,22, 7,12,17,22, 7,12,17,22,
            5, 9,14,20, 5, 9,14,20, 5, 9,14,20, 5, 9,14,20,
            4,11,16,23, 4,11,16,23, 4,11,16,23, 4,11,16,23,
            6,10,15,21, 6,10,15,21, 6,10,15,21, 6,10,15,21
        };
        static constexpr uint32_t kK[64] = {
            0xd76aa478u,0xe8c7b756u,0x242070dbu,0xc1bdceeeu,0xf57c0fafu,0x4787c62au,0xa8304613u,0xfd469501u,
            0x698098d8u,0x8b44f7afu,0xffff5bb1u,0x895cd7beu,0x6b901122u,0xfd987193u,0xa679438eu,0x49b40821u,
            0xf61e2562u,0xc040b340u,0x265e5a51u,0xe9b6c7aau,0xd62f105du,0x02441453u,0xd8a1e681u,0xe7d3fbc8u,
            0x21e1cde6u,0xc33707d6u,0xf4d50d87u,0x455a14edu,0xa9e3e905u,0xfcefa3f8u,0x676f02d9u,0x8d2a4c8au,
            0xfffa3942u,0x8771f681u,0x6d9d6122u,0xfde5380cu,0xa4beea44u,0x4bdecfa9u,0xf6bb4b60u,0xbebfbc70u,
            0x289b7ec6u,0xeaa127fau,0xd4ef3085u,0x04881d05u,0xd9d4d039u,0xe6db99e5u,0x1fa27cf8u,0xc4ac5665u,
            0xf4292244u,0x432aff97u,0xab9423a7u,0xfc93a039u,0x655b59c3u,0x8f0ccc92u,0xffeff47du,0x85845dd1u,
            0x6fa87e4fu,0xfe2ce6e0u,0xa3014314u,0x4e0811a1u,0xf7537e82u,0xbd3af235u,0x2ad7d2bbu,0xeb86d391u
        };

        uint32_t M[16];
        for (int i = 0; i < 16; ++i) {
            M[i] = static_cast<uint32_t>(block[i * 4 + 0]) |
                   (static_cast<uint32_t>(block[i * 4 + 1]) << 8) |
                   (static_cast<uint32_t>(block[i * 4 + 2]) << 16) |
                   (static_cast<uint32_t>(block[i * 4 + 3]) << 24);
        }

        uint32_t A = state_[0], B = state_[1], C = state_[2], D = state_[3];
        for (uint32_t i = 0; i < 64; ++i) {
            uint32_t F = 0, g = 0;
            if (i < 16) {
                F = (B & C) | ((~B) & D);
                g = i;
            } else if (i < 32) {
                F = (D & B) | ((~D) & C);
                g = (5 * i + 1) % 16;
            } else if (i < 48) {
                F = B ^ C ^ D;
                g = (3 * i + 5) % 16;
            } else {
                F = C ^ (B | (~D));
                g = (7 * i) % 16;
            }
            F = F + A + kK[i] + M[g];
            A = D;
            D = C;
            C = B;
            B = B + rotl(F, kS[i]);
        }
        state_[0] += A;
        state_[1] += B;
        state_[2] += C;
        state_[3] += D;
    }
};

// ---- Bitstream Writer ----
class BitWriter {
public:
    void writeBits(uint64_t val, int nbits) {
        for (int i = nbits - 1; i >= 0; --i) {
            cur_byte_ = static_cast<uint8_t>((cur_byte_ << 1) | ((val >> i) & 1ull));
            ++bit_count_;
            if (bit_count_ == 8) {
                buf_.push_back(cur_byte_);
                cur_byte_ = 0;
                bit_count_ = 0;
            }
        }
    }

    void writeSigned(int64_t val, int nbits) {
        uint64_t mask = (nbits == 64) ? ~0ull : ((1ull << nbits) - 1ull);
        writeBits(static_cast<uint64_t>(val) & mask, nbits);
    }

    void writeUnary(uint32_t q) {
        while (q >= 32) {
            writeBits(0, 32);
            q -= 32;
        }
        if (q > 0) writeBits(0, static_cast<int>(q));
        writeBits(1, 1);
    }

    void writeUtf8Number(uint64_t v) {
        if (v <= 0x7Full) {
            writeBits(v, 8);
        } else if (v <= 0x7FFull) {
            writeBits(0xC0u | (v >> 6), 8);
            writeBits(0x80u | (v & 0x3Fu), 8);
        } else if (v <= 0xFFFFull) {
            writeBits(0xE0u | (v >> 12), 8);
            writeBits(0x80u | ((v >> 6) & 0x3Fu), 8);
            writeBits(0x80u | (v & 0x3Fu), 8);
        } else if (v <= 0x1FFFFFull) {
            writeBits(0xF0u | (v >> 18), 8);
            writeBits(0x80u | ((v >> 12) & 0x3Fu), 8);
            writeBits(0x80u | ((v >> 6) & 0x3Fu), 8);
            writeBits(0x80u | (v & 0x3Fu), 8);
        } else if (v <= 0x3FFFFFFull) {
            writeBits(0xF8u | (v >> 24), 8);
            writeBits(0x80u | ((v >> 18) & 0x3Fu), 8);
            writeBits(0x80u | ((v >> 12) & 0x3Fu), 8);
            writeBits(0x80u | ((v >> 6) & 0x3Fu), 8);
            writeBits(0x80u | (v & 0x3Fu), 8);
        } else {
            writeBits(0xFCu | (v >> 30), 8);
            writeBits(0x80u | ((v >> 24) & 0x3Fu), 8);
            writeBits(0x80u | ((v >> 18) & 0x3Fu), 8);
            writeBits(0x80u | ((v >> 12) & 0x3Fu), 8);
            writeBits(0x80u | ((v >> 6) & 0x3Fu), 8);
            writeBits(0x80u | (v & 0x3Fu), 8);
        }
    }

    void alignToByte() {
        if (bit_count_ > 0) {
            cur_byte_ <<= (8 - bit_count_);
            buf_.push_back(cur_byte_);
            cur_byte_ = 0;
            bit_count_ = 0;
        }
    }

    const std::vector<uint8_t>& bytes() const { return buf_; }
    std::vector<uint8_t>& bytesMut() { return buf_; }

private:
    std::vector<uint8_t> buf_;
    uint8_t cur_byte_ = 0;
    int bit_count_ = 0;
};

// ---- Bitstream Reader ----
class BitReader {
public:
    BitReader(const uint8_t* data, size_t size) : data_(data), size_(size) {}

    bool readBits(int nbits, uint64_t& out) {
        out = 0;
        for (int i = 0; i < nbits; ++i) {
            if (byte_pos_ >= size_) return false;
            uint8_t bit = (data_[byte_pos_] >> (7 - bit_pos_)) & 1u;
            out = (out << 1) | bit;
            if (++bit_pos_ == 8) {
                bit_pos_ = 0;
                ++byte_pos_;
            }
        }
        return true;
    }

    bool readSigned(int nbits, int64_t& out) {
        if (nbits == 0) { out = 0; return true; }
        uint64_t u = 0;
        if (!readBits(nbits, u)) return false;
        if (nbits < 64 && (u & (1ull << (nbits - 1)))) {
            u |= (~0ull << nbits);
        }
        out = static_cast<int64_t>(u);
        return true;
    }

    bool readUnary(uint32_t& q) {
        q = 0;
        while (true) {
            uint64_t b = 0;
            if (!readBits(1, b)) return false;
            if (b == 1) return true;
            ++q;
            if (q > (1u << 24)) return false;
        }
    }

    bool readUtf8Number(uint64_t& out) {
        uint64_t first = 0;
        if (!readBits(8, first)) return false;
        if ((first & 0x80u) == 0) {
            out = first;
            return true;
        }
        int extra = 0;
        uint64_t val = 0;
        if ((first & 0xE0u) == 0xC0u)      { extra = 1; val = first & 0x1Fu; }
        else if ((first & 0xF0u) == 0xE0u) { extra = 2; val = first & 0x0Fu; }
        else if ((first & 0xF8u) == 0xF0u) { extra = 3; val = first & 0x07u; }
        else if ((first & 0xFCu) == 0xF8u) { extra = 4; val = first & 0x03u; }
        else if ((first & 0xFEu) == 0xFCu) { extra = 5; val = first & 0x01u; }
        else if (first == 0xFEu)           { extra = 6; val = 0; }
        else return false;

        for (int i = 0; i < extra; ++i) {
            uint64_t b = 0;
            if (!readBits(8, b) || (b & 0xC0u) != 0x80u) return false;
            val = (val << 6) | (b & 0x3Fu);
        }
        out = val;
        return true;
    }

    void alignToByte() {
        if (bit_pos_ != 0) {
            bit_pos_ = 0;
            ++byte_pos_;
        }
    }

    size_t bytePos() const { return byte_pos_; }
    bool eof() const { return byte_pos_ >= size_; }

private:
    const uint8_t* data_;
    size_t size_;
    size_t byte_pos_ = 0;
    int bit_pos_ = 0;
};

uint64_t zigzagEncode(int64_t r) {
    return (r >= 0) ? (static_cast<uint64_t>(r) << 1)
                    : ((static_cast<uint64_t>(-(r + 1)) << 1) | 1ull);
}

int64_t zigzagDecode(uint64_t u) {
    return (u & 1ull) ? -static_cast<int64_t>((u >> 1) + 1ull)
                      : static_cast<int64_t>(u >> 1);
}

void writeLE32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}

uint32_t readLE32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

uint8_t sampleRateCode(uint32_t sr) {
    switch (sr) {
        case 88200:  return 1;
        case 176400: return 2;
        case 192000: return 3;
        case 8000:   return 4;
        case 16000:  return 5;
        case 22050:  return 6;
        case 24000:  return 7;
        case 32000:  return 8;
        case 44100:  return 9;
        case 48000:  return 10;
        case 96000:  return 11;
        default:     return 0; // use STREAMINFO
    }
}

uint8_t sampleSizeCode(uint16_t bps) {
    switch (bps) {
        case 8:  return 1;
        case 12: return 2;
        case 16: return 4;
        case 20: return 5;
        case 24: return 6;
        default: return 0; // use STREAMINFO
    }
}

int64_t fixedPredict(const int32_t* s, size_t i, int order) {
    switch (order) {
        case 0: return 0;
        case 1: return static_cast<int64_t>(s[i - 1]);
        case 2: return 2ll * s[i - 1] - s[i - 2];
        case 3: return 3ll * s[i - 1] - 3ll * s[i - 2] + s[i - 3];
        case 4: return 4ll * s[i - 1] - 6ll * s[i - 2] + 4ll * s[i - 3] - s[i - 4];
        default: return 0;
    }
}

// Compute best Rice parameter and estimated bit cost for a residual vector (single partition, order=0)
bool encodeFixedSubframeTo(BitWriter& bw, const int32_t* samples, size_t n, uint16_t bps,
                           int order, int& out_rice_param, bool& out_rice2, uint64_t& out_est_bits) {
    if (n < static_cast<size_t>(order)) return false;
    std::vector<int64_t> res(n - static_cast<size_t>(order));
    uint64_t sum_zz = 0;
    uint64_t max_zz = 0;
    for (size_t i = static_cast<size_t>(order); i < n; ++i) {
        int64_t r = static_cast<int64_t>(samples[i]) - fixedPredict(samples, i, order);
        res[i - static_cast<size_t>(order)] = r;
        uint64_t zz = zigzagEncode(r);
        sum_zz += zz;
        if (zz > max_zz) max_zz = zz;
    }

    // Choose optimal Rice parameter k in 0..30
    int best_k = 0;
    uint64_t best_bits = std::numeric_limits<uint64_t>::max();
    for (int k = 0; k <= 30; ++k) {
        // Reject if any quotient would be excessively large
        if ((max_zz >> k) > 2048ull) continue;
        uint64_t bits = 0;
        for (int64_t r : res) {
            uint64_t zz = zigzagEncode(r);
            bits += (zz >> k) + 1ull + static_cast<uint64_t>(k);
        }
        if (bits < best_bits) {
            best_bits = bits;
            best_k = k;
        }
    }
    if (best_bits == std::numeric_limits<uint64_t>::max()) return false;

    bool use_rice2 = (best_k >= 15);
    out_rice_param = best_k;
    out_rice2 = use_rice2;
    // Header (8) + warmup (order*bps) + residual header (2+4+(4 or 5)) + payload
    out_est_bits = 8ull + static_cast<uint64_t>(order) * bps + 6ull + (use_rice2 ? 5ull : 4ull) + best_bits;
    (void)bw;
    return true;
}

void writeSubframe(BitWriter& bw, const int32_t* samples, size_t n, uint16_t bps) {
    // 1. Check CONSTANT
    bool is_const = true;
    for (size_t i = 1; i < n; ++i) {
        if (samples[i] != samples[0]) {
            is_const = false;
            break;
        }
    }
    if (is_const) {
        bw.writeBits(0, 1); // zero pad
        bw.writeBits(0, 6); // CONSTANT
        bw.writeBits(0, 1); // no wasted bits
        bw.writeSigned(samples[0], bps);
        return;
    }

    // 2. Compare FIXED orders 0..4 against VERBATIM
    uint64_t verbatim_bits = 8ull + static_cast<uint64_t>(n) * bps;
    int best_order = -1;
    int best_k = 0;
    bool best_rice2 = false;
    uint64_t best_bits = verbatim_bits;

    for (int order = 0; order <= 4; ++order) {
        int k = 0;
        bool r2 = false;
        uint64_t est = 0;
        if (encodeFixedSubframeTo(bw, samples, n, bps, order, k, r2, est) && est < best_bits) {
            best_bits = est;
            best_order = order;
            best_k = k;
            best_rice2 = r2;
        }
    }

    if (best_order < 0) {
        // VERBATIM
        bw.writeBits(0, 1);
        bw.writeBits(1, 6); // VERBATIM
        bw.writeBits(0, 1);
        for (size_t i = 0; i < n; ++i) {
            bw.writeSigned(samples[i], bps);
        }
        return;
    }

    // FIXED
    bw.writeBits(0, 1);
    bw.writeBits(static_cast<uint64_t>(8 + best_order), 6);
    bw.writeBits(0, 1);
    for (int i = 0; i < best_order; ++i) {
        bw.writeSigned(samples[i], bps);
    }
    bw.writeBits(best_rice2 ? 1u : 0u, 2); // Rice / Rice2
    bw.writeBits(0, 4);                    // partition_order = 0
    bw.writeBits(static_cast<uint64_t>(best_k), best_rice2 ? 5 : 4);

    for (size_t i = static_cast<size_t>(best_order); i < n; ++i) {
        int64_t r = static_cast<int64_t>(samples[i]) - fixedPredict(samples, i, best_order);
        uint64_t zz = zigzagEncode(r);
        uint32_t q = static_cast<uint32_t>(zz >> best_k);
        uint64_t rem = (best_k > 0) ? (zz & ((1ull << best_k) - 1ull)) : 0ull;
        bw.writeUnary(q);
        if (best_k > 0) bw.writeBits(rem, best_k);
    }
}

bool decodeResidual(BitReader& br, size_t block_size, size_t pred_order, std::vector<int64_t>& residuals) {
    uint64_t method = 0, part_order = 0;
    if (!br.readBits(2, method) || !br.readBits(4, part_order)) return false;
    if (method > 1) return false;
    size_t num_parts = 1u << part_order;
    if (num_parts == 0 || (block_size % num_parts) != 0) return false;
    size_t part_samples = block_size / num_parts;
    if (part_samples < pred_order) return false;

    int param_bits = (method == 0) ? 4 : 5;
    uint64_t escape_val = (method == 0) ? 15u : 31u;

    residuals.clear();
    residuals.reserve(block_size - pred_order);

    for (size_t p = 0; p < num_parts; ++p) {
        size_t count = (p == 0) ? (part_samples - pred_order) : part_samples;
        uint64_t param = 0;
        if (!br.readBits(param_bits, param)) return false;
        if (param == escape_val) {
            uint64_t raw_bps = 0;
            if (!br.readBits(5, raw_bps)) return false;
            for (size_t i = 0; i < count; ++i) {
                int64_t v = 0;
                if (raw_bps > 0 && !br.readSigned(static_cast<int>(raw_bps), v)) return false;
                residuals.push_back(v);
            }
        } else {
            int k = static_cast<int>(param);
            for (size_t i = 0; i < count; ++i) {
                uint32_t q = 0;
                if (!br.readUnary(q)) return false;
                uint64_t rem = 0;
                if (k > 0 && !br.readBits(k, rem)) return false;
                uint64_t u = (static_cast<uint64_t>(q) << k) | rem;
                residuals.push_back(zigzagDecode(u));
            }
        }
    }
    return residuals.size() == block_size - pred_order;
}

bool decodeSubframe(BitReader& br, size_t block_size, int bps, std::vector<int64_t>& out) {
    uint64_t pad = 0, stype = 0, wasted_flag = 0;
    if (!br.readBits(1, pad) || pad != 0) return false;
    if (!br.readBits(6, stype)) return false;
    if (!br.readBits(1, wasted_flag)) return false;

    int wasted = 0;
    if (wasted_flag) {
        uint32_t w = 0;
        if (!br.readUnary(w)) return false;
        wasted = static_cast<int>(w) + 1;
    }
    int eff_bps = bps - wasted;
    if (eff_bps <= 0 || eff_bps > 33) return false;

    out.assign(block_size, 0);

    if (stype == 0) {
        // CONSTANT
        int64_t v = 0;
        if (!br.readSigned(eff_bps, v)) return false;
        std::fill(out.begin(), out.end(), v);
    } else if (stype == 1) {
        // VERBATIM
        for (size_t i = 0; i < block_size; ++i) {
            if (!br.readSigned(eff_bps, out[i])) return false;
        }
    } else if (stype >= 8 && stype <= 12) {
        // FIXED
        int order = static_cast<int>(stype - 8);
        if (static_cast<size_t>(order) > block_size) return false;
        for (int i = 0; i < order; ++i) {
            if (!br.readSigned(eff_bps, out[static_cast<size_t>(i)])) return false;
        }
        std::vector<int64_t> residuals;
        if (!decodeResidual(br, block_size, static_cast<size_t>(order), residuals)) return false;
        for (size_t i = static_cast<size_t>(order); i < block_size; ++i) {
            int64_t pred = 0;
            switch (order) {
                case 0: pred = 0; break;
                case 1: pred = out[i - 1]; break;
                case 2: pred = 2 * out[i - 1] - out[i - 2]; break;
                case 3: pred = 3 * out[i - 1] - 3 * out[i - 2] + out[i - 3]; break;
                case 4: pred = 4 * out[i - 1] - 6 * out[i - 2] + 4 * out[i - 3] - out[i - 4]; break;
            }
            out[i] = pred + residuals[i - static_cast<size_t>(order)];
        }
    } else if (stype >= 32) {
        // LPC
        int order = static_cast<int>(stype - 32) + 1;
        if (static_cast<size_t>(order) > block_size) return false;
        for (int i = 0; i < order; ++i) {
            if (!br.readSigned(eff_bps, out[static_cast<size_t>(i)])) return false;
        }
        uint64_t prec_m1 = 0;
        int64_t shift = 0;
        if (!br.readBits(4, prec_m1) || prec_m1 == 15) return false;
        if (!br.readSigned(5, shift) || shift < 0) return false;
        int prec = static_cast<int>(prec_m1) + 1;
        std::vector<int64_t> coeffs(static_cast<size_t>(order));
        for (int i = 0; i < order; ++i) {
            if (!br.readSigned(prec, coeffs[static_cast<size_t>(i)])) return false;
        }
        std::vector<int64_t> residuals;
        if (!decodeResidual(br, block_size, static_cast<size_t>(order), residuals)) return false;
        for (size_t i = static_cast<size_t>(order); i < block_size; ++i) {
            int64_t sum = 0;
            for (int j = 0; j < order; ++j) {
                sum += coeffs[static_cast<size_t>(j)] * out[i - 1 - static_cast<size_t>(j)];
            }
            out[i] = (sum >> shift) + residuals[i - static_cast<size_t>(order)];
        }
    } else {
        return false;
    }

    if (wasted > 0) {
        for (auto& v : out) v <<= wasted;
    }
    return true;
}

uint32_t parseChannelMaskFromVorbisComment(const uint8_t* data, size_t len) {
    if (len < 8) return 0;
    size_t pos = 0;
    uint32_t vendor_len = readLE32(data + pos);
    pos += 4;
    if (pos + vendor_len + 4 > len) return 0;
    pos += vendor_len;
    uint32_t count = readLE32(data + pos);
    pos += 4;
    const std::string key = "WAVEFORMATEXTENSIBLE_CHANNEL_MASK=";
    for (uint32_t i = 0; i < count; ++i) {
        if (pos + 4 > len) break;
        uint32_t clen = readLE32(data + pos);
        pos += 4;
        if (pos + clen > len) break;
        std::string comment(reinterpret_cast<const char*>(data + pos), clen);
        pos += clen;
        // Case-insensitive prefix check
        if (comment.size() > key.size()) {
            bool match = true;
            for (size_t k = 0; k < key.size(); ++k) {
                char a = comment[k];
                if (a >= 'a' && a <= 'z') a = static_cast<char>(a - 'a' + 'A');
                if (a != key[k]) { match = false; break; }
            }
            if (match) {
                try {
                    return static_cast<uint32_t>(std::stoul(comment.substr(key.size()), nullptr, 0));
                } catch (...) {
                    return 0;
                }
            }
        }
    }
    return 0;
}

} // namespace

Result FlacIO::readFile(const std::string& path, AudioBuffer& out) {
    std::ifstream ifs = openInputFileUtf8(path, std::ios::binary);
    if (!ifs) return Result::fail("Cannot open FLAC file: " + path);
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    return decodeBytes(data, out);
}

Result FlacIO::writeFile(const std::string& path, const AudioBuffer& buf, uint16_t bits_per_sample) {
    std::vector<uint8_t> data;
    Result r = encodeBytes(buf, bits_per_sample, data);
    if (!r) return r;
    std::ofstream ofs = openOutputFileUtf8(path, std::ios::binary);
    if (!ofs) return Result::fail("Cannot open FLAC file for writing: " + path);
    ofs.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    if (!ofs) return Result::fail("Failed to write FLAC file: " + path);
    return Result::success();
}

Result FlacIO::encodeBytes(const AudioBuffer& buf, uint16_t bits_per_sample, std::vector<uint8_t>& out) {
    out.clear();
    uint32_t num_ch = static_cast<uint32_t>(buf.numChannels());
    size_t total_frames = buf.numFrames();
    if (num_ch == 0 || num_ch > 8) return Result::fail("FLAC supports 1..8 channels");
    if (bits_per_sample != 16 && bits_per_sample != 24) {
        return Result::fail("FLAC encoder supports 16-bit or 24-bit");
    }
    if (buf.sample_rate == 0 || buf.sample_rate > 655350) {
        return Result::fail("FLAC sample rate out of range");
    }

    // Quantize to signed integer PCM and compute MD5 simultaneously
    double scale = (bits_per_sample == 16) ? 32768.0 : 8388608.0;
    int32_t qmin = (bits_per_sample == 16) ? -32768 : -8388608;
    int32_t qmax = (bits_per_sample == 16) ? 32767 : 8388607;

    std::vector<std::vector<int32_t>> pcm(num_ch, std::vector<int32_t>(total_frames, 0));
    Md5 md5;
    std::vector<uint8_t> md5_chunk;
    md5_chunk.reserve(4096 * num_ch * (bits_per_sample / 8));

    for (size_t f = 0; f < total_frames; ++f) {
        for (uint32_t c = 0; c < num_ch; ++c) {
            float s = std::clamp(buf.channels[c][f], -1.0f, 1.0f);
            int32_t q = static_cast<int32_t>(std::llrint(static_cast<double>(s) * scale));
            q = std::clamp(q, qmin, qmax);
            pcm[c][f] = q;
            md5_chunk.push_back(static_cast<uint8_t>(q & 0xFF));
            md5_chunk.push_back(static_cast<uint8_t>((q >> 8) & 0xFF));
            if (bits_per_sample == 24) {
                md5_chunk.push_back(static_cast<uint8_t>((q >> 16) & 0xFF));
            }
        }
        if (md5_chunk.size() >= 16384) {
            md5.update(md5_chunk.data(), md5_chunk.size());
            md5_chunk.clear();
        }
    }
    if (!md5_chunk.empty()) md5.update(md5_chunk.data(), md5_chunk.size());
    auto digest = md5.finalDigest();

    // Encode frames first so we know min/max frame size
    constexpr uint16_t kBlockSize = 4096;
    std::vector<uint8_t> frames_blob;
    uint32_t min_frame_size = std::numeric_limits<uint32_t>::max();
    uint32_t max_frame_size = 0;
    uint64_t frame_index = 0;

    uint8_t sr_code = sampleRateCode(buf.sample_rate);
    uint8_t bps_code = sampleSizeCode(bits_per_sample);

    for (size_t offset = 0; offset < total_frames; offset += kBlockSize, ++frame_index) {
        size_t bs = std::min<size_t>(kBlockSize, total_frames - offset);
        BitWriter fbw;

        // Frame header
        fbw.writeBits(0x3FFE, 14); // Sync code
        fbw.writeBits(0, 1);       // Reserved
        fbw.writeBits(0, 1);       // Fixed blocksize strategy

        uint8_t bs_code = (bs == 4096) ? 0x0Cu : 0x07u; // 0x07 = 16-bit (bs-1) at end of header
        fbw.writeBits(bs_code, 4);
        fbw.writeBits(sr_code, 4);
        fbw.writeBits(num_ch - 1, 4); // Independent channels
        fbw.writeBits(bps_code, 3);
        fbw.writeBits(0, 1);          // Reserved

        fbw.writeUtf8Number(frame_index);
        if (bs_code == 0x07u) {
            fbw.writeBits(bs - 1, 16);
        }
        fbw.alignToByte();

        uint8_t hcrc = crc8(fbw.bytes().data(), fbw.bytes().size());
        fbw.writeBits(hcrc, 8);

        // Subframes
        for (uint32_t c = 0; c < num_ch; ++c) {
            writeSubframe(fbw, pcm[c].data() + offset, bs, bits_per_sample);
        }
        fbw.alignToByte();

        // CRC-16 footer
        uint16_t fcrc = crc16(fbw.bytes().data(), fbw.bytes().size());
        fbw.writeBits(fcrc, 16);

        uint32_t fsz = static_cast<uint32_t>(fbw.bytes().size());
        min_frame_size = std::min(min_frame_size, fsz);
        max_frame_size = std::max(max_frame_size, fsz);
        frames_blob.insert(frames_blob.end(), fbw.bytes().begin(), fbw.bytes().end());
    }
    if (total_frames == 0) {
        min_frame_size = 0;
        max_frame_size = 0;
    }

    // Build optional VORBIS_COMMENT for channel mask (and vendor tag)
    uint32_t mask = buf.channel_mask != 0 ? buf.channel_mask : defaultChannelMask(buf.layout);
    std::vector<uint8_t> vc_block;
    {
        const std::string vendor = kFlacVendor;
        writeLE32(vc_block, static_cast<uint32_t>(vendor.size()));
        vc_block.insert(vc_block.end(), vendor.begin(), vendor.end());

        std::vector<std::string> comments;
        if (mask != 0) {
            char hexbuf[64];
            std::snprintf(hexbuf, sizeof(hexbuf), "WAVEFORMATEXTENSIBLE_CHANNEL_MASK=0x%04X", mask);
            comments.emplace_back(hexbuf);
        }
        writeLE32(vc_block, static_cast<uint32_t>(comments.size()));
        for (const auto& cm : comments) {
            writeLE32(vc_block, static_cast<uint32_t>(cm.size()));
            vc_block.insert(vc_block.end(), cm.begin(), cm.end());
        }
    }

    // Stream marker
    out.insert(out.end(), {'f', 'L', 'a', 'C'});

    // Metadata block 0: STREAMINFO (not last because VORBIS_COMMENT follows)
    out.push_back(0x00u); // is_last=0, type=0 (STREAMINFO)
    out.push_back(0x00u);
    out.push_back(0x00u);
    out.push_back(34u);

    BitWriter sbw;
    sbw.writeBits(kBlockSize, 16);
    sbw.writeBits(kBlockSize, 16);
    sbw.writeBits(min_frame_size, 24);
    sbw.writeBits(max_frame_size, 24);
    sbw.writeBits(buf.sample_rate, 20);
    sbw.writeBits(num_ch - 1, 3);
    sbw.writeBits(bits_per_sample - 1, 5);
    sbw.writeBits(total_frames, 36);
    sbw.alignToByte();
    out.insert(out.end(), sbw.bytes().begin(), sbw.bytes().end());
    out.insert(out.end(), digest.begin(), digest.end());

    // Metadata block 1: VORBIS_COMMENT (last metadata block)
    out.push_back(0x84u); // is_last=1, type=4 (VORBIS_COMMENT)
    uint32_t vclen = static_cast<uint32_t>(vc_block.size());
    out.push_back(static_cast<uint8_t>((vclen >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((vclen >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(vclen & 0xFF));
    out.insert(out.end(), vc_block.begin(), vc_block.end());

    // Frames
    out.insert(out.end(), frames_blob.begin(), frames_blob.end());
    return Result::success();
}

Result FlacIO::decodeBytes(const std::vector<uint8_t>& data, AudioBuffer& out) {
    out = AudioBuffer{};
    if (data.size() < 42 || std::memcmp(data.data(), "fLaC", 4) != 0) {
        return Result::fail("Not a valid FLAC stream (missing fLaC marker)");
    }

    size_t pos = 4;
    bool has_streaminfo = false;
    uint32_t si_sample_rate = 0;
    uint32_t si_channels = 0;
    uint16_t si_bps = 0;
    uint64_t si_total_samples = 0;
    std::array<uint8_t, 16> si_md5{};
    uint32_t channel_mask = 0;

    bool is_last = false;
    while (!is_last) {
        if (pos + 4 > data.size()) return Result::fail("Truncated FLAC metadata header");
        uint8_t hdr = data[pos];
        is_last = (hdr & 0x80u) != 0;
        uint8_t btype = hdr & 0x7Fu;
        uint32_t blen = (static_cast<uint32_t>(data[pos + 1]) << 16) |
                        (static_cast<uint32_t>(data[pos + 2]) << 8) |
                        static_cast<uint32_t>(data[pos + 3]);
        pos += 4;
        if (pos + blen > data.size()) return Result::fail("Truncated FLAC metadata block");

        if (btype == 0) {
            if (blen < 34) return Result::fail("STREAMINFO block too small");
            BitReader sr(data.data() + pos, blen);
            uint64_t min_bs, max_bs, min_fs, max_fs, sr_v, ch_m1, bps_m1, tot;
            sr.readBits(16, min_bs);
            sr.readBits(16, max_bs);
            sr.readBits(24, min_fs);
            sr.readBits(24, max_fs);
            sr.readBits(20, sr_v);
            sr.readBits(3, ch_m1);
            sr.readBits(5, bps_m1);
            sr.readBits(36, tot);
            si_sample_rate = static_cast<uint32_t>(sr_v);
            si_channels = static_cast<uint32_t>(ch_m1) + 1;
            si_bps = static_cast<uint16_t>(bps_m1) + 1;
            si_total_samples = tot;
            std::memcpy(si_md5.data(), data.data() + pos + 18, 16);
            has_streaminfo = true;
        } else if (btype == 4) {
            uint32_t parsed_mask = parseChannelMaskFromVorbisComment(data.data() + pos, blen);
            if (parsed_mask != 0) channel_mask = parsed_mask;
        }
        pos += blen;
    }

    if (!has_streaminfo) return Result::fail("FLAC missing STREAMINFO block");
    if (si_channels == 0 || si_channels > 8) return Result::fail("Unsupported FLAC channel count");
    if (si_bps < 4 || si_bps > 32) return Result::fail("Unsupported FLAC bit depth");

    std::vector<std::vector<int32_t>> decoded(si_channels);
    if (si_total_samples > 0 && si_total_samples < (1ull << 30)) {
        for (uint32_t c = 0; c < si_channels; ++c) {
            decoded[c].reserve(static_cast<size_t>(si_total_samples));
        }
    }

    BitReader br(data.data() + pos, data.size() - pos);
    const uint8_t* stream_base = data.data() + pos;

    while (!br.eof()) {
        size_t frame_start = br.bytePos();
        uint64_t sync = 0, res0 = 0, strat = 0;
        if (!br.readBits(14, sync) || sync != 0x3FFE) {
            return Result::fail("Invalid FLAC frame sync code");
        }
        if (!br.readBits(1, res0) || res0 != 0) return Result::fail("Invalid FLAC frame reserved bit");
        if (!br.readBits(1, strat)) return Result::fail("Truncated FLAC frame header");

        uint64_t bs_code = 0, sr_code = 0, ch_assign = 0, ss_code = 0, res1 = 0;
        if (!br.readBits(4, bs_code) || !br.readBits(4, sr_code) ||
            !br.readBits(4, ch_assign) || !br.readBits(3, ss_code) ||
            !br.readBits(1, res1) || res1 != 0) {
            return Result::fail("Invalid FLAC frame header fields");
        }

        uint64_t coded_num = 0;
        if (!br.readUtf8Number(coded_num)) return Result::fail("Invalid FLAC UTF-8 coded number");

        // Block size
        size_t block_size = 0;
        if (bs_code == 1) block_size = 192;
        else if (bs_code >= 2 && bs_code <= 5) block_size = 576u << (bs_code - 2);
        else if (bs_code == 6) {
            uint64_t v = 0;
            if (!br.readBits(8, v)) return Result::fail("Truncated 8-bit block size");
            block_size = static_cast<size_t>(v + 1);
        } else if (bs_code == 7) {
            uint64_t v = 0;
            if (!br.readBits(16, v)) return Result::fail("Truncated 16-bit block size");
            block_size = static_cast<size_t>(v + 1);
        } else if (bs_code >= 8 && bs_code <= 15) {
            block_size = 256u << (bs_code - 8);
        } else {
            return Result::fail("Reserved FLAC block size code 0");
        }

        // Sample rate
        uint32_t frame_sr = si_sample_rate;
        if (sr_code == 12) { uint64_t v = 0; if (!br.readBits(8, v)) return Result::fail("Truncated SR"); frame_sr = static_cast<uint32_t>(v * 1000); }
        else if (sr_code == 13) { uint64_t v = 0; if (!br.readBits(16, v)) return Result::fail("Truncated SR"); frame_sr = static_cast<uint32_t>(v); }
        else if (sr_code == 14) { uint64_t v = 0; if (!br.readBits(16, v)) return Result::fail("Truncated SR"); frame_sr = static_cast<uint32_t>(v * 10); }
        else if (sr_code == 15) return Result::fail("Invalid FLAC sample rate code 15");
        (void)frame_sr;

        // Sample size
        int frame_bps = si_bps;
        switch (ss_code) {
            case 0: frame_bps = si_bps; break;
            case 1: frame_bps = 8; break;
            case 2: frame_bps = 12; break;
            case 4: frame_bps = 16; break;
            case 5: frame_bps = 20; break;
            case 6: frame_bps = 24; break;
            default: return Result::fail("Invalid FLAC sample size code");
        }

        // Verify header CRC-8
        size_t hdr_end = br.bytePos();
        uint64_t file_crc8 = 0;
        if (!br.readBits(8, file_crc8)) return Result::fail("Truncated FLAC header CRC-8");
        uint8_t calc_crc8 = crc8(stream_base + frame_start, hdr_end - frame_start);
        if (calc_crc8 != static_cast<uint8_t>(file_crc8)) {
            return Result::fail("FLAC frame header CRC-8 mismatch");
        }

        uint32_t frame_ch = (ch_assign < 8) ? static_cast<uint32_t>(ch_assign + 1) : 2u;
        if (frame_ch != si_channels || ch_assign > 10) {
            return Result::fail("FLAC channel assignment mismatch");
        }

        std::vector<std::vector<int64_t>> sub(frame_ch);
        for (uint32_t c = 0; c < frame_ch; ++c) {
            int sub_bps = frame_bps;
            if ((ch_assign == 8 && c == 1) || (ch_assign == 9 && c == 0) || (ch_assign == 10 && c == 1)) {
                sub_bps += 1; // Side channel gets +1 bit per RFC 9639
            }
            if (!decodeSubframe(br, block_size, sub_bps, sub[c])) {
                return Result::fail("Failed to decode FLAC subframe");
            }
        }

        br.alignToByte();
        size_t frame_body_end = br.bytePos();
        uint64_t file_crc16 = 0;
        if (!br.readBits(16, file_crc16)) return Result::fail("Truncated FLAC footer CRC-16");
        uint16_t calc_crc16 = crc16(stream_base + frame_start, frame_body_end - frame_start);
        if (calc_crc16 != static_cast<uint16_t>(file_crc16)) {
            return Result::fail("FLAC frame CRC-16 mismatch");
        }

        // Stereo decorrelation reconstruction
        if (ch_assign == 8) {
            // Left / Side: R = L - S
            for (size_t i = 0; i < block_size; ++i) sub[1][i] = sub[0][i] - sub[1][i];
        } else if (ch_assign == 9) {
            // Side / Right: L = R + S
            for (size_t i = 0; i < block_size; ++i) sub[0][i] = sub[1][i] + sub[0][i];
        } else if (ch_assign == 10) {
            // Mid / Side: mid = (mid << 1) | (side & 1); L = (mid + side) >> 1; R = (mid - side) >> 1
            for (size_t i = 0; i < block_size; ++i) {
                int64_t mid = sub[0][i];
                int64_t side = sub[1][i];
                mid = (mid << 1) | (side & 1);
                sub[0][i] = (mid + side) >> 1;
                sub[1][i] = (mid - side) >> 1;
            }
        }

        for (uint32_t c = 0; c < frame_ch; ++c) {
            for (size_t i = 0; i < block_size; ++i) {
                decoded[c].push_back(static_cast<int32_t>(sub[c][i]));
            }
        }
    }

    size_t num_frames = decoded[0].size();
    if (si_total_samples != 0 && num_frames != si_total_samples) {
        return Result::fail("FLAC decoded sample count mismatch vs STREAMINFO");
    }

    // Verify MD5 if non-zero in STREAMINFO
    bool has_md5 = false;
    for (uint8_t b : si_md5) if (b != 0) { has_md5 = true; break; }
    if (has_md5) {
        Md5 md5;
        uint32_t bytes_per_sample = (si_bps + 7) / 8;
        std::vector<uint8_t> chunk;
        chunk.reserve(16384);
        for (size_t f = 0; f < num_frames; ++f) {
            for (uint32_t c = 0; c < si_channels; ++c) {
                int32_t q = decoded[c][f];
                for (uint32_t b = 0; b < bytes_per_sample; ++b) {
                    chunk.push_back(static_cast<uint8_t>((q >> (8 * b)) & 0xFF));
                }
            }
            if (chunk.size() >= 16384) {
                md5.update(chunk.data(), chunk.size());
                chunk.clear();
            }
        }
        if (!chunk.empty()) md5.update(chunk.data(), chunk.size());
        auto calc_md5 = md5.finalDigest();
        if (calc_md5 != si_md5) {
            return Result::fail("FLAC MD5 integrity check failed");
        }
    }

    ChannelLayout layout = inferChannelLayout(si_channels, channel_mask);
    out.allocate(si_channels, num_frames, si_sample_rate, layout, channel_mask);
    out.source_bits_per_sample = si_bps;

    double inv_scale = 1.0 / static_cast<double>(1ull << (si_bps - 1));
    for (uint32_t c = 0; c < si_channels; ++c) {
        for (size_t f = 0; f < num_frames; ++f) {
            out.channels[c][f] = static_cast<float>(static_cast<double>(decoded[c][f]) * inv_scale);
        }
    }

    return Result::success();
}

} // namespace ethdaw
