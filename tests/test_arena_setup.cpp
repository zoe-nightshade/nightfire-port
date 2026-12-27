#include "test_framework.h"

#include "platform/keys.h"
#include "data/plugin_modifier.h"
#include "ui/arena_results.h"
#include "ui/arena_setup.h"

using namespace nf::ui;

namespace {
struct SetupInput {
    bool keys[256]{};
    UiInput input{};
    Canvas canvas = make_canvas(1280, 720);
    ArenaSetup setup;

    static ArenaSetup::Entry ravine() { return {nf::solo_arena::kRavine, L"Ravine", {}}; }
    static ArenaSetup::Entry plugin_without_bots() {
        ArenaSetup::Entry map{0x0700d70f, L"Plugin", {}};
        map.bots = false;
        return map;
    }

    explicit SetupInput(bool online = false, ArenaSetup::Entry second_map = ravine()) {
        input.keys = keys;
        setup.open({{0x07000024, L"Skyrail", {}}, std::move(second_map)},
                   {{0, L"Quick Game", {}}, {1, L"Arena", {}}, {0x20000002, L"Team Arena", {}}, {0x20000004, L"Capture the Flag", {}},
                    {nf::solo_arena::kKingOfTheHillScenario, L"King of the Hill", {}},
                    {nf::solo_arena::kTeamKingOfTheHillScenario, L"Team King of the Hill", {}},
                    {nf::solo_arena::kTopAgentScenario, L"Top Agent", {}},
                    {nf::solo_arena::kUplinkScenario, L"Uplink", {}},
                    {nf::solo_arena::kIndustrialEspionageScenario, L"Industrial Espionage", {}}},
                   {{0, L"Bond", {}, 0, nf::solo_arena::kBondSkin}, {1, L"Drake", {}, 0, 0x50000a5, 0x21b}},
                   {{0, L"Normal", {}}, {1, L"Pistols", {}}, {2, L"Random", {}}},
                   {{{0, L"Near", {}}, {1, L"Far", {}}, {2, L"Random", {}}}}, {}, {}, online);
    }

    nf::solo_arena::Launch frame() { return setup.frame(0.016f, input, canvas, default_tokens()); }

    nf::solo_arena::Launch press(int key) {
        frame();
        keys[key] = true;
        const auto result = frame();
        keys[key] = false;
        return result;
    }
};

}  // namespace

TEST(localhost_arena_results_offer_replay_the_lobby_and_the_main_menu) {
    nf::solo_arena::Round round;
    round.begin(nf::solo_arena::Rules{});
    ArenaResults results;
    bool keys[256]{};
    UiInput input{};
    input.keys = keys;
    const Canvas canvas = make_canvas(1280, 720);
    const auto select = [&] {
        keys[nf::key::Return] = false;
        results.frame(0.016f, input, canvas, default_tokens());
        keys[nf::key::Return] = true;
        return results.frame(0.016f, input, canvas, default_tokens());
    };
    const auto step = [&](int key) {
        keys[key] = true;
        const auto action = results.frame(0.016f, input, canvas, default_tokens());
        keys[key] = false;
        results.frame(0.016f, input, canvas, default_tokens());
        return action;
    };
    // Every online result can go back to the lobby or leave for the main menu.
    using Mode = ArenaResults::Mode;
    for (const auto mode : {Mode::Verifying, Mode::WaitingForPeer, Mode::PeerInLobby}) {
        results.follow(&round, mode);
        CHECK(select() == ArenaResults::Action::Lobby);
        results.follow(&round);
        results.follow(&round, mode);
        keys[nf::key::Return] = false;
        results.frame(0.016f, input, canvas, default_tokens());
        CHECK(step(nf::key::Right) == ArenaResults::Action::None);
        CHECK(select() == ArenaResults::Action::MainMenu);
        results.follow(&round);
    }
    results.follow(&round, ArenaResults::Mode::Connected);
    CHECK(select() == ArenaResults::Action::Replay);
    results.follow(&round, ArenaResults::Mode::WaitingForPeer);
    keys[nf::key::Return] = false;
    results.frame(0.016f, input, canvas, default_tokens());
    CHECK(step(nf::key::Escape) == ArenaResults::Action::Lobby);
    results.follow(&round);
    CHECK(select() == ArenaResults::Action::Replay);
}

