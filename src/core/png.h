#pragma once
// PNG from memory, without the system's codecs (platform/image_io.h reads files). Port only.

#include "core/binary.h"

namespace nf {

struct PngImage {
    int width = 0, height = 0;
    Bytes rgba;
};

// 8 bits per channel, not interlaced (grey, RGB, palette, with or without alpha). FormatError otherwise, or if a side is
// larger than max_side.
PngImage decode_png(ByteView file, int max_side);

}  // namespace nf
