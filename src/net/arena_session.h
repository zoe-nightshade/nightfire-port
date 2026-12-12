#pragma once

#include <array>
#include <chrono>
#include <deque>
#include <optional>

#include "engine/arena_tick_buffer.h"
#include "net/arena_transport.h"

namespace nf::arena_net {

// Drives a host-assigned roster through ready, lockstep play, and unanimous rematch.
// The caller provides monotonic time and owns the transport and the game.
class ArenaSession {
public:
    using Time = std::chrono::steady_clock::time_point;

    ArenaSession(ArenaTransport& transport, int local_slot, unsigned human_slots,
                 std::chrono::milliseconds test_send_delay = {});
    ArenaSession(const ArenaSession&) = delete;
    ArenaSession& operator=(const ArenaSession&) = delete;

    int local_slot() const { return local_slot_; }
    void start(uint32_t first_tick, Time now);
    void poll(Time now, bool round_finished);
    // Try sending newly queued input without waiting for the next receive poll.
    void flush(Time now);
    // The game calls this only once its round has finished.
    void request_rematch(Time now);
    bool rematch_pending() const { return rematch_requested_; }
    bool rematch_ready() const;
    bool can_submit() const;
    uint32_t next_local_tick() const { return next_local_; }
    void submit(const PlayerTickInput& input, Time now);
    bool ready(uint32_t tick) const;
    void take(uint32_t tick, TickInputs& inputs);

private:
    struct Outgoing {
        Message message;
        Time send_at;
    };
    struct Peer {
        std::deque<Outgoing> outgoing;
        Time last_receive{};
        std::optional<uint32_t> next_round_ready;
        uint32_t next_input = 0;
        uint32_t next_sent = 0;
        bool connected = false;
        bool closed = false;
        bool ready = false;
        bool rematch_received = false;
        bool rematch_sent = false;
    };

    bool remote(int slot) const { return (remote_slots_ & solo_arena::slot_bit(slot)) != 0; }
    void queue_for_peers(const Message& message, Time send_at);
    void receive_message(int slot, const Message& message);
    void receive(int slot, Time now);
    void send(int slot, Time now);
    bool peer_closed() const;

    ArenaTransport& transport_;
    const int local_slot_;
    const unsigned remote_slots_;
    const std::chrono::milliseconds test_send_delay_;
    std::array<Peer, solo_arena::kMaxHumans> peers_{};
    solo_arena::ArenaTickBuffer buffer_;
    uint32_t round_ = 0;
    uint32_t first_ = 0;
    uint32_t next_local_ = 0;
    uint32_t next_play_ = 0;
    bool rematch_requested_ = false;
};

}  // namespace nf::arena_net
