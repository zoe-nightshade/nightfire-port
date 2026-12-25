#pragma once
// Raw deflate (RFC 1951) and the CRC-32 that zip and PNG use. Port only.

#include "core/binary.h"

namespace nf {

// Inflates a stream of known size. FormatError if it is damaged, short or longer than plain_size.
Bytes inflate_raw(ByteView packed, size_t plain_size);
uint32_t crc32(ByteView data);

}  // namespace nf
