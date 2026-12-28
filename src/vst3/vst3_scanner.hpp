#pragma once

#include "core/types.hpp"

#include <string>
#include <vector>

namespace ethdaw {

struct Vst3PluginInfo {
    std::string bundle_path;    // Path to .vst3 bundle directory or standalone binary
    std::string binary_path;    // Resolved platform shared library (.so / .vst3 DLL)
    std::string class_id;       // 32-char uppercase hex TUID
    std::string name;
    std::string vendor;
    std::string version;
    std::string category;       // e.g. "Audio Module Class"
    std::string sub_categories; // e.g. "Instrument|Synth"
    bool is_instrument = false;
    bool is_fx = false; // subcategory contains the Fx token
};

class Vst3Scanner {
public:
    // Default platform VST3 search paths (Linux/WSL2 & Windows + ETHDAW_VST3_PATH)
    static std::vector<std::string> defaultSearchPaths();

    // Resolve a .vst3 bundle path (or direct .so/.vst3 binary) to the loadable shared library
    static std::string resolveModuleBinary(const std::string& bundle_or_binary_path);

    // Inspect a single .vst3 bundle / binary and return all Audio Module Class entries
    static Result scanBundle(const std::string& bundle_or_binary_path,
                             std::vector<Vst3PluginInfo>& out_plugins);

    // Recursively scan one directory for .vst3 bundles/files
    static std::vector<Vst3PluginInfo> scanDirectory(const std::string& dir_path,
                                                     bool instruments_only = false,
                                                     std::vector<std::string>* errors = nullptr);

    // Scan all default system VST3 directories
    static std::vector<Vst3PluginInfo> scanDefaultPaths(bool instruments_only = false,
                                                        std::vector<std::string>* errors = nullptr);
};

} // namespace ethdaw