TEST(arena_setup_opens_playable_flow_and_launches_selected_rules) {
    using Page = ArenaSetup::Page;
    SetupInput ui;
    ui.keys[nf::key::Return] = true;
    CHECK(ui.frame().level == 0 && ui.setup.page() == Page::Players);
    ui.keys[nf::key::Return] = false;
    ui.press(nf::key::Down);
    ui.press(nf::key::Return);
    CHECK(ui.setup.page() == Page::Players);
    ui.press(nf::key::Up);
    ui.press(nf::key::Return);
    CHECK(ui.setup.page() == Page::Map);
    ui.press(nf::key::Return);
    CHECK(ui.setup.page() == Page::Scenario);
    ui.press(nf::key::Return);
    CHECK(ui.setup.page() == Page::Character);
    ui.press(nf::key::Down);
    ui.press(nf::key::Return);
    CHECK(ui.setup.page() == Page::Handicap);
    ui.press(nf::key::Right);
    ui.press(nf::key::Down);
    ui.press(nf::key::Return);
    CHECK(ui.setup.page() == Page::Options);
    ui.press(nf::key::Down);
    ui.press(nf::key::Return);
    CHECK(ui.setup.page() == Page::Bots);
    ui.press(nf::key::Return);
    CHECK(ui.setup.page() == Page::BotCharacter);
    ui.press(nf::key::Return);
    CHECK(ui.setup.page() == Page::BotSettings);
    ui.press(nf::key::Down);
    ui.press(nf::key::Left);
    ui.press(nf::key::Escape);
    CHECK(ui.setup.page() == Page::Bots);
    ui.press(nf::key::Escape);
    CHECK(ui.setup.page() == Page::Options);
    ui.press(nf::key::Down);
    ui.press(nf::key::Return);
    CHECK(ui.setup.page() == Page::Rules);
    ui.press(nf::key::Right);
    ui.press(nf::key::Escape);
    ui.press(nf::key::Down);
    ui.press(nf::key::Return);
    CHECK(ui.setup.page() == Page::PlayerMods);
    ui.press(nf::key::Down);
    ui.press(nf::key::Left);
    CHECK(ui.setup.describe().ends_with("weapon_set 2 spawn_mode 2"));
    ui.press(nf::key::Right);
    ui.press(nf::key::Right);
    for (int row = 0; row < 3; ++row) ui.press(nf::key::Down);
    ui.press(nf::key::Right);  // Team ID.
    ui.press(nf::key::Escape);
    ui.press(nf::key::Down);
    ui.press(nf::key::Return);
    CHECK(ui.setup.page() == Page::Environment);
    ui.press(nf::key::Right);
    CHECK(ui.setup.describe().ends_with("spawn_mode 0"));
    ui.press(nf::key::Right);
    for (int row = 0; row < 4; ++row) {
        ui.press(nf::key::Down);
        ui.press(nf::key::Right);
    }
    ui.press(nf::key::Right);
    ui.press(nf::key::Escape);
    for (int row = 0; row < 4; ++row) ui.press(nf::key::Up);
    const auto launch = ui.press(nf::key::Return);
    CHECK(launch.level == 0x07000024 && launch.rules.roster[nf::solo_arena::bot_participant(0)].enabled && launch.rules.roster[nf::solo_arena::bot_participant(0)].health == 75);
    CHECK(launch.rules.score_limit == 4 && launch.rules.roster[nf::solo_arena::kDefaultHuman].health == 125);
    const auto& player = launch.rules.roster[nf::solo_arena::kDefaultHuman];
    CHECK(player.skin == 0x50000a5 && player.name_label == 0x21b);
    CHECK(launch.rules.weapon_set == 1 && launch.rules.spawn_mode == nf::solo_arena::SpawnMode::Far);
    CHECK(!launch.rules.team_id);
    CHECK(launch.rules.fixed_gun_emplacements && launch.rules.explosive_scenery);
    CHECK(!launch.rules.grapple);
    CHECK(launch.rules.mini_vehicles == nf::solo_arena::MiniVehicles::Helicopters);
    CHECK(!ui.setup.active());
}

TEST(arena_character_picker_returns_selected_id_and_supports_cancellation) {
    SetupInput ui;
    const std::vector<ArenaSetup::Entry> characters{
        {0, L"Bond", {}, 0, nf::solo_arena::kBondSkin}, {7, L"Drake", {}, 0, 0x50000a5, 0x21b}};
    ui.setup.open_character_picker(characters);
    CHECK(ui.setup.active());
    ui.press(nf::key::Down);
    ui.press(nf::key::Return);
    CHECK(!ui.setup.active());
    CHECK(ui.setup.character_choice() == 7);
    ui.setup.open_character_picker(characters);
    ui.press(nf::key::Escape);
    CHECK(!ui.setup.active());
    CHECK(!ui.setup.character_choice());
    ui.setup.open_character_picker(characters);
    ui.press(nf::key::Return);
    CHECK(ui.setup.character_choice() == 0);
}

TEST(arena_setup_ravine_and_back_keep_the_expected_flow) {
    using Page = ArenaSetup::Page;
    SetupInput ui;
    ui.press(nf::key::Return);
    ui.press(nf::key::Down);
    ui.press(nf::key::Return);
    CHECK(ui.setup.page() == Page::Scenario);
    ui.press(nf::key::Down);
    ui.press(nf::key::Return);
    CHECK(ui.setup.page() == Page::Scenario);  // Ravine has no bot navigation.
    ui.press(nf::key::Escape);
    CHECK(ui.setup.page() == Page::Map);
    ui.press(nf::key::Return);
    ui.press(nf::key::Return);
    ui.press(nf::key::Return);
    ui.press(nf::key::Down);
    ui.press(nf::key::Return);
    CHECK(ui.setup.page() == Page::Options);
    ui.press(nf::key::Down);
    CHECK(ui.press(nf::key::Return).level == 0 && ui.setup.page() == Page::Options);
    ui.press(nf::key::Up);
    CHECK(ui.press(nf::key::Return).level == nf::solo_arena::kRavine);
}

