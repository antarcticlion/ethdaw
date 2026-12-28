#include "vst3/vst3_scanner.hpp"
#include "vst3/vst3_abi.hpp"
#include "core/utf8_path.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <sstream>

#if defined(_WIN32)
    #ifndef NOMINMAX
        #define NOMINMAX
    #endif
    #include <windows.h>
#else
    #include <dlfcn.h>
#endif

namespace fs = std::filesystem;

namespace ethdaw {
namespace {

std::string toLowerCopy(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

bool containsFxSubCategory(const std::string& sub_cat) {
    // VST3 subcategory tokens are '|'-separated; FX plugins carry "Fx".
    std::string lo = toLowerCopy(sub_cat);
    size_t start = 0;
    while (start <= lo.size()) {
        size_t sep = lo.find('|', start);
        std::string tok = lo.substr(start, sep == std::string::npos ? std::string::npos : sep - start);
        if (tok == "fx" || tok.find("effect") != std::string::npos) return true;
        if (sep == std::string::npos) break;
        start = sep + 1;
    }
    return false;
}

bool containsInstrumentSubCategory(const std::string& sub_cat) {
    std::string lo = toLowerCopy(sub_cat);
    return lo.find("instrument") != std::string::npos ||
           lo.find("synth") != std::string::npos ||
           lo.find("sampler") != std::string::npos ||
           lo.find("drum") != std::string::npos ||
           lo.find("piano") != std::string::npos;
}

std::string platformArchDir() {
#if defined(_WIN32)
    #if defined(_M_ARM64) || defined(__aarch64__)
        return "arm64-win";
    #else
        return "x86_64-win";
    #endif
#elif defined(__aarch64__)
    return "aarch64-linux";
#elif defined(__arm__)
    return "armv7l-linux";
#else
    return "x86_64-linux";
#endif
}

} // namespace

std::vector<std::string> Vst3Scanner::defaultSearchPaths() {
    std::vector<std::string> dirs;

    // Optional override environment variable (colon-separated on POSIX, semicolon on Windows)
    std::string env_str = getEnvUtf8("ETHDAW_VST3_PATH");
    if (!env_str.empty()) {
        char sep =
#if defined(_WIN32)
            ';';
#else
            ':';
#endif
        std::stringstream ss(env_str);
        std::string item;
        while (std::getline(ss, item, sep)) {
            if (!item.empty()) dirs.push_back(item);
        }
    }

#if defined(_WIN32)
    std::string local_app = getEnvUtf8("LOCALAPPDATA");
    if (!local_app.empty()) {
        dirs.push_back(local_app + "/Programs/VST3");
        dirs.push_back(local_app + "/Programs/Common/VST3");
    }
    std::string common_pf = getEnvUtf8("COMMONPROGRAMFILES");
    if (!common_pf.empty()) {
        dirs.push_back(common_pf + "/VST3");
    } else {
        dirs.push_back("C:/Program Files/Common Files/VST3");
    }
    dirs.push_back("C:/Program Files/VST3");
#else
    std::string home = getEnvUtf8("HOME");
    if (!home.empty()) {
        dirs.push_back(home + "/.vst3");
    }
    dirs.push_back("/usr/local/lib/vst3");
    dirs.push_back("/usr/lib/vst3");
#endif
    return dirs;
}

std::string Vst3Scanner::resolveModuleBinary(const std::string& bundle_or_binary_path) {
    std::error_code ec;
    fs::path p = fsPathFromUtf8(bundle_or_binary_path);
    if (!fs::exists(p, ec)) return "";

    if (fs::is_regular_file(p, ec)) {
        return utf8FromFsPath(p.lexically_normal());
    }
    if (!fs::is_directory(p, ec)) return "";

    // Standard VST3 bundle layout: <Name>.vst3/Contents/<arch-os>/<Name>.so (or .vst3 on Windows)
    fs::path arch_dir = p / "Contents" / platformArchDir();
    if (fs::exists(arch_dir, ec) && fs::is_directory(arch_dir, ec)) {
        std::string stem = utf8FromFsPath(p.stem());
#if defined(_WIN32)
        fs::path exact = arch_dir / fsPathFromUtf8(stem + ".vst3");
        if (fs::is_regular_file(exact, ec)) return utf8FromFsPath(exact.lexically_normal());
        for (const auto& entry : fs::directory_iterator(arch_dir, ec)) {
            if (entry.is_regular_file(ec)) {
                std::string ext = toLowerCopy(utf8FromFsPath(entry.path().extension()));
                if (ext == ".vst3" || ext == ".dll") {
                    return utf8FromFsPath(entry.path().lexically_normal());
                }
            }
        }
#else
        fs::path exact = arch_dir / fsPathFromUtf8(stem + ".so");
        if (fs::is_regular_file(exact, ec)) return utf8FromFsPath(exact.lexically_normal());
        for (const auto& entry : fs::directory_iterator(arch_dir, ec)) {
            if (entry.is_regular_file(ec)) {
                std::string ext = toLowerCopy(utf8FromFsPath(entry.path().extension()));
                if (ext == ".so") {
                    return utf8FromFsPath(entry.path().lexically_normal());
                }
            }
        }
#endif
    }

    // Fallback: search inside Contents/ for any matching shared library
    fs::path contents = p / "Contents";
    if (fs::exists(contents, ec) && fs::is_directory(contents, ec)) {
        for (const auto& entry : fs::recursive_directory_iterator(contents, ec)) {
            if (!entry.is_regular_file(ec)) continue;
            std::string ext = toLowerCopy(entry.path().extension().string());
#if defined(_WIN32)
            if (ext == ".vst3" || ext == ".dll") return utf8FromFsPath(entry.path().lexically_normal());
#else
            if (ext == ".so") return utf8FromFsPath(entry.path().lexically_normal());
#endif
        }
    }

    return "";
}

Result Vst3Scanner::scanBundle(const std::string& bundle_or_binary_path,
                               std::vector<Vst3PluginInfo>& out_plugins) {
    std::string bin = resolveModuleBinary(bundle_or_binary_path);
    if (bin.empty()) {
        return Result::fail("Cannot locate VST3 binary in: " + bundle_or_binary_path);
    }

#if defined(_WIN32)
    std::wstring wbin = wideFromUtf8(bin);
    HMODULE mod = LoadLibraryExW(wbin.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!mod) mod = LoadLibraryW(wbin.c_str());
    if (!mod) {
        return Result::fail("LoadLibraryW failed (GLE=" +
                            std::to_string(static_cast<unsigned long>(GetLastError())) + ") for: " + bin);
    }
    auto fn_init = reinterpret_cast<vst3::FnInitDll>(GetProcAddress(mod, "InitDll"));
    auto fn_exit = reinterpret_cast<vst3::FnExitDll>(GetProcAddress(mod, "ExitDll"));
    auto fn_get_factory = reinterpret_cast<vst3::FnGetPluginFactory>(GetProcAddress(mod, "GetPluginFactory"));
    if (fn_init) fn_init();
#else
    void* mod = dlopen(bin.c_str(), RTLD_LOCAL | RTLD_NOW);
    if (!mod) {
        const char* dl_err = dlerror();
        return Result::fail("dlopen failed for " + bin + ": " + (dl_err ? dl_err : "unknown"));
    }
    auto fn_entry = reinterpret_cast<vst3::FnModuleEntry>(dlsym(mod, "ModuleEntry"));
    auto fn_exit  = reinterpret_cast<vst3::FnModuleExit>(dlsym(mod, "ModuleExit"));
    auto fn_get_factory = reinterpret_cast<vst3::FnGetPluginFactory>(dlsym(mod, "GetPluginFactory"));
    if (fn_entry && !fn_entry(mod)) {
        dlclose(mod);
        return Result::fail("VST3 ModuleEntry returned false: " + bin);
    }
#endif

    auto cleanup = [&]() {
#if defined(_WIN32)
        if (fn_exit) fn_exit();
        FreeLibrary(mod);
#else
        if (fn_exit) fn_exit();
        dlclose(mod);
#endif
    };

    if (!fn_get_factory) {
        cleanup();
        return Result::fail("Missing GetPluginFactory export in: " + bin);
    }

    vst3::IPluginFactory* factory = fn_get_factory();
    if (!factory) {
        cleanup();
        return Result::fail("GetPluginFactory returned null in: " + bin);
    }

    vst3::PFactoryInfo finfo{};
    if (factory->getFactoryInfo(&finfo) != vst3::kResultOk) {
        std::memset(&finfo, 0, sizeof(finfo));
    }
    std::string default_vendor = finfo.vendor;

    vst3::IPluginFactory2* factory2 = nullptr;
    factory->queryInterface(vst3::kIPluginFactory2IID.data, reinterpret_cast<void**>(&factory2));

    vst3::int32 count = factory->countClasses();
    if (count < 0) count = 0;
    if (count > 64) count = 64; // sanity clamp against misbehaving factories
    for (vst3::int32 i = 0; i < count; ++i) {
        Vst3PluginInfo pi;
        pi.bundle_path = utf8FromFsPath(fsPathFromUtf8(bundle_or_binary_path).lexically_normal());
        pi.binary_path = bin;

        if (factory2) {
            vst3::PClassInfo2 ci2{};
            if (factory2->getClassInfo2(i, &ci2) == vst3::kResultOk) {
                pi.category = ci2.category;
                if (pi.category != "Audio Module Class") continue;
                pi.class_id = vst3::uidToHex(ci2.cid);
                pi.name = ci2.name;
                pi.vendor = ci2.vendor[0] ? ci2.vendor : default_vendor;
                pi.version = ci2.version;
                pi.sub_categories = ci2.subCategories;
                pi.is_instrument = containsInstrumentSubCategory(pi.sub_categories);
                pi.is_fx = containsFxSubCategory(pi.sub_categories);
                out_plugins.push_back(std::move(pi));
                continue;
            }
        }

        vst3::PClassInfo ci{};
        if (factory->getClassInfo(i, &ci) == vst3::kResultOk) {
            pi.category = ci.category;
            if (pi.category != "Audio Module Class") continue;
            pi.class_id = vst3::uidToHex(ci.cid);
            pi.name = ci.name;
            pi.vendor = default_vendor;
            pi.is_instrument = true; // Unknown subcategory in Factory v1 -> allow mounting
            out_plugins.push_back(std::move(pi));
        }
    }

    if (factory2) factory2->release();
    factory->release();
    cleanup();
    return Result::success();
}

std::vector<Vst3PluginInfo> Vst3Scanner::scanDirectory(const std::string& dir_path, bool instruments_only,
                                                       std::vector<std::string>* errors) {
    std::vector<Vst3PluginInfo> results;
    std::error_code ec;
    fs::path root = fsPathFromUtf8(dir_path);
    if (!fs::exists(root, ec) || !fs::is_directory(root, ec)) return results;

    for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
         it != fs::recursive_directory_iterator(); it.increment(ec)) {
        if (ec) { ec.clear(); continue; }
        const fs::path& p = it->path();
        std::string ext = toLowerCopy(p.extension().string());
        if (ext == ".vst3") {
            if (it->is_directory(ec)) {
                it.disable_recursion_pending();
            }
            std::vector<Vst3PluginInfo> found;
            Result sr = scanBundle(utf8FromFsPath(p), found);
            if (sr.ok) {
                for (auto& pi : found) {
                    if (!instruments_only || pi.is_instrument) {
                        results.push_back(std::move(pi));
                    }
                }
            } else if (errors) {
                errors->push_back(utf8FromFsPath(p) + ": " + sr.error);
            }
        }
    }
    return results;
}

std::vector<Vst3PluginInfo> Vst3Scanner::scanDefaultPaths(bool instruments_only,
                                                          std::vector<std::string>* errors) {
    std::vector<Vst3PluginInfo> all;
    for (const auto& dir : defaultSearchPaths()) {
        auto part = scanDirectory(dir, instruments_only, errors);
        all.insert(all.end(), std::make_move_iterator(part.begin()), std::make_move_iterator(part.end()));
    }
    return all;
}

} // namespace ethdaw
