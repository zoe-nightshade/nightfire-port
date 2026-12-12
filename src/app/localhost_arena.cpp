#include "app/localhost_arena.h"

#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <deque>
#include <stdexcept>

#include "engine/arena_tick_buffer.h"
#include "engine/player_weapon.h"
#include "engine/resetmap.h"
#include "platform/input_bindings.h"
#include "platform/loopback_socket.h"

namespace nf::solo_arena {
namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr auto kStartupTimeout = 30s;
constexpr auto kInputTimeout = 15s;
constexpr uint32_t kLead = 32;
constexpr uint32_t kProtocol = 0x4e464a02;
constexpr uint32_t kReady = 0x52454144;
constexpr uint32_t kInput = 0x494e5054;
constexpr uint32_t kRematch = 0x52454d41;
constexpr unsigned kHumanSlots = slot_bit(kDefaultHuman) | slot_bit(kLocalhostGuest);
using Packet = std::array<uint8_t, (2 + kActMenuStart + 5) * sizeof(uint32_t)>;

// Little-endian, fixed-length frames. No pointers or native struct layout on the wire.
void put(Packet& packet, size_t word, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) packet[word * 4 + i] = uint8_t(value >> (i * 8));
}

uint32_t get(const Packet& packet, size_t word) {
    uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i) value |= uint32_t(packet[word * 4 + i]) << (i * 8);
    return value;
}

Packet encode_input(uint32_t tick, const PlayerTickInput& input) {
    Packet packet{};
    put(packet, 0, kInput);
    put(packet, 1, tick);
    size_t i = 2;
    for (float action : input.actions) put(packet, i++, std::bit_cast<uint32_t>(action));
    for (float v : {input.yaw, input.pitch, input.zoom_steps}) put(packet, i++, std::bit_cast<uint32_t>(v));
    put(packet, i++, input.pressed);
    put(packet, i, uint32_t(input.weapon));
    return packet;
}

PlayerTickInput decode_input(const Packet& packet) {
    PlayerTickInput input;
    size_t i = 2;
    const auto read_float = [&](float limit) {
        const float v = std::bit_cast<float>(get(packet, i++));
        if (!std::isfinite(v) || std::abs(v) > limit) throw std::runtime_error("Invalid localhost Arena input value.");
        return v;
    };
    for (float& action : input.actions) action = read_float(1.0f);
    input.yaw = read_float(1024.0f);
    input.pitch = read_float(1024.0f);
    input.zoom_steps = read_float(256.0f);
    input.pressed = get(packet, i++);
    const uint32_t weapon = get(packet, i);
    if (input.pressed >= (1u << nf::kPortWeaponWheel) || (weapon != UINT32_MAX && weapon >= kWeaponSlots)) {
        throw std::runtime_error("Invalid localhost Arena input command.");
    }
    input.weapon = weapon == UINT32_MAX ? -1 : int16_t(weapon);
    return input;
}

void handshake(nf::LoopbackSocket& socket, Packet& packet, bool write) {
    const auto deadline = Clock::now() + kStartupTimeout;
    size_t offset = 0;
    while (offset < packet.size()) {
        if (!socket.wait_for(write, deadline)) throw std::runtime_error("Localhost Arena handshake timed out.");
        const auto rest = std::span(packet).subspan(offset);
        const int n = write ? socket.write(rest) : socket.read(rest);
        if (n == 0) throw std::runtime_error("Localhost Arena peer disconnected during setup.");
        if (n > 0) offset += size_t(n);
    }
}

void validate_setup(const LocalhostSetup& setup) {
    if (!ResetMap_IsMultiplayerArena(setup.level) || setup.score_limit < 1 || setup.score_limit > 100 ||
        (setup.test_duel && (setup.level != kLocalhostSkyrail || setup.score_limit != 2))) {
        throw std::runtime_error("Invalid localhost Arena setup.");
    }
}

}  // namespace

struct LocalhostArena::State {
    struct Outgoing {
        Packet packet;
        Clock::time_point send_at;
    };
    nf::LoopbackSocket socket;
    LocalhostSetup setup;
    ArenaTickBuffer buffer;
    std::deque<Outgoing> outgoing;
    Packet incoming{};
    Clock::time_point last_receive{};
    std::chrono::milliseconds delay;
    size_t written = 0;
    size_t received = 0;
    uint32_t first = 0;
    uint32_t next_local = 0;
    uint32_t next_peer = 0;
    uint32_t next_play = 0;
    uint32_t next_unsent = 0;
    int slot;
    bool peer_ready = false;
    bool closed = false;
    bool rematch_requested = false;
    bool rematch_sent = false;
    bool peer_rematch = false;

    State(bool host, uint16_t port, LocalhostSetup selected, unsigned delay_ms)
        : socket(host, port), setup(selected), delay(delay_ms), slot(host ? kDefaultHuman : kLocalhostGuest) {}
};

Rules LocalhostSetup::rules() const {
    Rules result;
    result.seed = seed;
    result.score_limit = score_limit;
    result.roster[kFirstBot].enabled = false;
    result.roster[kLocalhostGuest].enabled = true;
    for (const int slot : {kDefaultHuman, kLocalhostGuest}) {
        result.human_controls[slot] = HumanControlOptions{};
        if (test_duel) result.roster[slot].health = 30;
    }
    return result;
}