TEST(arena_setup_for_connected_players_keeps_the_match_and_skips_the_player_count) {
    using Page = ArenaSetup::Page;
    ArenaSetup setup;
    nf::solo_arena::Launch last{0x07000024, {}};
    last.rules.score_limit = 35;
    last.rules.roster[2].enabled = true;
    const auto open = [&](uint32_t level) {
        last.level = level;
        setup.open({{0x07000024, L"Skyrail", {}}, {0x07000025, L"Second", {}}, {nf::solo_arena::kRavine, L"Ravine", {}}},
                   {{0, L"Quick Game", {}}, {1, L"Arena", {}}, {nf::solo_arena::kTeamArenaScenario, L"Team Arena", {}}},
                   {{0, L"Bond", {}, 0, nf::solo_arena::kPlayerBondSkin}}, {{0, L"Normal", {}}}, {}, last, {}, true, true);
    };
    bool keys[256]{};
    UiInput input{};
    input.keys = keys;
    const Canvas canvas = make_canvas(1280, 720);
    const auto press = [&](int key) {
        setup.frame(.016f, input, canvas, default_tokens());
        keys[key] = true;
        const auto launch = setup.frame(.016f, input, canvas, default_tokens());
        keys[key] = false;
        return launch;
    };
    open(0x07000024);
    CHECK(setup.page() == Page::Options);
    const auto again = press(nf::key::Return);
    CHECK(again.level == last.level && again.rules.score_limit == 35 && again.rules.human_slots() == 0b0101);
    // Backing out leaves without a match.
    open(0x07000024);
    CHECK(press(nf::key::Escape).level == 0 && !setup.active());
    // The map, the scenario and the handicap can each change from the options, and nothing else does.
    open(0x07000024);
    press(nf::key::Down);
    press(nf::key::Return);
    CHECK(setup.page() == Page::Map);
    press(nf::key::Down);
    press(nf::key::Return);
    CHECK(setup.page() == Page::Options);
    press(nf::key::Down);
    press(nf::key::Return);
    CHECK(setup.page() == Page::Scenario);
    press(nf::key::Down);
    press(nf::key::Return);
    CHECK(setup.page() == Page::Team);
    press(nf::key::Down);
    press(nf::key::Return);
    CHECK(setup.page() == Page::Options);
    press(nf::key::Down);
    press(nf::key::Right);
    for (int i = 0; i < 3; ++i) press(nf::key::Up);
    const auto changed = press(nf::key::Return);
    CHECK(changed.level == 0x07000025 && changed.rules.scenario == nf::solo_arena::kTeamArenaScenario);
    CHECK(changed.rules.score_limit == 35 && changed.rules.human_slots() == 0b0101);
    CHECK(changed.rules.roster[0].team == nf::solo_arena::Team::Phoenix && changed.rules.roster[2].team == nf::solo_arena::Team::MI6);
    CHECK(changed.rules.roster[0].health == 125);
    // Ravine has no team game.
    last.rules.scenario = nf::solo_arena::kTeamArenaScenario;
    open(0x07000025);
    press(nf::key::Down);
    press(nf::key::Return);
    press(nf::key::Down);
    press(nf::key::Return);
    press(nf::key::Up);
    const auto ravine = press(nf::key::Return);
    CHECK(ravine.level == nf::solo_arena::kRavine && ravine.rules.scenario == nf::solo_arena::kArenaScenario);
    last.rules.scenario = nf::solo_arena::kArenaScenario;
    // The last map can be gone from the list. The players are still the same.
    open(0x07000099);
    CHECK(setup.page() == Page::Map);
    for (int i = 0; i < 10 && setup.page() != Page::Options; ++i) {
        if (setup.page() == Page::Handicap) press(nf::key::Down);
        press(nf::key::Return);
    }
    CHECK(press(nf::key::Return).rules.human_slots() == 0b0101);
}

TEST(arena_setup_online_ravine_starts_without_bots_or_vehicles) {
    using Page = ArenaSetup::Page;
    for (const bool ravine : {true, false}) {
        SetupInput ui(true);
        ui.press(nf::key::Return);  // Two players.
        if (ravine) ui.press(nf::key::Down);
        for (int page = 0; page < 3; ++page) ui.press(nf::key::Return);  // Map, Arena, character.
        CHECK(ui.setup.page() == Page::Handicap);
        ui.press(nf::key::Down);
        ui.press(nf::key::Return);
        CHECK(ui.setup.page() == Page::Options);
        for (int row = 0; row < 2; ++row) ui.press(nf::key::Down);
        ui.press(nf::key::Return);
        CHECK(ui.setup.page() == Page::Rules);
        for (int step = 0; step < 8; ++step) ui.press(nf::key::Right);  // 3 to 15 points.
        ui.press(nf::key::Down);
        ui.press(nf::key::Right);  // One minute.
        ui.press(nf::key::Escape);
        for (int row = 0; row < 2; ++row) ui.press(nf::key::Down);
        ui.press(nf::key::Return);
        CHECK(ui.setup.page() == Page::Environment);
        for (int row = 0; row < 4; ++row) ui.press(nf::key::Down);
        ui.press(nf::key::Right);  // Tanks.
        ui.press(nf::key::Escape);
        for (int row = 0; row < 4; ++row) ui.press(nf::key::Up);
        const auto launch = ui.press(nf::key::Return);
        CHECK(launch.level == (ravine ? nf::solo_arena::kRavine : 0x07000024u));
        CHECK(launch.rules.bot_count() == (ravine ? 0 : 1));
        CHECK(launch.rules.score_limit == 15 && launch.rules.duration_minutes == 1);
        CHECK(launch.rules.mini_vehicles ==
              (ravine ? nf::solo_arena::MiniVehicles::Off : nf::solo_arena::MiniVehicles::Tanks));
        CHECK(launch.rules.human_slots() == (nf::solo_arena::slot_bit(0) | nf::solo_arena::slot_bit(2)));
    }
}

