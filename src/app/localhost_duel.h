#pragma once

#include <array>
#include <cstdint>

#include "engine/map_types.h"

namespace nf::solo_arena {

// Skyrail fixture shared by the two desktop processes in --arena-test-duel.
// The fixture positions both players, but all movement and shots come from input.
class LocalhostDuel {
public:
    explicit LocalhostDuel(uint32_t first_tick) : first_tick_(first_tick) {}
    void before_tick(uint32_t tick);
    void set_local_keys(uint32_t tick, int slot) const;
    bool after_tick(uint32_t tick);

private:
    uint32_t first_tick_;
    std::array<_VECTOR, 2> movement_start_{};
    std::array<bool, 2> saw_death_{};
    std::array<bool, 2> saw_respawn_{};
};

}  // namespace nf::solo_arena
