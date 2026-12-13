#pragma once

#include <cstdint>
#include <span>

struct Drone_tag;
struct PICKUPINFO;
struct obj_tag;

namespace nf::solo_arena::bots {

// Read-only view used by the shared simulation hash, including between lives.
struct RuntimeState {
    std::span<const bool> owned;
    std::span<const int16_t> magazine;
    std::span<const int16_t> reserve;
    float armour;
    int last_killer;
    int weapon;
    uint32_t ready_at;
    uint32_t stunned_until;
    const obj_tag* pickup;
    const obj_tag* rejected_pickup;
    uint32_t reconsider_at;
    uint32_t pickup_deadline;
};

RuntimeState runtime_state(int slot);
bool can_use_weapon(int weapon);
void reset();
void spawn(Drone_tag* drone, int slot);
void record_death(int slot, int killer);
obj_tag* choose_opponent(Drone_tag* drone, int slot);
obj_tag* objective(Drone_tag* drone, int slot);
obj_tag* pickup_goal(Drone_tag* drone, int slot, bool has_objective);
void abandon_pickup(int slot);
void pickup_removed(obj_tag* pickup);
bool wants_pickup(int slot, const PICKUPINFO& pickup);
bool take_pickup(obj_tag* agent, const PICKUPINFO& pickup);
void grant_set_weapon(int slot, int set);

float movement_speed(const Drone_tag* drone);
float accuracy(int slot, float distance, bool moving_target);
uint32_t reaction_ticks(int slot);
void stun(obj_tag* agent);
bool stunned(const Drone_tag* drone);
float absorb_damage(int slot, float damage);

bool prepare_weapon(Drone_tag* drone, int slot);
bool can_fire(const Drone_tag* drone, int slot);
void spend_round(Drone_tag* drone, int slot);

}  // namespace nf::solo_arena::bots