TEST(arena_setup_online_plugin_map_without_navigation_has_no_bots) {
    using Page = ArenaSetup::Page;
    SetupInput ui(true, SetupInput::plugin_without_bots());
    ui.press(nf::key::Return);  // Two players.
    ui.press(nf::key::Down);
    for (int page = 0; page < 3; ++page) ui.press(nf::key::Return);  // Map, Arena, character.
    ui.press(nf::key::Down);
    ui.press(nf::key::Return);
    CHECK(ui.setup.page() == Page::Options);
    ui.press(nf::key::Down);
    CHECK(ui.press(nf::key::Return).level == 0 && ui.setup.page() == Page::Options);  // Bots are locked.
    for (int row = 0; row < 3; ++row) ui.press(nf::key::Down);
    ui.press(nf::key::Return);
    CHECK(ui.setup.page() == Page::Environment);
    for (int row = 0; row < 4; ++row) ui.press(nf::key::Down);
    ui.press(nf::key::Right);  // Tanks: only Ravine refuses them.
    ui.press(nf::key::Escape);
    for (int row = 0; row < 4; ++row) ui.press(nf::key::Up);
    const auto launch = ui.press(nf::key::Return);
    CHECK(launch.level == 0x0700d70f && launch.rules.bot_count() == 0);
    CHECK(launch.rules.human_slots() == (nf::solo_arena::slot_bit(0) | nf::solo_arena::slot_bit(2)));
    CHECK(launch.rules.mini_vehicles == nf::solo_arena::MiniVehicles::Tanks);
}

// The modes need an opponent: a bot alone, another player online.
TEST(arena_setup_plugin_map_without_navigation_locks_the_modes_only_offline) {
    using Page = ArenaSetup::Page;
    for (const bool online : {false, true}) {
        SetupInput ui(online, SetupInput::plugin_without_bots());
        ui.press(nf::key::Return);
        ui.press(nf::key::Down);
        ui.press(nf::key::Return);
        CHECK(ui.setup.page() == Page::Scenario);
        ui.press(nf::key::Down);  // Team Arena.
        ui.press(nf::key::Return);
        CHECK(ui.setup.page() == (online ? Page::Team : Page::Scenario));
    }
}

TEST(arena_setup_gameplay_modifiers_are_off_until_the_host_turns_them_on) {
    using Page = ArenaSetup::Page;
    CHECK(nf::solo_arena::Rules{}.modifiers.empty());
    std::vector<nf::PluginModifier> plugins;
    for (const auto* id : {"aim-teleport", "double-jump", "missile-chain-reaction"}) {
        nf::Plugin plugin;
        plugin.name = id;
        plugins.push_back({plugin, {id, 1, 42}, {}});
    }
    nf::install_plugin_modifiers(std::move(plugins));
    SetupInput ui;
    ui.press(nf::key::Return);
    ui.press(nf::key::Down);  // Ravine.
    ui.press(nf::key::Return);
    for (int page = 0; page < 3; ++page) ui.press(nf::key::Return);
    if (ui.setup.page() == Page::Handicap) {
        ui.press(nf::key::Down);
        ui.press(nf::key::Return);
    }
    CHECK(ui.setup.page() == Page::Options);
    for (int row = 0; row < 5; ++row) ui.press(nf::key::Down);
    ui.press(nf::key::Return);
    CHECK(ui.setup.page() == Page::GameplayModifiers);
    for (int key : {nf::key::Return, nf::key::Left, nf::key::Right}) ui.press(key);  // On, off, on.
    for (int row = 0; row < 2; ++row) {
        ui.press(nf::key::Down);
        ui.press(nf::key::Right);
    }
    ui.press(nf::key::Escape);
    CHECK(ui.setup.page() == Page::Options);
    for (int row = 0; row < 5; ++row) ui.press(nf::key::Up);
    const auto launch = ui.press(nf::key::Return);
    CHECK(launch.level == nf::solo_arena::kRavine && launch.rules.modifiers.size() == 3);
    CHECK(launch.rules.modifiers[0].id == "aim-teleport");
    CHECK(launch.rules.modifiers[1].id == "double-jump");
    CHECK(launch.rules.modifiers[2].id == "missile-chain-reaction");
}

