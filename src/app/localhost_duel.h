#pragma once

#include <array>
#include <cstdint>

#include "engine/map_types.h"

namespace nf::solo_arena {

// Skyrail fixture shared by the desktop processes in --arena-test-duel.
// The fixture positions combatants, but all movement and shots come from input.
class LocalhostDuel {
public:
    LocalhostDuel(uint32_t first_tick, int player_count);
    void before_tick(uint32_t tick);
    void set_local_keys(uint32_t tick, int slot, bool test_look) const;
    uint32_t look_tick() const { return first_tick_ + 24; }
    bool after_tick(uint32_t tick);

private:
    struct Exchange {
        int shooter;
        int target;
        uint32_t setup_step;
        uint32_t fire_step;
    };

    uint32_t first_tick_;
    int player_count_;
    int exchange_count_;
    std::array<Exchange, 5> exchanges_{};
    std::array<_VECTOR, 4> movement_start_{};
    std::array<bool, 4> saw_death_{};
    std::array<bool, 4> saw_respawn_{};
};

}  // namespace nf::solo_arena
