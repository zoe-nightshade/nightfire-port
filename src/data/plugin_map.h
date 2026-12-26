#pragma once
// Maps from plugins (docs/plugins.md, "Maps"). The level pack of a plugin map, 0700xxxx.bin, is not on the disc: it is
// built in memory from the disc's kit level (characters, weapons and common objects) with the main map item replaced by the
// plugin's data. Its animations are the kit level's. Port only.

#include <cstdint>
#include <string>
#include <vector>

#include "core/binary.h"
#include "core/png.h"
#include "data/plugin.h"

namespace nf {

struct PluginMap {
    uint32_t level = 0;  // from the id, the same on every computer (engine/resetmap.h, ResetMap_IsPluginArena)
    Plugin plugin;
    std::string data_file;
    PngImage preview;  // empty without one. As in the disc's pictures, 128 is the full colour
    bool bots = false;  // it has the navigation that Arena bots walk on
};

// The map plugins of a scan. The ones that fail the checks go to scan.problems.
std::vector<PluginMap> read_plugin_maps(PluginScan& scan);
// The maps the game has from now on. Called once, before the levels are listed and before any other thread reads them.
void install_plugin_maps(std::vector<PluginMap> maps);
const std::vector<PluginMap>& plugin_maps();
const PluginMap* find_plugin_map(uint32_t level);

uint32_t plugin_map_level(const std::string& id);
// Reads the map's data again and hashes it: what online players compare. FormatError if it cannot be read.
uint64_t plugin_map_hash(const PluginMap& map);
// FormatError if the data does not have the structure in docs/plugins.md.
void check_plugin_map_data(ByteView data);
// Whether solo_arena's supports_bot will find a path for the bots once the map is loaded. FormatError if the navigation is cut.
bool plugin_map_has_bot_paths(ByteView data);

// Port-only menu keys: the name, the description and the picture are not on the disc.
constexpr uint32_t plugin_map_name_label(uint32_t level) { return 0x7f500000u | (level & 0xffff); }
constexpr uint32_t plugin_map_description_label(uint32_t level) { return 0x7f510000u | (level & 0xffff); }
constexpr uint32_t plugin_map_image(uint32_t level) { return 0x7f520000u | (level & 0xffff); }
constexpr bool is_plugin_map_image(uint32_t hash) { return (hash & 0xffff0000u) == 0x7f520000u; }
// The UTF-8 text of one of the labels above; null for any other label.
const std::string* plugin_map_text(uint32_t label);

// The disc file that stands in for `name` (any case), or empty if `name` does not belong to an installed plugin map.
std::string plugin_map_source(const std::string& name);
// The kit's level pack becomes the map's. Any other file (the animations) is returned as it is.
Bytes build_plugin_map_file(const std::string& name, Bytes source);

// Marks in used the texture numbers a 0x2d block draws with (exposed for the tests).
void mark_textures(ByteView gfx, std::vector<bool>& used);

}  // namespace nf
