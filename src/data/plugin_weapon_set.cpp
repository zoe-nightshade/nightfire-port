#include "data/plugin_weapon_set.h"

#include <algorithm>
#include <array>

namespace nf {

namespace {

constexpr PluginWeapon kWeapons[] = {
    {"wolfram-pp7", 0x02, true},
    {"wolfram-p2k", 0x06, true},
    {"kowloon-type-40", 0x0a, true},
    {"kowloon-type-80", 0x0c, true},
    {"raptor-magnum", 0x0e, true},
    {"raptor-magnum-50", 0x10, true},
    {"delta-repeater", 0x11, true},
    {"storm-m32", 0x12, true},
    {"deutsche-m9k", 0x14, true},
    {"sg5-commando-cloak-and-dagger", 0x16, true},  // both SG5s have the same name in the game; this is that preset's
    {"sg5-commando", 0x19, true},
    {"aims-20", 0x1a, true},
    {"frinesi-auto-12", 0x1c, true},
    {"winter-tactical-sniper", 0x1e, true},
    {"winter-covert-sniper", 0x24, true},
    {"militek-mgl", 0x2a, true},
    {"at-420-sentinel", 0x2c, true},
    {"at-600-scorpion", 0x2e, true},
    {"phoenix-samurai", 0x33, true},
    {"fragmentation-grenade", 0x34, true},
    {"stun-grenade", 0x35, false},
    {"smoke-grenade", 0x36, false},
    {"remote-mine", 0x37, true},
    {"laser-tripbomb", 0x3a, true},
    {"satchel-charge", 0x3b, true},
    {"golden-gun", 0x42, true},
    {"phoenix-ronin", 0x52, false},
};
constexpr std::array<const char*, kPickupSlotsPerSet> kSlots{"starting", "common", "standard", "specialist", "signature"};

std::vector<PluginWeaponSet> installed;

PluginWeaponSet read_set(const Plugin& plugin) {
    PluginWeaponSet set{plugin};
    for (int slot = 0; slot < kPickupSlotsPerSet; ++slot) {
        const std::string where = std::string("plugin.json: \"") + kSlots[slot] + "\"";
        const JVal* name = plugin.settings.get(kSlots[slot]);
        if (name == nullptr || name->type != JVal::Str) throw FormatError(where + " needs the name of a weapon");
        const auto weapon = std::find_if(std::begin(kWeapons), std::end(kWeapons), [&](const PluginWeapon& w) { return w.name == name->s; });
        if (weapon == std::end(kWeapons)) throw FormatError(where + ": there is no weapon called \"" + name->s + "\"");
        if (slot == 0 && !weapon->starting) throw FormatError(where + ": players cannot start with \"" + name->s + "\"");
        set.weapons[slot] = weapon->klass;
    }
    return set;
}

}  // namespace

std::span<const PluginWeapon> plugin_weapons() { return kWeapons; }

std::vector<PluginWeaponSet> read_plugin_weapon_sets(PluginScan& scan) {
    std::vector<PluginWeaponSet> sets;
    for (const Plugin& p : scan.plugins) {
        if (p.type != kPluginTypeWeaponSet) continue;
        try {
            sets.push_back(read_set(p));
        } catch (const std::exception& e) {
            scan.problems.push_back({p.path, p.name + ": " + e.what()});
        }
    }
    return sets;
}

void install_plugin_weapon_sets(std::vector<PluginWeaponSet> sets) { installed = std::move(sets); }
const std::vector<PluginWeaponSet>& plugin_weapon_sets() { return installed; }

}  // namespace nf
