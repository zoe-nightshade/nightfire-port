#pragma once
// Named reads of MPSettings, the multiplayer match settings (476 bytes; resetmap.h).
//
// Only the offsets whose meaning is clear from the ported code have a name. The others stay as numbers at the
// place that reads them.

#include <cstdint>
#include <cstring>

#include "engine/resetmap.h"

// Offsets in MPSettings, all 32-bit words.
constexpr uint32_t kMpMultiplayer = 0x180;       // copied from GameState.multiplayer by ResetMap_GameInit
constexpr uint32_t kMpTeams = 0x18c;             // team game
constexpr uint32_t kMpFriendlyFire = 0x198;      // team mates can hurt each other
constexpr uint32_t kMpScenario = 0x1a4;          // the game mode (same values as solo_arena's rules().scenario)
constexpr uint32_t kMpPlayers = 0x1ac;           // number of human players
constexpr uint32_t kMpWeaponSet = 0x1b4;         // weapon set of the pickups (10 = random)
constexpr uint32_t kMpFixedGuns = 0x1b8;         // gun emplacements are created
constexpr uint32_t kMpProfessional = 0x1bc;      // damage x3
constexpr uint32_t kMpLocationDamage = 0x1c8;    // damage depends on the body part hit
constexpr uint32_t kMpExplosiveScenery = 0x1d4;  // destructible objects (type 0x21) are created

// Nothing in the port writes this word yet, and its exact meaning is not established. When it is on, the original
// takes the multiplayer path in the drones (which are then bots), teams, pickups, doors and object removal.
constexpr uint32_t kMpUnknown184 = 0x184;

inline uint32_t mp_u32(uint32_t offset) {
    uint32_t v;
    std::memcpy(&v, MPSettings + offset, 4);
    return v;
}

inline bool multiplayer() { return mp_u32(kMpMultiplayer) != 0; }

// kMpUnknown184 as the AI code reads it: the drones are multiplayer bots.
inline bool bots_on() { return mp_u32(kMpUnknown184) != 0; }
