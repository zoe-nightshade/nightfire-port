#include "engine/arena_modifiers.h"

#include <algorithm>
#include <vector>
#include <stdexcept>

#include "data/plugin_modifier.h"
#include "engine/anim.h"
#include "engine/build.h"
#include "engine/bullet.h"
#include "engine/collide.h"
#include "engine/objects.h"
#include "engine/parsemap.h"
#include "engine/gameflow.h"
#include "engine/input.h"
#include "engine/object.h"
#include "engine/player.h"
#include "engine/player_weapon.h"
#include "engine/resetmap.h"
#include "engine/sound.h"
#include "engine/vecmath.h"
#include "platform/input_bindings.h"

namespace nf::arena_modifiers {
namespace {
using modifiers::Context;
using modifiers::Event;
using modifiers::State;
constexpr float kHip = 1.1f;
constexpr float kFitRadius = 0.4f;
constexpr uint32_t kSolid = 0x20a;
std::vector<const PluginModifier*> active;
std::vector<PlayerStates> player_states;

bool interested(Event event) {
    return std::any_of(active.begin(), active.end(), [event](const auto* plugin) {
        return (plugin->script.events & (1u << unsigned(event))) != 0;
    });
}
float dispatch(size_t index, Event event, const Context& context, State& state) {
    try {
        return modifiers::invoke(active[index]->script, event, context, state);
    } catch (const std::exception& error) {
        throw std::runtime_error(active[index]->identity.id + ": " + error.what());
    }
}
int slot_of(obj_tag* player) {
    if (active.empty() || !ResetMap_IsSoloArena()) return solo_arena::kNoAgent;
    return solo_arena::agent_slot(player);
}
Context player_context(obj_tag* player) {
    const BLData* body = bloke_of(player);
    return {.ticks = FRAME_RATE_MUL, .health = body->health, .vertical_velocity = body->fall.y,
        .jump = body->jump, .ground_bits = body->ground_bits, .grounded = (anim_of(player)->flags & 8) != 0};
}

bool person(const HITDATA_tag* hit) {
    const obj_tag* obj = hit->obj;
    return obj != nullptr && (obj->type == 2 || obj->type == 3 || obj->type == 5 || obj->type == 0x12);
}

bool first_hit(obj_tag* player, const cel_tag* cel, const _VECTOR& from, const _VECTOR& to, HITDATA_tag* out) {
    P32<HITDATA_tag> hits = nullptr;
    Collide_RayIntersect(&from, &to, cel, player, bloke_of(player)->gun, &hits, 0, kSolid, 0);
    bool found = false;
    for (const HITDATA_tag* h = hits; h != nullptr && !found; h = h->next) {
        if (h->dist >= kNoHit || person(h)) continue;
        *out = *h;
        found = true;
    }
    Collide_FreeHitList(&hits);
    return found;
}

bool fits(obj_tag* player, const _VECTOR& pos) {
    cel_tag* cel = build_FindCel(&pos, glb_world);
    if (cel == nullptr) return false;
    for (const float y : {-0.6f, 0.0f, 0.55f}) {
        _VECTOR at{pos.x, pos.y + y, pos.z, 0.0f};
        P32<HITDATA_tag> hits = nullptr;
        Collide_SphereIntersect(&at, kFitRadius, cel, player, bloke_of(player)->gun, &hits, 0, 0, kSolid, 4);
        bool blocked = false;
        for (const HITDATA_tag* h = hits; h != nullptr; h = h->next) blocked = blocked || (h->dist < kNoHit && !person(h));
        Collide_FreeHitList(&hits);
        if (blocked) return false;
    }
    return true;
}

// Engine primitive: move toward the aim hit, finding a position where the player fits.
// Keep movement, collision links and camera state consistent on every simulation peer.
bool teleport_toward_aim(obj_tag* player, float back_range) {
    BLData* b = bloke_of(player);
    _VECTOR from{}, to{};
    Player_GetHeadPos(&from, player, nullptr);
    Player_GetAimingPoint(player, &to);
    HITDATA_tag hit;
    if (!first_hit(player, player->cel, from, to, &hit)) return false;
    const float length = Vec_Dist3D(&from, &hit.pos);
    if (length < 0.01f) return false;
    const _VECTOR dir{(hit.pos.x - from.x) / length, (hit.pos.y - from.y) / length, (hit.pos.z - from.z) / length, 0.0f};
    // O primeiro lugar em que o jogador cabe, do ponto de volta para os olhos.
    for (float back = 0.0f; back <= std::min(back_range, length); back += 0.25f) {
        _VECTOR pos{hit.pos.x - dir.x * back + hit.plane.a * 0.45f, hit.pos.y - dir.y * back + hit.plane.b * 0.45f,
                    hit.pos.z - dir.z * back + hit.plane.c * 0.45f, 0.0f};
        const _VECTOR below{pos.x, pos.y - 200.0f, pos.z, 0.0f};
        HITDATA_tag floor;
        if (!first_hit(player, build_FindCel(&pos, glb_world), pos, below, &floor)) continue;
        pos.y = std::max(pos.y, floor.pos.y + kHip);
        if (!fits(player, pos)) continue;
        _VECTOR rot = player->rot;
        const float pitch = b->pitch, pitch_target = b->pitch_target;
        const int8_t look_state = b->look_state;
        Player_StandAtNewPosition(player, &pos, &rot, kPlrWalk);
        b->pitch = pitch;
        b->pitch_target = pitch_target;
        b->look_state = look_state;
        b->ground_bits = 0;
        anim_of(player)->flags &= 0xffd7;  // nem chão nem teto até a próxima colisão
        player->pos = player->old_pos = b->old_pos = pos;
        control_unlink_object(player);
        Control_BuildWorldSph(player);
        build_LinkToRoom(player, 1, glb_world);
        AnimScriptAdd(player, 0x60001d4);
        Sound_Play3D(0xa3, &player->pos, 100.0f, -1.0f, -1.0f, 0, 0, 0);
        return true;
    }
    return false;
}

void apply_jump(obj_tag* player, const _VECTOR& gravity, float force) {
    BLData* b = bloke_of(player);
    b->fall = {gravity.x * -force, gravity.y * -force, gravity.z * -force, 0.0f};
    b->fall_time = 0.0f;
    b->jump_wait = 4;
    b->jump = 1;
    anim_of(player)->flags &= 0xfff7;
    Sound_Play3D(0xa3, &player->pos, 100.0f, -1.0f, -1.0f, 0, 0, 0);
}
}

void reset() {
    active.clear();
    player_states.clear();
    if (!ResetMap_IsSoloArena()) return;
    const auto& selected = solo_arena::rules().modifiers;
    check_plugin_modifiers(selected);
    for (const auto& identity : selected) active.push_back(find_plugin_modifier(identity.id));
    player_states.resize(active.size());
}
std::span<const PlayerStates> states() { return player_states; }

bool jump(obj_tag* player, const _VECTOR& gravity) {
    const int slot = slot_of(player);
    if (!solo_arena::human_slot(slot) || !interested(Event::Jump)) return false;
    Context context = player_context(player);
    context.pressed = Input_Action(bloke_of(player)->player, kActJump, kActionPressed) != 0;
    for (size_t i = 0; i < active.size(); ++i) {
        const float force = dispatch(i, Event::Jump, context, player_states[i][slot]);
        if (force == 0) continue;
        if (force > 5) throw std::runtime_error("Modifier jump force out of range");
        apply_jump(player, gravity, force);
        return true;
    }
    return false;
}

bool land(obj_tag* player, bool immediate) {
    const int slot = slot_of(player);
    if (!solo_arena::human_slot(slot) || !interested(Event::Land)) return false;
    Context context = player_context(player);
    context.immediate = immediate;
    bool suppress_damage = false;
    for (size_t i = 0; i < active.size(); ++i) {
        suppress_damage |= dispatch(i, Event::Land, context, player_states[i][slot]) != 0;
    }
    return suppress_damage;
}

void action(obj_tag* player) {
    const int slot = slot_of(player);
    if (!solo_arena::human_slot(slot) || !interested(Event::Action)) return;
    const BLData* b = bloke_of(player);
    if (!Input_PortPressed(b->player, kPortExtra) || solo_arena::finished()) return;
    Context context = player_context(player);
    const int substate = int16_t(player->unknown_f6);
    context.pressed = true;
    context.eligible = b->health > 0 && b->ride == nullptr && (substate == kPlrWalk || substate == kPlrCrouch);
    if (!context.eligible) return;
    for (size_t i = 0; i < active.size(); ++i) {
        const float back = dispatch(i, Event::Action, context, player_states[i][slot]);
        if (back == 0) continue;
        if (back > 20) throw std::runtime_error("Modifier teleport range out of range");
        if (!teleport_toward_aim(player, back)) continue;
        for (size_t j = 0; j < active.size(); ++j) {
            context.initiator = i == j;
            dispatch(j, Event::Teleported, context, player_states[j][slot]);
        }
        return;
    }
}

void explosion(obj_tag* source, const _VECTOR& at) {
    if (!ResetMap_IsSoloArena() || !source || source->type != 5 || !interested(Event::Explosion)) return;
    const int weapon = bullet_of(source)->weapon->klass;
    Context context{.weapon = weapon};
    for (size_t i = 0; i < active.size(); ++i) {
        State temporary{};
        const float radius = dispatch(i, Event::Explosion, context, temporary);
        if (radius == 0) continue;
        std::vector<obj_tag*> linked;
        for (obj_tag* object = control_first_object(); object != nullptr; object = object->next) {
            if (object == source || object->type != 5 || bullet_of(object)->weapon->klass != weapon ||
                (object->life & 1) != 0 || object->state > 1) continue;
            if (Vec_Dist3D(&object->pos, &at) <= radius) linked.push_back(object);
        }
        for (obj_tag* object : linked) {
            if ((object->life & 1) == 0) Bullet_handle_object_destruction(object, bullet_of(source)->from);
        }
    }
}
}
