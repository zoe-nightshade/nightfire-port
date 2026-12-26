#include "data/plugin_map.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>

#include "core/xxh3.h"
#include "data/level_pak.h"
#include "engine/resetmap.h"

namespace nf {

namespace {

// kPluginKitLevel (engine/resetmap.h).
constexpr const char* kKitPack = "07000026.bin";
constexpr const char* kKitAnimations = "07f00026.bin";
constexpr size_t kMaxData = 64u << 20;
constexpr size_t kMaxPreviewFile = 8u << 20;
constexpr int kMaxPreviewSide = 1024;

std::vector<PluginMap> installed;

struct Block {
    uint8_t id = 0;
    Bytes data;  // com o cabeçalho
};

uint32_t rd(const Bytes& d, size_t at) { return u32(ByteView(d), at); }
void wr(Bytes& d, size_t at, uint32_t v) { std::memcpy(d.data() + at, &v, 4); }

std::vector<Block> split(ByteView item) {
    std::vector<Block> out;
    for (size_t entry = 4;; entry += 4) {
        const size_t at = size_t(u32(item, entry)) + 4;
        const uint32_t header = u32(item, at);
        const size_t size = header & 0xffffff;
        if (size < 4 || size > item.size() || at > item.size() - size) throw FormatError("bloco de mapa fora do item");
        out.push_back({uint8_t(header >> 24), Bytes(item.begin() + ptrdiff_t(at), item.begin() + ptrdiff_t(at + size))});
        if (out.back().id == 0x1d) return out;
    }
}

void append(Bytes& to, ByteView from) { to.insert(to.end(), from.begin(), from.end()); }

void grow(Block& b, ByteView extra) {
    append(b.data, extra);
    wr(b.data, 0, uint32_t(b.id) << 24 | uint32_t(b.data.size()));
}

std::vector<Block> stream(ByteView blocks) {
    std::vector<Block> out;
    for (size_t at = 0; at < blocks.size();) {
        const uint32_t header = u32(blocks, at);
        const size_t size = header & 0xffffff;
        if (size < 4 || size > blocks.size() - at) throw FormatError("a map block has an invalid size");
        out.push_back({uint8_t(header >> 24), Bytes(blocks.begin() + ptrdiff_t(at), blocks.begin() + ptrdiff_t(at + size))});
        at += size;
    }
    return out;
}

// Da fase de base só se usam a caixa dos pontos de partida, os barris e os seus restos, o ponto de gancho e a das
// armas. As outras entidades ficam vazias, para os índices não mudarem.
bool kept_entity(int index) { return index == 3 || index == 34 || index == 35 || index == 37 || index == 40; }

Bytes empty_gfx() {
    Bytes b(0x20);
    wr(b, 0, 0x2d000020);
    wr(b, 4, 0x10);
    wr(b, 0x10, 1);
    return b;
}

}  // namespace

// As texturas usadas por um bloco 0x2d. A lista de cada caixa guarda onde está cada etiqueta REF na cadeia de DMA; a
// palavra depois da etiqueta é o número da textura (psi_gfx.cpp lê igual).
void mark_textures(ByteView gfx, std::vector<bool>& used) {
    const uint32_t header = u32(gfx, 4);
    if (header == 0x10) return;
    const uint32_t count = u32(gfx, header), boxes = u32(gfx, header + 4) & ~3u;
    for (uint32_t i = 0; i < count; ++i) {
        const size_t box = boxes + size_t(i) * 0x38;
        const uint32_t chain = u32(gfx, box + 0x20) & ~3u, refs = u32(gfx, box + 0x24) & ~3u;
        if (chain == 0 || refs == 0) continue;
        for (size_t at = refs;; at += 4) {
            const uint32_t tag = u32(gfx, at);
            if (tag == 0xffffffff) break;
            const uint32_t t = u32(gfx, size_t(chain) + (tag & ~3u) + 4);
            if (t < used.size()) used[t] = true;
        }
    }
}

namespace {

struct MapParts {
    uint32_t textures = 0, entities = 0;
    std::array<ByteView, 6> part;
};

MapParts split_parts(ByteView plain) {
    MapParts out;
    out.textures = u32(plain, 0);
    out.entities = u32(plain, 4);
    size_t at = 32;
    for (size_t k = 0; k < out.part.size(); ++k) {
        const uint32_t size = u32(plain, 8 + k * 4);
        out.part[k] = sub(plain, at, size);
        at += size;
    }
    if (at != plain.size()) throw FormatError("the map data has sizes that do not add up");
    return out;
}

Bytes build_item(ByteView base, ByteView plain) {
    const MapParts map = split_parts(plain);
    const auto& part = map.part;
    std::vector<Block> in = split(base);

    std::vector<bool> used;
    uint32_t entities = 0;
    for (Block& b : in) {
        if (b.id == 0x0e) {
            entities = rd(b.data, 8);
            wr(b.data, 8, entities + map.entities);
            wr(b.data, 16, rd(b.data, 16) + map.textures);
        } else if (b.id == 0x10) {
            used.assign((b.data.size() - 4) / 12, false);
        }
    }
    // Primeiro as entidades (e as texturas que as que ficam usam), depois os blocos na ordem da fase.
    std::vector<Block> kept, late;
    int entity = 0;
    std::vector<Block> pending;
    for (Block& b : in) {
        if (b.id != 0x2e && b.id != 0x2d && b.id != 0x04) continue;
        if (b.id == 0x2d) {
            if (kept_entity(entity)) mark_textures(b.data, used);
            else b.data = empty_gfx();
        }
        if (b.id != 0x2e || kept_entity(entity)) pending.push_back(b);
        if (b.id == 0x04) {
            for (Block& p : pending) kept.push_back(std::move(p));
            pending.clear();
            ++entity;
        }
    }
    if (uint32_t(entity) != entities) throw FormatError("a fase de base não tem as entidades esperadas");
    for (Block& b : stream(part[3])) kept.push_back(std::move(b));
    for (Block& b : stream(part[4])) kept.push_back(std::move(b));

    std::vector<Block> order;
    size_t texture = 0;
    bool entities_done = false;
    for (Block& b : in) {
        switch (b.id) {
            case 0x10:
                // As texturas que ninguém usa passam a ter 1 x 1: a carga pula-as.
                for (size_t t = 0; t < used.size(); ++t) {
                    if (!used[t]) std::memset(b.data.data() + 4 + t * 12 + 2, 0, 4);
                }
                grow(b, part[0]);
                order.push_back(std::move(b));
                break;
            case 0x0f:
                grow(b, part[1]);
                order.push_back(std::move(b));
                break;
            case 0x16:
                if (!used[texture]) {
                    b.data.resize(4 + 16);
                    wr(b.data, 0, 0x16000014);
                }
                order.push_back(std::move(b));
                break;
            case 0x12:
                order.push_back(std::move(b));
                if (++texture == used.size()) {
                    for (Block& t : stream(part[2])) order.push_back(std::move(t));
                }
                break;
            case 0x2e:
            case 0x2d:
            case 0x04:
            case 0x05:
                if (!entities_done) {
                    for (Block& e : kept) order.push_back(std::move(e));
                    entities_done = true;
                }
                break;
            case 0x1a: {
                std::vector<Block> placed = stream(part[5]);
                order.push_back(std::move(placed.at(0)));
                break;
            }
            case 0x26:
                b.data.assign(8, 0);
                wr(b.data, 0, 0x26000008);
                order.push_back(std::move(b));
                break;
            case 0x27: {
                Bytes lod(size_t(map.entities) * 8);
                for (size_t e = 0; e < map.entities; ++e) {
                    std::memcpy(lod.data() + e * 8, b.data.data() + 4, 8);
                }
                grow(b, lod);
                order.push_back(std::move(b));
                break;
            }
            default: order.push_back(std::move(b)); break;
        }
    }

    // Como no disco: o que fica na memória vem antes do bloco 0x1c, o que a carga descarta depois.
    Bytes out(4 + order.size() * 4);
    wr(out, 0, 1);
    const auto keep = [](uint8_t id) { return id == 0x10 || id == 0x2e || id == 0x2d || id == 0x04 || id == 0x05; };
    const auto put = [&](size_t k) {
        // Os dados de 0x16 e 0x12 começam alinhados depois do cabeçalho; os outros blocos, no cabeçalho.
        const size_t lead = order[k].id == 0x16 || order[k].id == 0x12 ? 4 : 0;
        while ((out.size() + lead) % 16 != 0) out.push_back(0);
        wr(out, 4 + k * 4, uint32_t(out.size() - 4));
        append(out, order[k].data);
    };
    for (size_t k = 0; k < order.size(); ++k) {
        if (keep(order[k].id)) put(k);
    }
    for (size_t k = 0; k < order.size(); ++k) {
        if (order[k].id == 0x1c) put(k);
    }
    for (size_t k = 0; k < order.size(); ++k) {
        if (!keep(order[k].id) && order[k].id != 0x1c) put(k);
    }
    while (out.size() % 32 != 0) out.push_back(0);
    return out;
}

// The level number in "0700xxxx.bin" or "07f0xxxx.bin" (0: another name).
uint32_t level_of(const std::string& name, bool* animations) {
    if (name.size() != 12 || (name[8] != '.')) return 0;
    uint32_t v = 0;
    for (int i = 0; i < 8; ++i) {
        const int c = std::tolower(uint8_t(name[size_t(i)]));
        if (!std::isxdigit(c)) return 0;
        v = v << 4 | uint32_t(c <= '9' ? c - '0' : c - 'a' + 10);
    }
    *animations = (v & 0x00f00000) == 0x00f00000;
    return *animations ? v & 0xff0fffff : v;
}

PluginMap read_map(const Plugin& plugin) {
    const JVal& s = plugin.settings;
    const JVal* kit = s.get("kit");
    if (kit == nullptr || kit->type != JVal::Num) throw FormatError("plugin.json: \"map\" needs a \"kit\" number");
    if (kit->n != 1) throw FormatError("it needs a newer version of the game");
    const JVal* data = s.get("data");
    if (data == nullptr || data->type != JVal::Str) throw FormatError("plugin.json: \"map\" needs a \"data\" file name");
    PluginMap map;
    map.plugin = plugin;
    map.level = plugin_map_level(plugin.id);
    map.data_file = data->s;
    const Bytes contents = plugin.files->read(map.data_file, kMaxData);
    check_plugin_map_data(contents);
    map.bots = plugin_map_has_bot_paths(contents);
    if (const JVal* preview = s.get("preview")) {
        if (preview->type != JVal::Str) throw FormatError("plugin.json: \"preview\" must be a file name");
        map.preview = decode_png(plugin.files->read(preview->s, kMaxPreviewFile), kMaxPreviewSide);
        for (uint8_t& c : map.preview.rgba) c = uint8_t((c + 1) / 2);
    }
    return map;
}

}  // namespace

void check_plugin_map_data(ByteView data) {
    const MapParts map = split_parts(data);
    const auto ids = [&](size_t part, std::initializer_list<uint8_t> allowed) {
        std::array<uint32_t, 256> count{};
        uint8_t last = 0;
        for (const Block& b : stream(map.part[part])) {
            if (allowed.size() != 0 && std::find(allowed.begin(), allowed.end(), b.id) == allowed.end()) {
                throw FormatError("part " + std::to_string(part) + " of the map data has a block that does not belong there");
            }
            ++count[b.id];
            last = b.id;
        }
        return std::pair(count, last);
    };
    if (map.part[0].size() != size_t(map.textures) * 12 || map.part[1].size() != size_t(map.textures) * 8) {
        throw FormatError("the map data does not have one header for each texture");
    }
    const auto [images, last_image] = ids(2, {0x16, 0x12});
    if (images[0x16] != map.textures || images[0x12] != map.textures) {
        throw FormatError("the map data does not have every texture it declares");
    }
    const auto [entities, last_entity] = ids(3, {0x2e, 0x2d, 0x04});
    if (entities[0x04] != map.entities || entities[0x2d] != map.entities || (map.entities != 0 && last_entity != 0x04)) {
        throw FormatError("the map data does not have every entity it declares");
    }
    if (ids(4, {}).first[0x1d] != 0) throw FormatError("the map data has an end block in the middle");
    if (ids(5, {0x1a}).first[0x1a] != 1) throw FormatError("the map data needs one placement block");
}

bool plugin_map_has_bot_paths(ByteView data) {
    for (const Block& b : stream(split_parts(data).part[4])) {
        // The layout is AIPath_Parse's (engine/aipath.cpp). It ignores any other version.
        if (b.id != 0x05 || u32(b.data, 4) != 8) continue;
        const uint32_t count = u32(b.data, 8);
        uint64_t at = 0xc;
        const auto word = [&](uint64_t offset) {
            if (offset > b.data.size()) throw FormatError("the map's bot navigation is cut");
            return u32(b.data, size_t(offset));
        };
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t flags = word(at + 0x80), nodes = word(at + 0xa4);
            if ((flags & 0xd) == 0 && nodes != 0) return true;
            const bool bounds = (flags & 1) != 0;
            const uint64_t links = at + 0xac + word(at + 0xa8) + uint64_t(nodes) * (bounds ? 0x20 : 0x40);
            at = links + 4 + uint64_t(word(links)) * (bounds ? 0x14 : 0x10);
        }
    }
    return false;
}

