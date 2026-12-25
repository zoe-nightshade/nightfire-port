#pragma once
// Pointers carried in the int32_t parameters of the menu messages (__Menu_SendMessage and the handlers).
// For the menu_*.cpp files only: the names are too short for a header with wider use.

#include <cstdint>

#include "platform/ptr32.h"

inline int32_t val(const void* p) { return int32_t(nf::p32_u(p)); }

template <class T>
T* ptr(int32_t v) {
    return nf::p32_ptr<T>(uint32_t(v));
}
