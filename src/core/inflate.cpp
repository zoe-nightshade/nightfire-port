#include "core/inflate.h"

#include <algorithm>
#include <array>

namespace nf {

namespace {

struct Bits {
    ByteView in;
    size_t pos = 0;
    uint64_t hold = 0;
    int count = 0;

    // Fills as far as the input goes. Codes near the end may be shorter than what a table lookup peeks.
    void fill() {
        while (count <= 56 && pos < in.size()) {
            hold |= uint64_t(in[pos++]) << count;
            count += 8;
        }
    }
    void drop(int n) {
        if (n > count) throw FormatError("compressed data is truncated");
        hold >>= n;
        count -= n;
    }
    uint32_t take(int n) {
        if (count < n) fill();
        const uint32_t v = uint32_t(hold & ((uint64_t(1) << n) - 1));
        drop(n);
        return v;
    }
};

class Huffman {
public:
    explicit Huffman(const std::vector<uint8_t>& lengths) : symbols_(lengths.size()) {
        for (const uint8_t l : lengths) ++counts_[l];
        counts_[0] = 0;
        int left = 1;
        std::array<uint16_t, 16> at{};
        std::array<uint32_t, 16> next{};
        for (int l = 1; l < 16; ++l) {
            left = left * 2 - counts_[l];
            if (left < 0) throw FormatError("compressed data has an invalid code table");
            at[l] = uint16_t(at[l - 1] + counts_[l - 1]);
            next[l] = (next[l - 1] + counts_[l - 1]) << 1;
        }
        for (size_t s = 0; s < lengths.size(); ++s) {
            const int l = lengths[s];
            if (l == 0) continue;
            symbols_[at[l]++] = uint16_t(s);
            const uint32_t code = next[l]++;
            if (l > kFast) continue;
            uint32_t reversed = 0;
            for (int i = 0; i < l; ++i) reversed |= (code >> i & 1) << (l - 1 - i);
            for (uint32_t i = reversed; i < fast_.size(); i += 1u << l) fast_[i] = uint16_t(s << 4 | unsigned(l));
        }
    }

    uint32_t read(Bits& b) const {
        if (b.count < 15) b.fill();
        if (const uint16_t hit = fast_[b.hold & (fast_.size() - 1)]) {
            b.drop(hit & 15);
            return hit >> 4;
        }
        int code = 0, first = 0, index = 0;
        for (int l = 1; l < 16; ++l) {
            code |= int(b.take(1));
            const int n = counts_[l];
            if (code - n < first) return symbols_[size_t(index + code - first)];
            index += n;
            first = (first + n) << 1;
            code <<= 1;
        }
        throw FormatError("compressed data has an invalid code");
    }

private:
    static constexpr int kFast = 10;
    std::array<uint16_t, 16> counts_{};
    std::vector<uint16_t> symbols_;
    std::array<uint16_t, 1 << kFast> fast_{};  // symbol << 4 | length; 0 = a longer code
};

}  // namespace

Bytes inflate_raw(ByteView packed, size_t plain_size) {
    static constexpr uint16_t kLength[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                           35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static constexpr uint8_t kLengthBits[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static constexpr uint16_t kDistance[] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769,
                                             1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static constexpr uint8_t kDistanceBits[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    static constexpr uint8_t kOrder[] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    // Deflate cannot expand more than about 1032 times: do not reserve what the input cannot fill.
    if (plain_size / 1100 > packed.size()) throw FormatError("compressed data is truncated");
    Bytes out;
    out.reserve(plain_size);
    Bits b{packed};
    for (bool last = false; !last;) {
        last = b.take(1) != 0;
        const uint32_t type = b.take(2);
        if (type == 0) {
            b.drop(b.count % 8);
            const uint32_t n = b.take(16);
            if ((b.take(16) ^ n) != 0xffff) throw FormatError("compressed data has a damaged block");
            if (n > plain_size - out.size()) throw FormatError("compressed data is larger than declared");
            for (uint32_t i = 0; i < n; ++i) out.push_back(uint8_t(b.take(8)));
            continue;
        }
        if (type == 3) throw FormatError("compressed data has an invalid block");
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
                    if (s == 16 && all.empty()) throw FormatError("compressed data has an invalid repeat");
                    const uint8_t v = s == 16 ? all.back() : uint8_t(0);
                    const uint32_t n = s == 16 ? 3 + b.take(2) : s == 17 ? 3 + b.take(3) : 11 + b.take(7);
                    all.insert(all.end(), n, v);
                }
            }
            if (all.size() != nl + nd) throw FormatError("compressed data has an invalid code table");
            lengths.assign(all.begin(), all.begin() + nl);
            distances.assign(all.begin() + nl, all.end());
        }
        const Huffman literal(lengths), distance(distances);
        for (;;) {
            const uint32_t s = literal.read(b);
            if (s == 256) break;
            if (s < 256) {
                if (out.size() >= plain_size) throw FormatError("compressed data is larger than declared");
                out.push_back(uint8_t(s));
                continue;
            }
            if (s > 285) throw FormatError("compressed data has an invalid code");
            const size_t n = kLength[s - 257] + b.take(kLengthBits[s - 257]);
            const uint32_t d = distance.read(b);
            if (d > 29) throw FormatError("compressed data has an invalid code");
            const size_t back = kDistance[d] + b.take(kDistanceBits[d]);
            if (back > out.size() || n > plain_size - out.size()) throw FormatError("compressed data has an invalid copy");
            for (size_t i = 0; i < n; ++i) out.push_back(out[out.size() - back]);
        }
    }
    if (out.size() != plain_size) throw FormatError("compressed data is smaller than declared");
    return out;
}

uint32_t crc32(ByteView data) {
    static const auto table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < t.size(); ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1)));
            t[i] = c;
        }
        return t;
    }();
    uint32_t c = 0xffffffffu;
    for (const uint8_t b : data) c = (c >> 8) ^ table[(c ^ b) & 0xff];
    return ~c;
}

}  // namespace nf
