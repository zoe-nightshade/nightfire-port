#include "data/plugin_modifier.h"

#include <algorithm>
#include <stdexcept>

#include "core/xxh3.h"

namespace nf {
namespace {
std::vector<PluginModifier> installed;
}
std::vector<PluginModifier> read_plugin_modifiers(PluginScan& scan) {
    std::vector<PluginModifier> result;
    for (const auto& plugin : scan.plugins) {
        if (plugin.type != kPluginTypeModifier) continue;
        try {
            const auto* api = plugin.settings.get("api");
            const auto* file = plugin.settings.get("script");
            if (!api || api->type != JVal::Num || api->n != 1 || !file || file->type != JVal::Str) {
                throw FormatError("modifier needs api 1 and a script file");
            }
            const Bytes bytes = plugin.files->read(file->s, 64 * 1024);
            auto script = modifiers::load_script(std::string(bytes.begin(), bytes.end()));
            result.push_back({plugin, {plugin.id, plugin.version_number, xxh3_64(bytes.data(), bytes.size())}, std::move(script)});
        } catch (const std::exception& error) {
            scan.problems.push_back({plugin.path, plugin.name + ": " + error.what()});
        }
    }
    return result;
}
void install_plugin_modifiers(std::vector<PluginModifier> modifiers) {
    std::sort(modifiers.begin(), modifiers.end(), [](const auto& a, const auto& b) { return a.identity.id < b.identity.id; });
    installed = std::move(modifiers);
}
const std::vector<PluginModifier>& plugin_modifiers() { return installed; }
const PluginModifier* find_plugin_modifier(const std::string& id) {
    const auto it = std::lower_bound(installed.begin(), installed.end(), id,
        [](const auto& plugin, const auto& name) { return plugin.identity.id < name; });
    return it != installed.end() && it->identity.id == id ? &*it : nullptr;
}
void check_plugin_modifiers(const std::vector<ModifierIdentity>& identities) {
    if (!valid_modifiers(identities)) throw std::runtime_error("Invalid gameplay modifier selection.");
    for (const auto& identity : identities) {
        const auto* local = find_plugin_modifier(identity.id);
        if (!local || local->identity != identity) {
            throw std::runtime_error("Install gameplay modifier " + identity.id + " " + plugin_version_text(identity.version) +
                " (the same copy as the host), then restart the game.");
        }
    }
}
}
