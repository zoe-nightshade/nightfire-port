#pragma once

#include <cstdint>

struct _VECTOR;
struct celglist_tag;
struct obj_tag;

namespace nf::solo_arena {

enum class Team : uint16_t;
struct Round;

namespace ctf {

enum class FlagState { AtBase, Carried, Dropped };

void reset();
bool ready();
void register_marker(uint32_t kind, uint32_t team, _VECTOR* pos, _VECTOR* rot, celglist_tag* model);
void update(Round& match, float ticks);
void drop_carried_flag(int slot, obj_tag* carrier);
const obj_tag* flag_object(Team team);
const obj_tag* flag_base(Team team);
FlagState flag_state(Team team);
int flag_carrier(Team team);
float flag_return_ticks(Team team);
obj_tag* bot_goal(int slot, bool in_combat);

}  // namespace ctf
}  // namespace nf::solo_arena
