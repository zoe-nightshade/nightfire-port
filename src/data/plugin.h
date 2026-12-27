#pragma once
// Plugins: content added by files in a folder (docs/plugins.md). This part knows the packages and the manifest, and nothing
// about what each type of plugin adds (data/plugin_map.h has the maps, data/plugin_weapon_set.h the weapon sets). Port only.

#include <memory>
#include <string>
#include <vector>

#include "core/binary.h"
#include "core/json.h"

namespace nf {

// The files of one plugin, from a folder or a zip package.
class PluginFiles {
public:
    virtual ~PluginFiles() = default;
    virtual bool has(const std::string& name) const = 0;
    // FormatError if the file is missing, damaged or larger than max_size.
    virtual Bytes read(const std::string& name, size_t max_size) const = 0;
};
std::shared_ptr<const PluginFiles> open_plugin_folder(const std::wstring& path);
std::shared_ptr<const PluginFiles> open_plugin_package(const std::wstring& path);

// The types this version knows. A scan reports a plugin of any other type.
inline constexpr const char* kPluginTypeMap = "map";
inline constexpr const char* kPluginTypeWeaponSet = "weapon-set";
inline constexpr const char* kPluginTypeModifier = "modifier";

struct Plugin {
    std::wstring path;
    std::string type, id, name, author, description;
    std::string version;          // "1.2.3"
    uint32_t version_number = 0;  // 10 bits each: major << 20 | minor << 10 | patch
    JVal settings;                // the member of the manifest named after the type
    std::shared_ptr<const PluginFiles> files;
};

struct PluginProblem {
    std::wstring path;
    std::string reason;
};

struct PluginScan {
    std::wstring folder;
    std::vector<Plugin> plugins;  // in name order
    std::vector<PluginProblem> problems;
};

// Never throws: what cannot be read goes to problems. A folder that does not exist has no plugins.
PluginScan scan_plugins(const std::wstring& folder);
// Reads and checks a manifest (FormatError).
Plugin parse_plugin_manifest(ByteView json);
std::string plugin_version_text(uint32_t version_number);
// The folder used when none is chosen.
std::wstring default_plugins_folder();

}  // namespace nf
