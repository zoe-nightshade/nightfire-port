#pragma once
// Unaligned 32-bit reads and writes in raw game data (file blocks, tables copied from the ELF, save blocks).

#include <cstdint>
#include <cstring>

inline uint32_t rd32(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

inline void wr32(uint8_t* p, uint32_t v) { std::memcpy(p, &v, 4); }