LocalhostArena::LocalhostArena(bool host, uint16_t port, LocalhostSetup setup, unsigned delay_ms)
    : state_(std::make_unique<State>(host, port, setup, delay_ms)) {
    State& s = *state_;
    Packet packet{};
    if (host) {
        validate_setup(setup);
        put(packet, 0, kProtocol);
        put(packet, 1, setup.level);
        put(packet, 2, setup.seed);
        put(packet, 3, uint32_t(setup.score_limit));
        put(packet, 4, setup.test_duel ? 1 : 0);
    }
    handshake(s.socket, packet, host);
    if (!host) {
        if (get(packet, 0) != kProtocol || get(packet, 3) > 100 || get(packet, 4) > 1) {
            throw std::runtime_error("Incompatible localhost Arena setup.");
        }
        s.setup = {get(packet, 1), get(packet, 2), int(get(packet, 3)), get(packet, 4) != 0};
        validate_setup(s.setup);
    }
}

LocalhostArena::~LocalhostArena() = default;
const LocalhostSetup& LocalhostArena::setup() const { return state_->setup; }
int LocalhostArena::local_slot() const { return state_->slot; }

void LocalhostArena::start(uint32_t first_tick) {
    State& s = *state_;
    s.peer_ready = false;
    s.rematch_requested = s.rematch_sent = s.peer_rematch = false;
    s.first = s.next_local = s.next_peer = s.next_play = s.next_unsent = first_tick;
    s.buffer.reset(first_tick, kHumanSlots);
    s.last_receive = Clock::now();
    Packet packet{};
    put(packet, 0, kReady);
    put(packet, 1, first_tick);
    s.outgoing.push_back({packet, s.last_receive});
}

void LocalhostArena::request_rematch() {
    State& s = *state_;
    if (s.rematch_requested) return;
    s.rematch_requested = true;
    Packet packet{};
    put(packet, 0, kRematch);
    put(packet, 1, s.first);
    // Order the vote after any input already queued for this round.
    s.outgoing.push_back({packet, Clock::now()});
}

bool LocalhostArena::rematch_pending() const { return state_->rematch_requested; }

bool LocalhostArena::rematch_ready() const { return state_->rematch_sent && state_->peer_rematch; }

void LocalhostArena::poll(bool round_finished) {
    State& s = *state_;
    if (rematch_ready()) return;
    const auto now = Clock::now();
    // A peer can exit as soon as its final tick completes. Drain any remaining input.
    while (!s.closed) {
        const int n = s.socket.read(std::span(s.incoming).subspan(s.received));
        if (n < 0) break;
        if (n == 0) {
            s.closed = true;
            break;
        }
        s.last_receive = now;
        s.received += size_t(n);
        if (s.received != s.incoming.size()) continue;
        s.received = 0;
        const uint32_t tick = get(s.incoming, 1);
        const uint32_t kind = get(s.incoming, 0);
        if (!s.peer_ready && kind == kReady && tick == s.first) {
            s.peer_ready = true;
            continue;
        }
        if (s.peer_ready && !s.peer_rematch && kind == kRematch && tick == s.first) {
            s.peer_rematch = true;
            // A new round's Ready can already be on the stream. Leave it for start().
            if (rematch_ready()) return;
            continue;
        }
        const int peer = s.slot == kDefaultHuman ? kLocalhostGuest : kDefaultHuman;
        if (!s.peer_ready || s.peer_rematch || kind != kInput || tick != s.next_peer ||
            s.buffer.submit(tick, peer, decode_input(s.incoming)) != ArenaTickBuffer::Submit::Accepted) {
            throw std::runtime_error("Unexpected localhost Arena tick or incompatible starting frame.");
        }
        ++s.next_peer;
    }
    if (s.closed) {
        if (round_finished || !ready(s.next_play)) throw std::runtime_error("The other player left the Arena match.");
        return;
    }
    while (!s.outgoing.empty() && now >= s.outgoing.front().send_at) {
        const int n = s.socket.write(std::span(s.outgoing.front().packet).subspan(s.written));
        if (n < 0) break;
        if (n == 0) {
            s.closed = true;
            if (round_finished || !ready(s.next_play)) throw std::runtime_error("The other player left the Arena match.");
            return;
        }
        s.written += size_t(n);
        if (s.written != s.outgoing.front().packet.size()) continue;
        s.written = 0;
        const auto kind = get(s.outgoing.front().packet, 0);
        if (kind == kInput) ++s.next_unsent;
        if (kind == kRematch) s.rematch_sent = true;
        s.outgoing.pop_front();
    }
    if (!round_finished && now - s.last_receive >= kInputTimeout && !ready(s.next_play)) {
        throw std::runtime_error("Timed out waiting for the other player.");
    }
}

bool LocalhostArena::can_submit() const {
    const State& s = *state_;
    return !s.closed && !s.rematch_requested && s.next_local - s.next_play < kLead && s.outgoing.size() < kLead;
}

uint32_t LocalhostArena::next_local_tick() const { return state_->next_local; }

void LocalhostArena::submit(const PlayerTickInput& input) {
    State& s = *state_;
    if (!can_submit()) throw std::runtime_error("Localhost Arena input queue is full.");
    Packet packet = encode_input(s.next_local, input);
    if (s.buffer.submit(s.next_local, s.slot, decode_input(packet)) != ArenaTickBuffer::Submit::Accepted) {
        throw std::runtime_error("Cannot queue local Arena input.");
    }
    ++s.next_local;
    s.outgoing.push_back({packet, Clock::now() + s.delay});
}

bool LocalhostArena::ready(uint32_t tick) const {
    const State& s = *state_;
    // A peer may close after its last tick, so put our input on the wire before consuming it locally.
    return s.peer_ready && tick - s.first < s.next_unsent - s.first && s.buffer.ready(tick);
}

void LocalhostArena::take(uint32_t tick, TickInputs& inputs) {
    State& s = *state_;
    if (s.buffer.take(tick, inputs)) ++s.next_play;
}

}  // namespace nf::solo_arena