TEST(arena_setup_enables_an_independent_bot_slot_and_character) {
    using Page = ArenaSetup::Page;
    SetupInput ui;
    for (int page = 0; page < 4; ++page) ui.press(nf::key::Return);
    ui.press(nf::key::Down);
    ui.press(nf::key::Return);
    ui.press(nf::key::Down);
    ui.press(nf::key::Return);
    for (int row = 0; row < 3; ++row) ui.press(nf::key::Down);
    ui.press(nf::key::Return);
    ui.press(nf::key::Down);
    ui.press(nf::key::Return);
    CHECK(ui.setup.page() == Page::BotSettings);
    ui.press(nf::key::Escape);
    CHECK(ui.setup.page() == Page::Bots && ui.setup.describe().find("focus 3 ") != std::string::npos);
    ui.press(nf::key::Up);
    ui.press(nf::key::Return);
    CHECK(ui.setup.page() == Page::BotCharacter);
    ui.press(nf::key::Escape);
    ui.press(nf::key::Escape);
    ui.press(nf::key::Up);
    const auto launch = ui.press(nf::key::Return);
    CHECK(launch.level == 0x07000024 && launch.rules.bot_count() == 2);
    CHECK(launch.rules.roster[nf::solo_arena::bot_participant(0)].skin == nf::solo_arena::kBondSkin);
    CHECK(launch.rules.roster[nf::solo_arena::bot_participant(3)].enabled && launch.rules.roster[nf::solo_arena::bot_participant(3)].skin == 0x50000a5);
    CHECK(launch.rules.roster[nf::solo_arena::bot_participant(3)].name_label == 0x21b);
}

TEST(arena_setup_launches_team_arena_with_both_sides) {
    using namespace nf::key;
    using namespace nf::solo_arena;
    using Page = ArenaSetup::Page;
    SetupInput ui;
    ui.press(Return);
    ui.press(Return);
    ui.press(Down);
    ui.press(Return);
    CHECK(ui.setup.page() == Page::Team);
    ui.press(Down);
    ui.press(Return);
    ui.press(Return);
    ui.press(Down);
    ui.press(Return);
    CHECK(ui.setup.page() == Page::Options);
    ui.press(Down);
    ui.press(Return);
    ui.press(Return);
    ui.press(Return);
    CHECK(ui.setup.page() == Page::BotSettings);
    ui.press(Down);
    ui.press(Right);  // The only enabled bot is now on the player's side.
    for (int page = 0; page < 2; ++page) ui.press(Escape);
    ui.press(Up);
    CHECK(ui.press(Return).level == 0 && ui.setup.page() == Page::Options);
    ui.press(Down);
    ui.press(Return);
    ui.press(Down);
    ui.press(Return);
    ui.press(Return);
    ui.press(Down);
    ui.press(Right);  // Put it on the opposing side.
    for (int page = 0; page < 2; ++page) ui.press(Escape);
    ui.press(Down);
    ui.press(Down);
    ui.press(Return);
    ui.press(Right);  // Friendly fire.
    ui.press(Escape);
    for (int row = 0; row < 3; ++row) ui.press(Up);
    const auto launch = ui.press(Return);
    CHECK(launch.level == 0x07000024 && launch.rules.team_game());
    CHECK(launch.rules.team_of(kDefaultHuman) == Team::Phoenix && launch.rules.team_of(kFirstBot) == Team::Phoenix);
    CHECK(launch.rules.team_of(kFirstBot + 1) == Team::MI6);
    CHECK(launch.rules.bot_count() == 2 && launch.rules.has_opponents() && launch.rules.friendly_fire);
    CHECK(launch.rules.team_id);
}

TEST(arena_setup_randomizes_four_valid_bots_and_balances_teams) {
    using namespace nf::key;
    using namespace nf::solo_arena;
    using Page = ArenaSetup::Page;
    constexpr uint32_t skyrail = 0x07000024;
    const std::vector<ArenaSetup::Entry> characters{
        {0, L"Bond", {}, 0, kBondSkin, 10}, {1, L"Unavailable", {}, 0, 0, 11},
        {2, L"Drake", {}, 0, 0x050000a5, 12}, {3, L"Alura", {}, 0, 0x050000a6, 13},
        {4, L"Kiko", {}, 0, 0x050000a7, 14}, {5, L"Mayhew", {}, 0, 0x050000a8, 15}};
    for (const uint32_t mode : {kArenaScenario, kTeamArenaScenario}) {
        SetupInput ui;
        Launch draft{skyrail, {}};
        draft.rules.scenario = mode;
        draft.rules.bots[0].reaction = 125;
        draft.rules.roster[kFirstBot].health = 75;
        for (int slot = kFirstBot; slot < kAgentCount; ++slot) draft.rules.roster[slot].team = Team::Phoenix;
        ui.setup.open({{skyrail, L"Skyrail", {}}}, {{mode, L"Arena", {}}}, characters, {}, {}, draft);
        ui.press(Down);
        ui.press(Return);
        CHECK(ui.setup.page() == Page::Bots);
        for (int i = 0; i < kMaxBots; ++i) ui.press(Down);
        ui.press(Return);
        CHECK(ui.setup.page() == Page::Bots);
        ui.press(Escape);
        ui.press(Up);
        const auto launch = ui.press(Return);
        CHECK(launch.level == skyrail && launch.rules.bot_count() == kMaxBots);
        CHECK(launch.rules.bots[0].reaction == 125 && launch.rules.roster[kFirstBot].health == 75);
        CHECK(launch.rules.roster[kDefaultHuman] == draft.rules.roster[kDefaultHuman]);
        unsigned selected = 0;
        int mi6 = 0;
        int phoenix = 0;
        for (int slot = kFirstBot; slot < kAgentCount; ++slot) {
            const auto& bot = launch.rules.roster[slot];
            CHECK(bot.skin != 0 && bot.name_label >= 10 && bot.name_label <= 15);
            if (bot.name_label >= 10 && bot.name_label <= 15) {
                const unsigned bit = 1u << (bot.name_label - 10);
                CHECK((selected & bit) == 0 && characters[bot.name_label - 10].skin == bot.skin);
                selected |= bit;
            }
            mi6 += launch.rules.team_of(slot) == Team::MI6;
            phoenix += launch.rules.team_of(slot) == Team::Phoenix;
        }
        CHECK(mi6 == (mode == kTeamArenaScenario ? 2 : 0));
        CHECK(phoenix == (mode == kTeamArenaScenario ? 2 : 0));
    }
}

