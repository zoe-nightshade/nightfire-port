// The engine and its platform layer keep their state in globals, as the original executable did, so a test used to see
// whatever the previous one left: pointers into a heap that no longer exists, half-filled lists, held keys. Each module
// has a *_debug_power_on() that puts its globals back to their value at process start; this file calls all of them and
// restores the public globals that none of them covers.
//
// Nothing here prepares a level (no Mem_Init, no lists): a fixture has to create what its test uses. A module that gains
// global state should reset it in its own power_on, or have it listed here; `nf_tests --shuffle` finds what was missed.

#include "test_reset.h"

#include <cstdint>
#include <cstring>
#include <type_traits>
#include <vector>

#include "engine/ainetwork.h"
#include "engine/anim.h"
#include "engine/break.h"
#include "engine/bullet.h"
#include "engine/collide.h"
#include "engine/copter.h"
#include "engine/door.h"
#include "engine/drone.h"
#include "engine/drone_stubs.h"
#include "engine/effect.h"
#include "engine/emitter.h"
#include "engine/explode.h"
#include "engine/font.h"
#include "engine/game.h"
#include "engine/gameflow.h"
#include "engine/gamestate.h"
#include "engine/gunimp.h"
#include "engine/hashtable.h"
#include "engine/hazard.h"
#include "engine/hud.h"
#include "engine/input.h"
#include "engine/lights.h"
#include "engine/loader.h"
#include "engine/loadsave.h"
#include "engine/memory.h"
#include "engine/menu.h"
#include "engine/menu_cheats.h"
#include "engine/menu_dossier.h"
#include "engine/menu_frontend.h"
#include "engine/menu_modern.h"
#include "engine/menu_mouse.h"
#include "engine/menu_pc_options.h"
#include "engine/menu_tweaks.h"
#include "engine/mission.h"
#include "engine/modules.h"
#include "engine/npc.h"
#include "engine/object.h"
#include "engine/objects.h"
#include "engine/parsemap.h"
#include "engine/pc_text.h"
#include "engine/pickup.h"
#include "engine/player.h"
#include "engine/player_ads.h"
#include "engine/player_stats.h"
#include "engine/player_traverse.h"
#include "engine/player_weapon.h"
#include "engine/resetmap.h"
#include "engine/rigid_body.h"
#include "engine/scenery.h"
#include "engine/script.h"
#include "engine/searchlight.h"
#include "engine/sensor.h"
#include "engine/simple_script.h"
#include "engine/solo_arena.h"
#include "engine/arena_modifiers.h"
#include "data/plugin_modifier.h"
#include "engine/sound.h"
#include "engine/space_station.h"
#include "engine/sprite.h"
#include "engine/ssys.h"
#include "engine/text.h"
#include "engine/trigger.h"
#include "engine/turret.h"
#include "engine/txt.h"
#include "engine/view.h"
#include "engine/weapons.h"
#include "engine/weather.h"
#include "platform/audio_out.h"
#include "platform/game_options.h"
#include "platform/gamepad.h"
#include "platform/input_bindings.h"
#include "platform/psi.h"
#include "platform/psi_2d.h"
#include "platform/psi_card.h"
#include "platform/psi_draw.h"
#include "platform/psi_file.h"
#include "platform/psi_gfx.h"
#include "platform/psi_input.h"
#include "platform/psi_loading.h"
#include "platform/psi_movie.h"
#include "platform/psi_pad.h"
#include "platform/psi_shard.h"
#include "platform/psi_sound.h"
#include "platform/psi_woman.h"
#include "platform/sfx_iop.h"
#include "platform/video_settings.h"

namespace {

// Restores globals to the bytes they had when the runner first got here, before any test: no initial value is repeated.
// Site tells the calls apart, as each keeps its own copy.
template <int Site, class... T>
void restore(T&... globals) {
    static_assert((std::is_trivially_copyable_v<T> && ...));
    static std::vector<uint8_t> start;
    const bool first = start.empty();
    if (first) start.resize((sizeof(T) + ...));
    uint8_t* at = start.data();
    const auto one = [&](void* p, size_t n) {
        first ? std::memcpy(at, p, n) : std::memcpy(p, at, n);
        at += n;
    };
    (one(&globals, sizeof(T)), ...);
}

}  // namespace

