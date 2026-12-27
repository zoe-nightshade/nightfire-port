#pragma once
// The shared configuration of a runtime gameplay modifier. Stable IDs, never local menu indices.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace nf {
inline constexpr size_t kMaxMatchModifiers = 8;
struct ModifierIdentity {
    std::string id;
    uint32_t version = 0;
    uint64_t hash = 0;
    bool operator==(const ModifierIdentity&) const = default;
};
inline bool valid_modifier_id(const std::string& id) {
    return !id.empty() && id.size() <= 40 && std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
    });
}
inline bool valid_modifiers(const std::vector<ModifierIdentity>& modifiers) {
    if (modifiers.size() > kMaxMatchModifiers) return false;
    for (size_t i = 0; i < modifiers.size(); ++i) {
        if (!valid_modifier_id(modifiers[i].id) || (i && modifiers[i - 1].id >= modifiers[i].id)) return false;
    }
    return true;
}
}
