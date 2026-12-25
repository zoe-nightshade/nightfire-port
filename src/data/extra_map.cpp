#include "data/extra_map.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <vector>

#include "data/level_pak.h"

namespace nf {

namespace {

#include "data/extra_map_data.inc"
#include "data/extra_picture_data.inc"

// ---- deflate ----

struct Bits {
    ByteView in;
    size_t pos = 0;
    uint32_t hold = 0;
    int count = 0;

    uint32_t take(int n) {
        while (count < n) {
            if (pos >= in.size()) throw FormatError("mapa compactado truncado");
            hold |= uint32_t(in[pos++]) << count;
            count += 8;
        }
        const uint32_t v = hold & ((1u << n) - 1);
        hold >>= n;
        count -= n;
        return v;
    }
};

struct Huffman {
    std::array<uint16_t, 16> counts{};
    std::vector<uint16_t> symbols;

    explicit Huffman(const std::vector<uint8_t>& lengths) : symbols(lengths.size()) {
        for (const uint8_t l : lengths) ++counts[l];
        counts[0] = 0;
        std::array<uint16_t, 16> at{};
        for (int i = 1; i < 15; ++i) at[i + 1] = uint16_t(at[i] + counts[i]);
        for (size_t s = 0; s < lengths.size(); ++s) {
            if (lengths[s] != 0) symbols[at[lengths[s]]++] = uint16_t(s);
        }
    }

