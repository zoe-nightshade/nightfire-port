// The host lobby over real loopback sockets: NetworkArena hosts and joins in this process, without game data.
#include "test_framework.h"

#include <algorithm>
#include <future>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>

#include "app/tcp_arena.h"
#include "data/plugin_map.h"
#include "game/menu_tables.h"
#include "net/arena_session.h"
#include "platform/arena_wire.h"

using namespace nf::arena_net;
using namespace nf::solo_arena;
using namespace std::chrono_literals;

// Ends the test, so that a failed lobby does not also wait out the later timeouts.
#define REQUIRE(cond)                                                      \
    do {                                                                   \
        if (!(cond)) {                                                     \
            nftest::fail(__FILE__, __LINE__, "REQUIRE(" #cond ")");        \
            return;                                                        \
        }                                                                  \
    } while (0)

namespace {

using Clock = std::chrono::steady_clock;
constexpr uint32_t kHostCharacter = 0;

// The character list normally comes from the disc.
class FakeCharacters {
public:
    FakeCharacters() : list_(const_cast<std::vector<nf::ArenaMenuChoice>&>(nf::arena_characters())), saved_(list_) {
        list_.clear();
        for (uint32_t id = 0; id < 8; ++id) list_.push_back({id, 0x100 + id, 0, 0, skin(id)});
    }
    ~FakeCharacters() { list_ = saved_; }
    static uint32_t skin(uint32_t id) { return 0x05000100 + id; }

private:
    std::vector<nf::ArenaMenuChoice>& list_;
    std::vector<nf::ArenaMenuChoice> saved_;
};

template <typename Condition>
bool eventually(Condition condition, std::chrono::milliseconds limit = 5s) {
    const auto deadline = Clock::now() + limit;
    while (!condition()) {
        if (Clock::now() >= deadline) return false;
        std::this_thread::sleep_for(2ms);
    }
    return true;
}

// One NetworkArena connecting on its own thread, as ArenaOnlineJob does.
class Player {
public:
    Player(ArenaTransportKind kind, bool host, nf::TcpEndpoint endpoint, const Setup& setup, uint32_t character,
           ArenaConnectOptions options, char build = 'a') {
        options.cancelled = &cancelled_;
        options.stun_services.clear();
        options.port_mapping = false;
        options.report = [this](const ArenaLobbyUpdate& update) {
            std::lock_guard lock(mutex_);
            update_ = update;
        };
        result_ = std::async(std::launch::async, [=, options = std::move(options)] {
            return std::make_unique<NetworkArena>(kind, host, endpoint, setup, Compatibility{std::string(64, build), {1, 2}},
                                                  character, 0, options);
        });
    }
    ~Player() { leave(); }

    void leave() {
        cancelled_ = true;
        if (result_.valid()) result_.wait();
    }
    ArenaLobbyUpdate update() const {
        std::lock_guard lock(mutex_);
        return update_;
    }
    bool shows(int connected) const {
        return eventually([&] { return update().connected == connected; });
    }
    bool finished(std::chrono::milliseconds limit = 5s) const { return result_.wait_for(limit) == std::future_status::ready; }
    // Null if the lobby failed or is still open.
    std::unique_ptr<NetworkArena> take() {
        if (!finished()) return nullptr;
        try {
            return result_.get();
        } catch (const std::exception& error) {
            std::printf("  lobby: %s\n", error.what());
            return nullptr;
        }
    }

private:
    mutable std::mutex mutex_;
    ArenaLobbyUpdate update_;
    std::atomic<bool> cancelled_{false};
    std::future<std::unique_ptr<NetworkArena>> result_;
};

Setup match(int players) {
    Setup setup{kTcpArenaSkyrail};
    setup.rules.scenario = kArenaScenario;
    setup.rules.seed = 7;
    for (int i = 0; i < players; ++i) {
        const int slot = kTcpArenaSlots[i];
        setup.rules.roster[slot].enabled = true;
        setup.rules.human_controls[slot] = HumanControlOptions{};
    }
    return setup;
}

struct InvitationLobby {
    FakeCharacters characters;
    Setup setup;
    Player host;
    Invitation invitation{};

    explicit InvitationLobby(int players)
        : setup(match(players)),
          host(ArenaTransportKind::Enet, true, {nf::TcpEndpoint::kLoopback, 0}, setup, kHostCharacter, [] {
              ArenaConnectOptions options;
              options.create_invitation = true;
              return options;
          }()) {
        const bool open = eventually([&] { return !host.update().same_computer_invitation.empty(); });
        CHECK(open);
        if (open) invitation = decode_invitation(host.update().same_computer_invitation);
    }

    std::unique_ptr<Player> guest(uint32_t character) { return choosing_guest(nullptr, character); }
    // Stays on the character page until `chosen` is set.
    std::unique_ptr<Player> choosing_guest(const std::atomic<bool>* chosen, uint32_t character) {
        ArenaConnectOptions options;
        options.token = invitation.token;
        if (chosen) {
            options.character_selection = [=]() -> std::optional<uint32_t> {
                return *chosen ? std::optional(character) : std::nullopt;
            };
        }
        return std::make_unique<Player>(ArenaTransportKind::Enet, false, invitation.endpoint, Setup{}, character, options);
    }
};

// Everyone reaches the match with the same setup, in distinct slots with the characters they chose.
void check_match(Player& host, std::initializer_list<std::pair<Player*, uint32_t>> guests) {
    const auto hosted = host.take();
    CHECK(hosted != nullptr);
    unsigned slots = slot_bit(kDefaultHuman);
    for (const auto& [guest, character] : guests) {
        // Do not wait out every guest's timeout after the lobby has failed.
        if (!hosted) guest->leave();
        const auto joined = guest->take();
        CHECK(joined != nullptr);
        if (!hosted || !joined) continue;
        const int slot = joined->session().local_slot();
        CHECK(!(slots & slot_bit(slot)));
        slots |= slot_bit(slot);
        CHECK(joined->setup() == hosted->setup());
        CHECK(hosted->rules().roster[slot].skin == FakeCharacters::skin(character));
    }
    if (hosted) CHECK(slots == hosted->rules().human_slots());
}

bool choosing(const Player& guest) {
    return eventually([&] { return guest.update().choose_character; });
}

}  // namespace

TEST(arena_lobby_refuses_bots_on_a_plugin_map_without_navigation) {
    FakeCharacters characters;
    nf::PluginMap map;
    map.level = nf::plugin_map_level("no-bots");
    map.plugin.name = "Quiet";
    nf::install_plugin_maps({map});
    Setup setup = match(2);
    setup.level = map.level;
    setup.rules.roster[kFirstBot].enabled = true;
    std::string error;
    try {
        NetworkArena(ArenaTransportKind::Enet, true, {nf::TcpEndpoint::kLoopback, 0}, setup,
                     Compatibility{std::string(64, 'a'), {1, 2}}, kHostCharacter, 0, {});
    } catch (const std::exception& e) {
        error = player_text(e);
    }
    nf::install_plugin_maps({});
    CHECK(error == "The Quiet map does not support bots. Turn them off and host again.");
}

TEST(arena_lobby_frees_the_slot_of_a_seated_guest_who_leaves) {
    InvitationLobby lobby(4);
    auto first = lobby.guest(1);
    REQUIRE(lobby.host.shows(2));
    auto second = lobby.guest(2);
    REQUIRE(lobby.host.shows(3));
    CHECK(lobby.host.update().preview->rules.roster[kTcpArenaSlots[1]].skin == FakeCharacters::skin(1));

    first->leave();
    REQUIRE(lobby.host.shows(2));
    const auto update = lobby.host.update();
    CHECK(update.status == "A guest left. Waiting for players");
    CHECK(!update.can_start);
    // The leaver's character is gone from the host's preview. The other guest keeps their slot.
    CHECK(update.preview->rules.roster[kTcpArenaSlots[1]] == lobby.setup.rules.roster[kTcpArenaSlots[1]]);
    CHECK(update.preview->rules.roster[kTcpArenaSlots[2]].skin == FakeCharacters::skin(2));

    auto replacement = lobby.guest(3);
    REQUIRE(lobby.host.shows(3));
    CHECK(lobby.host.update().preview->rules.roster[kTcpArenaSlots[1]].skin == FakeCharacters::skin(3));
    auto last = lobby.guest(4);
    check_match(lobby.host, {{second.get(), 2}, {replacement.get(), 3}, {last.get(), 4}});
}

TEST(arena_lobby_seats_a_guest_while_another_is_choosing) {
    InvitationLobby lobby(3);
    std::atomic<bool> chosen{false};
    auto slow = lobby.choosing_guest(&chosen, 1);
    REQUIRE(choosing(*slow));
    auto quick = lobby.guest(2);
    REQUIRE(lobby.host.shows(2));
    CHECK(!lobby.host.finished(0ms) && !slow->finished(0ms));
    chosen = true;
    check_match(lobby.host, {{slow.get(), 1}, {quick.get(), 2}});
}

TEST(arena_lobby_reuses_the_slot_of_a_guest_who_leaves_while_choosing) {
    InvitationLobby lobby(3);
    const std::atomic<bool> never{false};
    auto undecided = lobby.choosing_guest(&never, 1);
    REQUIRE(choosing(*undecided));
    auto seated = lobby.guest(2);
    REQUIRE(lobby.host.shows(2));
    undecided->leave();
    auto replacement = lobby.guest(3);
    check_match(lobby.host, {{seated.get(), 2}, {replacement.get(), 3}});
}

TEST(arena_lobby_delays_token_checks_without_disturbing_a_choosing_guest) {
    InvitationLobby lobby(3);
    std::atomic<bool> chosen{false};
    auto slow = lobby.choosing_guest(&chosen, 1);
    REQUIRE(choosing(*slow));
    const auto token = lobby.invitation.token;
    lobby.invitation.token[0] ^= 1;
    auto intruder = lobby.guest(2);
    REQUIRE(eventually([&] { return lobby.host.update().status == "The guest sent an invalid Arena invitation."; }));
    const auto rejected = Clock::now();
    lobby.invitation.token = token;
    // The slow guest is seated during the delay, and the next token waits for its end.
    chosen = true;
    auto quick = lobby.guest(2);
    REQUIRE(lobby.host.shows(2));
    CHECK(lobby.host.update().preview->rules.roster[kTcpArenaSlots[1]].skin == FakeCharacters::skin(1));
    CHECK(intruder->take() == nullptr);
    check_match(lobby.host, {{slow.get(), 1}, {quick.get(), 2}});
    CHECK(Clock::now() - rejected >= 450ms);
}

TEST(arena_lobby_keeps_the_slot_open_after_an_incompatible_guest) {
    InvitationLobby lobby(3);
    auto seated = lobby.guest(1);
    REQUIRE(lobby.host.shows(2));
    ArenaConnectOptions options;
    options.token = lobby.invitation.token;
    Player outdated(ArenaTransportKind::Enet, false, lobby.invitation.endpoint, Setup{}, 2, options, 'b');
    CHECK(outdated.take() == nullptr);
    // The guest hangs up as soon as it sees the mismatch, sometimes before the host has read its build.
    REQUIRE(eventually([&] {
        const std::string status = lobby.host.update().status;
        return status == "Arena peers use different simulation builds." || status == "Arena peer disconnected during setup.";
    }));
    CHECK(lobby.host.update().connected == 2);
    auto last = lobby.guest(3);
    check_match(lobby.host, {{seated.get(), 1}, {last.get(), 3}});
}

TEST(arena_lobby_over_tcp_replaces_a_seated_guest_who_leaves) {
    const FakeCharacters characters;
    // The host needs an explicit TCP port, so borrow a free number from an ephemeral UDP socket.
    const nf::TcpEndpoint endpoint = make_enet_wire(nf::TcpEndpoint{nf::TcpEndpoint::kLoopback, 0})->bound_endpoint();
    Player host(ArenaTransportKind::Tcp, true, endpoint, match(3), kHostCharacter, {});
    REQUIRE(host.shows(1));
    const auto join = [&](uint32_t character) {
        return std::make_unique<Player>(ArenaTransportKind::Tcp, false, endpoint, Setup{}, character, ArenaConnectOptions{});
    };
    auto first = join(1);
    REQUIRE(host.shows(2));
    first->leave();
    REQUIRE(host.shows(1));
    auto replacement = join(2);
    REQUIRE(host.shows(2));
    auto last = join(3);
    check_match(host, {{replacement.get(), 2}, {last.get(), 3}});
}

namespace {

// Everyone in the same match, on this thread.
using Party = std::vector<std::unique_ptr<NetworkArena>>;

Party connect(int players) {
    InvitationLobby lobby(players);
    std::vector<std::unique_ptr<Player>> guests;
    for (int i = 1; i < players; ++i) {
        guests.push_back(lobby.guest(uint32_t(i)));
        CHECK(lobby.host.shows(i + 1));
    }
    Party party;
    party.push_back(lobby.host.take());
    for (auto& guest : guests) party.push_back(guest->take());
    for (const auto& player : party) {
        if (!player) return {};
    }
    return party;
}

template <typename Condition>
bool lobby_until(Party& party, Condition condition) {
    return eventually([&] {
        for (auto& player : party) {
            if (player && player->in_lobby()) player->poll_lobby(Clock::now());
            else if (player) player->pump_loading();
        }
        return condition();
    });
}

bool all_playing(const Party& party) {
    return std::ranges::none_of(party, [](const auto& player) { return player && player->in_lobby(); });
}

// Runs both sessions through the initial state check, which needs messages in both directions.
void check_session_starts(Party& party) {
    const SimulationHashes hashes{};
    for (auto& player : party) player->session().start(10, hashes, Clock::now());
    CHECK(eventually([&] {
        for (auto& player : party) player->session().poll(Clock::now());
        return std::ranges::all_of(party, [](const auto& player) { return player->session().verified_through().has_value(); });
    }));
}

}  // namespace

TEST(arena_players_stay_connected_and_a_guest_hosts_the_next_match) {
    const FakeCharacters characters;
    auto party = connect(2);
    REQUIRE(party.size() == 2);
    auto& host = *party[0];
    auto& guest = *party[1];
    check_session_starts(party);
    const auto delay = host.setup().input_delay_ticks;

    // The guest quits in the middle of the match. The host sees why and follows.
    guest.enter_lobby(LeaveReason::Quit);
    REQUIRE(eventually([&] { host.pump_loading(); return host.lobby_call() == LobbyCall::Waiting; }));
    CHECK(host.peer_leave_reason() == LeaveReason::Quit);
    host.enter_lobby(LeaveReason::Quit);

    guest.lobby().claim();
    REQUIRE(lobby_until(party, [&] { return host.lobby().owner() == kTcpArenaGuest && guest.lobby().owner() == kTcpArenaGuest; }));
    auto view = rules_as_owner(guest.rules(), guest.lobby().local(), guest.lobby().members());
    CHECK(view.roster[kDefaultHuman].skin == FakeCharacters::skin(1));
    view.score_limit = 25;
    view.scenario = kTeamArenaScenario;
    view.seed = 99;
    view.roster[kDefaultHuman].team = Team::Phoenix;
    view.roster[kDefaultHuman].skin = FakeCharacters::skin(5);  // picked in the setup screen
    view.roster[kDefaultHuman].name_label = 0x105;
    view.roster[kTcpArenaGuest].team = Team::MI6;
    guest.propose(kTcpArenaBotTestMap, view);
    REQUIRE(lobby_until(party, [&] { return all_playing(party); }));
    CHECK(host.setup() == guest.setup());
    CHECK(host.setup().level == kTcpArenaBotTestMap && host.setup().input_delay_ticks == delay);
    CHECK(host.rules().score_limit == 25 && host.rules().seed == 99u);
    CHECK(host.rules().roster[kTcpArenaGuest].skin == FakeCharacters::skin(5));
    CHECK(host.rules().roster[kTcpArenaGuest].team == Team::Phoenix);
    CHECK(host.rules().roster[kDefaultHuman].skin == FakeCharacters::skin(kHostCharacter));
    CHECK(host.lobby_call() == LobbyCall::None && guest.lobby_call() == LobbyCall::None);
    check_session_starts(party);

    // And back again, with the first host.
    host.enter_lobby(LeaveReason::Quit);
    guest.enter_lobby(LeaveReason::Quit);
    host.lobby().claim();
    host.propose(kTcpArenaSkyrail, rules_as_owner(host.rules(), kDefaultHuman, host.lobby().members()));
    REQUIRE(lobby_until(party, [&] { return all_playing(party); }));
    CHECK(host.setup() == guest.setup());
    check_session_starts(party);
}

TEST(arena_lobby_keeps_the_others_when_a_player_disconnects) {
    const FakeCharacters characters;
    auto party = connect(3);
    REQUIRE(party.size() == 3);
    check_session_starts(party);
    // The first guest closes the game. The host notices and takes the other one to the lobby.
    party[1].reset();
    REQUIRE(eventually([&] {
        try {
            party[0]->session().poll(Clock::now());
            return false;
        } catch (const std::runtime_error&) {
            return true;
        }
    }));
    CHECK(party[0]->still_connected());
    party[0]->enter_lobby(LeaveReason::PlayerLeft);
    REQUIRE(eventually([&] { party[2]->pump_loading(); return party[2]->lobby_call() != LobbyCall::None; }));
    party[2]->enter_lobby(LeaveReason::PlayerLeft);
    const unsigned left = slot_bit(kDefaultHuman) | slot_bit(party[2]->session().local_slot());
    REQUIRE(lobby_until(party, [&] { return party[2]->lobby().members() == left; }));

    auto& guest = *party[2];
    guest.lobby().claim();
    REQUIRE(lobby_until(party, [&] { return guest.lobby().owner() == guest.lobby().local(); }));
    guest.propose(kTcpArenaSkyrail, rules_as_owner(guest.rules(), guest.lobby().local(), left));
    REQUIRE(lobby_until(party, [&] { return all_playing(party); }));
    CHECK(party[0]->rules().human_slots() == left);
    party.erase(party.begin() + 1);
    check_session_starts(party);

    // With nobody else left, the connection is over.
    party[0]->enter_lobby(LeaveReason::Quit);
    party[1].reset();
    bool ended = false;
    CHECK(eventually([&] {
        try {
            party[0]->poll_lobby(Clock::now());
        } catch (const std::runtime_error&) {
            ended = true;
        }
        return ended;
    }));
}