std::vector<PluginMap> read_plugin_maps(PluginScan& scan) {
    std::vector<PluginMap> maps;
    for (const Plugin& p : scan.plugins) {
        if (p.type != kPluginTypeMap) continue;
        try {
            PluginMap map = read_map(p);
            const auto same = std::find_if(maps.begin(), maps.end(), [&](const PluginMap& m) { return m.level == map.level; });
            if (same != maps.end()) throw FormatError("its id clashes with the id of " + same->plugin.name + "; one of them must change");
            maps.push_back(std::move(map));
        } catch (const std::exception& e) {
            scan.problems.push_back({p.path, p.name + ": " + e.what()});
        }
    }
    return maps;
}

void install_plugin_maps(std::vector<PluginMap> maps) { installed = std::move(maps); }
const std::vector<PluginMap>& plugin_maps() { return installed; }

const PluginMap* find_plugin_map(uint32_t level) {
    const auto it = std::find_if(installed.begin(), installed.end(), [&](const PluginMap& m) { return m.level == level; });
    return it != installed.end() ? &*it : nullptr;
}

uint32_t plugin_map_level(const std::string& id) {
    return kFirstPluginArena | uint32_t(xxh3_64(id.data(), id.size()) & (kLastPluginArena - kFirstPluginArena));
}

