#pragma once

#include <cstdint>
#include <span>

struct CelPos_tag;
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
    std::span<const uint32_t> ignore_until;
    float anchor_x, anchor_z;
    uint32_t anchor_frame;
    float good_x, good_y, good_z;
    uint32_t good_frame;
    uint32_t recover_until;
    float away_x, away_z;
    uint32_t retreat_until;
};

RuntimeState runtime_state(int slot);
bool can_use_weapon(int weapon);
void reset();
void spawn(Drone_tag* drone, int slot);
void record_death(int slot, int killer);
obj_tag* choose_opponent(Drone_tag* drone, int slot);
// Por tick, antes da máquina de estados: um bot que não anda nem vê o oponente há 3 s desiste dele por um tempo
// e recomeça o ataque (verdadeiro quando trocou o estado). `steered`: o tick foi guiado por um objetivo.
bool watchdog(Drone_tag* drone, int slot, bool steered);
// Fora da rede de navegação (nenhum nó perto, kRouteNoStart), o bot volta em linha reta ao último lugar de onde uma
// rota pela rede saiu: o destino enquanto dura a volta (4 s), senão nulo. end_recovery encerra a volta.
const CelPos_tag* recovery_goal(Drone_tag* drone, int slot);
void end_recovery(int slot);
// Só com armas explosivas e o oponente à vista mais perto que a distância segura, o bot recua para longe dele até
// poder atirar (o combate original se aproxima a 6 m e fica mirando): o destino do recuo, senão nulo.
const CelPos_tag* retreat_goal(Drone_tag* drone, int slot);
void end_retreat(int slot);
obj_tag* objective(Drone_tag* drone, int slot);
obj_tag* pickup_goal(Drone_tag* drone, int slot, bool has_objective);
void abandon_pickup(int slot);
void pickup_removed(obj_tag* pickup);
bool wants_pickup(int slot, const PICKUPINFO& pickup);
bool take_pickup(obj_tag* agent, const PICKUPINFO& pickup);
void grant_set_weapon(int slot, int set);
// Só para as provas de nf_loader_check: tira a arma e a munição dela do bot.
void debug_remove_weapon(int slot, int weapon);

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