TEST(arena_setup_launches_capture_the_flag_with_team_options) {
    using namespace nf::key;
    using namespace nf::solo_arena;
    SetupInput ui;
    ui.press(Return);
    ui.press(Return);
    ui.press(Down);
    ui.press(Down);
    ui.press(Return);
    CHECK(ui.setup.page() == ArenaSetup::Page::Team);
    ui.press(Return);
    ui.press(Return);
    ui.press(Down);
    ui.press(Return);
    const auto launch = ui.press(Return);
    CHECK(launch.level == 0x07000024 && launch.rules.capture_the_flag());
    CHECK(launch.rules.team_of(kDefaultHuman) == Team::MI6 && launch.rules.team_of(kFirstBot) == Team::Phoenix);
}

TEST(arena_setup_turns_on_both_hill_modes_and_uses_a_hill_score_limit) {
    using namespace nf::key;
    using namespace nf::solo_arena;
    for (const bool teams : {false, true}) {
        SetupInput ui;
        ui.press(Return);
        ui.press(Return);
        for (int row = 0; row < (teams ? 4 : 3); ++row) ui.press(Down);
        ui.press(Return);
        CHECK(ui.setup.page() == (teams ? ArenaSetup::Page::Team : ArenaSetup::Page::Character));
        if (teams) ui.press(Return);
        ui.press(Return);
        ui.press(Down);
        ui.press(Return);
        const auto launch = ui.press(Return);
        CHECK(launch.level == 0x07000024 && launch.rules.hill_game());
        CHECK(launch.rules.team_game() == teams && launch.rules.score_limit == kHillScoreLimit);
    }
}

TEST(arena_setup_applies_bot_traits_to_the_selected_slot) {
    using nf::key::Down, nf::key::Escape, nf::key::Left, nf::key::Return, nf::key::Right, nf::key::Up;
    using nf::solo_arena::BotPersonality;
    SetupInput ui;
    for (int i = 0; i < 4; ++i) ui.press(Return);
    ui.press(Down);
    ui.press(Return);  // Match options
    ui.press(Down);
    ui.press(Return);  // AI bots
    ui.press(Return);  // Bot 1 character
    ui.press(Return);  // Bot 1 settings
    CHECK(ui.setup.page() == ArenaSetup::Page::BotSettings);
    for (int i = 0; i < 7; ++i) {
        ui.press(Down);
        if (i != 0) ui.press(i == 4 ? Left : Right);
    }
    for (int i = 0; i < 2; ++i) ui.press(Escape);
    ui.press(Up);
    const auto launch = ui.press(Return);
    CHECK(launch.level == 0x07000024);
    const auto& bot = launch.rules.bots[0];
    CHECK(bot.move_speed == 3);
    CHECK(bot.personality == BotPersonality::Judge);
    CHECK(bot.aggression == 3);
    CHECK(bot.accuracy == 1);
    CHECK(bot.reaction == 125);
    CHECK(bot.recovery == 125);
    CHECK(launch.rules.bots[1].personality == BotPersonality::TeamPlayer);
    CHECK(launch.rules.bots[1].move_speed == 2);
}

TEST(arena_setup_applies_duration_and_lives_to_top_agent) {
    using nf::key::Down, nf::key::Escape, nf::key::Left, nf::key::Return, nf::key::Right, nf::key::Up;
    using namespace nf::solo_arena;
    SetupInput ui;
    ui.press(Return);
    ui.press(Return);
    for (int i = 0; i < 5; ++i) ui.press(Down);
    ui.press(Return);
    ui.press(Return);
    ui.press(Down);
    ui.press(Return);
    ui.press(Down);
    ui.press(Down);
    ui.press(Return);
    CHECK(ui.setup.page() == ArenaSetup::Page::Rules);
    ui.press(Left);
    ui.press(Down);
    ui.press(Right);
    ui.press(Escape);
    ui.press(Up);
    ui.press(Up);
    const auto launch = ui.press(Return);
    CHECK(launch.level == 0x07000024 && launch.rules.top_agent());
    CHECK(launch.rules.lives == kTopAgentLives - 1 && launch.rules.duration_minutes == 1);
}

