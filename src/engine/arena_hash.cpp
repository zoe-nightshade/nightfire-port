#include "engine/arena_hash.h"

#include <bit>
#include <type_traits>
#include <unordered_map>

#include "engine/anim.h"
#include "engine/arena_assault.h"
#include "engine/arena_bots.h"
#include "engine/arena_espionage.h"
#include "engine/arena_flags.h"
#include "engine/arena_goldeneye.h"
#include "engine/arena_hill.h"
#include "engine/arena_uplink.h"
#include "engine/break.h"
#include "engine/bullet.h"
#include "engine/door.h"
#include "engine/drone.h"
#include "engine/gameflow.h"
#include "engine/gamestate.h"
#include "engine/gunimp.h"
#include "engine/input.h"
#include "engine/mini_vehicle.h"
#include "engine/pickup.h"
#include "engine/player.h"
#include "engine/player_ads.h"
#include "engine/player_weapon.h"
#include "engine/resetmap.h"
#include "engine/rigid_body.h"
#include "engine/script.h"
#include "engine/arena_modifiers.h"
#include "engine/simple_script.h"
#include "engine/ssys.h"
#include "engine/solo_arena.h"
#include "engine/trigger.h"
#include "engine/turret.h"
#include "engine/view.h"

namespace nf::solo_arena {
namespace {

// Serialize each selected field as a 32-bit little-endian word. Canonicalize
// signed zero and NaNs. Never hash padding, pointers or render state.
struct Hash {
    uint64_t value = 14695981039346656037ull;

    template <class T> static uint32_t canonical(T field) {
        uint32_t bits;
        if constexpr (std::is_same_v<T, float>) {
            bits = std::bit_cast<uint32_t>(field);
            if ((bits & 0x7fffffffu) == 0) bits = 0;
            if ((bits & 0x7fffffffu) > 0x7f800000u) bits = 0x7fc00000u;
        } else {
            bits = uint32_t(field);
        }
        return bits;
    }

    template <class T> void word(T field) {
        const uint32_t bits = canonical(field);
        for (unsigned shift = 0; shift < 32; shift += 8) {
            value = (value ^ uint8_t(bits >> shift)) * 1099511628211ull;
        }
    }

    template <class... T> void add(T... fields) { (word(fields), ...); }
    template <class T> void range(const T& fields) { for (const auto& field : fields) word(field); }
    void vector(const _VECTOR& v) { add(v.x, v.y, v.z); }
    void matrix(const MATRIX& transform) {
        for (unsigned row = 0; row < 4; ++row) {
            for (unsigned column = 0; column < 3; ++column) add(transform.m[row][column]);
        }
    }
};

// Hashes named fields and, when tracing, also keeps their values. Hashing and
// tracing share the visitors, so the trace covers every hashed field.
struct StateWriter {
    Hash& hash;
    std::vector<StateField>* trace = nullptr;

