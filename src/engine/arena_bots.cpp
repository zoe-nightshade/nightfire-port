#include "engine/arena_bots.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

#include "engine/ainetwork.h"
#include "engine/anim.h"
#include "engine/arena_flags.h"
#include "engine/arena_assault.h"
#include "engine/arena_espionage.h"
#include "engine/arena_goldeneye.h"
#include "engine/arena_hill.h"
#include "engine/arena_uplink.h"
#include "engine/drone.h"
#include "engine/gameflow.h"
#include "engine/gamestate.h"
#include "engine/object.h"
#include "engine/pickup.h"
#include "engine/player.h"
#include "engine/player_weapon.h"
#include "engine/solo_arena.h"
#include "engine/vecmath.h"

namespace nf::solo_arena::bots {

bool can_use_weapon(int weapon) {
    if (weapon <= 1 || weapon >= kWeaponSlots) return false;
    const auto& def = *weapon_def(weapon);
    // Weapons requiring manual deployment or remote control use different action paths.
    return def.id == weapon && def.bullets != 0 && def.clip > 0 && def.ammo_type > 0 &&
           def.ammo_type < kAmmoTypes && def.range > 0.0f && def.damage > 0.0f;
}

namespace {

constexpr int kFallbackPistol = 2;
constexpr float kMaxArmour = 50.0f;

struct BotState {
    std::array<bool, kWeaponSlots> owned{};
    std::array<int16_t, kWeaponSlots> magazine{};
    std::array<int16_t, kAmmoTypes> reserve{};
    float armour = 0.0f;
    int last_killer = kNoAgent;
    int weapon = 0;
    uint32_t ready_at = 0;
    uint32_t stunned_until = 0;
    obj_tag* pickup = nullptr;
    obj_tag* rejected_pickup = nullptr;
    uint32_t reconsider_at = 0;
    uint32_t pickup_deadline = 0;
    // Oponentes que este bot não consegue alcançar nem ver, ignorados até o quadro guardado (watchdog).
    std::array<uint32_t, kAgentCount> ignore_until{};
    // Onde o bot estava quando fez progresso pela última vez (andou ou viu o oponente).
    float anchor_x = 0.0f, anchor_z = 0.0f;
    uint32_t anchor_frame = 0;
    // Os últimos lugares (um por segundo) de onde uma rota pela rede saiu, o mais novo em trail[0]; good_frame 0:
    // nenhum. `good` é o destino da volta, escolhido no trilho quando ela começa.
    std::array<CelPos_tag, 4> trail{};
    CelPos_tag good{};
    uint32_t good_frame = 0;
    uint32_t recover_until = 0;
    bool recover_fresh = false;
    // Recuo de quem só tem arma explosiva com o oponente perto demais (retreat_goal).
    CelPos_tag away{};
    uint32_t retreat_until = 0;
};

std::array<BotState, kMaxBots> states;

BotState& state(int slot) { return states[bot_index(slot)]; }
const BotSettings& settings(int slot) { return rules().bots[bot_index(slot)]; }
int level(int value) { return std::clamp(value, 0, 4); }
uint32_t frames(float seconds) { return uint32_t(seconds * FRAME_RATE + 0.5f); }

int weapon_class(int item) {
    return item > 0 && item < kWeaponSlots ? weapon_def(item)->klass : 0;
}

uint16_t animation_class(const Drone_tag* drone, int weapon) {
    if (weapon == 1) return 0xc;
    if (weapon < 0x12 || (weapon >= 0x3b && weapon <= 0x42)) return drone->klass == 0xc ? 8 : 4;
    if (weapon <= 0x15 || weapon >= 0x2e) return 6;
    if (weapon <= 0x1b) return 5;
    if (weapon == 0x1e || weapon == 0x24) return 0x13;
    return 9;
}

int shot_cost(const weapon_definition_tag& weapon) { return std::max(1, int(weapon.rounds_per_shot)); }

int ammo_room(const BotState& bot, const weapon_definition_tag& def) {
    return std::max(0, int(ammo_max(def.ammo_type)) - bot.reserve[def.ammo_type]);
}

void load_magazine(BotState& bot, int weapon) {
    const auto& def = *weapon_def(weapon);
    auto& reserve = bot.reserve[def.ammo_type];
    const int load = std::min(int(reserve), int(def.clip) - bot.magazine[weapon]);
    reserve -= load;
    bot.magazine[weapon] += load;
}

void switch_weapon(Drone_tag* drone, BotState& bot, int weapon) {
    auto* animation = anim_of(drone->obj);
    if (animation == nullptr) return;
    bot.weapon = weapon;
    animation->weapon = int8_t(weapon);
    drone->subclass = animation_class(drone, weapon);
    drone->clip = bot.magazine[weapon];
    drone->clip_size = uint16_t(weapon_def(weapon)->clip);
    drone->firing = 0;
    drone->burst = 0;
    drone->burst_over = 0;
    bot.ready_at = GameState.frame + frames(0.35f);
    drone->next_shot = bot.ready_at;
}

// A menor distância em que o bot dispara uma arma explosiva: o raio da explosão mais 1 m (antes 1,5 vezes o raio, 12 m
// no lança-granadas, mais que os 6 m a que o combate original se aproxima: o bot mirava e nunca atirava).
float safe_distance(const weapon_definition_tag& def) {
    return def.blast_radius > 0.0f ? def.blast_radius + 1.0f : 0.0f;
}

float weapon_value(const weapon_definition_tag& def, float distance) {
    if (distance > def.range || (def.blast_radius > 0.0f && distance < safe_distance(def))) return 0.0f;
    const float delay = float(uint16_t(def.fire_delay));
    const float power = std::min(def.damage * def.bullets, 150.0f);
    const float spread = 1.0f + std::max(0.0f, def.spread) * distance * 0.0015f;
    const float reach = std::clamp(def.range / (40.0f + 5.0f * distance), 0.65f, 1.45f);
    const float close_range = def.bullets > 1 && distance < 8.0f ? 2.0f : 1.0f;
    return power * reach * close_range / ((8.0f + delay) * spread);
}

bool fighting(const Drone_tag* drone, float distance) {
    return drone->opponent != nullptr && drone->opp_dist < distance && drone->seen_ticks > 0 && drone->lost_ticks < 15;
}

obj_tag* teammate(const Drone_tag* drone, int slot) {
    if (!round().team_game()) return nullptr;
    const Team team = round().teams[slot];
    const int carrier = rules().capture_the_flag() ? ctf::flag_carrier(opposing_team(team)) : kNoAgent;
    if (carrier != slot && carrier != kNoAgent) return live_agent(carrier);
    obj_tag* closest = nullptr;
    float distance = std::numeric_limits<float>::infinity();
    for (int other = 0; other < kAgentCount; ++other) {
        if (other == slot || round().teams[other] != team) continue;
        obj_tag* agent = live_agent(other);
        if (agent == nullptr) continue;
        const float candidate = Vec_SqDist3D(&agent->pos, &drone->obj->pos);
        if (candidate >= distance) continue;
        closest = agent;
        distance = candidate;
    }
    return closest;
}

float health(obj_tag* agent) {
    return agent->type == 3 ? bloke_of(agent)->health : static_cast<const Drone_tag*>(agent->data.get())->health;
}

bool visible_pickup(obj_tag* obj) {
    return obj->type == kPickupObjectType && (obj->life & 1) == 0 &&
           pickup_of(obj)->state == kPickupResting;
}

}  // namespace

RuntimeState runtime_state(int slot) {
    const BotState& bot = state(slot);
    return {bot.owned, bot.magazine, bot.reserve, bot.armour, bot.last_killer, bot.weapon, bot.ready_at,
            bot.stunned_until, bot.pickup, bot.rejected_pickup, bot.reconsider_at, bot.pickup_deadline,
            bot.ignore_until, bot.anchor_x, bot.anchor_z, bot.anchor_frame, bot.good.pos.x, bot.good.pos.y,
            bot.good.pos.z, bot.good_frame, bot.recover_until, bot.away.pos.x, bot.away.pos.z, bot.retreat_until};
}

void reset() { states = {}; }

void spawn(Drone_tag* drone, int slot) {
    BotState& bot = state(slot);
    const int killer = bot.last_killer;
    bot = {};
    bot.last_killer = killer;
    int weapon = weapon_class(Pickup_WeaponForSet(rules().weapon_set, 0));
    if (!can_use_weapon(weapon)) {
        for (int index = 1; index < kPickupSlotsPerSet && !can_use_weapon(weapon); ++index) {
            weapon = weapon_class(Pickup_WeaponForSet(rules().weapon_set, index));
        }
    }
    if (!can_use_weapon(weapon)) weapon = kFallbackPistol;
    const auto& def = *weapon_def(weapon);
    bot.owned[weapon] = true;
    bot.magazine[weapon] = def.clip;
    bot.reserve[def.ammo_type] = int16_t(std::min(int(def.clip), int(ammo_max(def.ammo_type))));
    switch_weapon(drone, bot, weapon);
    drone->stats[1] = uint8_t(level(settings(slot).aggression));
    bot.anchor_x = drone->obj->pos.x;
    bot.anchor_z = drone->obj->pos.z;
    bot.anchor_frame = GameState.frame;
}

void record_death(int slot, int killer) {
    if (bot_slot(slot) && killer != kNoAgent && round().opponents(slot, killer)) state(slot).last_killer = killer;
    // Quem morreu renasce em outro lugar: deixa de ser ignorado pelo watchdog.
    if (slot >= 0 && slot < kAgentCount) {
        for (auto& bot : states) bot.ignore_until[slot] = 0;
    }
}

obj_tag* choose_opponent(Drone_tag* drone, int slot) {
    if (round().assassination_game()) {
        const int role = slot == round().assassin ? round().target : round().assassin;
        if (role != slot) {
            if (obj_tag* opponent = live_agent(role)) return opponent;
        }
    }
    if (round().goldeneye_game()) {
        for (int half = 0; half < 2; ++half) {
            const int holder = goldeneye::carrier(half);
            if (round().opponents(slot, holder)) {
                if (obj_tag* carrier = live_agent(holder)) return carrier;
            }
        }
    }
    const auto personality = settings(slot).personality;
    const obj_tag* guard = personality == BotPersonality::Guardian ? teammate(drone, slot) : nullptr;
    const int disc_carrier = rules().espionage_game() ? espionage::carrier() : kNoAgent;
    if (round().opponents(slot, disc_carrier)) {
        if (obj_tag* carrier = live_agent(disc_carrier)) return carrier;
    }
    obj_tag* best = nullptr;
    bool best_ignored = true;
    float best_priority = -std::numeric_limits<float>::infinity();
    float best_cost = std::numeric_limits<float>::infinity();
    for (int other = 0; other < kAgentCount; ++other) {
        if (!round().opponents(slot, other)) continue;
        obj_tag* agent = live_agent(other);
        if (agent == nullptr) continue;
        // Quem o watchdog marcou como fora de alcance só é escolhido se não houver mais ninguém.
        const bool ignored = GameState.frame < state(slot).ignore_until[other];
        float cost = 4.0f + Vec_SqDist3D(&agent->pos, &drone->obj->pos);
        float priority = 0.0f;
        switch (personality) {
            case BotPersonality::Guardian:
                if (guard != nullptr) cost += 2.0f * Vec_SqDist3D(&agent->pos, &guard->pos);
                break;
            case BotPersonality::Judge:
                priority = float((round().hill_game() || round().uplink_game()) ? round().standing_score(other)
                                                                                 : round().score[other]);
                break;
            case BotPersonality::Vengeful:
                priority = other == state(slot).last_killer ? 1.0f : 0.0f;
                break;
            case BotPersonality::Assassin:
                priority = -health(agent);
                break;
            default: break;
        }
        if (agent == drone->opponent && drone->lost_ticks < 15) cost *= 0.8f;
        if (ignored && !best_ignored) continue;
        if (ignored == best_ignored &&
            (priority < best_priority || (priority == best_priority && cost >= best_cost))) continue;
        best = agent;
        best_ignored = ignored;
        best_priority = priority;
        best_cost = cost;
    }
    return best;
}

bool watchdog(Drone_tag* drone, int slot, bool steered) {
    BotState& bot = state(slot);
    const uint32_t now = GameState.frame;
    const _VECTOR& pos = drone->obj->pos;
    const AIRoute_tag& route = drone->route;
    if ((route.flags & kRouteValid) != 0 && route.status <= kRouteNearest && drone->obj->cel != nullptr &&
        (bot.good_frame == 0 || now - bot.good_frame >= frames(1.0f))) {
        std::copy_backward(bot.trail.begin(), bot.trail.end() - 1, bot.trail.end());
        NDrone2_FeetPos(drone->obj, &bot.trail[0].pos);
        bot.trail[0].cel = drone->obj->cel;
        bot.good_frame = now;
    }
    const float dx = pos.x - bot.anchor_x;
    const float dz = pos.z - bot.anchor_z;
    // Ver o oponente só conta se o bot atirou nos últimos 3 s: senão um bot que mira sem poder atirar ficava parado.
    const bool engaging = drone->opponent != nullptr && (drone->sight_flags & 4) != 0 &&
                          now - drone->last_shot < frames(3.0f);
    // Andar 1,5 m, atirar no oponente ou seguir um objetivo (que tem as suas próprias desistências) conta como progresso.
    if (steered || engaging || dx * dx + dz * dz > 2.25f || drone->opponent == nullptr) {
        bot.anchor_x = pos.x;
        bot.anchor_z = pos.z;
        bot.anchor_frame = now;
        return false;
    }
    if (now - bot.anchor_frame < frames(3.0f)) return false;
    // Parado sem ver o oponente: a rota até ele falhou (outro andar, atrás de uma parede, fora da rede) ou a máquina
    // de estados original ficou num estado de espera que, para ela, só termina quando o jogador anda (0x5f). Desiste
    // dele por 8 s, para que choose_opponent escolha outro, e recomeça o ataque com uma rota nova.
    const int target = agent_slot(drone->opponent);
    if (target >= 0 && target < kAgentCount) bot.ignore_until[target] = now + frames(8.0f);
    // Sem nó da rede perto do bot nenhuma rota sai dali, para oponente nenhum: primeiro volta para a rede, ao lugar
    // mais novo do trilho a mais de 1,5 m (na borda da rede a busca de nós falha a poucos centímetros de onde achava).
    if (route.status == kRouteNoStart && bot.good_frame != 0) {
        const CelPos_tag* back = nullptr;
        float farthest = -1.0f;
        for (const CelPos_tag& spot : bot.trail) {
            if (spot.cel == nullptr) continue;
            const float gx = spot.pos.x - pos.x;
            const float gz = spot.pos.z - pos.z;
            const float distance = gx * gx + gz * gz;
            if (distance > 2.25f) {
                back = &spot;
                break;
            }
            if (distance > farthest) {
                farthest = distance;
                back = &spot;
            }
        }
        if (back != nullptr) {
            bot.good = *back;
            bot.recover_until = now + frames(4.0f);
            bot.recover_fresh = true;
        }
    }
    bot.anchor_x = pos.x;
    bot.anchor_z = pos.z;
    bot.anchor_frame = now;
    drone->seen_ticks = 0;
    drone->sight_flags &= ~4u;
    NDrone2_SetOpponent(drone, choose_opponent(drone, slot));
    AINetwork_InvalidateRoute(&drone->route);
    drone->firing = 0;
    Drone_SM_SetState(&drone->sm, 0x56, 0);
    return true;
}

const CelPos_tag* recovery_goal(Drone_tag* drone, int slot) {
    BotState& bot = state(slot);
    if (GameState.frame >= bot.recover_until) return nullptr;
    if (bot.recover_fresh) {
        AINetwork_InvalidateRoute(&drone->route);
        bot.recover_fresh = false;
    }
    return &bot.good;
}

void end_recovery(int slot) {
    BotState& bot = state(slot);
    bot.recover_until = 0;
    bot.recover_fresh = false;
}

const CelPos_tag* retreat_goal(Drone_tag* drone, int slot) {
    BotState& bot = state(slot);
    const uint32_t now = GameState.frame;
    obj_tag* opponent = drone->opponent;
    if (opponent == nullptr || (drone->sight_flags & 4) == 0) {
        bot.retreat_until = 0;
        return nullptr;
    }
    // A distância segura da melhor arma carregada; nenhuma arma utilizável aqui com uma explosiva carregada.
    float safe = 0.0f;
    for (int weapon = 2; weapon < kWeaponSlots; ++weapon) {
        if (!bot.owned[weapon]) continue;
        const auto& def = *weapon_def(weapon);
        if (bot.magazine[weapon] + bot.reserve[def.ammo_type] < shot_cost(def)) continue;
        if (weapon_value(def, drone->opp_dist) > 0.0f) {
            bot.retreat_until = 0;
            return nullptr;
        }
        if (def.blast_radius > 0.0f && drone->opp_dist <= def.range) safe = std::max(safe, safe_distance(def));
    }
    if (safe == 0.0f || drone->opp_dist >= safe) {
        bot.retreat_until = 0;
        return nullptr;
    }
    if (now < bot.retreat_until) return &bot.away;
    // Um ponto 1,5 m além da distância segura, na direção oposta ao oponente (no plano), refeito a cada 1,5 s.
    const _VECTOR& pos = drone->obj->pos;
    float dx = pos.x - opponent->pos.x;
    float dz = pos.z - opponent->pos.z;
    float length = std::sqrt(dx * dx + dz * dz);
    if (length < 0.01f) {
        dx = -PS2Sinf(drone->obj->rot.y);
        dz = -PS2Sinf(drone->obj->rot.y + 1.5707964f);
        length = 1.0f;
    }
    const float step = safe + 1.5f - drone->opp_dist;
    NDrone2_FeetPos(drone->obj, &bot.away.pos);
    bot.away.pos.x += dx / length * step;
    bot.away.pos.z += dz / length * step;
    bot.away.cel = NDrone2_FindCel(&bot.away.pos);
    if (bot.away.cel == nullptr) bot.away.cel = drone->obj->cel;
    bot.retreat_until = now + frames(1.5f);
    AINetwork_InvalidateRoute(&drone->route);
    return &bot.away;
}

void end_retreat(int slot) {
    BotState& bot = state(slot);
    bot.retreat_until = 0;
}

obj_tag* objective(Drone_tag* drone, int slot) {
    const auto& config = settings(slot);
    const bool busy = fighting(drone, 7.0f + level(config.aggression));
    const bool berserker = config.personality == BotPersonality::Berserker;
    if (rules().assault_game()) return assault::bot_goal(slot, busy);
    if (rules().goldeneye_game()) return goldeneye::bot_goal(slot, busy);
    if (rules().espionage_game()) return espionage::bot_goal(slot, busy || berserker);
    if (rules().uplink_game()) {
        return busy || berserker ? nullptr : uplink::bot_goal(slot, config.personality == BotPersonality::Guardian);
    }
    if (rules().capture_the_flag() && ctf::flag_carrier(opposing_team(round().teams[slot])) == slot) {
        return ctf::bot_goal(slot, true);
    }
    if (config.personality == BotPersonality::Guardian && !busy) {
        obj_tag* ally = teammate(drone, slot);
        if (ally != nullptr && Vec_SqDist3D(&drone->obj->pos, &ally->pos) > 36.0f) return ally;
    }
    if (rules().capture_the_flag()) return ctf::bot_goal(slot, busy || berserker);
    if (rules().hill_game() && !berserker) return hill::bot_goal(busy);
    return nullptr;
}

bool wants_pickup(int slot, const PICKUPINFO& pickup) {
    const BotState& bot = state(slot);
    if (pickup.kind == kPickupArmour) return bot.armour < kMaxArmour;
    if (pickup.kind != kPickupWeapon && pickup.kind != kPickupAmmo) return false;
    const int weapon = weapon_class(pickup.item);
    if (!can_use_weapon(weapon) || pickup.count == 0) return false;
    const auto& def = *weapon_def(weapon);
    return (pickup.kind == kPickupWeapon && !bot.owned[weapon]) ||
           (bot.owned[weapon] && ammo_room(bot, def) > 0);
}

bool take_pickup(obj_tag* agent, const PICKUPINFO& pickup) {
    const int slot = agent_slot(agent);
    if (!bot_slot(slot) || finished() || !wants_pickup(slot, pickup)) return false;
    BotState& bot = state(slot);
    if (pickup.kind == kPickupArmour) {
        bot.armour = kMaxArmour;
        return true;
    }
    const int weapon = weapon_class(pickup.item);
    const auto& def = *weapon_def(weapon);
    int rounds = pickup.count;
    if (!bot.owned[weapon]) {
        bot.owned[weapon] = true;
        bot.magazine[weapon] = int16_t(std::min(rounds, int(def.clip)));
        rounds -= bot.magazine[weapon];
    }
    bot.reserve[def.ammo_type] += std::min(rounds, ammo_room(bot, def));
    return true;
}

void grant_set_weapon(int slot, int set) {
    if (!bot_slot(slot)) return;
    auto* agent = live_agent(slot);
    if (agent == nullptr) return;
    for (int index = 1; index < kPickupSlotsPerSet; ++index) {
        const int16_t item = Pickup_WeaponForSet(set, index);
        const int weapon = weapon_class(item);
        if (!can_use_weapon(weapon) || state(slot).owned[weapon]) continue;
        PICKUPINFO reward{};
        reward.kind = kPickupWeapon;
        reward.item = uint16_t(item);
        reward.count = 999;
        if (take_pickup(agent, reward)) return;
    }
}

void debug_remove_weapon(int slot, int weapon) {
    if (!bot_slot(slot) || weapon <= 1 || weapon >= kWeaponSlots) return;
    BotState& bot = state(slot);
    bot.owned[weapon] = false;
    bot.magazine[weapon] = 0;
    bot.reserve[weapon_def(weapon)->ammo_type] = 0;
}

obj_tag* pickup_goal(Drone_tag* drone, int slot, bool has_objective) {
    BotState& bot = state(slot);
    const auto personality = settings(slot).personality;
    const bool unarmed = bot.weapon == 1;
    if ((rules().capture_the_flag() && ctf::flag_carrier(opposing_team(round().teams[slot])) == slot) ||
        (rules().espionage_game() && espionage::carrier() == slot)) return nullptr;
    const bool greedy = personality == BotPersonality::Greedy;
    const bool collector = personality == BotPersonality::Collector;
    if (!unarmed && (personality == BotPersonality::Berserker || (has_objective && !collector && !greedy))) return nullptr;
    if (!unarmed && fighting(drone, greedy ? 3.0f : 9.0f)) return nullptr;
    const uint32_t now = GameState.frame;
    if (bot.pickup != nullptr && now >= bot.pickup_deadline) abandon_pickup(slot);
    if (bot.pickup != nullptr && visible_pickup(bot.pickup) && wants_pickup(slot, *pickup_of(bot.pickup))) return bot.pickup;
    bot.pickup = nullptr;
    if (now < bot.reconsider_at) return nullptr;
    bot.reconsider_at = now + frames(0.5f);
    // Sem munição nenhuma, qualquer arma ou munição do mapa serve: antes, a mais de 40 m o bot ficava parado.
    float cost = unarmed ? std::numeric_limits<float>::infinity() : (greedy ? 1600.0f : (collector ? 576.0f : 144.0f));
    for (obj_tag* item = control_first_object(); item != nullptr; item = item->next) {
        if (item == bot.rejected_pickup || !visible_pickup(item) || !wants_pickup(slot, *pickup_of(item))) continue;
        const auto& pickup = *pickup_of(item);
        if (!collector && !greedy && !unarmed) {
            if (pickup.kind == kPickupArmour) {
                if (bot.armour >= 25.0f) continue;
            } else {
                const int weapon = weapon_class(pickup.item);
                const auto& def = *weapon_def(weapon);
                if (bot.owned[weapon] && bot.reserve[def.ammo_type] >= def.clip) continue;
                if (!bot.owned[weapon] && weapon_value(def, 12.0f) < weapon_value(*weapon_def(bot.weapon), 12.0f)) continue;
            }
        }
        const float candidate = Vec_SqDist3D(&item->pos, &drone->obj->pos);
        if (candidate >= cost) continue;
        cost = candidate;
        bot.pickup = item;
    }
    bot.rejected_pickup = nullptr;
    bot.pickup_deadline = now + frames(5.0f);
    return bot.pickup;
}

void abandon_pickup(int slot) {
    BotState& bot = state(slot);
    bot.rejected_pickup = bot.pickup;
    bot.pickup = nullptr;
    bot.reconsider_at = GameState.frame + frames(2.0f);
}

void pickup_removed(obj_tag* pickup) {
    for (auto& bot : states) {
        if (bot.pickup == pickup) bot.pickup = nullptr;
        if (bot.rejected_pickup == pickup) bot.rejected_pickup = nullptr;
    }
}

float movement_speed(const Drone_tag* drone) {
    const int slot = agent_slot(drone->obj);
    if (!bot_slot(slot)) return 1.0f;
    return 0.6f + 0.2f * level(settings(slot).move_speed);
}

float accuracy(int slot, float distance, bool moving_target) {
    const float rating = 25.0f + 17.5f * level(settings(slot).accuracy);
    return std::clamp(rating + std::max(0.0f, 12.0f - distance) * 2.0f - (moving_target ? 12.0f : 0.0f),
                      5.0f, 98.0f);
}

uint32_t reaction_ticks(int slot) {
    return frames(0.17f * 100.0f / std::clamp(settings(slot).reaction, 25, 200));
}

void stun(obj_tag* agent) {
    const int slot = agent_slot(agent);
    if (!bot_slot(slot)) return;
    state(slot).stunned_until = GameState.frame + frames(1.5f * 100.0f / std::clamp(settings(slot).recovery, 25, 200));
}

bool stunned(const Drone_tag* drone) {
    const int slot = agent_slot(drone->obj);
    return bot_slot(slot) && GameState.frame < state(slot).stunned_until;
}

float absorb_damage(int slot, float damage) {
    BotState& bot = state(slot);
    const float absorbed = std::min(bot.armour, damage * 0.5f);
    bot.armour -= absorbed;
    return damage - absorbed;
}

bool prepare_weapon(Drone_tag* drone, int slot) {
    BotState& bot = state(slot);
    if (GameState.frame < bot.ready_at || stunned(drone)) return false;
    const float distance = drone->opponent != nullptr && drone->seen_ticks > 0 ? drone->opp_dist : 12.0f;
    int best = 1;
    float value = -1.0f;
    for (int weapon = 2; weapon < kWeaponSlots; ++weapon) {
        if (!bot.owned[weapon]) continue;
        const auto& def = *weapon_def(weapon);
        if (bot.magazine[weapon] + bot.reserve[def.ammo_type] < shot_cost(def)) continue;
        const float candidate = weapon_value(def, distance) * (weapon == bot.weapon ? 1.2f : 1.0f);
        if (candidate <= value) continue;
        best = weapon;
        value = candidate;
    }
    if (best != bot.weapon) switch_weapon(drone, bot, best);
    if (best == 1) {
        drone->clip = 0;
        return false;
    }
    const auto& def = *weapon_def(best);
    if (bot.magazine[best] < shot_cost(def)) {
        load_magazine(bot, best);
        bot.ready_at = GameState.frame + frames(1.0f);
    }
    drone->clip = bot.magazine[best];
    return GameState.frame >= bot.ready_at;
}

bool can_fire(const Drone_tag* drone, int slot) {
    const BotState& bot = state(slot);
    if (bot.weapon <= 1 || GameState.frame < bot.ready_at || stunned(drone) ||
        drone->opponent == nullptr || drone->seen_ticks < reaction_ticks(slot) || drone->seen_ticks == 0) return false;
    const auto& def = *weapon_def(bot.weapon);
    return bot.magazine[bot.weapon] >= shot_cost(def) && weapon_value(def, drone->opp_dist) > 0.0f;
}

void spend_round(Drone_tag* drone, int slot) {
    BotState& bot = state(slot);
    bot.magazine[bot.weapon] -= shot_cost(*weapon_def(bot.weapon));
    drone->clip = bot.magazine[bot.weapon];
}

}  // namespace nf::solo_arena::bots
