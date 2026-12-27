#pragma once
#include <array>
#include <span>
#include "engine/modifier_script.h"
#include "engine/solo_arena.h"

struct obj_tag;
struct _VECTOR;
namespace nf::arena_modifiers {
using PlayerStates = std::array<modifiers::State, solo_arena::kMaxHumans>;
void reset();
std::span<const PlayerStates> states();
bool jump(obj_tag* player, const _VECTOR& gravity);
bool land(obj_tag* player, bool immediate);
void action(obj_tag* player);
void explosion(obj_tag* source, const _VECTOR& at);
}
