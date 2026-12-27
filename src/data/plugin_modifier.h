#pragma once
#include "data/plugin.h"
#include "engine/modifier_identity.h"
#include "engine/modifier_script.h"

namespace nf {
struct PluginModifier {
    Plugin plugin;
    ModifierIdentity identity;
    modifiers::Script script;
};
std::vector<PluginModifier> read_plugin_modifiers(PluginScan& scan);
void install_plugin_modifiers(std::vector<PluginModifier> modifiers);
const std::vector<PluginModifier>& plugin_modifiers();
const PluginModifier* find_plugin_modifier(const std::string& id);
void check_plugin_modifiers(const std::vector<ModifierIdentity>& identities);
}
