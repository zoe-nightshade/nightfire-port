// Plugins (docs/plugins.md): the packages, the manifest, the scan of a folder and the checks of a map.

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#include "core/inflate.h"
#include "core/png.h"
#include "data/plugin.h"
#include "data/plugin_map.h"
#include "data/plugin_weapon_set.h"
#include "data/plugin_modifier.h"
#include "engine/resetmap.h"
#include "test_framework.h"

namespace {

namespace fs = std::filesystem;

#include "plugin_fixtures.inc"

fs::path fresh_dir(const char* name) {
    const fs::path d = fs::temp_directory_path() / "nf_tests_plugin" / name;
    std::error_code ec;
    fs::remove_all(d, ec);
    fs::create_directories(d);
    return d;
}

void write(const fs::path& p, const nf::Bytes& data) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
}

nf::Bytes bytes(const std::string& s) { return nf::Bytes(s.begin(), s.end()); }

std::string manifest(const std::string& id, const std::string& version = "1.0.0", const std::string& type = "map") {
    return R"({"format": 1, "type": ")" + type + R"(", "id": ")" + id + R"(", "name": "Name of )" + id + R"(", "version": ")" + version +
           R"(", "map": {"kit": 1, "data": "map.bin"}})";
}

template <class F> std::string error_of(F f) {
    try {
        f();
    } catch (const std::exception& e) {
        return e.what();
    }
    return {};
}

bool has(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }

nf::Bytes fixture_map() {
    const fs::path d = fresh_dir("fixture");
    write(d / "a.nfplugin", kPackage);
    return nf::open_plugin_package((d / "a.nfplugin").wstring())->read("data/map.bin", 1 << 20);
}

}  // namespace

TEST(plugin_inflate_reads_dynamic_and_fixed_codes_and_rejects_damage) {
    std::string text;
    for (int i = 0; i < 400; ++i) text += std::to_string(i) + " squared is " + std::to_string(i * i) + "\n";
    CHECK(nf::inflate_raw(kDeflated, text.size()) == bytes(text));
    CHECK(nf::inflate_raw(kDeflatedFixed, text.size()) == bytes(text));
    CHECK(nf::crc32(bytes("123456789")) == 0xcbf43926u);  // the check value of the CRC's definition
    CHECK(!error_of([&] { nf::inflate_raw(kDeflated, text.size() - 1); }).empty());
    CHECK(!error_of([&] { nf::inflate_raw(kDeflated, text.size() + 1); }).empty());
    // Cut or changed anywhere: an error or other text, never a read or write outside the buffers.
    for (size_t n = 0; n < kDeflated.size(); ++n) {
        CHECK(!error_of([&] { nf::inflate_raw(nf::ByteView(kDeflated).first(n), text.size()); }).empty());
        nf::Bytes damaged = kDeflated;
        damaged[n] ^= 0x5a;
        error_of([&] { nf::inflate_raw(damaged, text.size()); });
    }
}

TEST(plugin_png_undoes_every_row_filter) {
    const fs::path d = fresh_dir("png");
    write(d / "a.zip", kPackage);
    const nf::Bytes file = nf::open_plugin_package((d / "a.zip").wstring())->read("preview.png", 1 << 20);
    const nf::PngImage image = nf::decode_png(file, 16);
    CHECK(image.width == 3 && image.height == 5);
    for (int y = 0; y < 5; ++y) {  // each row of the fixture uses another filter
        for (int x = 0; x < 3; ++x) {
            const uint8_t* p = image.rgba.data() + (y * 3 + x) * 4;
            CHECK(p[0] == x * 60 + y * 7 && p[1] == y * 50 && p[2] == x * y * 11 && p[3] == 255 - x);
        }
    }
    CHECK(has(error_of([&] { nf::decode_png(file, 4); }), "too large"));
    CHECK(has(error_of([&] { nf::decode_png(bytes("not a picture"), 16); }), "not a PNG"));
    for (size_t n = 0; n < file.size(); ++n) {
        error_of([&] { nf::decode_png(nf::ByteView(file).first(n), 16); });
    }
}