TEST(arena_setup_launches_uplink_with_team_options_and_a_dish_score_limit) {
    using namespace nf::key;
    using namespace nf::solo_arena;
    SetupInput ui;
    ui.press(Return);
    ui.press(Return);
    for (int i = 0; i < 6; ++i) ui.press(Down);
    ui.press(Return);
    CHECK(ui.setup.page() == ArenaSetup::Page::Team);
    ui.press(Down);
    ui.press(Return);
    ui.press(Return);
    ui.press(Down);
    ui.press(Return);
    const auto launch = ui.press(Return);
    CHECK(launch.level == 0x07000024 && launch.rules.uplink_game());
    CHECK(launch.rules.score_limit == kUplinkScoreLimit && launch.rules.roster[nf::solo_arena::kDefaultHuman].team == Team::Phoenix);
    CHECK(launch.rules.has_opponents());
}

TEST(arena_setup_launches_industrial_espionage_on_supported_maps) {
    using namespace nf::key;
    using namespace nf::solo_arena;
    using Page = ArenaSetup::Page;
    SetupInput ui;
    ui.press(Return);
    ui.press(Return);
    for (int i = 0; i < 7; ++i) ui.press(Down);
    ui.press(Return);
    CHECK(ui.setup.page() == Page::Team);
    ui.press(Down);
    ui.press(Return);
    ui.press(Return);
    ui.press(Down);
    ui.press(Return);
    const auto launch = ui.press(Return);
    CHECK(launch.level == 0x07000024 && launch.rules.espionage_game());
    CHECK(launch.rules.score_limit == 3 && launch.rules.roster[nf::solo_arena::kDefaultHuman].team == Team::Phoenix);
    CHECK(launch.rules.has_opponents());

    SetupInput ravine;
    ravine.press(Return);
    ravine.press(Down);
    ravine.press(Return);
    for (int i = 0; i < 7; ++i) ravine.press(Down);
    CHECK(ravine.press(Return).level == 0 && ravine.setup.page() == Page::Scenario);
}

TEST(arena_weapon_set_preview_confirms_or_discards_the_browsed_preset) {
    using namespace nf::key;
    using namespace nf::solo_arena;
    using Page = ArenaSetup::Page;
    SetupInput ui;
    std::vector<ArenaSetup::WeaponSet> details(3);
    details[0][0] = {L"Wolfram P2K", 0x30000f2};
    details[1][0] = {L"Wolfram PP7", 0x30000f3};
    ui.setup.open({{0x07000024, L"Skyrail", {}, 0, 0, 0, ArenaSetup::PickupCounts{5, 8, 4, 4, 2}}},
                  {{kArenaScenario, L"Arena", {}}}, {}, {{0, L"Normal", {}}, {1, L"Pistols", {}}, {kRandomPickupSet, L"Random", {}}},
                  {}, {.level = 0x07000024}, {.sets = std::move(details)});
    for (int row = 0; row < 3; ++row) ui.press(Down);
    ui.press(Return);
    ui.press(Down);
    ui.press(Return);
    CHECK(ui.setup.page() == Page::WeaponSets);

    const auto tokens = default_tokens();
    const Frame frame{tokens, ui.canvas, estimate_width};
    DrawList fixed_set;
    ui.setup.draw(fixed_set, frame);
    CHECK(fixed_set.find_text(L"Starting") && fixed_set.find_text(L"Wolfram P2K") && fixed_set.find_text(L"8"));
    ImageList images;
    ui.setup.images(images, frame);
    CHECK(images.size() == 1);
    if (!images.empty()) CHECK(images.front().hash == 0x30000f2 && images.front().port);

    ui.press(Left);
    DrawList random_set;
    ui.setup.draw(random_set, frame);
    CHECK(random_set.find_text(L"Five weapons are drawn when the round starts."));
    CHECK(!random_set.find_text(L"Wolfram P2K"));
    ui.press(Escape);
    CHECK(ui.setup.page() == Page::PlayerMods);
    CHECK(ui.setup.describe().ends_with("weapon_set 0 spawn_mode 2"));

    ui.press(Return);
    ui.press(Right);
    ui.press(Return);
    CHECK(ui.setup.page() == Page::PlayerMods);
    CHECK(ui.setup.describe().ends_with("weapon_set 1 spawn_mode 2"));
    ui.press(Escape);
    for (int row = 0; row < 3; ++row) ui.press(Up);
    CHECK(ui.press(Return).rules.weapon_set == 1);
}