    template <class T> void operator()(const char* name, T value, int index = -1) {
        hash.word(value);
        if (trace) trace->push_back({name, index, std::is_same_v<T, float>, Hash::canonical(value)});
    }
    void vector(const char* name, const _VECTOR& v) {
        (*this)(name, float(v.x), 0);
        (*this)(name, float(v.y), 1);
        (*this)(name, float(v.z), 2);
    }
};

bool world_object(int type) {
    // Rigid bodies, doors, triggers, destructible scenery, vehicles, mounted
    // guns, switches, locks, traversal anchors and dynamic map objects in control_funcs.
    switch (type) {
        case 0x1a: case 0x1c: case 0x1d: case 0x20: case 0x21:
        case 0x25: case 0x27: case 0x28: case 0x2b: case 0x2c:
        case 0x2d: case 0x36: case 0x39: case 0x3a: case 0x47:
        case 0x51: case 0x52:
            return true;
        default:
            return false;
    }
}

bool tracked_object(int type) {
    return world_object(type) || type == 2 || type == 3 || type == 0x11 || type == 0x12 ||
           type == 5 || type == 0x0f || type == 0x35 || type == kPickupObjectType;
}

// Assign identities in simulation update order, skipping render-only objects.
// The lookup uses native addresses internally. The serialized IDs never do.
using ObjectIds = std::unordered_map<const obj_tag*, uint32_t>;

uint32_t object_id(const ObjectIds& objects, const obj_tag* object) {
    if (object == nullptr) return 0;
    const auto found = objects.find(object);
    return found == objects.end() ? UINT32_MAX : found->second;
}

void body(StateWriter& out, const obj_tag* object) {
    out("present", object != nullptr);
    if (object == nullptr) return;
    out("type", object->type);
    out("created", object->created);
    out("state", object->state);
    out("life", object->life & 1);
    out.vector("pos", object->pos);
    out.vector("rot", object->rot);
}

void body(Hash& hash, const obj_tag* object) {
    StateWriter out{hash};
    body(out, object);
}

void human_state(StateWriter& state, StateWriter& inventory, obj_tag* object, int slot, const ObjectIds& ids) {
    const auto& human = *bloke_of(object);
    const auto& anim = *anim_of(object);
    state.vector("vel", human.vel);
    state.vector("rot_vel", human.rot_vel);
    state.vector("fall", human.fall);
    state.vector("grapple_point", human.grapple_point);
    state("ride", object_id(ids, human.ride));
    state("ladder", object_id(ids, human.ladder));
    state("grapple_obj", object_id(ids, human.grapple_obj));
    state("health", human.health);
    state("armour", human.armour);
    state("pitch", human.pitch);
    state("pitch_target", human.pitch_target);
    state("aim_x", human.aim_x);
    state("aim_y", human.aim_y);
    state("aim_cur_x", human.aim_cur_x);
    state("aim_cur_y", human.aim_cur_y);
    state("aim_turn_x", human.aim_turn_x);
    state("aim_turn_y", human.aim_turn_y);
    state("ground_bits", human.ground_bits);
    state("jump", human.jump);
    state("jump_wait", human.jump_wait);
    state("floor_normal_y", human.floor_normal_y);
    state("fall_time", human.fall_time);
    state("traverse_step", human.traverse_step);
    state("traverse_wait", human.traverse_wait);
    state("move_locked", human.move_locked);
    state("grapple_speed", human.grapple_speed);
    state("grapple_wait", human.grapple_wait);
    state("air", human.air);
    state("underwater", human.underwater);
    state("visibility", human.visibility);
    state("eye_height", human.eye_height);
    state("crouch_drop", human.crouch_drop);
    state("anim_flags", anim.flags);
    state("walk_pos", anim.walk_pos);
    const auto& input = PlayerSetting[slot];
    for (int action = 0; action < kActMenuStart; ++action) {
        state("action", input.actions[action], action);
        state("action_state", input.state[action], action);
        state("action_hold", input.hold[action], action);
        state("action_lock", input.lock[action], action);
    }
    inventory("weapon", anim.weapon);
    inventory("next_weapon", anim.next_weapon);
    inventory("prev_weapon", anim.prev_weapon);
    inventory("last_weapon", human.last_weapon);
    inventory("last_gadget", human.last_gadget);
    inventory("fire_timer", human.fire_timer);
    inventory("burst", human.burst);
    inventory("bullet_out", human.bullet_out);
    inventory("zoom", human.zoom);
    inventory("zoom_target", human.zoom_target);
    inventory("zoom_max", human.zoom_max);
    inventory("ads_weight", ads_weight(slot));
    inventory("ads_view_zoom", ads_view_zoom(slot));
    inventory("recoil_x", human.recoil_x);
    inventory("recoil_y", human.recoil_y);
    int index = 0;
    for (const auto& ammo : human.ammo) inventory("ammo", ammo, index++);
    index = 0;
    for (const auto& weapon : human.weapons) {
        inventory("weapon_have", weapon.have, index);
        inventory("weapon_rounds", weapon.rounds, index);
        inventory("weapon_mode", weapon.mode, index);
        inventory("weapon_variant", weapon.variant, index);
        inventory("weapon_zoom", weapon.zoom, index);
        ++index;
    }
}

// Barrels are type-zero children used as projectile origins and collision exclusions.
const obj_tag* gun_barrel(const obj_tag* object) {
    if (object->data == nullptr) return nullptr;
    if (object->type == 0x47) return static_cast<const GUNIMP_tag*>(object->data)->gun;
    if (object->type == 0x36) return static_cast<const GUNTURRET*>(object->data)->barrel;
    return nullptr;
}

// IDs follow simulation update order, including barrels right after their guns.
ObjectIds object_ids() {
    ObjectIds ids;
    for (obj_tag* obj = control_first_object(); obj != nullptr; obj = obj->next) {
        if (!tracked_object(obj->type)) continue;
        ids.emplace(obj, uint32_t(ids.size()) + 1);
        if (const auto* barrel = gun_barrel(obj)) ids.emplace(barrel, uint32_t(ids.size()) + 1);
    }
    return ids;
}

void human_participant(Hash& participants, Hash& inventory, int slot, const ObjectIds& ids,
                       std::vector<StateField>* trace = nullptr) {
    obj_tag* object = glb_players[slot];
    participants.add(slot);
    StateWriter state{participants, trace};
    body(state, object);
    if (object == nullptr) return;
    inventory.add(slot);
    StateWriter items{inventory, trace};
    human_state(state, items, object, slot, ids);
}

void bot_state(Hash& hash, obj_tag* object, int slot, const ObjectIds& ids) {
    const auto runtime = bots::runtime_state(slot);
    hash.range(runtime.owned);
    hash.range(runtime.magazine);
    hash.range(runtime.reserve);
    hash.add(runtime.armour, runtime.last_killer, runtime.weapon, runtime.ready_at, runtime.stunned_until,
             object_id(ids, runtime.pickup), object_id(ids, runtime.rejected_pickup),
             runtime.reconsider_at, runtime.pickup_deadline, runtime.anchor_x, runtime.anchor_z, runtime.anchor_frame,
             runtime.good_x, runtime.good_y, runtime.good_z, runtime.good_frame, runtime.recover_until,
             runtime.away_x, runtime.away_z, runtime.retreat_until);
    hash.range(runtime.ignore_until);
    if (round().uplink_game()) {
        const auto goal = uplink::bot_goal_state(slot);
        hash.add(goal.dish);
        hash.range(goal.retry_after);
    }
    if (object == nullptr) return;
    const auto& bot = *static_cast<const Drone_tag*>(object->data);
    const auto& anim = *anim_of(object);
    hash.add(bot.health, bot.armour, bot.type, bot.behaviour_type, bot.firing, bot.fire_ready,
             bot.lost_sight, bot.stun_time, bot.last_shot, bot.next_shot, bot.aiming, bot.skin,
             bot.seen_ticks, bot.lost_ticks, bot.opp_dist, bot.clip, bot.clip_size, bot.burst, bot.burst_over,
             object_id(ids, bot.opponent), anim.weapon, anim.next_weapon, anim.walk_pos);
}

void projectile_state(Hash& hash, obj_tag* object, const ObjectIds& ids) {
    body(hash, object);
    if (object->type == 0x0f) {
        const auto& explosion = *static_cast<const EXPLODE_tag*>(object->data);
        hash.add(object_id(ids, explosion.from), explosion.damage, explosion.radius, explosion.duration, explosion.propagated);
        return;
    }
    const auto& bullet = *bullet_of(object);
    hash.vector(bullet.dir);
    hash.vector(bullet.start);
    hash.add(object_id(ids, bullet.from), object_id(ids, bullet.owner), object_id(ids, bullet.target),
             bullet.dist, bullet.speed, bullet.timer, bullet.bounces, bullet.charge, bullet.resting);
    const auto* weapon = nf::raw(bullet.weapon);
    hash.add(weapon != nullptr ? weapon->id : -1);
}

void pickup_state(Hash& hash, obj_tag* object) {
    const auto& pickup = *pickup_of(object);
    body(hash, object);
    hash.add(pickup.state, pickup.kind, pickup.item, pickup.count, pickup.channel, pickup.respawn, pickup.lifetime);
    hash.vector(pickup.vel);
}

void script_progress(Hash& hash, const SCRIPTINFO* script) {
    hash.add(script != nullptr);
    if (script != nullptr) {
        hash.add(script->hash, script->time, script->wait, script->play, script->cur, script->end, script->loop_start);
    }
}

void script_player_state(Hash& hash, const obj_tag* object) {
    hash.add(object != nullptr && object->data != nullptr);
    if (object == nullptr || object->data == nullptr) return;
    const auto& player = *static_cast<const SCRIPTPLAYER_tag*>(object->data);
    hash.add(player.state, player.cur, player.unpause, player.cooldown, player.damage, player.hidden);
    for (const auto& script : player.scripts) script_progress(hash, script);
}

void world_state(Hash& hash, const obj_tag* object, const ObjectIds& ids) {
    body(hash, object);
    hash.add(object->flags & 0x30);
    hash.matrix(object->matrix);
    if (const auto* barrel = gun_barrel(object)) {
        hash.add(object_id(ids, barrel));
        hash.matrix(barrel->matrix);
    } else {
        hash.add(0);
    }
    if (object->data == nullptr) return;
    switch (object->type) {
        case kRigidBodyType: {
            const auto& rigid = *static_cast<const RIGIDBODY*>(object->data);
            hash.vector(rigid.vel);
            hash.vector(rigid.omega);
            hash.vector(rigid.accel);
            hash.vector(rigid.ang_accel);
            hash.vector(rigid.impulse);
            hash.vector(rigid.ang_impulse);
            hash.range(rigid.quat);
            break;
        }
        case 0x1c: {
            const auto& door = *static_cast<const DOORINFO*>(object->data);
            hash.add(door.pos, door.speed, door.dir, door.side, door.flags, door.cooldown, door.open_time);
            break;
        }
        case 0x1d: {
            const auto& trigger = *static_cast<const TRIGGER_Tag*>(object->data);
            hash.add(trigger.pos, trigger.speed);
            break;
        }
        case 0x20:
            hash.add(static_cast<const BREAK_tag*>(object->data)->strength);
            break;
        case 0x21: {
            const auto& scenery = *static_cast<const DESTROY_tag*>(object->data);
            hash.add(scenery.strength, scenery.delay, scenery.channel_in, scenery.smashed_flag);
            break;
        }
        case 0x25: {
            const auto& script = *static_cast<const SIMPLESCRIPT_tag*>(object->data);
            hash.add(script.t, script.speed, script.mode, script.moved);
            break;
        }
        case 0x27:
            hash.add(static_cast<const HURT_tag*>(object->data)->t);
            break;
        case 0x28:
            if (Car_IsMiniVehicle(object)) {
                const auto car = Car_GetMatchState(object);
                hash.add(car.helicopter, car.driver, car.attacker, car.heading, car.aim_yaw, car.pitch,
                         car.health, car.cooldown, car.rocket_cooldown, car.heat, car.rockets, car.overheated, car.respawn);
            }
            break;
        case 0x36: {
            const auto& turret = *static_cast<const GUNTURRET*>(object->data);
            hash.add(object_id(ids, turret.owner), object_id(ids, turret.target), object->unknown_f6,
                     turret.health, turret.timer, turret.fire_timer, turret.ammo, turret.controlled);
            hash.vector(turret.control);
            hash.matrix(turret.aim);
            hash.matrix(turret.rest);
            script_progress(hash, turret.body);
            script_progress(hash, turret.base);
            break;
        }
        case 0x39: {
            const auto& sw = *static_cast<const SWITCH_tag*>(object->data);
            hash.add(object->unknown_f6, sw.uses);
            script_player_state(hash, sw.player);
            break;
        }
        case 0x3a:
            hash.add(static_cast<const LOCK_tag*>(object->data)->t);
            break;
        case 0x47: {
            const auto& gun = *static_cast<const GUNIMP_tag*>(object->data);
            hash.add(object_id(ids, gun.player), object->unknown_f6, gun.kind, gun.pitch_target, gun.yaw_target,
                     gun.pitch, gun.yaw, gun.heat, gun.fire_wait, gun.overheated);
            break;
        }
        default:
            break;
    }
}

void objective_state(Hash& hash, const Round& match) {
    hash.add(match.scenario);
    if (match.capture_the_flag()) {
        for (Team team : {Team::Phoenix, Team::MI6}) {
            hash.add(ctf::flag_state(team), ctf::flag_carrier(team), ctf::flag_return_ticks(team));
            body(hash, ctf::flag_object(team));
            body(hash, ctf::flag_base(team));
        }
    }
    if (match.hill_game()) body(hash, hill::marker());
    if (match.uplink_game()) {
        for (int dish = 0; dish < kUplinkDishCount; ++dish) {
            hash.add(uplink::owner(dish), uplink::captured_by(dish));
            body(hash, uplink::dish_object(dish));
        }
    }
    if (match.assault_game()) {
        const auto target = assault::target_state();
        hash.add(target.health, target.charge_ticks, target.planter, target.last_attacker);
        body(hash, assault::target());
    }
    if (match.espionage_game()) {
        hash.add(espionage::carrier(), espionage::spawn_index(), espionage::disc_return_ticks());
        body(hash, espionage::disc_object());
    }
    if (match.goldeneye_game()) {
        const auto strike = goldeneye::strike_state();
        hash.add(strike.target, strike.team, strike.ticks);
        script_player_state(hash, strike.effect);
        for (int key = 0; key < 2; ++key) {
            hash.add(goldeneye::carrier(key), goldeneye::team_holds(Team::Phoenix, key), goldeneye::team_holds(Team::MI6, key));
            body(hash, goldeneye::key_object(key));
        }
    }
}

void match_state(Hash& hash, const Round& match, const Rules& config) {
    hash.add(GameState.level_file, match.scenario, config.seed.has_value(), config.seed.value_or(0),
             match.participants, match.score_limit, match.life_limit, match.duration_minutes, match.remaining_ticks(),
             match.assault_round, match.assault_break_ticks(), match.assassin, match.target, match.result().reason,
             match.winner(), match.winning_team(), config.professional, config.location_damage, config.friendly_fire,
             config.fixed_gun_emplacements, config.explosive_scenery, config.grapple, config.mini_vehicles,
             config.weapon_set, config.spawn_mode, config.end_top_agent_on_solo_elimination);
    hash.add(config.modifiers.size());
    for (const auto& modifier : config.modifiers) {
        hash.add(modifier.id.size());
        hash.range(modifier.id);
        hash.add(modifier.version, uint32_t(modifier.hash), uint32_t(modifier.hash >> 32));
    }
    for (const auto& state : arena_modifiers::states()) {
        for (const auto& player : state) hash.range(player);
    }
    hash.range(config.custom_weapons);
    hash.range(match.team_scores);
    hash.range(match.uplink_team_ticks);
    for (int slot = 0; slot < kAgentCount; ++slot) {
        if (!match.participates(slot)) continue;
        const auto& player = config.roster[slot];
        hash.add(slot, player.skin, player.health, match.teams[slot], match.score[slot], match.deaths[slot],
                 match.respawn[slot], match.spawn_index[slot], lethal_attacker(slot), match.captures[slot],
                 match.hill_points[slot], match.hill_ticks[slot], match.uplink_ticks[slot], match.role_points[slot]);
        if (human_slot(slot)) {
            const auto& options = config.human_controls[slot];
            hash.add(options.has_value());
            if (options) hash.add(options->aim_toggle, options->crouch_toggle, options->auto_center, options->keep_zoom,
                                  options->auto_switch, options->autoaim, options->modern_aim);
        } else {
            const auto& bot = config.bots[bot_index(slot)];
            hash.add(bot.move_speed, bot.personality, bot.aggression, bot.accuracy, bot.reaction, bot.recovery);
        }
    }
}

}  // namespace

SimulationHashes simulation_hashes() {
    std::array<Hash, HashPartCount> hashes;
    hashes[Rng].add(SEED_X, SEED_Y);
    hashes[Clock].add(GameState.frame, GameState.ticks, FRAME_RATE_INT);
    const auto& match = round();
    match_state(hashes[Match], match, rules());
    objective_state(hashes[Objectives], match);
    hashes[World].range(switch_channels);
    hashes[World].range(switch_channels_prev);
    hashes[World].range(switch_channels_hold);
    hashes[World].range(switch_channels_time);

    const ObjectIds ids = object_ids();
    for (int slot = 0; slot < kAgentCount; ++slot) {
        if (!match.participates(slot)) continue;
        if (human_slot(slot)) {
            human_participant(hashes[Participants], hashes[Inventory], slot, ids);
            continue;
        }
        obj_tag* object = live_agent(slot);
        hashes[Bots].add(slot);
        body(hashes[Bots], object);
        bot_state(hashes[Bots], object, slot, ids);
    }
    for (obj_tag* obj = control_first_object(); obj != nullptr; obj = obj->next) {
        if (obj->type == 5 || obj->type == 0x0f) projectile_state(hashes[Projectiles], obj, ids);
        else if (obj->type == kPickupObjectType) pickup_state(hashes[Pickups], obj);
        else if (world_object(obj->type)) world_state(hashes[World], obj, ids);
    }
    SimulationHashes result;
    for (size_t i = 0; i < hashes.size(); ++i) result.parts[i] = hashes[i].value;
    return result;
}

void participant_state(ParticipantState& out) {
    const ObjectIds ids = object_ids();
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        out[slot].clear();
        if (!round().participates(slot)) continue;
        Hash participants, inventory;
        human_participant(participants, inventory, slot, ids, &out[slot]);
    }
}

}  // namespace nf::solo_arena
