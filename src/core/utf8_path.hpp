#pragma once

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#if defined(_WIN32)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
#endif

namespace ethdaw {

#if defined(_WIN32)
inline std::wstring wideFromUtf8(const std::string& utf8) {
    if (utf8.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
}

inline std::string utf8FromWide(const std::wstring& ws) {
    if (ws.empty()) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()),
                                     nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, ws.data(), static_cast<int>(ws.size()),
                        out.data(), needed, nullptr, nullptr);
    return out;
}
#endif

// Construct std::filesystem::path reliably from a UTF-8 std::string on both Linux/POSIX and Windows (CP932-safe).
inline std::filesystem::path fsPathFromUtf8(const std::string& utf8) {
#if defined(_WIN32)
    return std::filesystem::path(wideFromUtf8(utf8));
#else
    return std::filesystem::path(utf8);
#endif
}

// Convert std::filesystem::path to a forward-slash UTF-8 std::string.
inline std::string utf8FromFsPath(const std::filesystem::path& p) {
#if defined(_WIN32)
    return utf8FromWide(p.generic_wstring());
#else
    return p.generic_string();
#endif
}

// Open binary/text std::ifstream using a UTF-8 path (wide-char safe on MSVC & MinGW-w64).
inline std::ifstream openInputFileUtf8(const std::string& utf8_path,
                                       std::ios::openmode mode = std::ios::binary) {
    return std::ifstream(fsPathFromUtf8(utf8_path), mode);
}

// Open binary/text std::ofstream using a UTF-8 path (wide-char safe on MSVC & MinGW-w64).
inline std::ofstream openOutputFileUtf8(const std::string& utf8_path,
                                        std::ios::openmode mode = std::ios::binary) {
    return std::ofstream(fsPathFromUtf8(utf8_path), mode);
}

// Read environment variable as UTF-8 (safe for Japanese Windows user directories).
inline std::string getEnvUtf8(const char* ascii_name) {
    if (!ascii_name) return {};
#if defined(_WIN32)
    std::wstring wname = wideFromUtf8(ascii_name);
    DWORD len = GetEnvironmentVariableW(wname.c_str(), nullptr, 0);
    if (len == 0) return {};
    std::wstring buf(len, L'\0');
    DWORD got = GetEnvironmentVariableW(wname.c_str(), buf.data(), len);
    if (got == 0) return {};
    buf.resize(got);
    return utf8FromWide(buf);
#else
    const char* val = std::getenv(ascii_name);
    return val ? std::string(val) : std::string{};
#endif
}

} // namespace ethdaw