TEST(plugin_manifest_rules) {
    const nf::Plugin p = nf::parse_plugin_manifest(bytes(manifest("a-1", "1.20.300")));
    CHECK(p.id == "a-1" && p.type == "map" && p.name == "Name of a-1" && p.version == "1.20.300");
    CHECK(p.version_number == (1u << 20 | 20u << 10 | 300u) && nf::plugin_version_text(p.version_number) == p.version);
    CHECK(p.settings.get("data") != nullptr);
    for (const char* version : {"1", "1.0", "1.0.0.0", "1.0.x", "1.0.1000", "1.00.0", "", "1..0", "-1.0.0", "1.0.0 "}) {
        CHECK(!error_of([&] { nf::parse_plugin_manifest(bytes(manifest("a", version))); }).empty());
    }
    for (const char* id : {"", "A", "a b", "../a", "a/b"}) {
        CHECK(!error_of([&] { nf::parse_plugin_manifest(bytes(manifest(id))); }).empty());
    }
    std::string newer = manifest("a");
    newer.replace(newer.find("1"), 1, "2");
    CHECK(has(error_of([&] { nf::parse_plugin_manifest(bytes(newer)); }), "newer version"));
    CHECK(!error_of([&] { nf::parse_plugin_manifest(bytes("{")); }).empty());
}

TEST(plugin_files_stay_inside_the_plugin) {
    const fs::path d = fresh_dir("inside");
    write(d / "secret.txt", bytes("x"));
    write(d / "p" / "plugin.json", bytes(manifest("p")));
    const auto files = nf::open_plugin_folder((d / "p").wstring());
    CHECK(files->has("plugin.json") && !files->has("other"));
    for (const char* name : {"../secret.txt", "/etc/hosts", "a/../../secret.txt", "", "a//b", "c:\\x", "..\\secret.txt", "a/"}) {
        CHECK(has(error_of([&] { files->read(name, 100); }), "not valid"));
    }
    CHECK(has(error_of([&] { files->read("plugin.json", 4); }), "too large"));
}

