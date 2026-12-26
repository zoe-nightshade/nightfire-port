#pragma once

#include <array>
#include <chrono>
#include <deque>
#include <optional>
#include <vector>

#include "engine/arena_tick_buffer.h"
#include "net/arena_transport.h"

namespace nf::arena_net {

struct Desync {
    uint32_t round;
    uint32_t tick;
    int peer;
    bool initial;
    bool final;
    solo_arena::SimulationHashes local;
    solo_arena::SimulationHashes remote;
};

struct RecordedInput {
    uint32_t tick;
    TickInputs inputs;
};

struct InputWait {
    unsigned missing_peers = 0;
    unsigned pending_sends = 0;
    bool missing_local = false;

    bool blocked() const { return missing_peers || pending_sends || missing_local; }
};

struct PeerTiming {
    uint32_t rtt_samples = 0;
    double mean_rtt_ms = 0.0;
    double jitter_ms = 0.0;
    size_t peak_send_queue = 0;
};

// Drives a host-assigned roster through ready, lockstep play, and unanimous rematch.
// The caller provides monotonic time and owns the transport and the game.
// Rounds are numbered from `previous_round` + 1, so that a later match on the same connection
// can tell its messages from late ones of an earlier match.
class ArenaSession {
public:
    using Time = std::chrono::steady_clock::time_point;
    static constexpr uint32_t kMaxInputLeadTicks = 32;

    ArenaSession(ArenaTransport& transport, int local_slot, unsigned human_slots,
                 uint32_t input_delay_ticks = 0, std::chrono::milliseconds test_send_delay = {},
                 uint32_t previous_round = 0);
    ArenaSession(const ArenaSession&) = delete;
    ArenaSession& operator=(const ArenaSession&) = delete;

    int local_slot() const { return local_slot_; }
    void start(uint32_t first_tick, const solo_arena::SimulationHashes& initial, Time now);
    void poll(Time now);
    // Try sending newly queued input without waiting for the next receive poll.
    void flush(Time now);
    void finish(uint32_t tick, const solo_arena::SimulationHashes& hashes, Time now);
    bool final_verified() const { return final_verified_; }
    // Records a vote while verification is pending and sends it after verification.
    void request_rematch(Time now);
    bool rematch_pending() const { return rematch_requested_; }
    bool rematch_ready() const;
    bool can_submit() const;
    uint32_t next_local_tick() const { return next_local_; }
    uint32_t local_input_lead() const { return next_local_ - next_play_; }
    const PlayerTickInput* pending_local_input(uint32_t tick) const { return buffer_.input_at(tick, local_slot_); }
    InputWait input_wait() const;
    const PeerTiming& peer_timing(int slot) const { return peers_[slot].timing; }
    void submit(const PlayerTickInput& input, Time now);
    // Peers start a round up to one network trip apart. Returns how many ticks this
    // peer should give back because it runs ahead of another, or zero. Only pacing
    // uses it, and a returned amount counts as applied.
    double take_schedule_slip(Time now);
    // The first input tick the local clock has not reached yet. The lead limit can
    // hold next_local_tick() back from it.
    void set_input_clock(uint32_t tick) { input_clock_ = tick; }
    bool ready(uint32_t tick) const;
    void take(uint32_t tick, TickInputs& inputs);
    bool should_hash(uint32_t tick) const;
    void report_hash(uint32_t tick, const solo_arena::SimulationHashes& hashes, Time now);
    std::optional<uint32_t> verified_through() const { return verified_through_; }
    const std::optional<Desync>& desync() const { return desync_; }
    std::vector<RecordedInput> recent_inputs(uint32_t through_tick) const;

private:
    struct Outgoing {
        Message message;
        Time send_at;
    };
    struct PendingInput {
        uint32_t tick;
        PlayerTickInput input;
        Time send_at;
    };
    // Two seconds of input, long enough to average out jitter.
    static constexpr size_t kLeadSamples = 120;
    struct Peer {
        std::deque<Outgoing> outgoing;
        // With input datagrams: everything this peer has not acknowledged.
        std::deque<PendingInput> unacked;
        std::optional<Time> last_batch;
        bool ack_due = false;
        std::array<int32_t, kLeadSamples> leads{};
        size_t lead_samples = 0;
        std::optional<uint32_t> newest_clock;
        std::optional<double> remote_lead;
        Time last_input{};
        Time last_send{};
        std::optional<uint32_t> final_tick;
        std::optional<Message> next_round_ready;
        PeerTiming timing;
        Time next_probe_at{};
        std::optional<Time> probe_sent_at;
        uint32_t probe_id = 0;
        double previous_rtt_ms = 0.0;
        uint32_t next_input = 0;
        uint32_t next_sent = 0;
        uint32_t next_hash = 0;
        bool connected = false;
        bool closed = false;
        bool ready = false;
        bool rematch_received = false;
        bool rematch_sent = false;
        bool probe_queued = false;
        bool reply_queued = false;
    };
    struct Checkpoint {
        uint32_t tick;
        std::optional<solo_arena::SimulationHashes> local;
        std::optional<Time> reported_at;
        std::array<std::optional<solo_arena::SimulationHashes>, solo_arena::kMaxHumans> from_peer{};
        unsigned sent = 0;
    };

    bool remote(int slot) const { return (remote_slots_ & solo_arena::slot_bit(slot)) != 0; }
    void queue(Peer& peer, const Message& message, Time send_at);
    void queue_for_peers(const Message& message, Time send_at);
    void queue_probes(Time now);
    void receive_probe(Peer& peer, const Message& message, Time now);
    void receive_message(int slot, const Message& message, Time now);
    void receive_inputs(int slot, const InputBatch& batch, Time now);
    void receive(int slot, Time now);
    void send_inputs(int slot, Time now);
    static std::optional<double> local_lead(const Peer& peer);
    void discard_leads(Time valid_at);
    void send(int slot, Time now);
    bool started() const { return round_ != previous_round_; }
    bool peer_closed() const;
    Checkpoint& checkpoint(uint32_t tick);
    void verify_checkpoints(Time now);
    void check_progress(Time now);
    void send_rematch_vote(Time now);

    ArenaTransport& transport_;
    const int local_slot_;
    const unsigned remote_slots_;
    const uint32_t input_delay_ticks_;
    const std::chrono::milliseconds test_send_delay_;
    std::array<Peer, solo_arena::kMaxHumans> peers_{};
    solo_arena::ArenaTickBuffer buffer_;
    std::deque<Checkpoint> checkpoints_;
    std::optional<Desync> desync_;
    std::optional<uint32_t> verified_through_;
    static constexpr uint32_t kHistorySize = 256;
    std::array<TickInputs, kHistorySize> history_{};
    uint32_t history_count_ = 0;
    const uint32_t previous_round_;
    uint32_t round_;
    uint32_t first_ = 0;
    uint32_t next_local_ = 0;
    uint32_t next_play_ = 0;
    uint32_t next_hash_ = 0;
    std::optional<uint32_t> final_tick_;
    std::optional<Time> ready_since_;
    Time leads_valid_at_{};
    std::optional<Time> last_poll_;
    uint32_t input_clock_ = 0;
    bool aligned_once_ = false;
    bool final_verified_ = false;
    bool rematch_requested_ = false;
};

}  // namespace nf::arena_net
