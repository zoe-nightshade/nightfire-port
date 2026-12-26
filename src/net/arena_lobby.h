#pragma once

#include <array>
#include <chrono>
#include <functional>
#include <optional>
#include <string>

#include "net/arena_protocol.h"

namespace nf::arena_net {

enum class LeaveReason : uint32_t { Quit, PlayerLeft, Desync, Error };
enum class CancelReason : uint32_t { CannotLoad, TimedOut, PlayerLeft, Invalid };

using LobbyCharacters = std::array<uint32_t, solo_arena::kMaxHumans>;

// The lobby of players who are already connected, between two matches. Any of them can become the
// owner, who picks the next match. The player who opened the connection (slot 0) relays all
// traffic, so their computer also decides who the owner is and whether everyone can start. That
// gives them no say in the match itself.
//
// Knows neither sockets nor the game: `send` queues a message for a peer, `prepare` completes a
// proposal with what the owner does not decide, and `check` throws if this computer cannot play it.
class ArenaLobby {
public:
    using Time = std::chrono::steady_clock::time_point;
    struct Hooks {
        std::function<void(int peer, const LobbyMessage&)> send;
        std::function<void(Setup&, unsigned members, const LobbyCharacters&)> prepare;
        std::function<void(const Setup&)> check;
    };
    static constexpr auto kAcceptTimeout = std::chrono::seconds(30);

    ArenaLobby(int local, unsigned members, const LobbyCharacters& characters, uint32_t match, Hooks hooks);

    int local() const { return local_; }
    unsigned members() const { return members_; }
    const LobbyCharacters& characters() const { return characters_; }
    // The player setting up the next match, or kNoAgent.
    int owner() const { return owner_; }
    // Asked to be the owner and not answered yet. The host may still be in the results screen.
    bool claiming() const { return claiming_; }
    // A setup is on its way to the players, or waiting for all of them to accept it.
    bool starting() const { return proposed_ || pending_.has_value(); }
    // The last thing that happened, for the player. Empty when there is nothing to say.
    const std::string& notice() const { return notice_; }
    void set_notice(std::string text) { notice_ = std::move(text); }

    void claim();
    void release();
    void choose_character(uint32_t character);
    // Only the owner. The setup must already be valid here.
    void propose(const Setup& setup, Time now);
    void receive(int from, const LobbyMessage& message, Time now);
    // Host only: a player's connection ended.
    void remove(int slot);
    void poll(Time now);
    // Set once, when everyone accepted. The lobby is over then.
    const std::optional<Setup>& started() const { return started_; }

private:
    bool host() const { return local_ == solo_arena::kDefaultHuman; }
    bool member(int slot) const { return (members_ & solo_arena::slot_bit(slot)) != 0; }
    void send(int peer, LobbyKind kind, uint32_t a = 0, uint32_t b = 0, const std::array<uint32_t, kLobbyWords>& data = {});
    void broadcast(LobbyKind kind, uint32_t a = 0, uint32_t b = 0, const std::array<uint32_t, kLobbyWords>& data = {});
    void broadcast_state();
    void receive_state(const LobbyMessage& message);
    // The whole setup, once its last part arrives.
    std::optional<Setup> assemble(const LobbyMessage& message);
    void offer(Setup setup, Time now);
    void accept(int slot);
    void cancel(CancelReason reason);
    void cancelled(CancelReason reason);

    const int local_;
    unsigned members_;
    LobbyCharacters characters_;
    const uint32_t match_;
    Hooks hooks_;
    int owner_ = solo_arena::kNoAgent;
    bool claiming_ = false;
    bool releasing_ = false;  // until the host confirms. An older state can still name this player.
    bool proposed_ = false;
    std::string notice_;
    std::string check_error_;
    SetupPacket parts_{};
    size_t next_part_ = 0;
    std::optional<Setup> pending_;
    std::optional<Setup> started_;
    uint32_t proposal_ = 0;
    unsigned waiting_ = 0;
    Time deadline_{};
};

// The setup screens show the local player in slot 0 and the others in join order. These translate
// a roster between that view and the real slots. Both keep the bots and all other rules.
solo_arena::Rules rules_as_owner(const solo_arena::Rules& rules, int local, unsigned members);
solo_arena::Rules rules_from_owner(const solo_arena::Rules& view, int local, unsigned members);
// 1 for the player who opened the connection, then in join order.
int player_number(int slot);

}  // namespace nf::arena_net