TEST(plugin_scan_finds_folders_and_packages_and_reports_the_rest) {
    const fs::path d = fresh_dir("scan");
    const nf::Bytes map = fixture_map();
    write(d / "downloaded.nfplugin", kPackage);  // everything inside one folder, with the Finder's __MACOSX
    write(d / "repo" / "maps" / "one" / "plugin.json", bytes(manifest("one")));
    write(d / "repo" / "maps" / "one" / "map.bin", map);
    write(d / "repo" / "dist" / "one.nfplugin", bytes("not looked at"));
    write(d / ".git" / "plugin.json", bytes("not looked at"));
    write(d / "a" / "b" / "c" / "d" / "plugin.json", bytes(manifest("too-deep")));
    write(d / "copy" / "plugin.json", bytes(manifest("test-map", "9.0.0")));  // a folder wins over the package
    write(d / "copy" / "map.bin", map);
    write(d / "cut.nfplugin", nf::Bytes(kPackage.begin(), kPackage.begin() + 200));
    write(d / "holiday photos.zip", {'P', 'K', 5, 6, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    write(d / "hat" / "plugin.json", bytes(manifest("hat", "1.0.0", "hat")));
    write(d / "broken" / "plugin.json", bytes(manifest("broken")));

    nf::PluginScan scan = nf::scan_plugins(d.wstring());
    CHECK(scan.plugins.size() == 3 && scan.problems.size() == 3);  // cut.nfplugin, the second test-map and the hat
    const auto maps = nf::read_plugin_maps(scan);
    CHECK(maps.size() == 2 && scan.problems.size() == 4);  // and the map without its data
    CHECK(maps[0].plugin.id == "one" && maps[1].plugin.id == "test-map" && maps[1].plugin.version == "9.0.0");
    const auto reported = [&](const char* text) {
        return std::any_of(scan.problems.begin(), scan.problems.end(), [&](const auto& p) { return has(p.reason, text); });
    };
    CHECK(reported("another copy") && reported("not a zip file") && reported("plugin type \"hat\"") && reported("map.bin is missing"));

    CHECK(nf::scan_plugins((d / "nowhere").wstring()).plugins.empty());
    CHECK(nf::scan_plugins((d / "copy").wstring()).plugins.size() == 1);  // the plugin's own folder
}

TEST(plugin_package_and_folder_give_the_same_map) {
    const fs::path d = fresh_dir("same");
    write(d / "package" / "a.nfplugin", kPackage);
    const auto files = nf::open_plugin_package((d / "package" / "a.nfplugin").wstring());
    for (const char* name : {"plugin.json", "data/map.bin", "preview.png"}) write(d / "folder" / name, files->read(name, 1 << 20));
    nf::PluginScan a = nf::scan_plugins((d / "package").wstring()), b = nf::scan_plugins((d / "folder").wstring());
    const auto from_package = nf::read_plugin_maps(a), from_folder = nf::read_plugin_maps(b);
    CHECK(from_package.size() == 1 && from_folder.size() == 1);
    CHECK(from_package[0].level == from_folder[0].level && from_package[0].preview.rgba == from_folder[0].preview.rgba);
    CHECK(nf::plugin_map_hash(from_package[0]) == nf::plugin_map_hash(from_folder[0]));
    nf::Bytes changed = files->read("data/map.bin", 1 << 20);
    changed.back() ^= 1;
    write(d / "folder" / "data/map.bin", changed);
    CHECK(nf::plugin_map_hash(from_package[0]) != nf::plugin_map_hash(from_folder[0]));
    // Any damaged byte in the package is an error or no change, never a different map.
    for (size_t n = 0; n < kPackage.size(); ++n) {
        nf::Bytes damaged = kPackage;
        damaged[n] ^= 0xff;
        write(d / "damaged.nfplugin", damaged);
        nf::Bytes data;
        const std::string error = error_of([&] { data = nf::open_plugin_package((d / "damaged.nfplugin").wstring())->read("data/map.bin", 1 << 20); });
        CHECK(!error.empty() || data == files->read("data/map.bin", 1 << 20));
    }
}

TEST(plugin_map_data_checks) {
    const nf::Bytes good = fixture_map();
    nf::check_plugin_map_data(good);
    for (size_t n = 0; n < good.size(); ++n) CHECK(!error_of([&] { nf::check_plugin_map_data(nf::ByteView(good).first(n)); }).empty());
    for (size_t word = 0; word < 8; ++word) {  // no count or size in the header can change alone
        nf::Bytes bad = good;
        ++bad[word * 4];
        CHECK(!error_of([&] { nf::check_plugin_map_data(bad); }).empty());
        bad = good;
        bad[word * 4 + 3] = 0xff;
        CHECK(!error_of([&] { nf::check_plugin_map_data(bad); }).empty());
    }
}

// Part 4 replaced with one navigation block that holds the given paths, as {flags, nodes}. No path has links.
nf::Bytes with_navigation(const nf::Bytes& map, std::initializer_list<std::pair<uint32_t, uint32_t>> paths, uint32_t version = 8) {
    const auto put = [](nf::Bytes& to, size_t at, uint32_t v) { std::memcpy(to.data() + at, &v, 4); };
    nf::Bytes nav(0xc);
    for (const auto& [flags, nodes] : paths) {
        const size_t at = nav.size();
        nav.resize(at + 0xac + nodes * ((flags & 1) != 0 ? 0x20 : 0x40) + 4);
        put(nav, at + 0x80, flags);
        put(nav, at + 0xa4, nodes);
    }
    put(nav, 0, 0x05000000u | uint32_t(nav.size()));
    put(nav, 4, version);
    put(nav, 8, uint32_t(paths.size()));
    size_t start = 32;
    for (size_t part = 0; part < 4; ++part) start += nf::u32(map, 8 + part * 4);
    nf::Bytes out(map.begin(), map.begin() + ptrdiff_t(start));
    out.insert(out.end(), nav.begin(), nav.end());
    out.insert(out.end(), map.begin() + ptrdiff_t(start + nf::u32(map, 24)), map.end());
    put(out, 24, uint32_t(nav.size()));
    return out;
}

TEST(plugin_map_has_bots_only_with_a_path_they_can_walk) {
    const nf::Bytes map = fixture_map();
    const auto bots = [&](std::initializer_list<std::pair<uint32_t, uint32_t>> paths, uint32_t version = 8) {
        const nf::Bytes data = with_navigation(map, paths, version);
        nf::check_plugin_map_data(data);
        return nf::plugin_map_has_bot_paths(data);
    };
    CHECK(!bots({}));
    CHECK(bots({{0, 3}}));
    CHECK(!bots({{0, 0}}));                          // no nodes
    CHECK(!bots({{1, 4}}) && !bots({{4, 4}}) && !bots({{8, 4}}));  // boundaries and the paths of other uses
    CHECK(bots({{1, 4}, {4, 2}, {2, 1}}));           // the ones before it are stepped over
    CHECK(!bots({{0, 3}}, 7));                       // the game ignores other versions
    nf::Bytes cut = with_navigation(map, {{1, 4}});
    size_t nav = 32;
    for (size_t part = 0; part < 4; ++part) nav += nf::u32(cut, 8 + part * 4);
    cut[nav + 8] = 2;  // one path more than there is
    CHECK(!error_of([&] { nf::plugin_map_has_bot_paths(cut); }).empty());

    const fs::path d = fresh_dir("bots");
    for (const bool with : {true, false}) {
        const std::string id = with ? "with" : "without";
        write(d / id / "plugin.json", bytes(manifest(id)));
        write(d / id / "map.bin", with ? with_navigation(map, {{0, 3}}) : with_navigation(map, {}));
    }
    nf::PluginScan scan = nf::scan_plugins(d.wstring());
    const auto maps = nf::read_plugin_maps(scan);
    CHECK(maps.size() == 2);
    for (const auto& m : maps) CHECK(m.bots == (m.plugin.id == "with"));
}

TEST(plugin_map_levels_and_files) {
    const uint32_t level = nf::plugin_map_level("lisbon");
    CHECK(ResetMap_IsPluginArena(level) && ResetMap_IsMultiplayerArena(level));
    CHECK(level == nf::plugin_map_level("lisbon") && level != nf::plugin_map_level("porto"));
    CHECK(ResetMap_DiscLevel(level) == kPluginKitLevel && ResetMap_DiscLevel(0x07000024) == 0x07000024);
    CHECK(!ResetMap_IsMultiplayerArena(0x0700002a) && !ResetMap_IsPluginArena(0x0700004b));

    const fs::path d = fresh_dir("files");
    write(d / "a.nfplugin", kPackage);
    nf::PluginScan scan = nf::scan_plugins(d.wstring());
    nf::install_plugin_maps(nf::read_plugin_maps(scan));
    const uint32_t installed = nf::plugin_maps().at(0).level;
    char name[13];
    std::snprintf(name, sizeof(name), "%08X.BIN", installed);
    CHECK(nf::plugin_map_source(name) == "07000026.bin");
    std::snprintf(name, sizeof(name), "%08x.bin", installed | 0x00f00000);
    CHECK(nf::plugin_map_source(name) == "07f00026.bin");
    CHECK(nf::plugin_map_source("07000026.bin").empty() && nf::plugin_map_source("0700ffff.bin").empty() && nf::plugin_map_source("").empty());
    CHECK(*nf::plugin_map_text(nf::plugin_map_name_label(installed)) == "Test map");
    CHECK(*nf::plugin_map_text(nf::plugin_map_description_label(installed)) == "A map for the tests.");
    CHECK(nf::plugin_map_text(0x0100013e) == nullptr);
    nf::install_plugin_maps({});
    CHECK(nf::plugin_map_source(name).empty());
}

// The list of a 0x2d box holds where each REF tag is in the chain, and the word after the tag is the texture number.
TEST(plugin_kept_objects_keep_their_textures) {
    nf::Bytes gfx(0xa0);
    const auto put = [&](size_t at, uint32_t v) { std::memcpy(gfx.data() + at, &v, 4); };
    put(0, 0x2d0000a0);
    put(4, 0x90);           // header: one box at 0x50
    put(0x10, 0x30000004);  // chain at 0x10: REF, texture 5
    put(0x14, 5);
    put(0x20, 0x10000000);  // CNT, empty
    put(0x30, 0x30000004);  // REF, texture 2
    put(0x34, 2);
    put(0x40, 0x00);        // the list: offsets 0 and 0x20
    put(0x44, 0x20);
    put(0x48, 0xffffffff);
    put(0x50 + 0x20, 0x10);
    put(0x50 + 0x24, 0x40);
    put(0x90, 1);
    put(0x94, 0x50);
    std::vector<bool> used(40);
    nf::mark_textures(gfx, used);
    for (size_t t = 0; t < used.size(); ++t) CHECK(bool(used[t]) == (t == 5 || t == 2));
}

TEST(plugin_weapon_sets_name_five_weapons) {
    const fs::path d = fresh_dir("weapon-sets");
    const auto add = [&](const std::string& id, const std::string& starting, const std::string& rest) {
        write(d / id / "plugin.json", bytes(R"({"format": 1, "type": "weapon-set", "id": ")" + id + R"(", "name": ")" + id +
                                            R"(", "version": "1.0.0", "weapon-set": {"starting": ")" + starting + "\"" + rest + "}}"));
    };
    const std::string rest = R"(, "common": "golden-gun", "standard": "phoenix-ronin", "specialist": "golden-gun", "signature": "militek-mgl")";
    add("good", "wolfram-pp7", rest);
    add("unknown-weapon", "banana", rest);
    add("cannot-start", "phoenix-ronin", rest);
    add("four-slots", "wolfram-pp7", R"(, "common": "golden-gun", "standard": "golden-gun", "specialist": "golden-gun")");
    write(d / "map" / "plugin.json", bytes(manifest("map")));
    write(d / "map" / "map.bin", fixture_map());

    nf::PluginScan scan = nf::scan_plugins(d.wstring());
    const auto sets = nf::read_plugin_weapon_sets(scan);
    CHECK(sets.size() == 1 && sets[0].plugin.id == "good");
    CHECK((sets[0].weapons == CustomWeaponSet{0x02, 0x42, 0x52, 0x42, 0x2a}));
    CHECK(scan.problems.size() == 3);
    const auto reported = [&](const char* text) {
        return std::any_of(scan.problems.begin(), scan.problems.end(), [&](const auto& p) { return has(p.reason, text); });
    };
    CHECK(reported("no weapon called \"banana\"") && reported("cannot start with \"phoenix-ronin\"") && reported("\"signature\" needs"));
    CHECK(nf::read_plugin_maps(scan).size() == 1 && scan.problems.size() == 3);  // each type leaves the other's plugins alone

    const auto weapons = nf::plugin_weapons();
    for (size_t i = 0; i < weapons.size(); ++i) {
        for (size_t k = 0; k < i; ++k) CHECK(weapons[i].name != weapons[k].name && weapons[i].klass != weapons[k].klass);
    }
}

TEST(plugin_modifier_loads_and_checks_script_identity) {
    const auto folder = fresh_dir("modifier");
    const auto manifest_text = R"({"format":1,"type":"modifier","id":"demo","name":"Demo","version":"1.0.0","modifier":{"api":1,"script":"main.lua"}})";
    write(folder / "plugin.json", bytes(manifest_text));
    write(folder / "main.lua", bytes("return {jump = function(p,s) return 1 end}"));
    auto scan = nf::scan_plugins(folder.wstring());
    auto plugins = nf::read_plugin_modifiers(scan);
    CHECK(plugins.size() == 1 && scan.problems.empty());
    const auto identity = plugins.front().identity;
    nf::install_plugin_modifiers(std::move(plugins));
    CHECK(error_of([&] { nf::check_plugin_modifiers({identity}); }).empty());
    write(folder / "main.lua", bytes("return {jump = function(p,s) return 2 end}"));
    scan = nf::scan_plugins(folder.wstring());
    nf::install_plugin_modifiers(nf::read_plugin_modifiers(scan));
    CHECK(has(error_of([&] { nf::check_plugin_modifiers({identity}); }), "demo"));
    write(folder / "main.lua", bytes("while true do end"));
    scan = nf::scan_plugins(folder.wstring());
    CHECK(nf::read_plugin_modifiers(scan).empty());
    CHECK(scan.problems.size() == 1 && has(scan.problems[0].reason, "instruction limit"));
}

TEST(plugin_modifier_callbacks_have_only_explicit_persistent_state) {
    using namespace nf::modifiers;
    const Script script = load_script(R"(
        local hidden = 0
        return {jump = function(p,s)
            hidden = hidden + 1
            s[1] = s[1] + p.ticks
            return hidden
        end}
    )");
    State state{};
    Context context{.ticks = 2};
    CHECK(invoke(script, Event::Jump, context, state) == 1);
    CHECK(invoke(script, Event::Jump, context, state) == 1);
    CHECK(state[0] == 4);
    CHECK(invoke(script, Event::Land, context, state) == 0);
    const Script bad = load_script("return {jump = function(p,s) s[1] = 100; return 0/0 end}");
    CHECK(has(error_of([&] { invoke(bad, Event::Jump, context, state); }), "finite"));
    CHECK(state[0] == 4);
    const Script sandbox = load_script("return {jump = function(p,s) return os.time() end}");
    CHECK(!error_of([&] { invoke(sandbox, Event::Jump, context, state); }).empty());
    const Script runaway = load_script("return {jump = function(p,s) while true do end end}");
    CHECK(has(error_of([&] { invoke(runaway, Event::Jump, context, state); }), "instruction limit"));
}
