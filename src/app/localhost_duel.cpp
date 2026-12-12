#include "app/localhost_duel.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <utility>

#include "app/tcp_arena.h"
#include "engine/anim.h"
#include "engine/arena_assault.h"
#include "engine/arena_espionage.h"
#include "engine/arena_goldeneye.h"
#include "engine/arena_uplink.h"
#include "engine/arena_flags.h"
#include "engine/arena_hill.h"
#include "engine/bullet.h"
#include "engine/drone.h"
#include "engine/input.h"
#include "engine/mini_vehicle.h"
#include "engine/player.h"
#include "engine/player_weapon.h"
#include "engine/vecmath.h"
#include "engine/view.h"
#include "platform/keys.h"
#include "platform/psi_input.h"

namespace nf::solo_arena {
namespace {

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void face_each_other(int shooter, int target) {
    _VECTOR pos[] = {{-33.379f, 21.505f, -66.711f, 1.0f}, {-43.642f, 21.515f, -60.148f, 1.0f}};
    const int pair[] = {shooter, target};
    for (int i = 0; i < 2; ++i) {
        obj_tag* obj = live_agent(pair[i]);
        check(obj != nullptr, "Localhost duel: both combatants must be alive before the next exchange.");
        _VECTOR rot{0, std::atan2(pos[1 - i].x - pos[i].x, pos[1 - i].z - pos[i].z), 0, 0};
        Player_StandAtNewPosition(obj, &pos[i], &rot, 0);
        BLData* player = bloke_of(obj);
        player->pitch = player->pitch_target = -0.030f;
    }
}

void stand_at(int slot, _VECTOR position) {
    auto* player = live_agent(slot);
    check(player != nullptr, "Localhost objective: the test player is not alive.");
    _VECTOR rotation{};
    Player_StandAtNewPosition(player, &position, &rotation, 0);
}

void place_hill_player(int slot, float side) {
    const auto* marker = hill::marker();
    check(marker && marker->glist != nullptr, "Localhost hill: the map has no hill.");
    const auto& low = marker->glist->box_min;
    const auto& high = marker->glist->box_max;
    _VECTOR position = marker->pos;
    position.x += (low.x + high.x) * 0.5f + side * (high.x - low.x) * 0.2f;
    position.y += 1.5f;
    position.z += (low.z + high.z) * 0.5f;
    stand_at(slot, position);
}

void stage_hill_test(uint32_t step) {
    constexpr _VECTOR away{29.451f, 1.130f, 73.102f, 1.0f};
    switch (step) {
        case 150: case 360: place_hill_player(kDefaultHuman, -1.0f); break;
        case 210: place_hill_player(kTcpArenaGuest, 1.0f); break;
        case 300: stand_at(kDefaultHuman, away); break;
        case 535: stand_at(kTcpArenaGuest, away); break;
    }
}

void stand_near_marker(int slot, const obj_tag* marker) {
    check(marker != nullptr, "Localhost objective: the map is missing a marker.");
    _VECTOR position = marker->pos;
    position.y += 1.5f;
    stand_at(slot, position);
}

void stage_flag_test(uint32_t step) {
    switch (step) {
        case 150: case 510: stand_near_marker(kTcpArenaGuest, ctf::flag_object(Team::MI6)); break;
        case 350: stand_near_marker(kDefaultHuman, ctf::flag_object(Team::MI6)); break;
        case 520: stand_near_marker(kTcpArenaGuest, ctf::bot_goal(kTcpArenaGuest, false)); break;
    }
}

void verify_flag_test(const Round& match, uint32_t step) {
    switch (step) {
        case 155: case 515:
            check(ctf::flag_carrier(Team::MI6) == kTcpArenaGuest,
                  "Localhost Capture the Flag: Phoenix did not pick up the MI6 flag.");
            std::puts("localhost_flag_picked_up");
            break;
        case 325:
            check(match.deaths[kTcpArenaGuest] == 1 && ctf::flag_carrier(Team::MI6) == kNoAgent &&
                      ctf::flag_return_ticks(Team::MI6) > 0 && match.team_scores == std::array{0, 0},
                  "Localhost Capture the Flag: the carrier's death did not drop the flag without a team point.");
            std::puts("localhost_flag_dropped");
            break;
        case 355:
            check(ctf::flag_carrier(Team::MI6) == kNoAgent && ctf::flag_return_ticks(Team::MI6) == 0,
                  "Localhost Capture the Flag: MI6 did not return its dropped flag.");
            std::puts("localhost_flag_returned");
            break;
    }
}


void stage_uplink_test(uint32_t step) {
    switch (step) {
        case 130: stand_near_marker(kDefaultHuman, uplink::dish_object(0)); break;
        case 200: stand_at(kDefaultHuman, {29.451f, 1.130f, 73.102f, 1.0f}); break;
        case 230: stand_near_marker(kTcpArenaGuest, uplink::dish_object(0)); break;
        case 265: stand_near_marker(kTcpArenaGuest, uplink::dish_object(1)); break;
    }
}

void verify_uplink_test(uint32_t step) {
    if (step == 215) {
        check(uplink::owner(0) == Team::MI6 && round().uplink_ticks[kDefaultHuman] > 75.0f,
              "Localhost Uplink: the first dish stopped scoring after its owner left.");
    }
    if (step == 275) {
        check(uplink::owner(0) == Team::Phoenix && uplink::owner(1) == Team::Phoenix &&
                  uplink::owner(2) == Team::None,
              "Localhost Uplink: Phoenix did not steal the first dish and take a second.");
        std::puts("localhost_uplink_controlled");
    }
}

int weapon_count(int slot) {
    auto* agent = live_agent(slot);
    check(agent != nullptr, "Localhost Industrial Espionage: missing disc runner.");
    return int(std::ranges::count_if(bloke_of(agent)->weapons, [](const auto& weapon) { return weapon.have != 0; }));
}

void stage_espionage_test(uint32_t step) {
    switch (step) {
        case 150: case 510: case 580: stand_near_marker(kTcpArenaGuest, espionage::disc_object()); break;
        case 520: case 600: stand_near_marker(kTcpArenaGuest, espionage::terminal_object(Team::Phoenix)); break;
    }
}

void verify_espionage_test(uint32_t step, int weapons_before) {
    if (step == 325) {
        check(espionage::carrier() == kNoAgent && espionage::disc_return_ticks() > 0.0f,
              "Localhost Industrial Espionage: the carrier did not drop the disc on death.");
        std::puts("localhost_espionage_dropped");
    }
    if (step == 550) {
        check(round().captures[kTcpArenaGuest] == 1 && espionage::carrier() == kNoAgent &&
                  espionage::spawn_index() >= 0 && weapon_count(kTcpArenaGuest) == weapons_before + 1,
              "Localhost Industrial Espionage: delivery did not spawn a disc and unlock a weapon.");
        std::puts("localhost_espionage_rewarded");
    }
}

void stage_goldeneye_test(uint32_t step) {
    if (step == 150) stand_near_marker(kDefaultHuman, goldeneye::key_object(0));
    if (step == 200) stand_near_marker(kDefaultHuman, goldeneye::key_object(1));
}

void verify_goldeneye_test(uint32_t step) {
    if (step == 160) {
        check(goldeneye::carrier(0) == kDefaultHuman && goldeneye::strike_state().target == kNoAgent,
              "Localhost GoldenEye: the first key half did not register on its own.");
    }
    if (step == 205) {
        const auto strike = goldeneye::strike_state();
        check(goldeneye::carrier(0) == kDefaultHuman && goldeneye::carrier(1) == kDefaultHuman &&
                  strike.target == kTcpArenaGuest && strike.team == Team::MI6 && strike.ticks > 0.0f,
              "Localhost GoldenEye: the completed key did not call a strike on Phoenix.");
        std::puts("localhost_goldeneye_targeted");
    }
}

constexpr int kSatchel = 0x3b;
constexpr std::array<uint32_t, 2> kAssaultSetupSteps{150, 4550};

int assault_attacker() { return rules().defenders() == Team::MI6 ? kTcpArenaGuest : kDefaultHuman; }

void stage_assault_test(uint32_t step) {
    for (const uint32_t start : kAssaultSetupSteps) {
        if (step == start) {
            auto* target = assault::target();
            check(target != nullptr, "Localhost assault: the map has no dish.");
            _VECTOR position = target->pos;
            position.y += 2.0f;
            position.z -= 2.0f;
            check(build_PointOnFloor(target->cel, target, &position, 5.0f, nullptr),
                  "Localhost assault: the fixture could not find the floor next to the dish.");
            position.y += 1.6f;
            stand_at(assault_attacker(), position);
        }
        if (step >= start && step <= start + 165) {
            auto* attacker = live_agent(assault_attacker());
            if (attacker != nullptr) bloke_of(attacker)->pitch = bloke_of(attacker)->pitch_target = -0.55f;
        }
        if (step == start + 200) {
            constexpr _VECTOR away{29.451f, 1.130f, 73.102f, 1.0f};
            if (live_agent(assault_attacker()) != nullptr) stand_at(assault_attacker(), away);
        }
    }
}

bool active_satchel(int slot) {
    for (obj_tag* obj = control_first_object(); obj != nullptr; obj = obj->next) {
        if (obj->type == 5 && bullet_of(obj)->weapon->klass == kSatchel &&
            agent_slot(bullet_of(obj)->from) == slot) return true;
    }
    return false;
}

constexpr uint32_t kVehicleEnter = 150;
constexpr uint32_t kVehicleExit = 250;
constexpr uint32_t kVehicleRespawnCheck = 2070;
constexpr uint32_t kVehicleDuelOffset = 2100;

uint32_t movement_step(int order) { return 30 + 18 * uint32_t(order); }

bool shooting(uint32_t tick, uint32_t first) {
    return tick >= first && tick < first + 110 && (tick - first) % 22 < 2;
}

}  // namespace

LocalhostDuel::LocalhostDuel(uint32_t first_tick, int player_count, int bot_count)
    : first_tick_(first_tick), player_count_(player_count), bot_count_(bot_count),
      exchange_count_(bot_count || rules().hill_game() || rules().assault_game() ||
                      rules().uplink_game() || rules().goldeneye_game() ? 0 : player_count + 1) {
    if (exchange_count_ == 0) return;
    if (rules().capture_the_flag() || rules().espionage_game()) {
        exchange_count_ = 1;
        exchanges_[0] = {kDefaultHuman, kTcpArenaGuest, 180, 210};
        return;
    }
    if (rules().assassination_game()) {
        exchange_count_ = 2;
        const int shooter = round().target;
        const int opponent = round().assassin;
        exchanges_[0] = {shooter, opponent, 70, 100};
        exchanges_[1] = {shooter, opponent, 400, 430};
        return;
    }
    if (player_count_ == 2) {
        exchanges_[0] = {kDefaultHuman, kTcpArenaGuest, 70, 100};
        exchanges_[1] = {kTcpArenaGuest, kDefaultHuman, 400, 430};
        exchanges_[2] = {kDefaultHuman, kTcpArenaGuest, 725, 755};
        if (rules().mini_vehicles != MiniVehicles::Off) {
            for (int i = 0; i < exchange_count_; ++i) {
                exchanges_[i].setup_step += kVehicleDuelOffset;
                exchanges_[i].fire_step += kVehicleDuelOffset;
            }
        }
        return;
    }
    const int friendly = rules().team_game() ? 1 : 0;
    if (friendly) exchanges_[0] = {kDefaultHuman, kTcpArenaSlots[2], 125, 155};
    for (int i = 0; i < exchange_count_; ++i) {
        // Leave time for the last possible shot in the burst and a full respawn.
        const uint32_t setup = 125 + 320 * uint32_t(i + friendly);
        exchanges_[i + friendly] = {kTcpArenaSlots[i % player_count_], kTcpArenaSlots[(i + 1) % player_count_], setup, setup + 30};
    }
    exchange_count_ += friendly;
}

void LocalhostDuel::before_tick(uint32_t tick) {
    if (bot_count_) return;
    const uint32_t step = tick - first_tick_;
    if (step == 0) face_each_other(kDefaultHuman, kTcpArenaGuest);
    if (rules().mini_vehicles != MiniVehicles::Off && step == kVehicleEnter - 25) {
        for (obj_tag* obj = control_first_object(); obj != nullptr; obj = obj->next) {
            if (Car_IsMiniVehicle(obj)) { tested_vehicle_ = obj; break; }
        }
        check(tested_vehicle_ != nullptr, "Localhost vehicle: the arena has no vehicle placement.");
        const auto state = Car_GetMatchState(tested_vehicle_);
        vehicle_start_ = tested_vehicle_->pos;
        vehicle_start_yaw_ = state.aim_yaw;
        _VECTOR approach = vehicle_start_;
        approach.x -= 0.8f;
        approach.y += state.helicopter ? 0.0f : 0.4f;
        auto* driver = live_agent(kTcpArenaGuest);
        check(driver != nullptr, "Localhost vehicle: the driver is missing.");
        vehicle_weapon_ = anim_of(driver)->weapon;
        stand_at(kTcpArenaGuest, approach);
    }
    if (rules().hill_game()) stage_hill_test(step);
    if (rules().capture_the_flag()) stage_flag_test(step);
    if (rules().assault_game()) stage_assault_test(step);
    if (rules().uplink_game()) stage_uplink_test(step);
    if (rules().espionage_game()) {
        if (step == 519) espionage_weapons_before_ = weapon_count(kTcpArenaGuest);
        stage_espionage_test(step);
    }
    if (rules().goldeneye_game()) stage_goldeneye_test(step);
    for (int i = 0; i < exchange_count_; ++i) {
        const auto& exchange = exchanges_[i];
        if (step == exchange.setup_step) {
            face_each_other(exchange.shooter, exchange.target);
            if (round().team_game() && i == 0 && player_count_ == 4) {
                auto* shooter = live_agent(exchange.shooter);
                friendly_clip_ = bloke_of(shooter)->weapons[anim_of(shooter)->weapon].rounds;
            }
            // Keep the other two players clear of the firing lane between exchanges.
            _VECTOR waiting[] = {{29.451f, 1.130f, 73.102f, 1.0f}, {36.471f, 1.427f, 85.887f, 1.0f}};
            _VECTOR rotation{};
            int position = 0;
            for (int j = 0; j < player_count_; ++j) {
                const int slot = kTcpArenaSlots[j];
                if (slot == exchange.shooter || slot == exchange.target) continue;
                if (auto* obj = live_agent(slot)) Player_StandAtNewPosition(obj, &waiting[position++], &rotation, 0);
            }
        }
        if (step < exchange.fire_step || step >= exchange.fire_step + 110) continue;
        if (player_count_ <= 2 && !rules().capture_the_flag() && !rules().espionage_game() &&
            !rules().assassination_game() && !rules().top_agent()) continue;
        auto* shooter = live_agent(exchange.shooter);
        auto* target = live_agent(exchange.target);
        if (!shooter || !target) continue;
        // Aim inside the body hit volume even when the selected characters stand at different heights.
        _VECTOR eye{};
        Player_GetHeadPos(&eye, shooter, nullptr);
        const float range = std::sqrt(Vec_SqDist2D(&eye, &target->pos));
        auto* player = bloke_of(shooter);
        player->pitch = player->pitch_target = std::atan2(target->pos.y - eye.y, range) / 1.5707964f;
    }
}

void LocalhostDuel::set_local_keys(uint32_t tick, int slot, bool test_look) const {
    const uint32_t step = tick - first_tick_;
    auto& km = g_psi_keyboard_mouse;
    km.active = true;
    std::memset(km.down, 0, sizeof(km.down));
    for (int i = 0; i < player_count_; ++i) {
        const auto movement = movement_step(i);
        if (kTcpArenaSlots[i] != slot) continue;
        km.down['W'] = movement <= step && step < movement + 16;
        if (bot_count_) km.down[nf::key::LButton] = shooting(step, movement + 25);
    }
    for (int i = 0; i < exchange_count_; ++i) {
        const auto& exchange = exchanges_[i];
        if (exchange.shooter == slot && shooting(step, exchange.fire_step)) km.down[nf::key::LButton] = true;
    }
    if (rules().mini_vehicles != MiniVehicles::Off && slot == kTcpArenaGuest && step < kVehicleExit + 1) {
        km.down['E'] = step == kVehicleEnter || step == kVehicleExit;
        if (step >= 160) {
            km.down['W'] = step < 224;
            km.down[nf::key::Space] = rules().mini_vehicles == MiniVehicles::Helicopters && step < 190;
            km.down[nf::key::LButton] = step >= 201 && step < 225;
            km.down['X'] = step == 230;
            if (step == 224) km.look_dx -= 32.0f;
        }
    }
    if (rules().assault_game() && slot == assault_attacker()) {
        for (const uint32_t start : kAssaultSetupSteps) {
            if (step == start + 5) Input_QueueWeapon(slot, kSatchel);
            if (step == start + 80 || step == start + 150) km.down[nf::key::LButton] = true;
        }
    }
    if (test_look) {
        km.down[nf::key::RButton] = step >= 22 && step < 32;
        if (tick == look_tick() || step == 30 || step == 33) {
            km.look_dx += step == 30 ? -42.0f : 64.0f;
            km.look_dy -= 16.0f;
        }
    }
}

bool LocalhostDuel::after_tick(uint32_t tick) {
    const auto& match = round();
    const uint32_t step = tick - first_tick_;
    const auto bits = [](float value) { return std::bit_cast<uint32_t>(value); };
    std::printf("localhost_tick %u rng=%08x,%08x", tick, SEED_X, SEED_Y);
    for (int i = 0; i < player_count_; ++i) {
        const int slot = kTcpArenaSlots[i];
        obj_tag* obj = live_agent(slot);
        saw_death_[i] |= obj == nullptr && match.deaths[slot] > 0;
        saw_respawn_[i] |= saw_death_[i] && obj != nullptr;
        std::printf(" slot=%d score=%d deaths=%d respawn=%08x spawn=%d", slot, match.score[slot],
                    match.deaths[slot], bits(match.respawn[slot]), match.spawn_index[slot]);
        if (obj != nullptr) {
            if (match.team_game()) {
                check(spawn_group(match.spawn_index[slot]) == int(match.teams[slot]),
                      "Localhost Team Arena: a player spawned outside their team spawn group.");
            }
            const auto* player = bloke_of(obj);
            const int weapon = anim_of(obj)->weapon;
            std::printf(" pos=%08x,%08x,%08x aim=%08x,%08x hp=%08x weapon=%d clip=%d",
                        bits(obj->pos.x), bits(obj->pos.y), bits(obj->pos.z), bits(obj->rot.y),
                        bits(player->pitch), bits(player->health), weapon,
                        unsigned(weapon) < kWeaponSlots ? int(player->weapons[weapon].rounds) : 0);
            if (step + 1 == movement_step(i)) movement_start_[i] = obj->pos;
        }
        if (!bot_count_ && step == movement_step(i) + 17) {
            check(obj != nullptr && Vec_SqDist2D(&movement_start_[i], &obj->pos) > 0.05f,
                  "Localhost duel: player did not move.");
        }
    }
    for (int i = 0; i < bot_count_; ++i) {
        const int slot = bot_participant(i);
        auto& observed = observed_bots_[i];
        const auto* obj = live_agent(slot);
        observed.died |= obj == nullptr && match.deaths[slot] > 0;
        std::printf(" bot=%d score=%d deaths=%d respawn=%08x spawn=%d", slot, match.score[slot],
                    match.deaths[slot], bits(match.respawn[slot]), match.spawn_index[slot]);
        if (obj == nullptr) continue;
        const auto* drone = static_cast<const Drone_tag*>(obj->data);
        if (!observed.spawned) {
            check(drone->skin == rules().roster[slot].skin, "Localhost Arena: a bot did not load its assigned skin.");
            observed.spawned = true;
            observed.start = obj->pos;
        }
        observed.moved |= Vec_SqDist2D(&observed.start, &obj->pos) > 0.05f;
        observed.fired |= drone->last_shot == tick;
        observed.respawned |= observed.died;
        std::printf(" pos=%08x,%08x,%08x hp=%08x skin=%08x clip=%u last_shot=%u",
                    bits(obj->pos.x), bits(obj->pos.y), bits(obj->pos.z), bits(drone->health),
                    drone->skin, unsigned(drone->clip), drone->last_shot);
    }
    if (match.capture_the_flag()) {
        std::printf(" flags=%d,%d return=%08x,%08x", ctf::flag_carrier(Team::MI6), ctf::flag_carrier(Team::Phoenix),
                    bits(ctf::flag_return_ticks(Team::MI6)), bits(ctf::flag_return_ticks(Team::Phoenix)));
    }
    if (match.hill_game()) {
        std::printf(" hill=%d,%d progress=%08x,%08x", match.hill_points[kDefaultHuman], match.hill_points[kTcpArenaGuest],
                    bits(match.hill_ticks[kDefaultHuman]), bits(match.hill_ticks[kTcpArenaGuest]));
    }
    if (tested_vehicle_ != nullptr) {
        const auto car = Car_GetMatchState(tested_vehicle_);
        const auto& pos = tested_vehicle_->pos;
        std::printf(" vehicle=%d,%d pos=%08x,%08x,%08x yaw=%08x heat=%08x rockets=%d respawn=%08x",
                    car.helicopter, car.driver, bits(pos.x), bits(pos.y), bits(pos.z), bits(car.aim_yaw),
                    bits(car.heat), car.rockets, bits(car.respawn));
    }
    const bool satchel = match.assault_game() && active_satchel(assault_attacker());
    if (match.assault_game()) {
        const auto target = assault::target_state();
        std::printf(" assault=%d dish=%08x clock=%08x break=%08x satchel=%d",
                    match.assault_round, bits(target.health), bits(match.remaining_ticks()), bits(match.assault_break_ticks()), satchel);
    }
    if (match.uplink_game()) {
        std::printf(" dishes=%d,%d,%d income=%08x,%08x", int(uplink::owner(0)), int(uplink::owner(1)), int(uplink::owner(2)),
                    bits(match.uplink_team_ticks[int(Team::MI6)]), bits(match.uplink_team_ticks[int(Team::Phoenix)]));
    }
    if (match.espionage_game()) {
        std::printf(" disc=%d spawn=%d return=%08x", espionage::carrier(), espionage::spawn_index(),
                    bits(espionage::disc_return_ticks()));
    }
    if (match.goldeneye_game()) {
        const auto strike = goldeneye::strike_state();
        std::printf(" halves=%d,%d strike=%d,%d,%08x", goldeneye::carrier(0), goldeneye::carrier(1),
                    strike.target, int(strike.team), bits(strike.ticks));
    }
    if (match.assassination_game()) {
        std::printf(" roles=%d,%d points=%d,%d", match.assassin, match.target,
                    match.role_points[kDefaultHuman], match.role_points[kTcpArenaGuest]);
    }
    if (match.top_agent()) {
        std::printf(" lives=%d,%d", match.lives_left(kDefaultHuman), match.lives_left(kTcpArenaGuest));
    }
    if (match.team_game()) {
        std::printf(" teams=%d,%d team_winner=%d", match.team_scores[int(Team::MI6)],
                    match.team_scores[int(Team::Phoenix)], int(match.winning_team()));
    }
    std::printf(" finished=%d winner=%d\n", match.finished(), match.winner());
    if (match.scenario == kTeamArenaScenario && !bot_count_ && player_count_ == 4 &&
        step == exchanges_[0].fire_step + 110) {
        const auto& friendly = exchanges_[0];
        auto* shooter = live_agent(friendly.shooter);
        auto* teammate = live_agent(friendly.target);
        check(shooter && teammate && bloke_of(shooter)->weapons[anim_of(shooter)->weapon].rounds < friendly_clip_ &&
                  bloke_of(teammate)->health == rules().roster[friendly.target].health &&
                  match.team_scores == std::array{0, 0},
              "Localhost Team Arena: friendly fire was not blocked.");
        std::printf("localhost_friendly_fire blocked\n");
    }
    if (tested_vehicle_ != nullptr) {
        const auto car = Car_GetMatchState(tested_vehicle_);
        if (step == kVehicleEnter + 4) {
            check(car.driver == kTcpArenaGuest, "Localhost vehicle: the guest did not take control.");
        } else if (step == kVehicleExit - 5) {
            const auto& pos = tested_vehicle_->pos;
            check(car.driver == kTcpArenaGuest && Vec_SqDist2D(&vehicle_start_, &pos) > 0.05f &&
                      (!car.helicopter || pos.y > vehicle_start_.y + 0.4f) && car.aim_yaw != vehicle_start_yaw_ &&
                      car.heat > 0.0f && car.rockets == (car.helicopter ? 3 : 9),
                  "Localhost vehicle: motion, mouse aim, gunfire, or rocket launch did not register.");
            std::puts("localhost_vehicle_operated");
        } else if (step == 325) {
            auto* player = live_agent(kTcpArenaGuest);
            check(player && !bloke_of(player)->ride && anim_of(player)->weapon == vehicle_weapon_ && car.respawn > 0.0f,
                  "Localhost vehicle: exiting did not restore the player's weapon.");
            std::puts("localhost_vehicle_exited");
        } else if (step == kVehicleRespawnCheck) {
            const auto& pos = tested_vehicle_->pos;
            check(car.driver == kNoAgent && Vec_SqDist3D(&vehicle_start_, &pos) == 0.0f && car.respawn == 0.0f &&
                      car.heat == 0.0f && car.rockets == (car.helicopter ? 4 : 10),
                  "Localhost vehicle: it did not respawn at home with fresh ammunition.");
            std::puts("localhost_vehicle_respawned");
        }
    }
    uint32_t limit = kTcpArenaBotTestMinutes * 60 * 60 + 120;
    if (exchange_count_ != 0) limit = exchanges_[exchange_count_ - 1].fire_step + 120;
    if (match.hill_game() && !bot_count_) {
        limit = 950;
        if (step == 320) {
            const auto* player = live_agent(kDefaultHuman);
            check(player && !hill::contains(player->sphere) && match.hill_ticks[kDefaultHuman] > 0 &&
                      match.hill_ticks[kDefaultHuman] < kHillPointTicks && match.hill_ticks[kTcpArenaGuest] > 0,
                  "Localhost hill: expected partial progress after leaving the zone.");
        }
        if (step == 520) {
            check(match.hill_points[kDefaultHuman] == 1 && match.hill_points[kTcpArenaGuest] == 1 && !match.finished(),
                  "Localhost hill: both opponents should score while contesting the hill.");
            std::printf("localhost_hill_contested points=1,1\n");
        }
    }
    if (match.capture_the_flag() && !bot_count_) {
        limit = 650;
        verify_flag_test(match, step);
    }
    if (match.assault_game()) {
        limit = 5500;
        saw_satchel_ |= satchel;
        const auto attackers = opposing_team(match.defenders());
        if (match.team_scores[int(attackers)] > assault_scores_[int(attackers)]) {
            check(saw_satchel_ && assault::target_percent() == 0 && match.captures[assault_attacker()] > 0,
                  "Localhost assault: expected a human satchel detonation to win the round.");
            std::printf("localhost_assault_detonated round=%d\n", match.assault_round);
        }
        if (match.team_scores[int(match.defenders())] > assault_scores_[int(match.defenders())]) {
            check(match.remaining_ticks() == 0 && assault::target_percent() == 100,
                  "Localhost assault: the defenders did not win on time with the dish intact.");
            std::printf("localhost_assault_defended round=%d\n", match.assault_round);
        }
        assault_scores_ = match.team_scores;
        if (match.assault_round != assault_round_) {
            auto* attacker = live_agent(assault_attacker());
            const int defender = assault_attacker() == kDefaultHuman ? kTcpArenaGuest : kDefaultHuman;
            auto* defender_body = live_agent(defender);
            check(attacker && defender_body, "Localhost assault: both players must respawn at the start of a round.");
            const auto* attacking_player = bloke_of(attacker);
            const auto* defending_player = bloke_of(defender_body);
            const auto& charge = attacking_player->weapons[kSatchel];
            const int ammo = attacking_player->ammo[weapon_def(kSatchel)->ammo_type];
            check(assault::target_percent() == 100 && !satchel && match.remaining_ticks() == 60 * 60 &&
                      attacking_player->health == rules().roster[assault_attacker()].health &&
                      defending_player->health == rules().roster[defender].health &&
                      charge.have && charge.rounds + ammo == 2 && !defending_player->weapons[kSatchel].have,
                  "Localhost assault: the target, clock, players, and loadouts did not reset for the new round.");
            assault_round_ = match.assault_round;
            saw_satchel_ = false;
            std::printf("localhost_assault_reset round=%d\n", assault_round_);
        }
        if (step == 760) check(match.assault_round == 2, "Localhost assault: the first attack did not win.");
    }
    if (!bot_count_) {
        if (match.uplink_game()) { limit = 750; verify_uplink_test(step); }
        if (match.espionage_game()) { limit = 750; verify_espionage_test(step, espionage_weapons_before_); }
        if (match.goldeneye_game()) { limit = 500; verify_goldeneye_test(step); }
    }
    if (!bot_count_ && step == 320) {
        if (match.assassination_game()) {
            const auto& first = exchanges_[0];
            check(match.assassin == first.shooter && match.target == first.target &&
                      match.role_points[first.shooter] == 3 && live_agent(first.target),
                  "Localhost Assassination: the target did not become the assassin after the first kill.");
            std::puts("localhost_assassination_promoted");
        } else if (match.top_agent()) {
            check(match.lives_left(kDefaultHuman) == 2 && match.lives_left(kTcpArenaGuest) == 1 && saw_respawn_[1],
                  "Localhost Top Agent: the guest did not respawn with one life remaining.");
            std::puts("localhost_top_agent_remaining_life");
        }
    }
    check(step < limit, "Localhost Arena: the test match did not finish.");
    if (!match.finished()) return false;
    if (bot_count_) {
        int spawned = 0, moved = 0, fired = 0, respawned = 0, kills = 0;
        for (int i = 0; i < bot_count_; ++i) {
            const auto& bot = observed_bots_[i];
            spawned += bot.spawned;
            moved += bot.moved;
            fired += bot.fired;
            respawned += bot.respawned;
            kills += match.score[bot_participant(i)];
        }
        check(spawned == bot_count_ && moved > 0 && fired > 0 && kills > 0,
              "Localhost Arena: bots did not spawn, move, fire, and score.");
        std::printf("localhost_bots tick=%u spawned=%d moved=%d fired=%d respawned=%d kills=%d\n",
                    tick, spawned, moved, fired, respawned, kills);
    } else if (match.assassination_game()) {
        const int winner = exchanges_[0].shooter;
        check(match.winner() == winner && match.role_points[winner] == 8 && match.score[winner] == 2,
              "Localhost Assassination: three points for promotion and five for the target should win.");
    } else if (match.uplink_game()) {
        check(match.winning_team() == Team::Phoenix && match.team_scores[int(Team::Phoenix)] == 2 &&
                  match.team_scores[int(Team::MI6)] == 0 && match.score[kTcpArenaGuest] == 0,
              "Localhost Uplink: unexpected result from the two controlled dishes.");
    } else if (match.espionage_game()) {
        check(match.winning_team() == Team::Phoenix && match.captures[kTcpArenaGuest] == 2 &&
                  saw_respawn_[1] && match.team_scores[int(Team::MI6)] == 0,
              "Localhost Industrial Espionage: the two disc deliveries did not win the match.");
    } else if (match.goldeneye_game()) {
        check(match.winning_team() == Team::MI6 && match.captures[kDefaultHuman] == 1 &&
                  match.deaths[kTcpArenaGuest] == 1 && goldeneye::key_object(0) && goldeneye::key_object(1) &&
                  goldeneye::carrier(0) == kNoAgent && goldeneye::carrier(1) == kNoAgent,
              "Localhost GoldenEye: the strike did not score and reset both keys.");
    } else if (match.assault_game()) {
        const auto attackers = opposing_team(match.defenders());
        check(match.winning_team() == attackers && match.team_scores[int(attackers)] == 2 &&
                  match.team_scores[int(match.defenders())] == 1 && match.captures[assault_attacker()] == 2,
              "Localhost assault: unexpected final round score or demolition credit.");
    } else if (match.capture_the_flag()) {
        check(match.winning_team() == Team::Phoenix && match.team_scores[int(Team::Phoenix)] == 1 &&
                  match.team_scores[int(Team::MI6)] == 0 && match.captures[kTcpArenaGuest] == 1 &&
                  saw_respawn_[1] && ctf::flag_carrier(Team::MI6) == kNoAgent,
              "Localhost Capture the Flag: the respawned player did not win by capturing the flag.");
    } else if (match.hill_game()) {
        const bool winner = match.team_game() ? match.winning_team() == Team::MI6 : match.winner() == kDefaultHuman;
        check(winner && match.hill_points[kDefaultHuman] == 2 && match.hill_points[kTcpArenaGuest] == 1 &&
                  match.score[kDefaultHuman] == 0 && match.score[kTcpArenaGuest] == 0,
              "Localhost hill: unexpected winner or objective score.");
    } else {
        if (match.team_game()) {
            check(match.winning_team() == Team::MI6 && match.team_scores[int(Team::MI6)] == match.score_limit &&
                      match.team_scores[int(Team::Phoenix)] == match.score_limit - 1,
                  "Localhost Team Arena: unexpected winning team or score.");
        } else {
            check(match.winner() == kDefaultHuman, "Localhost duel: unexpected winner.");
        }
        if (match.top_agent()) {
            check(match.result().reason == FinishReason::LastStanding && match.eliminated(kTcpArenaGuest) &&
                      match.respawn[kTcpArenaGuest] == 0.0f && match.lives_left(kDefaultHuman) == 1,
                  "Localhost Top Agent: the last life should end the match without a respawn.");
        }
        for (int i = 0; i < player_count_; ++i) {
            const int slot = kTcpArenaSlots[i];
            check(saw_respawn_[i], "Localhost duel: every player must die and respawn.");
            check(match.score[slot] == (i == 0 ? 2 : 1) && match.deaths[slot] == (i == 1 ? 2 : 1),
                  "Localhost duel: unexpected final score or deaths.");
        }
    }
    const auto print_scores = [&](const auto& values) {
        for (int i = 0; i < player_count_; ++i) std::printf("%s%d", i ? "," : "", values[kTcpArenaSlots[i]]);
        for (int i = 0; i < bot_count_; ++i) std::printf(",%d", values[bot_participant(i)]);
    };
    std::printf("localhost_result tick=%u winner=%d score=", tick, match.winner());
    print_scores(match.score);
    std::printf(" deaths=");
    print_scores(match.deaths);
    if (match.assassination_game()) {
        std::printf(" points=");
        print_scores(match.role_points);
    }
    if (match.top_agent()) {
        std::printf(" lives=%d,%d", match.lives_left(kDefaultHuman), match.lives_left(kTcpArenaGuest));
    }
    if (match.capture_the_flag() || match.assault_game() || match.espionage_game() || match.goldeneye_game()) {
        std::printf(" captures=");
        print_scores(match.captures);
    }
    if (match.hill_game()) {
        std::printf(" hill=%d,%d", match.hill_points[kDefaultHuman], match.hill_points[kTcpArenaGuest]);
    }
    if (match.team_game()) {
        std::printf(" teams=%d,%d team_winner=%d", match.team_scores[int(Team::MI6)],
                    match.team_scores[int(Team::Phoenix)], int(match.winning_team()));
    }
    std::putchar('\n');
    return true;
}

}  // namespace nf::solo_arena
