#pragma once
// Weapon sets from plugins (docs/plugins.md, "Weapon sets"): a name and the weapons of the five slots. In a match one is a
// custom set (kCustomPickupSet) whose slots come from the plugin, so the online setup already carries it. Port only.

#include <span>
#include <string_view>
#include <vector>

#include "data/plugin.h"
#include "engine/weapon_set.h"

namespace nf {

struct PluginWeapon {
    std::string_view name;  // in the manifest; it never changes
    int16_t klass;          // the index in weapon_data
    bool starting;          // may be in the starting slot: Pickup_CanCustomizeWeapon(klass, 0)
};
// Every weapon a set can hold. nf_loader_check compares the list with the disc.
std::span<const PluginWeapon> plugin_weapons();

struct PluginWeaponSet {
    Plugin plugin;
    CustomWeaponSet weapons{};  // starting, common, standard, specialist, signature
};

// The weapon set plugins of a scan. The ones that fail the checks go to scan.problems.
std::vector<PluginWeaponSet> read_plugin_weapon_sets(PluginScan& scan);
// The sets the game has from now on. Called once, with install_plugin_maps.
void install_plugin_weapon_sets(std::vector<PluginWeaponSet> sets);
const std::vector<PluginWeaponSet>& plugin_weapon_sets();

}  // namespace nf
