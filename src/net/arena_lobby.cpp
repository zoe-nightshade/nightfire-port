#include "net/arena_lobby.h"

#include <algorithm>
#include <bit>
#include <stdexcept>
#include <utility>

namespace nf::arena_net {

using solo_arena::kDefaultHuman;
using solo_arena::kMaxHumans;
using solo_arena::kNetworkHumanSlots;
using solo_arena::kNoAgent;
using solo_arena::slot_bit;

ArenaLobby::ArenaLobby(int local, unsigned members, const LobbyCharacters& characters, uint32_t match, Hooks hooks)
    : local_(local), members_(members), characters_(characters), match_(match), hooks_(std::move(hooks)) {
    if (!solo_arena::human_slot(local) || !member(local) || !member(kDefaultHuman) || (members & ~solo_arena::kHumanMask)) {
        throw std::runtime_error("Invalid Arena lobby roster.");
    }
    if (host()) broadcast_state();
}

void ArenaLobby::send(int peer, LobbyKind kind, uint32_t a, uint32_t b, const std::array<uint32_t, kLobbyWords>& data) {
    hooks_.send(peer, {kind, match_, a, b, data});
}

void ArenaLobby::broadcast(LobbyKind kind, uint32_t a, uint32_t b, const std::array<uint32_t, kLobbyWords>& data) {
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        if (slot != local_ && member(slot)) send(slot, kind, a, b, data);
    }
}

void ArenaLobby::broadcast_state() {
    std::array<uint32_t, kLobbyWords> data{};
    static_assert(kMaxHumans <= int(kLobbyWords));
    std::ranges::copy(characters_, data.begin());
    broadcast(LobbyKind::State, uint32_t(owner_ + 1), members_, data);
}

void ArenaLobby::claim() {
    if (owner_ != kNoAgent || starting() || claiming_) return;
    notice_.clear();
    if (host()) {
        owner_ = local_;
        broadcast_state();
    } else {
        claiming_ = true;
        send(kDefaultHuman, LobbyKind::Claim);
    }
}

void ArenaLobby::release() {
    if (owner_ != local_ || starting()) return;
    owner_ = kNoAgent;
    if (host()) {
        broadcast_state();
    } else {
        releasing_ = true;
        send(kDefaultHuman, LobbyKind::Release);
    }
}

void ArenaLobby::choose_character(uint32_t character) {
    if (starting() || characters_[local_] == character) return;
    characters_[local_] = character;
    if (host()) broadcast_state();
    else send(kDefaultHuman, LobbyKind::Character, character);
}

void ArenaLobby::propose(const Setup& setup, Time now) {
    if (owner_ != local_ || starting()) return;
    notice_.clear();
    if (host()) {
        offer(setup, now);
        return;
    }
    proposed_ = true;
    const auto packet = encode_setup(setup);
    for (size_t i = 0; i < kSetupParts; ++i) send(kDefaultHuman, LobbyKind::SetupPart, uint32_t(i), 0, setup_part(packet, i));
}

std::optional<Setup> ArenaLobby::assemble(const LobbyMessage& message) {
    if (message.a == 0) next_part_ = 0;
    if (message.a != next_part_ || next_part_ >= kSetupParts) throw std::runtime_error("Unexpected part of an Arena match setup.");
    store_setup_part(parts_, next_part_++, message.data);
    if (next_part_ < kSetupParts) return std::nullopt;
    return decode_setup(parts_);
}

void ArenaLobby::offer(Setup setup, Time now) {
    pending_.reset();
    try {
        hooks_.prepare(setup, members_, characters_);
    } catch (const std::runtime_error& error) {
        cancel(CancelReason::Invalid);
        notice_ = error.what();
        return;
    }
    try {
        hooks_.check(setup);
    } catch (const std::runtime_error& error) {
        cancel(CancelReason::CannotLoad);
        notice_ = error.what();
        return;
    }
    pending_ = setup;
    ++proposal_;
    waiting_ = members_ & ~slot_bit(local_);
    deadline_ = now + kAcceptTimeout;
    const auto packet = encode_setup(setup);
    for (size_t i = 0; i < kSetupParts; ++i) broadcast(LobbyKind::SetupPart, uint32_t(i), proposal_, setup_part(packet, i));
}

void ArenaLobby::accept(int slot) {
    waiting_ &= ~slot_bit(slot);
    if (waiting_) return;
    broadcast(LobbyKind::Start);
    started_ = std::move(pending_);
}

void ArenaLobby::cancel(CancelReason reason) {
    pending_.reset();
    waiting_ = 0;
    owner_ = kNoAgent;
    broadcast(LobbyKind::Cancel, uint32_t(reason));
    broadcast_state();
    cancelled(reason);
}

void ArenaLobby::cancelled(CancelReason reason) {
    pending_.reset();
    proposed_ = false;
    switch (reason) {
        case CancelReason::CannotLoad: notice_ = "A player does not have that map, or has another version of it. Choose another."; break;
        case CancelReason::TimedOut: notice_ = "A player did not answer in time. Try again."; break;
        case CancelReason::PlayerLeft: notice_ = "A player left, so the match did not start."; break;
        case CancelReason::Invalid: notice_ = "These players cannot play that match. Choose other settings."; break;
    }
    // This computer knows exactly what is missing.
    if (!check_error_.empty()) notice_ = std::exchange(check_error_, {});
}