namespace nftest {

void reset_engine_state() {
    // Loaded data and memory: the heap goes back to "never created", so the next Mem_Init allocates it again.
    PtrHeap = nullptr;
    hashtable_debug_power_on();
    loader_debug_power_on();  // and parsemap
    nf::movie_debug_power_on();
    psi_gfx_debug_power_on();
    psi_woman_debug_power_on();
    psi_loading_debug_power_on();
    psi_draw_debug_power_on();
    psi_2d_debug_power_on();
    psi_shard_debug_power_on();

    // The game's flow, settings and input.
    while (GameFlow_GetState() != 0) GameFlow_PopState();
    restore<0>(GameState, MPSettings, MPGame, CheatInfo, SoundInfo, DrawInfo, GlobalVars, ScriptCam, FreezeGame,
               SkipCodeFrame, sloflag, mf_menu, VBlankCount, RealFrameRate, MemStats, PS2IconSize, PS2UpdateScreenPos,
               psiMemHeapSize);
    g_gameflow_hooks = GameFlowHooks{};
    g_psi_gfx_backend = PsiGfxBackend{};
    GS_SetRefreshRate(60, 60);
    nf::solo_arena::configure({});
    ResetMap_SetSoloArena(0);
    nf::arena_modifiers::reset();
    nf::install_plugin_modifiers({});
    PcText_SetLanguage("en");
    PcText_SetHdText(false);
    nf::controls() = nf::ControlsConfig{};
    nf::video_controller() = nf::VideoController{};
    restore<1>(g_psi_keyboard_mouse, psiMouseSensitivity, nf::g_pad_enabled, tSlot, psiPadStates, psiPadMask,
               psiPadDeadZone, psiPadTriggersR1);
    Input_SetTickSource(nullptr);
    Input_SetTickObserver(nullptr);
    Input_Init();  // and the platform's edges, capture and wheel
    std::memset(PlayerSetting, 0, sizeof(PlayerSetting));
    std::memset(&ComboKeysList, 0, sizeof(ComboKeysList));
    menu_debug_power_on();           // and the mouse in the menus
    menu_handlers_debug_power_on();  // and every page, the save card, the volumes and the options
    menu_pc_debug_power_on();
    menu_modern_debug_power_on();

    // The level. The tables are the ones the game copies from its executable, which some tests fill by hand.
    restore<2>(gbl_room_cels, glb_players, TheDoors, GlobalEnv, SunVector, SwitchList, CameraList, CopterList, Bits,
               CamPos, Tots, ProcessTouch, EffectInfo, g_emitters_created, g_dynamic_object_calls,
               g_simple_script_stats, g_rigid_body_stats, GlbAnimListItems, Morph_Index, Morph_Weight, Cam2_133,
               SSysMinutes, TurretGuns, ammo_data, FontTable, HUDCrossCoords, BulletImg_189, CursorInfo, RewardsTable,
               ScoringRows, g_fSubtitleDurationModification, MapDroneData, MusicVars);
    restore<3>(PS2FogR, PS2FogG, PS2FogB, Ps2Far1, PS2SnowSize, PS2ParticleSize, PS2NumLights, TLight, TColor0, TColor1);
    object_debug_power_on();
    view_debug_power_on();
    collide_debug_power_on();
    lights_debug_power_on();
    sprite_debug_power_on();
    text_debug_power_on();
    font_debug_power_on();
    txt_debug_power_on();
    anim_debug_power_on();
    script_debug_power_on();
    effect_debug_power_on();
    explode_debug_power_on();
    break_debug_power_on();
    bullet_debug_power_on();
    pickup_debug_power_on();
    scenery_debug_power_on();
    hazard_debug_power_on();
    weather_debug_power_on();
    copter_debug_power_on();
    turret_debug_power_on();
    searchlight_debug_power_on();
    security_debug_power_on();
    ssys_debug_power_on();
    space_station_debug_power_on();
    gunimp_debug_power_on();
    mission_debug_power_on();
    hud_debug_power_on();

    // The characters.
    restore<4>(NPCGlobals, AINetwork, AIBoxList, Drone_bDisableSystem, Drone_bDontDraw, Drone_SM_LLDelayed,
               Drone_SM_LLItems, g_drone_state_pending, NDrone2_StateFuncs, drone_stats, Drone_SfxInfo, DroneFiring,
               HitList2, g_drone_weapon_guards, g_drone_spawner_stats);
    restore<5>(DroneDamage_Easy, DroneDamage_Normal, DroneDamage_Hard, DroneDamage_Head, DroneDamage_Legs,
               DroneDamage_Arms, DroneDamage_Torso, DroneArmour_Helmet, DroneArmour_Combat, DroneArmour_Jacket,
               DroneArmour_Vest, DroneCaptain_Mod_BulletDamage, DroneCaptain_Mod_BulletAccuracy,
               DroneCaptain_Mod_Health);

    // The player.
    restore<6>(Plr_DMod_Multi, Plr_DMod_Head, Plr_DMod_LowerLimb, Plr_DMod_UpperLimb, Plr_DMod_Easy, Plr_DMod_Normal,
               Plr_DMod_Hard);
    player_debug_power_on();
    player_weapon_debug_power_on();
    player_stats_debug_power_on();
    traverse_debug_power_on();
    ads_debug_power_on();

    // The sound.
    nf::audio_out_debug_power_on();
    nf::sfx_iop_debug_power_on();
    sound_debug_power_on();  // and the music
}

}  // namespace nftest
