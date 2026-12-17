#pragma once

#include <cstdint>

struct _VECTOR;
struct celglist_tag;
struct obj_tag;

namespace nf::solo_arena {
enum class Team : uint16_t;
struct Round;
namespace goldeneye {

void reset();
void register_key(uint32_t kind, _VECTOR* pos, _VECTOR* rot, celglist_tag* model);
void start();
void update(Round& match, float ticks);
void on_death(int slot);
const obj_tag* key_object(int half);
int carrier(int half);
bool team_holds(Team team, int half);
struct StrikeState {
    int target;
    Team team;
    float ticks;
    const obj_tag* effect;
};
StrikeState strike_state();
obj_tag* bot_goal(int slot, bool fighting);

}  // namespace goldeneye
}  // namespace nf::solo_arena