uint64_t plugin_map_hash(const PluginMap& map) {
    const Bytes data = map.plugin.files->read(map.data_file, kMaxData);
    return xxh3_64(data.data(), data.size());
}

const std::string* plugin_map_text(uint32_t label) {
    const uint32_t kind = label & 0xffff0000u;
    if (kind != plugin_map_name_label(0) && kind != plugin_map_description_label(0)) return nullptr;
    const PluginMap* map = find_plugin_map(0x07000000u | (label & 0xffff));
    if (map == nullptr) return nullptr;
    return kind == plugin_map_name_label(0) ? &map->plugin.name : &map->plugin.description;
}

std::string plugin_map_source(const std::string& name) {
    if (installed.empty()) return {};
    bool animations = false;
    const uint32_t level = level_of(name, &animations);
    if (level == 0 || find_plugin_map(level) == nullptr) return {};
    return animations ? kKitAnimations : kKitPack;
}

Bytes build_plugin_map_file(const std::string& name, Bytes source) {
    bool animations = false;
    const PluginMap* plugin = find_plugin_map(level_of(name, &animations));
    if (plugin == nullptr || animations) return source;
    const Bytes plain = plugin->plugin.files->read(plugin->data_file, kMaxData);
    check_plugin_map_data(plain);  // the file may have changed since the scan

    const std::vector<PakItem> items = parse_pak(source);
    const auto main = std::find_if(items.begin(), items.end(), [](const PakItem& i) { return i.type == ItemType::MapMain; });
    if (main == items.end()) throw FormatError("a fase de base não tem o item principal");
    const Bytes map = build_item(main->view(source), plain);

    // O mesmo pacote com o tamanho novo na tabela e os dados trocados.
    size_t entry = 0x800;
    for (auto i = items.begin(); i != main; ++i) entry += 5 + i->name.size() + 1;
    if (u32(ByteView(source), entry) != main->size) throw FormatError("a tabela da fase de base não é a esperada");
    Bytes out;
    out.reserve(source.size() - main->size + map.size() + 0x800);
    const ByteView all(source);
    append(out, all.subspan(0, main->offset));
    append(out, map);
    append(out, all.subspan(main->offset + main->size));
    wr(out, entry, uint32_t(map.size()));
    return out;
}

}  // namespace nf
