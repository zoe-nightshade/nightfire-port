// The lobby between two matches, over an in-memory network.
#include "test_framework.h"

#include <algorithm>
#include <deque>
#include <memory>
#include <stdexcept>

#include "net/arena_lobby.h"

using namespace nf::arena_net;
using namespace nf::solo_arena;
using namespace std::chrono_literals;

namespace {

constexpr uint32_t kMissingMap = 77;
constexpr uint32_t kMatch = 3;

struct Lobbies {
    struct Packet {
        int from;
        int to;
        LobbyMessage message;
    };
    std::array<std::unique_ptr<ArenaLobby>, kMaxHumans> players;
    std::deque<Packet> wire;
    int without_map = kNoAgent;
    ArenaLobby::Time now{};

    explicit Lobbies(unsigned members) {
        const LobbyCharacters characters{10, 11, 12, 13};
        for (int slot = 0; slot < kMaxHumans; ++slot) {
            if (!(members & slot_bit(slot))) continue;
            players[slot] = std::make_unique<ArenaLobby>(slot, members, characters, kMatch, ArenaLobby::Hooks{
                [this, slot](int peer, const LobbyMessage& message) {
                    // Through the real encoding.
                    const auto packet = encode_lobby(slot, peer, message);
                    CHECK(is_lobby_packet(packet) && decode_route(packet) == std::pair(slot, peer));
                    CHECK(decode_lobby(packet) == message);
                    wire.push_back({slot, peer, decode_lobby(packet)});
                },
                [](Setup& setup, unsigned members, const LobbyCharacters& ids) {
                    for (int i = 0; i < kMaxHumans; ++i) {
                        setup.rules.roster[i].enabled = (members & slot_bit(i)) != 0;
                        setup.rules.roster[i].skin = ids[i];
                    }
                },
                [this, slot](const Setup& setup) {
                    if (slot == without_map && setup.level == kMissingMap) throw std::runtime_error("missing map");
                }});
        }
    }
    ArenaLobby& operator[](int slot) { return *players[slot]; }
    bool step() {
        if (wire.empty()) return false;
        const auto packet = wire.front();
        wire.pop_front();
        if (players[packet.to]) players[packet.to]->receive(packet.from, packet.message, now);
        return true;
    }
    void settle() {
        while (step()) {}
    }
};

Setup next_match(uint32_t level = 5) {
    Setup setup;
    setup.level = level;
    setup.rules.seed = 42;
    setup.rules.score_limit = 20;
    setup.rules.friendly_fire = true;
    return setup;
}

constexpr unsigned kThree = 0b0111;

}  // namespace

TEST(arena_next_match_any_player_can_set_it_up) {
    for (int owner = 0; owner < 3; ++owner) {
        Lobbies lobby(kThree);
        lobby[owner].claim();
        lobby.settle();
        for (int slot = 0; slot < 3; ++slot) CHECK(lobby[slot].owner() == owner && !lobby[slot].claiming());
        lobby[owner].propose(next_match(), lobby.now);
        CHECK(lobby[owner].starting());
        lobby.settle();
        for (int slot = 0; slot < 3; ++slot) {
            const auto& started = lobby[slot].started();
            CHECK(started.has_value());
            if (!started) continue;
            CHECK(*started == *lobby[0].started());
            CHECK(started->level == 5 && started->rules.score_limit == 20 && started->rules.friendly_fire);
            CHECK(started->rules.human_slots() == kThree && started->rules.roster[2].skin == 12);
        }
    }
}

TEST(arena_next_match_has_one_owner_when_two_players_ask_at_once) {
    Lobbies lobby(kThree);
    lobby[2].claim();
    lobby[1].claim();
    CHECK(lobby[1].claiming());
    lobby.settle();
    for (int slot = 0; slot < 3; ++slot) CHECK(lobby[slot].owner() == 2 && !lobby[slot].claiming());
    // Only the owner can propose or give up.
    lobby[1].propose(next_match(), lobby.now);
    lobby[1].release();
    lobby[0].claim();
    lobby.settle();
    CHECK(lobby[0].owner() == 2 && !lobby[0].starting());
    lobby[2].release();
    lobby.settle();
    CHECK(lobby[1].owner() == kNoAgent);
    lobby[1].claim();
    lobby.settle();
    CHECK(lobby[2].owner() == 1);
}

TEST(arena_next_match_ignores_an_old_state_after_giving_up) {
    Lobbies lobby(kThree);
    lobby[1].claim();
    lobby.settle();
    // The host repeats that player 1 is the owner while player 1 gives up and asks again.
    lobby[2].choose_character(20);
    CHECK(lobby.step());
    lobby[1].release();
    lobby[1].claim();
    while (lobby.wire.front().to != 1) CHECK(lobby.step());
    CHECK(lobby.step());
    CHECK(lobby[1].owner() == kNoAgent && lobby[1].claiming());
    lobby.settle();
    CHECK(lobby[1].owner() == 1 && lobby[0].owner() == 1 && !lobby[1].claiming());
    CHECK(lobby[1].characters()[2] == 20);
}