void ArenaLobby::receive_state(const LobbyMessage& message) {
    const int owner = int(message.a) - 1;
    const unsigned members = message.b;
    if ((message.a && (!solo_arena::human_slot(owner) || !(members & slot_bit(owner)))) || (members & ~members_) ||
        !(members & slot_bit(local_)) || !(members & slot_bit(kDefaultHuman))) {
        throw std::runtime_error("Invalid Arena lobby state.");
    }
    if (members != members_ && !starting()) notice_ = "A player left.";
    members_ = members;
    // The host only answers a claim. A state it sent before the claim arrived names no owner.
    if (owner != local_) releasing_ = false;
    if (!releasing_) {
        owner_ = owner;
        if (owner != kNoAgent) claiming_ = false;
    }
    std::copy_n(message.data.begin(), characters_.size(), characters_.begin());
}

void ArenaLobby::receive(int from, const LobbyMessage& message, Time now) {
    if (started_ || message.match != match_ || message.kind == LobbyKind::Leave || !member(from) || from == local_) return;
    if (host()) {
        switch (message.kind) {
            case LobbyKind::Claim:
                if (owner_ == kNoAgent && !pending_) {
                    owner_ = from;
                    notice_.clear();
                }
                broadcast_state();
                return;
            case LobbyKind::Release:
                if (owner_ != from || pending_) return;
                owner_ = kNoAgent;
                broadcast_state();
                return;
            case LobbyKind::Character:
                // The setup everyone is accepting already names the characters.
                if (!pending_) characters_[from] = message.a;
                broadcast_state();
                return;
            case LobbyKind::SetupPart:
                // The rest of a proposal that was cancelled when another player left.
                if (owner_ != from || pending_) return;
                if (auto setup = assemble(message)) offer(std::move(*setup), now);
                return;
            case LobbyKind::Accept:
                if (!pending_ || message.a != proposal_ || !(waiting_ & slot_bit(from))) return;
                if (message.b) accept(from);
                else cancel(CancelReason::CannotLoad);
                return;
            default:
                break;
        }
    } else if (from == kDefaultHuman) {
        switch (message.kind) {
            case LobbyKind::State:
                receive_state(message);
                return;
            case LobbyKind::SetupPart:
                if (auto setup = assemble(message)) {
                    check_error_.clear();
                    try {
                        hooks_.check(*setup);
                        if (setup->rules.human_slots() != members_) throw std::runtime_error("The match setup has other players.");
                    } catch (const std::runtime_error& error) {
                        check_error_ = error.what();
                    }
                    pending_ = std::move(setup);
                    send(kDefaultHuman, LobbyKind::Accept, message.b, check_error_.empty());
                }
                return;
            case LobbyKind::Cancel:
                if (message.a > uint32_t(CancelReason::Invalid)) break;
                owner_ = kNoAgent;
                cancelled(CancelReason(message.a));
                return;
            case LobbyKind::Start:
                if (!pending_ || !check_error_.empty()) break;
                started_ = std::move(pending_);
                return;
            default:
                break;
        }
    }
    throw std::runtime_error("Unexpected Arena lobby message.");
}

void ArenaLobby::remove(int slot) {
    if (!host() || slot == local_ || !member(slot) || started_) return;
    members_ &= ~slot_bit(slot);
    if (owner_ == slot) owner_ = kNoAgent;
    if (pending_) {
        cancel(CancelReason::PlayerLeft);
    } else {
        notice_ = "A player left.";
        broadcast_state();
    }
}

void ArenaLobby::poll(Time now) {
    if (host() && pending_ && now >= deadline_) cancel(CancelReason::TimedOut);
}

namespace {

// Slot order in the owner's view: the owner, then the others in join order.
template <typename Visit>
void each_member(int local, unsigned members, Visit visit) {
    size_t next = 0;
    visit(local, kNetworkHumanSlots[next++]);
    for (const int slot : kNetworkHumanSlots) {
        if (slot != local && (members & slot_bit(slot))) visit(slot, kNetworkHumanSlots[next++]);
    }
}

}  // namespace

solo_arena::Rules rules_as_owner(const solo_arena::Rules& rules, int local, unsigned members) {
    auto view = rules;
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        view.roster[slot] = {};
        view.human_controls[slot].reset();
    }
    each_member(local, members, [&](int slot, int shown) {
        view.roster[shown] = rules.roster[slot];
        view.roster[shown].enabled = true;
    });
    if (!view.team_game() || view.has_opponents()) return view;
    // The only opponents left. Split the players as the team page does.
    const auto team = view.roster[kDefaultHuman].team == solo_arena::Team::None ? solo_arena::Team::MI6 : view.roster[kDefaultHuman].team;
    for (size_t i = 0; i < kNetworkHumanSlots.size(); ++i) {
        auto& player = view.roster[kNetworkHumanSlots[i]];
        if (player.enabled) player.team = i % 2 ? solo_arena::opposing_team(team) : team;
    }
    return view;
}

solo_arena::Rules rules_from_owner(const solo_arena::Rules& view, int local, unsigned members) {
    auto rules = view;
    for (int slot = 0; slot < kMaxHumans; ++slot) rules.roster[slot] = {};
    each_member(local, members, [&](int slot, int shown) {
        rules.roster[slot] = view.roster[shown];
        rules.roster[slot].enabled = true;
    });
    return rules;
}

int player_number(int slot) {
    return int(std::ranges::find(kNetworkHumanSlots, slot) - kNetworkHumanSlots.begin()) + 1;
}

}  // namespace nf::arena_net