TEST(custom_weapon_set_edits_each_slot_and_commits_the_draft_only_on_confirm) {
    using namespace nf::key;
    using namespace nf::solo_arena;
    using Page = ArenaSetup::Page;
    SetupInput ui;
    const CustomWeaponSet original{6, 28, 30, 25, 44};
    ArenaSetup::WeaponPreview preview{
        .sets = std::vector<ArenaSetup::WeaponSet>(kPickupSets + 1),
        .catalog = {{L"Frinesi Auto 12", 1, 28, true}, {L"Phoenix Ronin", 2, 82, false},
                    {L"Wolfram P2K", 3, 6, true}, {L"Winter Tactical Sniper", 4, 30, true},
                    {L"SG5 Commando", 5, 25, true}, {L"AT-420 Sentinel", 6, 44, true}},
        .saved = original,
    };
    std::vector<ArenaSetup::Entry> presets(kPickupSets + 1);
    for (int i = 0; i <= kCustomPickupSet; ++i) presets[i].id = uint32_t(i);
    ui.setup.open({{0x07000024, L"Skyrail", {}}}, {{kArenaScenario, L"Arena", {}}}, {},
                  std::move(presets), {}, {.level = 0x07000024}, std::move(preview));
    for (int row = 0; row < 3; ++row) ui.press(Down);
    ui.press(Return);
    ui.press(Down);
    ui.press(Return);
    ui.press(Left);
    ui.press(Return);
    CHECK(ui.setup.page() == Page::WeaponCatalog && ui.setup.describe().ends_with("slot 0 choices 5"));
    ui.press(Up);
    ui.press(Return);
    CHECK(ui.setup.page() == Page::WeaponSets);
    CHECK(!ui.setup.take_custom_set().has_value());
    ui.press(Escape);
    ui.press(Return);
    ui.press(Left);
    ui.press(Return);
    CHECK(ui.setup.describe().find("focus 1 ") != std::string::npos);  // P2K was restored.
    ui.press(Escape);
    ui.press(Down);
    ui.press(Return);
    CHECK(ui.setup.describe().ends_with("slot 1 choices 6"));
    ui.press(Down);
    ui.press(Return);
    ui.press(Down);
    ui.press(Down);
    ui.press(Down);
    ui.press(Down);
    ui.press(Return);
    const auto saved = ui.setup.take_custom_set();
    const CustomWeaponSet expected{6, 82, 30, 25, 44};
    CHECK(saved == expected && ui.setup.page() == Page::PlayerMods);
    ui.press(Escape);
    for (int row = 0; row < 3; ++row) ui.press(Up);
    const auto launch = ui.press(Return);
    CHECK(launch.level == 0x07000024 && launch.rules.weapon_set == kCustomPickupSet);
    CHECK(launch.rules.custom_weapons == expected);
}

TEST(plugin_weapon_set_plays_as_a_custom_set_and_keeps_the_players_own) {
    using namespace nf::key;
    using namespace nf::solo_arena;
    const CustomWeaponSet own{6, 28, 30, 25, 44}, plugin{2, 66, 66, 66, 42};
    // Browsing (the full-screen page) and the plain list, which has no Custom set.
    for (const bool browse : {true, false}) {
        const auto open = [&](SetupInput& ui, Launch resume) {
            std::vector<ArenaSetup::Entry> sets{{0, L"Normal", {}}, {kRandomPickupSet, L"Random", {}},
                                                {kCustomPickupSet + 1, L"Gold rush", L"Golden Guns everywhere."}};
            sets.back().weapons = plugin;
            ArenaSetup::WeaponPreview preview;
            if (browse) {
                sets.push_back({kCustomPickupSet, L"Custom", {}});
                preview.sets.resize(sets.size());
                preview.sets[2][1] = {L"Golden Gun", 7, 66, true};
                preview.catalog = {{L"Wolfram P2K", 3, 6, true}};
                preview.saved = own;
            }
            ui.setup.open({{0x07000024, L"Skyrail", {}}}, {{kArenaScenario, L"Arena", {}}}, {}, std::move(sets), {},
                          std::move(resume), std::move(preview));
            for (int row = 0; row < 3; ++row) ui.press(Down);
            ui.press(Return);
            ui.press(Down);
        };
        const auto drawn = [](SetupInput& ui, const wchar_t* text) {
            const auto tokens = default_tokens();
            DrawList list;
            ui.setup.draw(list, Frame{tokens, ui.canvas, estimate_width});
            return list.find_text(text);
        };
        SetupInput ui;
        open(ui, {.level = 0x07000024});
        if (browse) {
            ui.press(Return);
            ui.press(Right);
            ui.press(Right);
            CHECK(drawn(ui, L"Gold rush") && drawn(ui, L"Golden Guns everywhere.") && drawn(ui, L"Golden Gun"));
            ui.press(Return);
        } else {
            ui.press(Right);
            ui.press(Right);
        }
        CHECK(drawn(ui, L"Gold rush"));
        CHECK(!ui.setup.take_custom_set().has_value());  // the player's saved set is not replaced
        if (browse) {
            ui.press(Return);
            ui.press(Right);  // Custom still holds the player's own weapons
            CHECK(drawn(ui, L"Wolfram P2K") && !drawn(ui, L"Golden Gun"));
            ui.press(Escape);
        }
        ui.press(Escape);
        for (int row = 0; row < 3; ++row) ui.press(Up);
        const Launch launch = ui.press(Return);
        CHECK(launch.rules.weapon_set == kCustomPickupSet && launch.rules.custom_weapons == plugin);

        SetupInput again;  // back from the match, the plugin's set is still the chosen one
        open(again, launch);
        CHECK(drawn(again, L"Gold rush"));
    }
}

TEST(quick_game_starts_timed_arena_with_three_bots_on_a_supported_map) {
    using namespace nf::key;
    using namespace nf::solo_arena;
    SetupInput ui;
    ui.press(Return);
    ui.press(Down);  // Quick Game picks a bot-enabled arena even after Ravine was highlighted.
    ui.press(Return);
    ui.press(Up);
    const auto launch = ui.press(Return);
    CHECK(launch.level == 0x07000024 && launch.rules.scenario == kArenaScenario);
    CHECK(launch.rules.duration_minutes == 10 && launch.rules.score_limit == 10 && launch.rules.bot_count() == 3);
}
