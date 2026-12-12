#include "app/localhost_duel.h"

#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <utility>

#include "app/localhost_arena.h"
#include "engine/anim.h"
#include "engine/player.h"
#include "engine/player_weapon.h"
#include "engine/vecmath.h"
#include "engine/view.h"
#include "platform/keys.h"
#include "platform/psi_input.h"

namespace nf::solo_arena {
namespace {

constexpr std::array<int, 2> kPlayers{kDefaultHuman, kLocalhostGuest};

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void face_each_other(int shooter) {
    _VECTOR pos[] = {{-33.379f, 21.505f, -66.711f, 1.0f}, {-43.642f, 21.515f, -60.148f, 1.0f}};
    if (shooter == kLocalhostGuest) std::swap(pos[0], pos[1]);
    for (int i = 0; i < 2; ++i) {
        obj_tag* obj = live_agent(kPlayers[i]);
        check(obj != nullptr, "Localhost duel: both players must be alive before the next exchange.");
        _VECTOR rot{0, std::atan2(pos[1 - i].x - pos[i].x, pos[1 - i].z - pos[i].z), 0, 0};
        Player_StandAtNewPosition(obj, &pos[i], &rot, 0);
        BLData* player = bloke_of(obj);
        player->pitch = player->pitch_target = -0.030f;
    }
}

bool shooting(uint32_t tick, uint32_t first) {
    return tick >= first && tick < first + 110 && (tick - first) % 22 < 2;
}

}  // namespace

void LocalhostDuel::before_tick(uint32_t tick) {
    const uint32_t step = tick - first_tick_;
    if (step == 0 || step == 70 || step == 725) face_each_other(kDefaultHuman);
    if (step == 400) face_each_other(kLocalhostGuest);
}

void LocalhostDuel::set_local_keys(uint32_t tick, int slot) const {
    const uint32_t step = tick - first_tick_;
    auto& km = g_psi_keyboard_mouse;
    km.active = true;
    std::memset(km.down, 0, sizeof(km.down));
    const bool host = slot == kDefaultHuman;
    km.down['W'] = host ? (30 <= step && step < 46) : (48 <= step && step < 64);
    km.down[nf::key::LButton] = host ? shooting(step, 100) || shooting(step, 755) : shooting(step, 430);
}

bool LocalhostDuel::after_tick(uint32_t tick) {
    const auto& match = round();
    const uint32_t step = tick - first_tick_;
    const auto bits = [](float value) { return std::bit_cast<uint32_t>(value); };
    std::printf("localhost_tick %u rng=%08x,%08x", tick, SEED_X, SEED_Y);
    for (int i = 0; i < 2; ++i) {
        const int slot = kPlayers[i];
        obj_tag* obj = live_agent(slot);
        saw_death_[i] |= obj == nullptr && match.deaths[slot] > 0;
        saw_respawn_[i] |= saw_death_[i] && obj != nullptr;
        std::printf(" slot=%d score=%d deaths=%d respawn=%08x spawn=%d", slot, match.score[slot],
                    match.deaths[slot], bits(match.respawn[slot]), match.spawn_index[slot]);
        if (obj != nullptr) {
            const auto* player = bloke_of(obj);
            const int weapon = anim_of(obj)->weapon;
            std::printf(" pos=%08x,%08x,%08x aim=%08x,%08x hp=%08x weapon=%d clip=%d",
                        bits(obj->pos.x), bits(obj->pos.y), bits(obj->pos.z), bits(obj->rot.y),
                        bits(player->pitch), bits(player->health), weapon,
                        unsigned(weapon) < kWeaponSlots ? int(player->weapons[weapon].rounds) : 0);
            if (step == 29) movement_start_[i] = obj->pos;
        }
        if (step == 65) {
            check(obj != nullptr && Vec_SqDist2D(&movement_start_[i], &obj->pos) > 0.05f,
                  "Localhost duel: player did not move.");
        }
    }
    std::printf(" finished=%d winner=%d\n", match.finished(), match.winner());
    check(step < 900, "Localhost duel: the match did not reach its score limit.");
    if (!match.finished()) return false;
    check(saw_respawn_[0] && saw_respawn_[1], "Localhost duel: both players must die and respawn.");
    check(match.winner() == kDefaultHuman && match.score[kDefaultHuman] == 2 && match.score[kLocalhostGuest] == 1,
          "Localhost duel: unexpected final score.");
    std::printf("localhost_result tick=%u winner=%d score=2,1 deaths=1,2\n", tick, match.winner());
    return true;
}

}  // namespace nf::solo_arena
