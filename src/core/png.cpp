#include "core/png.h"

#include <algorithm>
#include <cstdlib>

#include "core/inflate.h"

namespace nf {

PngImage decode_png(ByteView file, int max_side) {
    static constexpr uint8_t kSignature[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    if (file.size() < 8 || !std::equal(std::begin(kSignature), std::end(kSignature), file.begin())) {
        throw FormatError("the picture is not a PNG");
    }
    const auto be32 = [&](size_t at) {
        return uint32_t(u8(file, at)) << 24 | uint32_t(u8(file, at + 1)) << 16 | uint32_t(u8(file, at + 2)) << 8 | u8(file, at + 3);
    };
    PngImage out;
    int type = -1;
    Bytes packed;
    ByteView palette, alpha;
    for (size_t at = 8;;) {
        const uint32_t size = be32(at);
        const uint32_t name = be32(at + 4);
        const ByteView data = sub(file, at + 8, size);
        if (name == 0x49484452) {  // IHDR
            const uint32_t w = be32(at + 8), h = be32(at + 12);
            if (size != 13 || w == 0 || h == 0 || w > uint32_t(max_side) || h > uint32_t(max_side)) {
                throw FormatError("the picture is too large (the limit is " + std::to_string(max_side) + " pixels a side)");
            }
            if (data[8] != 8 || data[12] != 0) throw FormatError("the picture must be an 8-bit PNG without interlacing");
            out.width = int(w);
            out.height = int(h);
            type = data[9];
        } else if (name == 0x504c5445) {  // PLTE
            palette = data;
        } else if (name == 0x74524e53) {  // tRNS
            alpha = data;
        } else if (name == 0x49444154) {  // IDAT
            packed.insert(packed.end(), data.begin(), data.end());
        } else if (name == 0x49454e44) {  // IEND
            break;
        }
        at += size_t(size) + 12;
    }
    const size_t channels = type == 0 || type == 3 ? 1 : type == 2 ? 3 : type == 4 ? 2 : type == 6 ? 4 : 0;
    if (channels == 0) throw FormatError("the picture has an unknown colour type");
    // The zlib wrapper: two bytes before the deflate stream, a checksum after it.
    if (packed.size() < 6) throw FormatError("the picture is truncated");
    const size_t stride = size_t(out.width) * channels;
    Bytes raw = inflate_raw(ByteView(packed).subspan(2, packed.size() - 6), (stride + 1) * size_t(out.height));
    out.rgba.resize(size_t(out.width) * size_t(out.height) * 4);
    for (int y = 0; y < out.height; ++y) {
        uint8_t* const row = raw.data() + size_t(y) * (stride + 1) + 1;
        const uint8_t* const above = y > 0 ? row - stride - 1 : nullptr;
        const uint8_t filter = row[-1];
        if (filter > 4) throw FormatError("the picture is damaged");
        for (size_t i = 0; i < stride; ++i) {
            const int a = i >= channels ? row[i - channels] : 0, b = above != nullptr ? above[i] : 0;
            const int c = above != nullptr && i >= channels ? above[i - channels] : 0;
            int add = 0;
            if (filter == 1) add = a;
            else if (filter == 2) add = b;
            else if (filter == 3) add = (a + b) / 2;
            else if (filter == 4) {
                const int pa = std::abs(b - c), pb = std::abs(a - c), pc = std::abs(a + b - 2 * c);
                add = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
            }
            row[i] = uint8_t(row[i] + add);
        }
        uint8_t* to = out.rgba.data() + size_t(y) * size_t(out.width) * 4;
        for (int x = 0; x < out.width; ++x, to += 4) {
            const uint8_t* from = row + size_t(x) * channels;
            if (type == 3) {
                const ByteView colour = sub(palette, size_t(from[0]) * 3, 3);
                std::copy(colour.begin(), colour.end(), to);
                to[3] = from[0] < alpha.size() ? alpha[from[0]] : 255;
            } else {
                for (size_t k = 0; k < 3; ++k) to[k] = channels < 3 ? from[0] : from[k];
                to[3] = channels == 2 ? from[1] : channels == 4 ? from[3] : 255;
            }
        }
    }
    return out;
}

}  // namespace nf
