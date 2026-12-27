#include "audio_io.hpp"
#include "utf8_path.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>

namespace ethdaw {
namespace {

std::string lowerExt(const std::string& path) {
    auto pos = path.rfind('.');
    if (pos == std::string::npos) return "";
    std::string ext = path.substr(pos);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

} // namespace

Result AudioIO::readFile(const std::string& path, AudioBuffer& out) {
    std::ifstream ifs = openInputFileUtf8(path, std::ios::binary);
    if (!ifs) return Result::fail("Cannot open audio file: " + path);
    char magic[4] = {};
    ifs.read(magic, 4);
    ifs.close();

    if (std::memcmp(magic, "fLaC", 4) == 0) {
        return FlacIO::readFile(path, out);
    }
    if (std::memcmp(magic, "RIFF", 4) == 0) {
        return WavIO::readFile(path, out);
    }
    std::string ext = lowerExt(path);
    if (ext == ".flac") return FlacIO::readFile(path, out);
    if (ext == ".wav") return WavIO::readFile(path, out);
    return Result::fail("Unrecognized audio format: " + path);
}

Result AudioIO::writeFile(const std::string& path, const AudioBuffer& buf, AudioFileFormat format) {
    if (format == AudioFileFormat::Auto) {
        std::string ext = lowerExt(path);
        if (ext == ".flac") {
            format = (buf.source_bits_per_sample <= 16) ? AudioFileFormat::Flac16 : AudioFileFormat::Flac24;
        } else {
            format = AudioFileFormat::WavPcm24;
        }
    }

    switch (format) {
        case AudioFileFormat::WavPcm16:   return WavIO::writeFile(path, buf, WavSampleFormat::Pcm16);
        case AudioFileFormat::WavPcm24:   return WavIO::writeFile(path, buf, WavSampleFormat::Pcm24);
        case AudioFileFormat::WavFloat32: return WavIO::writeFile(path, buf, WavSampleFormat::Float32);
        case AudioFileFormat::Flac16:     return FlacIO::writeFile(path, buf, 16);
        case AudioFileFormat::Flac24:     return FlacIO::writeFile(path, buf, 24);
        case AudioFileFormat::Auto:       return WavIO::writeFile(path, buf, WavSampleFormat::Pcm24);
    }
    return Result::fail("Unsupported AudioFileFormat");
}

} // namespace ethdaw