TEST(arena_next_match_needs_everyone_to_have_the_map) {
    for (int without = 0; without < 3; ++without) {
        Lobbies lobby(kThree);
        lobby.without_map = without;
        lobby[1].claim();
        lobby.settle();
        lobby[1].propose(next_match(kMissingMap), lobby.now);
        lobby.settle();
        for (int slot = 0; slot < 3; ++slot) {
            CHECK(!lobby[slot].started() && !lobby[slot].starting() && lobby[slot].owner() == kNoAgent);
            CHECK((lobby[slot].notice() == "missing map") == (slot == without));
            CHECK(!lobby[slot].notice().empty());
        }
        // Another map works, with an answer to the first proposal still under way.
        lobby[2].claim();
        lobby.settle();
        lobby[2].propose(next_match(), lobby.now);
        lobby.settle();
        for (int slot = 0; slot < 3; ++slot) CHECK(lobby[slot].started().has_value());
    }
}

TEST(arena_next_match_is_cancelled_when_a_player_leaves_or_does_not_answer) {
    Lobbies lobby(kThree);
    lobby[1].claim();
    lobby.settle();
    lobby[1].propose(next_match(), lobby.now);
    for (size_t i = 0; i < kSetupParts; ++i) CHECK(lobby.step());
    CHECK(lobby[0].starting());
    lobby.players[2].reset();
    lobby[0].remove(2);
    lobby.settle();
    CHECK(!lobby[0].started() && !lobby[1].starting() && lobby[1].members() == 0b0011);

    lobby[0].claim();
    lobby[0].propose(next_match(), lobby.now);
    lobby.wire.clear();
    lobby[0].poll(lobby.now + ArenaLobby::kAcceptTimeout - 1ms);
    CHECK(lobby[0].starting());
    lobby[0].poll(lobby.now + ArenaLobby::kAcceptTimeout);
    CHECK(!lobby[0].starting() && lobby[0].owner() == kNoAgent);
    lobby.settle();
    lobby[1].claim();
    lobby.settle();
    lobby[1].propose(next_match(), lobby.now);
    lobby.settle();
    CHECK(lobby[1].started() && lobby[1].started()->rules.human_slots() == 0b0011);
}

TEST(arena_next_match_frees_the_setup_of_an_owner_who_leaves) {
    Lobbies lobby(kThree);
    lobby[2].claim();
    lobby.settle();
    lobby.players[2].reset();
    lobby[0].remove(2);
    lobby.settle();
    CHECK(lobby[0].owner() == kNoAgent && lobby[1].owner() == kNoAgent && lobby[1].notice() == "A player left.");
}

TEST(arena_next_match_ignores_messages_of_other_matches_and_rejects_forged_ones) {
    Lobbies lobby(kThree);
    lobby.settle();
    lobby[0].receive(1, {LobbyKind::Claim, kMatch - 1}, lobby.now);
    CHECK(lobby[0].owner() == kNoAgent);
    const auto rejects = [&](int to, int from, LobbyMessage message) {
        try {
            lobby[to].receive(from, message, lobby.now);
            return false;
        } catch (const std::runtime_error&) {
            return true;
        }
    };
    CHECK(rejects(1, 2, {LobbyKind::State, kMatch, 0, kThree}));  // only the host decides
    CHECK(rejects(1, 0, {LobbyKind::State, kMatch, 0, 0b0101}));  // without this player
    CHECK(rejects(1, 0, {LobbyKind::State, kMatch, 4, kThree}));  // an owner who is not here
    CHECK(rejects(1, 0, {LobbyKind::Start, kMatch}));
    CHECK(rejects(1, 0, {LobbyKind::SetupPart, kMatch, 3}));
    CHECK(rejects(0, 1, {LobbyKind::Start, kMatch}));
}

TEST(arena_owner_view_puts_the_local_player_first_and_translates_back) {
    Rules rules;
    rules.scenario = kTeamArenaScenario;
    const unsigned members = 0b0111;
    for (int slot = 0; slot < 3; ++slot) {
        rules.roster[slot] = {.enabled = true, .team = slot == 2 ? Team::Phoenix : Team::MI6, .skin = 100u + slot, .health = 50 + 25 * slot};
    }
    rules.roster[3] = {};
    const auto view = rules_as_owner(rules, 2, members);
    CHECK(view.roster[0].skin == 102 && view.roster[2].skin == 100 && view.roster[1].skin == 101);
    CHECK(view.roster[0].team == Team::Phoenix);
    CHECK(rules_from_owner(view, 2, members) == rules);
    // The slots the setup screen fills are contiguous in join order, whoever is left.
    const auto two = rules_as_owner(rules, 1, 0b0011);
    CHECK(two.human_slots() == 0b0101);
    CHECK(two.roster[0].skin == 101 && two.roster[2].skin == 100);
    // Those two were on the same team, and the only bot is off.
    Rules friends = rules;
    for (int slot = kFirstBot; slot < kAgentCount; ++slot) friends.roster[slot].enabled = false;
    const auto split = rules_as_owner(friends, 1, 0b0011);
    CHECK(split.has_opponents() && split.roster[0].team == Team::MI6);
    CHECK(player_number(0) == 1 && player_number(2) == 2 && player_number(1) == 3);
}
