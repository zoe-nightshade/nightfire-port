#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace nf::solo_arena {

enum HashPart : size_t { Rng, Clock, Participants, Inventory, Bots, Projectiles, Pickups, World, Objectives, Match, HashPartCount };
inline constexpr std::array<const char*, HashPartCount> kHashPartNames{
    "rng", "clock", "participants", "inventory", "bots", "projectiles", "pickups", "world", "objectives", "match"};

struct SimulationHashes {
    std::array<uint64_t, HashPartCount> parts{};
    bool operator==(const SimulationHashes&) const = default;

    uint64_t combined() const {
        uint64_t hash = 14695981039346656037ull;
        for (uint64_t part : parts) {
            for (unsigned shift = 0; shift < 64; shift += 8) {
                hash = (hash ^ uint8_t(part >> shift)) * 1099511628211ull;
            }
        }
        return hash;
    }
};

// Read only the shared state, after a complete simulation tick and before rendering.
SimulationHashes simulation_hashes();

}  // namespace nf::solo_arena
