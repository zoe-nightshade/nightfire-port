#pragma once

#include <array>
#include <cstdint>

#include "engine/map_types.h"
#include "engine/solo_arena.h"

namespace nf::solo_arena {

// The desktop fixture runs a controlled human duel or plays against the normal Arena AI.
class LocalhostDuel {
public:
    LocalhostDuel(uint32_t first_tick, int player_count, int bot_count);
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
    struct ObservedBot {
        _VECTOR start{};
        bool spawned = false;
        bool moved = false;
        bool fired = false;
        bool died = false;
        bool respawned = false;
    };

    uint32_t first_tick_;
    int player_count_;
    int bot_count_;
    int exchange_count_;
    std::array<Exchange, 6> exchanges_{};
    obj_tag* tested_vehicle_ = nullptr;
    _VECTOR vehicle_start_{};
    float vehicle_start_yaw_ = 0.0f;
    int vehicle_weapon_ = -1;
    int friendly_clip_ = 0;
    int espionage_weapons_before_ = 0;
    int assault_round_ = 1;
    std::array<int, 2> assault_scores_{};
    bool saw_satchel_ = false;
    std::array<_VECTOR, 4> movement_start_{};
    std::array<bool, 4> saw_death_{};
    std::array<bool, 4> saw_respawn_{};
    std::array<ObservedBot, kMaxBots> observed_bots_{};
};

}  // namespace nf::solo_arena
