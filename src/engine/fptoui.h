#pragma once
// Float to unsigned conversions, for the places where the original calls libgcc's fptoui (0x00224608).
//
// The port has two versions of it, and they are NOT interchangeable: they differ for negative numbers, NaN and
// values from 2^32 up. Each caller keeps the one it was ported with; which one matches the PS2 is still to be
// checked in the disassembly.

#include <cstdint>

// Negative, zero and NaN give 0; from 2^32 up, the maximum.
inline uint32_t fptoui_saturate(float f) {
    if (!(f > 0.0f)) return 0;
    if (f >= 4294967296.0f) return 0xffffffffu;
    return static_cast<uint32_t>(f);
}

// Below 2^31, the signed conversion (negative numbers give huge integers); from there up, subtracts 2^31 first.
inline uint32_t fptoui_wrap(float f) {
    if (f >= 2147483648.0f) return uint32_t(int32_t(f - 2147483648.0f)) + 0x80000000u;
    return uint32_t(int32_t(f));
}