    uint32_t read(Bits& b) const {
        int code = 0, first = 0, index = 0;
        for (int l = 1; l < 16; ++l) {
            code |= int(b.take(1));
            const int n = counts[l];
            if (code - n < first) return symbols[size_t(index + code - first)];
            index += n;
            first = (first + n) << 1;
            code <<= 1;
        }
        throw FormatError("mapa compactado com código inválido");
    }
};

// ---- blocos do item de mapa ----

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
        if (size < 4 || size > blocks.size() - at) throw FormatError("bloco gerado com tamanho inválido");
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

// As texturas usadas por um bloco 0x2d: as etiquetas REF de 4 linhas da cadeia de DMA.
void mark_textures(const Bytes& gfx, std::vector<bool>& used) {
    const uint32_t header = rd(gfx, 4);
    if (header == 0x10) return;
    const uint32_t count = rd(gfx, header), boxes = rd(gfx, header + 4) & ~3u;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t refs = rd(gfx, boxes + size_t(i) * 0x38 + 0x24);
        for (size_t at = refs; at != 0; at += 4) {
            const uint32_t t = rd(gfx, at);
            if (t == 0xffffffff) break;
            if (t < used.size()) used[t] = true;
        }
    }
}

Bytes build_item(ByteView base, const Bytes& plain) {
    std::array<uint32_t, 8> head{};
    std::memcpy(head.data(), plain.data(), sizeof(head));
    std::array<ByteView, 6> part;
    size_t at = sizeof(head);
    for (size_t k = 0; k < part.size(); ++k) {
        if (head[2 + k] > plain.size() - at) throw FormatError("mapa gerado com tamanhos que não fecham");
        part[k] = ByteView(plain).subspan(at, head[2 + k]);
        at += head[2 + k];
    }
    std::vector<Block> in = split(base);

    std::vector<bool> used;
    uint32_t entities = 0;
    for (Block& b : in) {
        if (b.id == 0x0e) {
            entities = rd(b.data, 8);
            wr(b.data, 8, entities + head[1]);
            wr(b.data, 16, rd(b.data, 16) + head[0]);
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
                Bytes lod(size_t(head[1]) * 8);
                for (size_t e = 0; e < head[1]; ++e) {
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

Bytes unpack(const uint64_t* words, size_t size) {
    Bytes out(size);
    for (size_t i = 0; i < size; ++i) out[i] = uint8_t(words[i / 8] >> (i % 8 * 8));
    return out;
}

uint32_t crc32(ByteView data) {
    uint32_t c = 0xffffffffu;
    for (const uint8_t b : data) {
        c ^= b;
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1)));
    }
    return ~c;
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

}  // namespace

Bytes inflate_raw(ByteView packed, size_t plain_size) {
    static constexpr uint16_t kLength[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                           35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static constexpr uint8_t kLengthBits[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static constexpr uint16_t kDistance[] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769,
                                             1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static constexpr uint8_t kDistanceBits[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    static constexpr uint8_t kOrder[] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    Bytes out;
    out.reserve(plain_size);
    Bits b{packed};
    for (bool last = false; !last;) {
        last = b.take(1) != 0;
        const uint32_t type = b.take(2);
        if (type == 0) {
            b.hold = 0;
            b.count = 0;
            const uint32_t n = b.take(16);
            b.take(16);
            if (n > plain_size - out.size()) throw FormatError("mapa compactado maior do que o esperado");
            for (uint32_t i = 0; i < n; ++i) out.push_back(uint8_t(b.take(8)));
            continue;
        }
        if (type == 3) throw FormatError("mapa compactado com bloco inválido");
        std::vector<uint8_t> lengths, distances;
        if (type == 1) {
            lengths.assign(288, 8);
            std::fill(lengths.begin() + 144, lengths.begin() + 256, uint8_t(9));
            std::fill(lengths.begin() + 256, lengths.begin() + 280, uint8_t(7));
            distances.assign(30, 5);
        } else {
            const uint32_t nl = b.take(5) + 257, nd = b.take(5) + 1, nc = b.take(4) + 4;
            std::vector<uint8_t> code(19, 0);
            for (uint32_t i = 0; i < nc; ++i) code[kOrder[i]] = uint8_t(b.take(3));
            const Huffman h(code);
            std::vector<uint8_t> all;
            while (all.size() < nl + nd) {
                const uint32_t s = h.read(b);
                if (s < 16) {
                    all.push_back(uint8_t(s));
                } else {
                    if (s == 16 && all.empty()) throw FormatError("mapa compactado com repetição inválida");
                    const uint8_t v = s == 16 ? all.back() : uint8_t(0);
                    const uint32_t n = s == 16 ? 3 + b.take(2) : s == 17 ? 3 + b.take(3) : 11 + b.take(7);
                    all.insert(all.end(), n, v);
                }
            }
            if (all.size() != nl + nd) throw FormatError("mapa compactado com tabela inválida");
            lengths.assign(all.begin(), all.begin() + nl);
            distances.assign(all.begin() + nl, all.end());
        }
        const Huffman literal(lengths), distance(distances);
        for (;;) {
            const uint32_t s = literal.read(b);
            if (s == 256) break;
            if (s < 256) {
                if (out.size() >= plain_size) throw FormatError("mapa compactado maior do que o esperado");
                out.push_back(uint8_t(s));
                continue;
            }
            if (s > 285) throw FormatError("mapa compactado com código inválido");
            const size_t n = kLength[s - 257] + b.take(kLengthBits[s - 257]);
            const uint32_t d = distance.read(b);
            if (d > 29) throw FormatError("mapa compactado com código inválido");
            const size_t back = kDistance[d] + b.take(kDistanceBits[d]);
            if (back > out.size() || n > plain_size - out.size()) throw FormatError("mapa compactado com cópia inválida");
            for (size_t i = 0; i < n; ++i) out.push_back(out[out.size() - back]);
        }
    }
    if (out.size() != plain_size) throw FormatError("mapa compactado menor do que o esperado");
    return out;
}

ExtraPicture extra_picture() {
    const size_t pixels = size_t(kPictureWidth) * kPictureHeight;
    const Bytes plain = inflate_raw(unpack(kPicture, kPicturePackedSize), 768 + pixels);
    ExtraPicture out{kPictureWidth, kPictureHeight, Bytes(pixels * 4, 255)};
    // Como nas imagens do disco, 128 é a cor cheia.
    for (size_t i = 0; i < pixels; ++i) {
        for (size_t k = 0; k < 3; ++k) out.rgba[i * 4 + k] = uint8_t(plain[size_t(plain[768 + i]) * 3 + k] / 2);
    }
    return out;
}

std::string extra_source(const std::string& name) {
    const std::string want = lower(name);
    if (want == "0700002a.bin") return kExtraBase;
    if (want == "07f0002a.bin") return "07f00026.bin";
    return {};
}

Bytes build_extra_file(const std::string& name, Bytes source) {
    if (lower(name) != "0700002a.bin") return source;
    const Bytes plain = inflate_raw(unpack(kPacked, kPackedSize), kPlainSize);
    if (crc32(plain) != kPlainCrc) throw FormatError("o mapa gerado está corrompido");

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
