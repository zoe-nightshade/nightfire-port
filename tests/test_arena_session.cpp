#include "test_framework.h"

#include <algorithm>
#include <bit>
#include <limits>
#include <memory>
#include <random>
#include <stdexcept>
#include <string_view>

#include "app/arena_diagnostics.h"
#include "app/arena_look_preview.h"
#include "app/arena_pacing.h"
#include "app/arena_state_history.h"
#include "net/arena_input_delay.h"
#include "net/arena_session.h"
#include "platform/tcp_endpoint.h"

namespace {

using namespace nf::arena_net;
using nf::solo_arena::kMaxHumans;
using nf::solo_arena::slot_bit;
using namespace std::chrono_literals;

struct MemoryNetwork {
    struct Delivery {
        ArenaSession::Time at;
        TransportEvent event;
    };
    struct Link {
        std::deque<Delivery> incoming;
        std::chrono::milliseconds input_delay{};
        std::chrono::milliseconds probe_delay{};
        bool blocked = false;
    };

    ArenaSession::Time now{};
    std::array<std::array<Link, kMaxHumans>, kMaxHumans> links;

    void deliver(int from, int to, TransportEvent event, std::chrono::milliseconds delay = {}) {
        auto& incoming = links[from][to].incoming;
        auto at = now + delay;
        if (!incoming.empty()) at = std::max(at, incoming.back().at);
        incoming.push_back({at, event});
    }
};

class MemoryTransport final : public ArenaTransport {
public:
    MemoryTransport(MemoryNetwork& network, int slot) : network_(network), slot_(slot) {}

    std::optional<TransportEvent> receive(int peer) override {
        auto& incoming = network_.links[peer][slot_].incoming;
        if (incoming.empty() || incoming.front().at > network_.now) return std::nullopt;
        const auto event = incoming.front().event;
        incoming.pop_front();
        return event;
    }

    Send send(int peer, const Message& message) override {
        const auto& link = network_.links[slot_][peer];
        if (link.blocked) return Send::Blocked;
        auto delay = 0ms;
        if (message.kind == MessageKind::Input) delay = link.input_delay;
        if (message.kind == MessageKind::Ping || message.kind == MessageKind::Pong) delay = link.probe_delay;
        network_.deliver(slot_, peer, {TransportEvent::Kind::Message, message}, delay);
        return Send::Sent;
    }

private:
    MemoryNetwork& network_;
    int slot_;
};

struct Sessions {
    MemoryNetwork network;
    std::array<std::unique_ptr<MemoryTransport>, kMaxHumans> transport{};
    std::array<std::unique_ptr<ArenaSession>, kMaxHumans> participants{};

    explicit Sessions(unsigned slots, uint32_t input_delay_ticks = 0) {
        for (int slot = 0; slot < kMaxHumans; ++slot) {
            if (!(slots & slot_bit(slot))) continue;
            transport[slot] = std::make_unique<MemoryTransport>(network, slot);
            participants[slot] = std::make_unique<ArenaSession>(*transport[slot], slot, slots, input_delay_ticks);
            for (int peer = 0; peer < kMaxHumans; ++peer) {
                if (slot != peer && (slots & slot_bit(peer))) {
                    network.deliver(peer, slot, {TransportEvent::Kind::Connected});
                }
            }
        }
    }

    ArenaSession& operator[](int slot) { return *participants[slot]; }

    void start(uint32_t first) {
        for (const auto& participant : participants) {
            if (participant) participant->start(first, {}, network.now);
        }
    }

    void pump() {
        for (const auto& participant : participants) {
            if (participant) participant->poll(network.now);
        }
    }
};

template <class Action>
bool reports_error(Action action, std::string_view expected) {
    try {
        action();
    } catch (const std::runtime_error& error) {
        return std::string_view(error.what()).find(expected) != std::string_view::npos;
    }
    return false;
}

}  // namespace

TEST(arena_diagnostics_measures_overlapping_tick_blockers_without_double_counting) {
    ArenaRoundDiagnostics stats;
    const ArenaSession::Time start{};
    stats.observe_wait(start, {.missing_peers = slot_bit(2)});
    stats.observe_wait(start + 10ms, {.missing_peers = slot_bit(2) | slot_bit(3), .pending_sends = slot_bit(1)});
    stats.observe_wait(start + 24ms, {.missing_peers = slot_bit(3)});
    stats.observe_wait(start + 30ms, {});
    stats.observe_wait(start + 35ms, {.missing_local = true});
    stats.observe_wait(start + 40ms, {});
    CHECK(stats.stalls == 2);
    CHECK(stats.total_stall == 35ms);
    CHECK(stats.longest_stall == 30ms);
    CHECK(stats.missing_input[2] == 24ms);
    CHECK(stats.missing_input[3] == 20ms);
    CHECK(stats.pending_send[1] == 14ms);
    CHECK(stats.missing_local == 5ms);
}

TEST(arena_diagnostics_measures_only_consumed_local_captures_across_tick_wrap) {
    ArenaRoundDiagnostics stats;
    const ArenaSession::Time start{};
    constexpr auto first = std::numeric_limits<uint32_t>::max() - 1;
    stats.record_capture(first + 3, start);
    stats.record_consumption(first, start);
    stats.record_consumption(first + 1, start + 17ms);
    stats.record_consumption(first + 2, start + 34ms);
    CHECK(stats.input_samples == 0);
    stats.record_consumption(first + 3, start + 51ms);
    stats.record_consumption(first + 3, start + 60ms);

    stats.record_capture(first + 4, start + 60ms);
    stats.record_consumption(first + 4, start + 70ms);
    stats.record_capture(first + 5, start + 70ms);
    stats.record_consumption(first + 5, start + 3309ms);
    stats.record_capture(first + 6, start + 3309ms);
    CHECK(stats.input_samples == 3);
    CHECK(stats.latency_percentile_ms(50) == 51);
    CHECK(stats.latency_percentile_ms(95) == 3200);
    CHECK(stats.input_latency_max == 3239ms);
    CHECK(stats.input_latency_total == 3300ms);
}

TEST(arena_diagnostics_counts_overdue_intervals_once_until_catch_up) {
    ArenaRoundDiagnostics stats;
    using nf::solo_arena::ArenaPacing;
    const ArenaSession::Time start{};
    const ArenaPacing pacing(start, 3);
    const auto period = std::chrono::ceil<ArenaRoundDiagnostics::Duration>(ArenaPacing::TickDuration{1});
    stats.record_tick(1, pacing.deadline(3), start, start + 1ms);
    stats.record_tick(4, pacing.deadline(4), start + 80ms, start + 81ms);
    stats.record_tick(3, pacing.deadline(5), start + 81ms, start + 83ms);
    stats.record_tick(2, pacing.deadline(6), start + 83ms, start + 84ms);
    stats.record_tick(1, pacing.deadline(7), start + 84ms, start + 85ms);
    stats.record_tick(1, pacing.deadline(8), start + 85ms, start + 86ms);
    const auto first_catchup = start + 85ms - (pacing.deadline(4) + period);
    CHECK(stats.behind_schedule == first_catchup);
    CHECK(stats.longest_catchup == first_catchup);
    stats.record_behind(pacing.deadline(9), start + 125ms);
    CHECK(stats.behind_schedule == first_catchup + (start + 125ms - (pacing.deadline(9) + period)));
    CHECK(stats.longest_catchup == first_catchup);
    CHECK(stats.schedule_lag_max == start + 80ms - pacing.deadline(4));
    CHECK(stats.tick_processing_total == 7ms);
    CHECK(stats.tick_processing_max == 2ms);
    CHECK(stats.input_lead_total == 12);
    CHECK(stats.input_lead_counts[1] == 3);
    CHECK(stats.input_lead_counts[2] == 1);
    CHECK(stats.input_lead_counts[3] == 1);
    CHECK(stats.input_lead_counts[4] == 1);
}

TEST(arena_session_measures_round_trip_latency_and_jitter_per_peer) {
    Sessions sessions(slot_bit(0) | slot_bit(2));
    sessions.network.links[0][2].probe_delay = 5ms;
    sessions.network.links[2][0].probe_delay = 10ms;
    sessions.start(1);
    sessions.pump();
    sessions.pump();
    sessions.pump();
    const ArenaSession::Time start{};
    const auto pump_at = [&](std::chrono::milliseconds at) {
        sessions.network.now = start + at;
        sessions.pump();
    };
    pump_at(5ms);
    pump_at(10ms);
    pump_at(15ms);
    CHECK(sessions[0].peer_timing(2).rtt_samples == 1);
    CHECK(sessions[0].peer_timing(2).mean_rtt_ms == 15.0);
    sessions.network.links[0][2].probe_delay = 20ms;
    pump_at(1s);
    pump_at(1010ms);
    pump_at(1020ms);
    pump_at(1030ms);
    for (int slot : {0, 2}) {
        const auto& timing = sessions[slot].peer_timing(2 - slot);
        CHECK(timing.rtt_samples == 2);
        CHECK(timing.mean_rtt_ms == 22.5);
        CHECK(timing.jitter_ms == 15.0);
    }
    const Message invalid_pong{MessageKind::Pong, 2, 2, {}};
    sessions.network.deliver(2, 0, {TransportEvent::Kind::Message, invalid_pong});
    sessions.pump();
    CHECK(sessions[0].peer_timing(2).rtt_samples == 2);
}

TEST(arena_pacing_keeps_60_hz_at_different_render_rates) {
    using nf::solo_arena::ArenaPacing;
    using Clock = std::chrono::steady_clock;
    ArenaPacing pacing({}, 100);
    for (const int fps : {30, 45, 60, 120}) {
        uint32_t next_tick = 100;
        for (int frame = 0; frame < fps; ++frame) {
            const auto time = std::chrono::ceil<Clock::duration>(std::chrono::duration<double>(double(frame) / fps));
            next_tick += pacing.budget(Clock::time_point{} + time, next_tick);
        }
        // The last frame at 30 or 45 Hz can precede the last tick of the second.
        next_tick += pacing.budget(Clock::time_point{} + 999ms, next_tick);
        CHECK(next_tick == 160);
    }
}

TEST(arena_mouse_preview_reconciles_consumed_inputs_and_clears_look_on_view_changes) {
    using nf::solo_arena::ArenaLookPreview;
    Sessions sessions(slot_bit(0) | slot_bit(2));
    constexpr uint32_t first = UINT32_MAX;
    constexpr float vertical = 1.5707964f;
    sessions.start(first);
    sessions.pump();
    sessions.pump();
    ArenaLookPreview preview;
    preview.update(first, 0, true, true, false, 1.0f);

    PlayerTickInput look;
    look.yaw = 0.25f;
    look.pitch = 0.5f;
    look.mouse_aim_scale = 0.5f;
    sessions[0].submit(look, sessions.network.now);
    look.yaw = 0.125f;
    look.pitch = -0.125f;
    sessions[0].submit(look, sessions.network.now);
    sessions[2].submit({}, sessions.network.now);
    sessions.pump();
    sessions.pump();

    auto offset = preview.offset(sessions[0], first, 1.5f, {}, {.yaw = 0.125f});
    CHECK(offset.yaw == 0.5f);
    CHECK_NEAR(1.5f + offset.pitch, vertical - 0.125f, 1e-6);
    TickInputs inputs;
    CHECK(sessions[0].ready(first));
    sessions[0].take(first, inputs);
    CHECK(inputs[0].yaw == 0.25f);
    offset = preview.offset(sessions[0], 0, vertical, {}, {.yaw = 0.125f});
    CHECK(offset.yaw == 0.25f);
    CHECK_NEAR(vertical + offset.pitch, vertical - 0.125f, 1e-6);

    preview.update(1, 0, true, true, true, 2.0f);
    CHECK(preview.offset(sessions[0], 0, 0.0f, {}, {}).yaw == 0.03125f);
    preview.update(1, 0, false, false, false, 1.0f);
    CHECK(!preview.active());
    preview.update(1, 0, true, true, false, 1.0f);
    CHECK(preview.offset(sessions[0], 0, 0.0f, {}, {}).yaw == 0.0f);
    sessions[0].submit(look, sessions.network.now);
    CHECK(preview.offset(sessions[0], 0, 0.0f, {}, {}).yaw == look.yaw);
    preview.update(2, 1, true, true, false, 1.0f);
    CHECK(preview.offset(sessions[0], 0, 0.0f, {}, {}).yaw == 0.0f);
}

TEST(arena_pacing_keeps_missing_ticks_due_and_bounds_catch_up) {
    using nf::solo_arena::ArenaPacing;
    Sessions sessions(slot_bit(0) | slot_bit(2));
    constexpr uint32_t first = UINT32_MAX - 2;
    sessions.start(first);
    sessions.pump();
    sessions.pump();
    ArenaPacing pacing(sessions.network.now, first);
    CHECK(pacing.budget(sessions.network.now, first) == 1);
    sessions.network.now += 105ms;  // Seven due ticks, with a four-tick work limit.
    CHECK(pacing.budget(sessions.network.now, first) == ArenaPacing::kMaxBatch);
    for (uint32_t n = 0; n < 7; ++n) sessions[0].submit({}, sessions.network.now);
    sessions.pump();
    CHECK(!sessions[0].ready(first));
    for (uint32_t n = 0; n < 7; ++n) {
        PlayerTickInput input{};
        input.yaw = float(n);
        sessions[2].submit(input, sessions.network.now);
    }
    sessions.pump();
    sessions.pump();
    uint32_t next_tick = first;
    for (const uint32_t expected : {4u, 3u}) {
        const uint32_t budget = pacing.budget(sessions.network.now, next_tick);
        CHECK(budget == expected);
        for (uint32_t n = 0; n < budget; ++n, ++next_tick) {
            CHECK(sessions[0].ready(next_tick));
            TickInputs inputs;
            sessions[0].take(next_tick, inputs);
            CHECK(inputs[2].yaw == float(next_tick - first));
        }
    }
    CHECK(pacing.budget(sessions.network.now, next_tick) == 0);
}

TEST(arena_input_delay_primes_neutral_ticks_and_buffers_sampled_inputs) {
    using nf::solo_arena::ArenaPacing;
    constexpr uint32_t first = UINT32_MAX - 1;
    for (const uint32_t delay : {0u, 2u, 3u}) {
        Sessions sessions(slot_bit(0) | slot_bit(2), delay);
        sessions.network.links[2][0].input_delay = 40ms;
        sessions.start(first);
        CHECK(!sessions[0].ready(first));
        CHECK(sessions[0].next_local_tick() == first + delay);
        sessions.pump();
        sessions.pump();
        ArenaPacing pacing(sessions.network.now, first, delay);
        CHECK(pacing.input_budget(sessions.network.now, sessions[0].next_local_tick()) == 1);
        PlayerTickInput guest;
        guest.actions[kActFire] = 1.0f;
        sessions[0].submit({}, sessions.network.now);
        sessions[2].submit(guest, sessions.network.now);
        CHECK(pacing.input_budget(sessions.network.now, sessions[0].next_local_tick()) == 0);
        sessions.pump();
        for (uint32_t offset = 0; offset < delay; ++offset) {
            TickInputs inputs;
            CHECK(sessions[0].ready(first + offset));
            sessions[0].take(first + offset, inputs);
            CHECK(inputs == TickInputs{});
        }
        const auto due = std::chrono::ceil<ArenaSession::Time::duration>(ArenaPacing::TickDuration(delay));
        sessions.network.now += due;
        sessions.pump();
        CHECK(pacing.budget(sessions.network.now, first + delay) == 1);
        CHECK(sessions[0].ready(first + delay) == (due >= 40ms));
        sessions.network.now += 40ms;
        sessions.pump();
        TickInputs actual;
        CHECK(sessions[0].ready(first + delay));
        sessions[0].take(first + delay, actual);
        CHECK(actual[2] == guest);
        CHECK(!sessions[0].ready(first + delay + 1));
    }
}

TEST(arena_input_delay_counts_neutral_and_sampled_ticks_against_the_lead_limit) {
    Sessions sessions(slot_bit(0) | slot_bit(2), kMaxInputDelayTicks);
    sessions.start(1);
    sessions.pump();
    sessions.pump();
    CHECK(sessions[0].local_input_lead() == kMaxInputDelayTicks);
    for (uint32_t lead = kMaxInputDelayTicks; lead < ArenaSession::kMaxInputLeadTicks; ++lead) {
        CHECK(sessions[0].can_submit());
        sessions[0].submit({}, sessions.network.now);
    }
    CHECK(!sessions[0].can_submit());
    CHECK(sessions[0].local_input_lead() == ArenaSession::kMaxInputLeadTicks);
    TickInputs inputs;
    sessions[0].take(1, inputs);
    CHECK(sessions[0].can_submit());
}

TEST(arena_input_delay_ends_the_round_if_a_peer_leaves_during_the_neutral_prefix) {
    Sessions sessions(slot_bit(0) | slot_bit(2), 3);
    sessions.start(1);
    sessions.pump();
    sessions.pump();
    CHECK(sessions[0].ready(1));
    sessions.network.deliver(2, 0, {TransportEvent::Kind::Disconnected});
    CHECK(reports_error([&] { sessions[0].poll(sessions.network.now); }, "left the Arena"));
}

TEST(arena_session_exchanges_four_participants_inputs_with_asymmetric_latency) {
    Sessions sessions(nf::solo_arena::kHumanMask);
    sessions.network.links[3][0].input_delay = 70ms;
    const uint32_t first = UINT32_MAX;
    sessions.start(first);
    sessions.pump();
    sessions.pump();
    TickInputs expected;
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        expected[slot].yaw = float(slot + 1);
        sessions[slot].submit(expected[slot], sessions.network.now);
        sessions[slot].submit({}, sessions.network.now);
    }
    for (int i = 0; i < 3; ++i) sessions.pump();
    CHECK(!sessions[0].ready(first));
    CHECK(sessions[0].input_wait().missing_peers == slot_bit(3));
    CHECK(!sessions[0].input_wait().pending_sends);
    CHECK(sessions[1].ready(first));
    sessions.network.now += 69ms;
    sessions.pump();
    CHECK(!sessions[0].ready(first));
    sessions.network.now += 1ms;
    sessions.pump();
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        TickInputs frame;
        CHECK(!sessions[slot].ready(0));
        CHECK(sessions[slot].ready(first));
        sessions[slot].take(first, frame);
        CHECK(frame == expected);
        CHECK(sessions[slot].ready(0));
        sessions[slot].take(0, frame);
        CHECK(frame == TickInputs{});
    }
}

// Reliable messages stay ordered. Input datagrams go through the wire encoding
// and can be lost, repeated, or overtaken.
struct DatagramNetwork {
    struct Condition {
        double loss = 0.0;
        double duplicate = 0.0;
        std::chrono::milliseconds delay{};
        std::chrono::milliseconds jitter{};
        std::chrono::milliseconds reliable_delay{};
    };
    struct Packet {
        ArenaSession::Time at;
        std::vector<uint8_t> bytes;
    };
    MemoryNetwork messages;
    std::array<std::array<std::vector<Packet>, kMaxHumans>, kMaxHumans> packets;
    Condition condition;
    std::mt19937 random{7};
    size_t largest = 0;
    size_t sent = 0;

    bool chance(double probability) { return std::uniform_real_distribution<>(0.0, 1.0)(random) < probability; }
    void deliver(int from, int to, const std::vector<uint8_t>& bytes) {
        ++sent;
        largest = std::max(largest, bytes.size());
        if (chance(condition.loss)) return;
        for (int copies = 1 + chance(condition.duplicate); copies > 0; --copies) {
            const auto extra = std::chrono::milliseconds(random() % (condition.jitter.count() + 1));
            packets[from][to].push_back({messages.now + condition.delay + extra, bytes});
        }
    }
};

class DatagramTransport final : public ArenaTransport {
public:
    DatagramTransport(DatagramNetwork& network, int slot) : network_(network), slot_(slot) {}

    std::optional<TransportEvent> receive(int peer) override {
        auto& packets = network_.packets[peer][slot_];
        const auto due = std::ranges::find_if(packets, [&](const auto& packet) { return packet.at <= network_.messages.now; });
        if (due != packets.end()) {
            TransportEvent event{TransportEvent::Kind::Inputs};
            event.inputs = decode_input_batch(due->bytes);
            packets.erase(due);
            // A connection is always announced first.
            if (connected_ & slot_bit(peer)) return event;
        }
        auto& incoming = network_.messages.links[peer][slot_].incoming;
        if (incoming.empty() || incoming.front().at > network_.messages.now) return std::nullopt;
        const auto event = incoming.front().event;
        incoming.pop_front();
        if (event.kind == TransportEvent::Kind::Connected) connected_ |= slot_bit(peer);
        return event;
    }
    Send send(int peer, const Message& message) override {
        CHECK(message.kind != MessageKind::Input);
        network_.messages.deliver(slot_, peer, {TransportEvent::Kind::Message, message}, network_.condition.reliable_delay);
        return Send::Sent;
    }
    bool input_datagrams() const override { return true; }
    size_t send_inputs(int peer, const InputBatch& batch) override {
        size_t encoded = 0;
        network_.deliver(slot_, peer, encode_input_batch(slot_, peer, batch, &encoded));
        return encoded;
    }

private:
    DatagramNetwork& network_;
    int slot_;
    unsigned connected_ = 0;
};

// Plays a round on a 1 ms clock, with 60 Hz input on each peer's own timeline.
struct DatagramMatch {
    DatagramNetwork network;
    std::array<std::unique_ptr<DatagramTransport>, kMaxHumans> transport{};
    std::array<std::unique_ptr<ArenaSession>, kMaxHumans> sessions{};
    std::array<std::optional<nf::solo_arena::ArenaPacing>, kMaxHumans> pacing{};
    std::array<std::vector<TickInputs>, kMaxHumans> played{};
    std::array<uint32_t, kMaxHumans> stalled_ms{};
    std::array<ArenaSession::Time, kMaxHumans> loaded_at{};
    std::array<bool, kMaxHumans> started{};
    std::array<double, kMaxHumans> slipped{};
    int frozen = -1;
    std::vector<int> slots;
    uint32_t first;
    uint32_t delay;
    bool align = true;

    DatagramMatch(unsigned mask, uint32_t first_tick, uint32_t input_delay) : first(first_tick), delay(input_delay) {
        for (int slot = 0; slot < kMaxHumans; ++slot) {
            if (!(mask & slot_bit(slot))) continue;
            slots.push_back(slot);
            transport[slot] = std::make_unique<DatagramTransport>(network, slot);
            sessions[slot] = std::make_unique<ArenaSession>(*transport[slot], slot, mask, input_delay);
            for (int peer = 0; peer < kMaxHumans; ++peer) {
                if (slot != peer && (mask & slot_bit(peer))) network.messages.deliver(peer, slot, {TransportEvent::Kind::Connected});
            }
        }
    }

    static PlayerTickInput sample(int slot, uint32_t tick) {
        PlayerTickInput input;
        input.yaw = float(int32_t(tick % 97)) * 0.125f + float(slot);
        input.actions[kActFire] = float((tick / 7 + uint32_t(slot)) % 2);
        input.pressed = tick % 5;
        return input;
    }

    // Returns whether every peer verified the same final result.
    bool run(uint32_t ticks, std::chrono::milliseconds limit) {
        auto& now = network.messages.now;
        const auto end = now + limit;
        for (; now < end; now += 1ms) {
            bool verified = true;
            for (const int slot : slots) {
                if (slot == frozen) {
                    verified = false;
                    continue;
                }
                auto& session = *sessions[slot];
                if (!started[slot]) {
                    verified = false;
                    if (now < loaded_at[slot]) continue;
                    session.start(first, {}, now);
                    started[slot] = true;
                }
                session.poll(now);
                verified = verified && session.final_verified();
                if (played[slot].size() == ticks) continue;
                auto& clock = pacing[slot];
                if (!clock && session.can_submit()) clock.emplace(now, first, delay);
                if (!clock) continue;
                clock->advance(now);
                session.set_input_clock(clock->scheduled_input_tick(now));
                for (auto n = clock->input_budget(now, session.next_local_tick()); n && session.can_submit(); --n) {
                    session.submit(sample(slot, session.next_local_tick()), now);
                }
                session.flush(now);
                if (align) {
                    const double slip = session.take_schedule_slip(now);
                    slipped[slot] += slip;
                    clock->slip(slip);
                }
                uint32_t next = first + uint32_t(played[slot].size());
                for (auto n = clock->budget(now, next); n && played[slot].size() < ticks; --n, ++next) {
                    if (!session.ready(next)) {
                        ++stalled_ms[slot];
                        break;
                    }
                    session.take(next, played[slot].emplace_back());
                    if (played[slot].size() == ticks) session.finish(next, {}, now);
                    else if (session.should_hash(next)) session.report_hash(next, {}, now);
                }
            }
            if (verified) return true;
        }
        return false;
    }

    bool played_expected_inputs() const {
        for (const int slot : slots) {
            for (size_t i = 0; i < played[slot].size(); ++i) {
                for (const int from : slots) {
                    const auto expected = i < delay ? PlayerTickInput{} : sample(from, first + uint32_t(i));
                    if (played[slot][i][from] != expected) return false;
                }
            }
        }
        return true;
    }
};

TEST(arena_input_batches_round_trip_within_a_datagram_and_reject_truncation) {
    InputBatch batch{3, UINT32_MAX - 1, 41, 77, -24};
    for (uint32_t i = 0; i < 40; ++i) batch.inputs.push_back(DatagramMatch::sample(2, i));
    size_t encoded = 0;
    const auto packet = encode_input_batch(2, 1, batch, &encoded);
    CHECK(encoded == 40 && packet.size() <= kMaxInputBatchBytes);
    CHECK((decode_batch_route(packet) == std::pair{2, 1}));
    CHECK(decode_input_batch(packet) == batch);
    for (size_t size = 0; size < packet.size(); ++size) {
        CHECK(reports_error([&] { (void)decode_input_batch(std::span(packet).first(size)); }, "Arena input batch"));
    }
    // Input that changes in every field still fits, as a shorter prefix.
    for (size_t i = 0; i < batch.inputs.size(); ++i) {
        auto& input = batch.inputs[i];
        for (float& action : input.actions) action = i % 2 ? 0.25f : 0.75f;
        input.pitch = input.zoom_steps = float(i);
        input.mouse_aim_scale = 1.0f + float(i % 3);
        input.weapon = int16_t(i % 4);
    }
    const auto dense = encode_input_batch(2, 1, batch, &encoded);
    CHECK(encoded > 0 && encoded < 40 && dense.size() <= kMaxInputBatchBytes);
    const auto prefix = decode_input_batch(dense);
    CHECK(prefix.inputs.size() == encoded);
    CHECK(std::equal(prefix.inputs.begin(), prefix.inputs.end(), batch.inputs.begin()));
}

TEST(arena_session_plays_identical_inputs_over_lossy_reordered_datagrams) {
    for (const unsigned mask : {slot_bit(0) | slot_bit(2), unsigned(nf::solo_arena::kHumanMask)}) {
        DatagramMatch match(mask, UINT32_MAX - 200, 9);
        match.network.condition = {.loss = 0.2, .duplicate = 0.2, .delay = 60ms, .jitter = 60ms, .reliable_delay = 90ms};
        CHECK(match.run(610, 30s));
        CHECK(match.played_expected_inputs());
        CHECK(match.network.largest <= kMaxInputBatchBytes);
        for (const int slot : match.slots) CHECK(match.played[slot].size() == 610);
    }
}

TEST(arena_session_keeps_playing_while_a_checkpoint_is_retransmitted) {
    // Six seconds covers several retransmissions of the reliable stream.
    DatagramMatch match(slot_bit(0) | slot_bit(2), 1, 3);
    match.network.condition = {.delay = 10ms, .reliable_delay = 6s};
    CHECK(match.run(900, 60s));
    CHECK(match.played_expected_inputs());
    for (const int slot : match.slots) CHECK(match.stalled_ms[slot] < 300);
}

TEST(arena_session_recovers_when_the_link_drops_every_packet_for_a_second) {
    DatagramMatch match(slot_bit(0) | slot_bit(2), 1, 6);
    match.network.condition = {.delay = 40ms, .reliable_delay = 40ms};
    CHECK(!match.run(600, 3s));
    match.network.condition.loss = 1.0;
    CHECK(!match.run(600, 1s));
    match.network.condition.loss = 0.0;
    CHECK(match.run(600, 20s));
    CHECK(match.played_expected_inputs());
}

TEST(arena_session_repeats_unacknowledged_input_and_stops_after_the_acknowledgement) {
    DatagramMatch match(slot_bit(0) | slot_bit(2), 1, 0);
    auto& now = match.network.messages.now;
    for (const int slot : match.slots) match.sessions[slot]->start(1, {}, now);
    for (int i = 0; i < 2; ++i) for (const int slot : match.slots) match.sessions[slot]->poll(now);
    match.network.condition.loss = 1.0;
    match.sessions[0]->submit(DatagramMatch::sample(0, 1), now);
    match.sessions[0]->flush(now);
    CHECK(match.network.sent == 1);
    match.sessions[0]->flush(now);
    CHECK(match.network.sent == 1);
    match.network.condition.loss = 0.0;
    for (int i = 0; i < 5; ++i) {
        now += 20ms;
        for (const int slot : match.slots) match.sessions[slot]->poll(now);
    }
    match.sessions[2]->submit(DatagramMatch::sample(2, 1), now);
    match.sessions[2]->flush(now);
    CHECK(match.sessions[2]->ready(1));
    for (int i = 0; i < 5; ++i) {
        now += 20ms;
        for (const int slot : match.slots) match.sessions[slot]->poll(now);
    }
    const auto settled = match.network.sent;
    for (int i = 0; i < 20; ++i) {
        now += 20ms;
        for (const int slot : match.slots) match.sessions[slot]->poll(now);
    }
    CHECK(match.network.sent == settled);
}

TEST(arena_session_aligns_clocks_so_one_way_latency_fits_the_input_delay) {
    // One peer loads last, so it starts a full trip before the other can.
    std::array<uint32_t, 2> stalled{};
    for (const bool align : {false, true}) {
        DatagramMatch match(slot_bit(0) | slot_bit(2), 1, 8);
        match.align = align;
        match.loaded_at[2] = match.network.messages.now + 500ms;
        match.network.condition = {.delay = 100ms, .reliable_delay = 100ms};
        CHECK(match.run(1200, 60s));
        CHECK(match.played_expected_inputs());
        stalled[align] = std::max(match.stalled_ms[0], match.stalled_ms[2]);
    }
    CHECK(stalled[false] > 10000);
    CHECK(stalled[true] < 3000);
}

TEST(arena_session_aligns_clocks_after_a_ready_message_is_lost) {
    // The retransmission makes one peer start much later than one trip, so the
    // other reaches the input lead limit.
    DatagramMatch match(slot_bit(0) | slot_bit(2), 1, 8);
    match.network.condition = {.delay = 100ms, .reliable_delay = 800ms};
    match.loaded_at[2] = match.network.messages.now + 500ms;
    CHECK(match.run(1800, 90s));
    CHECK(match.played_expected_inputs());
    for (const int slot : match.slots) CHECK(match.stalled_ms[slot] < 5000);
}

TEST(arena_session_does_not_mistake_a_freeze_or_an_outage_for_a_clock_offset) {
    for (const bool freeze : {false, true}) {
        DatagramMatch match(slot_bit(0) | slot_bit(2), 1, 8);
        match.network.condition = {.delay = 60ms, .reliable_delay = 60ms};
        CHECK(!match.run(1200, 3s));
        const auto before = match.slipped;
        if (freeze) match.frozen = 2;
        else match.network.condition.loss = 1.0;
        CHECK(!match.run(1200, 1500ms));
        match.frozen = -1;
        match.network.condition.loss = 0.0;
        CHECK(match.run(1200, 60s));
        CHECK(match.played_expected_inputs());
        CHECK(match.slipped == before);
    }
}

TEST(arena_pacing_slips_its_timeline_gradually_without_repeating_ticks) {
    using nf::solo_arena::ArenaPacing;
    const ArenaSession::Time start{};
    ArenaPacing pacing(start, 1);
    pacing.slip(6.0);
    uint32_t next = 1;
    for (auto now = start; now < start + 4s; now += 1ms) {
        pacing.advance(now);
        const auto due = pacing.budget(now, next);
        CHECK(due <= 1);
        next += due;
    }
    CHECK(next - 1 >= 233 && next - 1 <= 235);
    CHECK(pacing.start() == start);
}

TEST(arena_input_delay_choice_follows_the_link_and_ignores_a_short_spike) {
    const auto link = [](double median, double spread) { return LinkQuality{80, 80, median, spread}; };
    const auto choose = [](std::vector<LinkQuality> links) { return choose_input_delay(links); };
    CHECK(choose({}) == kMinAutoInputDelayTicks);
    CHECK(choose({LinkQuality{.sent = 80}}) == kMinAutoInputDelayTicks);
    CHECK(choose({link(1, 0)}) == kMinAutoInputDelayTicks);
    CHECK(choose({link(5000, 900)}) == kMaxInputDelayTicks);
    uint32_t previous = 0;
    for (double rtt = 0; rtt <= 400; rtt += 10) {
        const auto ticks = choose({link(rtt, 10)});
        CHECK(ticks >= previous);
        // Enough for one crossing whenever the limit allows it.
        CHECK(ticks == kMaxInputDelayTicks || ticks * 1000.0 / 60.0 >= rtt / 2 + 10);
        previous = ticks;
    }
    // Guest-to-guest input crosses both links.
    CHECK(choose({link(100, 5), link(100, 5)}) > choose({link(100, 5)}));

    std::vector<double> samples;
    for (int i = 0; i < 80; ++i) samples.push_back(200.0 + i % 20);
    const auto calm = summarize_link(80, samples);
    for (int i = 30; i < 36; ++i) samples[size_t(i)] = 600.0;
    const auto spiked = summarize_link(80, samples);
    CHECK(choose({spiked}) == choose({calm}));
    std::ranges::reverse(samples);
    CHECK(summarize_link(80, samples).median_ms == spiked.median_ms);
}

TEST(arena_session_waits_for_a_blocked_send_and_drains_final_input_on_disconnect) {
    Sessions sessions(slot_bit(0) | slot_bit(2));
    sessions.start(1);
    sessions.pump();
    sessions.pump();
    sessions.network.links[0][2].blocked = true;
    sessions[0].submit({}, sessions.network.now);
    PlayerTickInput guest;
    guest.actions[kActFire] = 1.0f;
    sessions[2].submit(guest, sessions.network.now);
    sessions.pump();
    sessions.pump();
    CHECK(!sessions[0].ready(1));
    CHECK(!sessions[2].ready(1));
    CHECK(sessions[0].input_wait().pending_sends == slot_bit(2));
    CHECK(sessions[2].input_wait().missing_peers == slot_bit(0));
    sessions.network.links[0][2].blocked = false;
    sessions[0].flush(sessions.network.now);
    sessions[2].poll(sessions.network.now);
    CHECK(sessions[0].ready(1));
    CHECK(sessions[2].ready(1));
    sessions.network.deliver(2, 0, {TransportEvent::Kind::Disconnected});
    sessions[0].poll(sessions.network.now);
    TickInputs frame;
    sessions[0].take(1, frame);
    CHECK(frame[2] == guest);
    CHECK(!sessions[0].can_submit());
    sessions[0].finish(1, {}, sessions.network.now);
    CHECK(reports_error([&] { sessions[0].poll(sessions.network.now); }, "left before the Arena result"));
}

TEST(arena_session_uses_the_supplied_clock_for_startup_and_input_timeouts) {
    Sessions sessions(slot_bit(0) | slot_bit(1));
    sessions[0].start(1, {}, sessions.network.now);
    sessions[0].poll(sessions.network.now);
    sessions.network.now += 44s;
    sessions[0].poll(sessions.network.now);
    CHECK(!sessions[0].can_submit());
    CHECK(sessions[0].next_local_tick() == 1);
    sessions[1].start(1, {}, sessions.network.now);
    sessions.pump();
    sessions.pump();
    CHECK(sessions[0].can_submit());
    CHECK(sessions[1].can_submit());
    sessions.network.now += 14s;
    const Message ping{MessageKind::Ping, 1, 1, {}};
    sessions.network.deliver(1, 0, {TransportEvent::Kind::Message, ping});
    sessions[0].poll(sessions.network.now);
    sessions.network.now += 1s;
    CHECK(reports_error([&] { sessions[0].poll(sessions.network.now); }, "Timed out"));
}

TEST(arena_session_times_out_when_local_ready_is_blocked_with_input_delay) {
    Sessions sessions(slot_bit(0) | slot_bit(2), 3);
    sessions.network.links[0][2].blocked = true;
    sessions.start(1);
    sessions.pump();
    sessions[0].poll(sessions.network.now);
    CHECK(sessions[0].next_local_tick() == 4);
    CHECK(!sessions[0].ready(1) && !sessions[0].can_submit());
    sessions.network.now += 44s;
    sessions[0].poll(sessions.network.now);
    sessions.network.now += 1s;
    CHECK(reports_error([&] { sessions[0].poll(sessions.network.now); }, "sending the initial Arena state"));
}

TEST(arena_session_times_out_if_peer_never_loads_an_agreed_rematch) {
    Sessions sessions(slot_bit(0) | slot_bit(2), 3);
    sessions.start(1);
    sessions.pump();
    sessions.pump();
    for (int slot : {0, 2}) {
        TickInputs frame;
        sessions[slot].take(1, frame);
        sessions[slot].finish(1, {}, sessions.network.now);
        sessions[slot].request_rematch(sessions.network.now);
    }
    sessions.pump();
    sessions.pump();
    sessions.pump();
    CHECK(sessions[0].rematch_ready() && sessions[2].rematch_ready());
    sessions[0].start(1, {}, sessions.network.now);
    sessions[0].poll(sessions.network.now);
    sessions.network.now += 44s;
    sessions[0].poll(sessions.network.now);
    CHECK(!sessions[0].can_submit());
    sessions.network.now += 1s;
    CHECK(reports_error([&] { sessions[0].poll(sessions.network.now); }, "loading the Arena rematch"));
}

TEST(arena_session_requires_all_rematch_votes_and_accepts_early_ready) {
    Sessions sessions(slot_bit(0) | slot_bit(1) | slot_bit(2), 3);
    sessions.start(2);
    sessions.pump();
    sessions.pump();
    for (int slot : {0, 1, 2}) {
        TickInputs frame;
        sessions[slot].take(2, frame);
        sessions[slot].finish(2, {}, sessions.network.now);
    }
    sessions[0].request_rematch(sessions.network.now);
    sessions[1].request_rematch(sessions.network.now);
    CHECK(!sessions[0].final_verified());
    CHECK(!sessions[0].rematch_ready());
    sessions.pump();
    sessions.pump();
    sessions.pump();
    CHECK(sessions[0].final_verified() && sessions[1].final_verified());
    CHECK(!sessions[0].rematch_ready());
    CHECK(!sessions[1].rematch_ready());
    CHECK(reports_error([&] { sessions[0].start(2, {}, sessions.network.now); }, "not been agreed"));
    // A completed match can wait for a person's vote without a protocol timeout.
    sessions.network.now += 60s;
    sessions.pump();
    sessions[2].request_rematch(sessions.network.now);
    sessions[2].poll(sessions.network.now);
    sessions[0].poll(sessions.network.now);
    CHECK(sessions[0].rematch_ready());
    sessions[0].start(2, {}, sessions.network.now);
    sessions[0].poll(sessions.network.now);
    sessions[1].poll(sessions.network.now);
    CHECK(sessions[1].rematch_ready());
    sessions[1].start(2, {}, sessions.network.now);
    sessions[2].start(2, {}, sessions.network.now);
    sessions.pump();
    sessions.pump();
    PlayerTickInput sampled;
    sampled.yaw = 0.5f;
    for (int i = 0; i < 3; ++i) {
        CHECK(sessions[i].next_local_tick() == 5);
        sessions[i].submit(sampled, sessions.network.now);
    }
    for (int i = 0; i < 3; ++i) sessions.pump();
    for (int i = 0; i < 3; ++i) {
        for (uint32_t tick = 2; tick < 5; ++tick) {
            CHECK(sessions[i].ready(tick));
            TickInputs inputs;
            sessions[i].take(tick, inputs);
            CHECK(inputs == TickInputs{});
        }
        CHECK(sessions[i].ready(5));
        TickInputs inputs;
        sessions[i].take(5, inputs);
        CHECK(inputs[i] == sampled);
        CHECK(!sessions[i].rematch_pending());
    }
    const Message stale{MessageKind::Input, 1, 2, {}};
    sessions.network.deliver(2, 0, {TransportEvent::Kind::Message, stale});
    CHECK(reports_error([&] { sessions[0].poll(sessions.network.now); }, "Unexpected Arena round"));
}

TEST(arena_protocol_round_trips_setup_and_input_and_rejects_invalid_data) {
    Setup setup{0x07000024};
    setup.rules.seed = 0x12345678;
    setup.rules.score_limit = 2;
    setup.test_duel = true;
    setup.input_delay_ticks = kMaxInputDelayTicks;
    CHECK(decode_setup(encode_setup(setup)) == setup);
    setup.map_plugin = {"A name of thirty-one characters", 0x3fffffff, 0xfedcba9876543210u};
    CHECK(decode_setup(encode_setup(setup)) == setup);
    setup.map_plugin.name += "!";
    CHECK(reports_error([&] { encode_setup(setup); }, "too long"));
    setup.map_plugin = {};
    auto old_setup = encode_setup(setup);
    old_setup[0] ^= 1;
    CHECK(reports_error([&] { decode_setup(old_setup); }, "protocol version"));
    auto invalid_delay = encode_setup(setup);
    invalid_delay[16] = uint8_t(kMaxInputDelayTicks + 1);
    CHECK(reports_error([&] { decode_setup(invalid_delay); }, "match option"));
    ++setup.input_delay_ticks;
    CHECK(reports_error([&] { encode_setup(setup); }, "input delay"));
    Message message{MessageKind::Input, 3, UINT32_MAX, {}};
    message.input.actions[kActForward] = -0.625f;
    message.input.yaw = 0.1f;
    message.input.pitch = -1.0f;
    message.input.zoom_steps = 1.0f;
    message.input.mouse_aim_scale = 0.75f;
    message.input.pressed = 2;
    message.input.weapon = 5;
    CHECK(decode_message(encode_message(message)) == message);
    message.input.mouse_aim_scale = 8.0f;
    CHECK(reports_error([&] { decode_message(encode_message(message)); }, "mouse aim scale"));
    message.input.mouse_aim_scale = 0.75f;
    message.input.yaw = std::numeric_limits<float>::infinity();
    CHECK(reports_error([&] { decode_message(encode_message(message)); }, "input value"));

    Message checkpoint{MessageKind::Hash, 9, 60, {}};
    for (size_t i = 0; i < checkpoint.hashes.parts.size(); ++i) checkpoint.hashes.parts[i] = 0xfedcba9876543210ull - i;
    CHECK(decode_message(encode_message(checkpoint)) == checkpoint);
    checkpoint.kind = MessageKind::Final;
    CHECK(decode_message(encode_message(checkpoint)) == checkpoint);
    for (const auto kind : {MessageKind::Ping, MessageKind::Pong}) {
        const Message probe{kind, 7, 500, {}};
        CHECK(decode_message(encode_message(probe)) == probe);
    }
}

TEST(arena_protocol_round_trips_the_rules_used_by_each_scenario) {
    using namespace nf::solo_arena;
    Setup setup{0x07000024};
    auto& rules = setup.rules;
    rules.seed = UINT32_MAX;
    rules.score_limit = 105;
    rules.duration_minutes = 45;
    rules.lives = 25;
    for (int slot = 0; slot < kAgentCount; ++slot) {
        rules.roster[slot] = {slot != 1, slot % 2 ? Team::Phoenix : Team::MI6,
                              kBondSkin + uint32_t(slot), 0x215u + uint32_t(slot), 75 + slot};
    }
    CHECK(rules.human_slots() == (slot_bit(0) | slot_bit(2) | slot_bit(3)));
    CHECK(rules.bot_count() == kMaxBots);
    rules.human_controls[0] = HumanControlOptions{true, false, false, false, false, true, true};
    rules.human_controls[2] = HumanControlOptions{true, true, false, true, false, false, true};
    rules.human_controls[3] = HumanControlOptions{};
    for (int slot = 0; slot < kMaxBots; ++slot) {
        rules.bots[slot] = {slot + 1, BotPersonality(slot + 3), 4 - slot, slot, 100 + slot, 150 - slot};
    }
    rules.end_top_agent_on_solo_elimination = false;
    rules.professional = true;
    rules.location_damage = false;
    rules.team_id = false;
    rules.fixed_gun_emplacements = true;
    rules.explosive_scenery = true;
    rules.grapple = false;
    rules.friendly_fire = true;
    rules.wobbly_pelican = true;
    CHECK(decode_setup(encode_setup(setup)) == setup);  // Each option travels on its own.
    rules.dizzy_walrus = true;
    CHECK(decode_setup(encode_setup(setup)) == setup);
    rules.fuzzy_teapot = true;
    CHECK(decode_setup(encode_setup(setup)) == setup);
    rules.sleepy_cactus = true;
    CHECK(decode_setup(encode_setup(setup)) == setup);
    rules.jolly_pickle = true;
    rules.mini_vehicles = MiniVehicles::Tanks;
    rules.spawn_mode = SpawnMode::Far;
    rules.weapon_set = kCustomPickupSet;
    rules.custom_weapons = {6, 10, 16, 23, 45};
    for (const auto scenario : {kArenaScenario, kTeamArenaScenario, kCaptureTheFlagScenario, kKingOfTheHillScenario,
                               kTeamKingOfTheHillScenario, kTopAgentScenario, kUplinkScenario, kIndustrialEspionageScenario,
                               kDemolitionScenario, kProtectionScenario, kGoldenEyeScenario, kAssassinationScenario}) {
        rules.scenario = scenario;
        CHECK(decode_setup(encode_setup(setup)) == setup);
    }
    auto malformed = encode_setup(setup);
    malformed[12] = 2;  // Test flag is a canonical 0 or 1.
    CHECK(reports_error([&] { decode_setup(malformed); }, "match option"));
    rules.seed.reset();
    CHECK(reports_error([&] { encode_setup(setup); }, "match rules"));
}

TEST(arena_startup_rejects_incompatible_simulation_and_assets) {
    const Compatibility local{std::string(64, 'a'), {0xfedcba9876543210ull, 0x0123456789abcdefull}};
    CHECK(decode_compatibility(encode_compatibility(local)) == local);
    check_compatibility(local, local);
    auto different = local;
    different.simulation[5] = 'b';
    CHECK(reports_error([&] { check_compatibility(local, different); }, "different simulation builds"));
    different = local;
    different.assets[1] ^= 1;
    CHECK(reports_error([&] { check_compatibility(local, different); }, "different game data"));
    CHECK(decode_setup_ack(encode_setup_ack(true)));
    CHECK(!decode_setup_ack(encode_setup_ack(false)));
}

TEST(arena_protocol_preserves_assigned_slots_and_relay_routes) {
    for (int slot = 0; slot < kMaxHumans; ++slot) CHECK(decode_slot(encode_slot(slot)) == slot);
    CHECK(reports_error([] { encode_slot(kMaxHumans); }, "player slot"));
    RoutedMessage routed{3, 1, {MessageKind::Input, 2, 500, {}}};
    routed.message.input.actions[kActFire] = 1.0f;
    auto packet = encode_routed(routed);
    CHECK(decode_routed(packet) == routed);
    packet[1] = packet[0];
    CHECK(reports_error([&] { decode_routed(packet); }, "message route"));
    packet[1] = kMaxHumans;
    CHECK(reports_error([&] { decode_routed(packet); }, "message route"));
}

TEST(arena_protocol_carries_character_ids_in_distinct_handshake_packets) {
    CHECK(decode_character(encode_character(0)) == 0);
    CHECK(decode_character(encode_character(28)) == 28);
    CHECK(reports_error([] { decode_character(encode_slot(2)); }, "Unexpected Arena handshake"));
}

TEST(arena_session_detects_initial_mismatch_before_accepting_inputs) {
    using namespace nf::solo_arena;
    Sessions sessions(slot_bit(0) | slot_bit(2));
    SimulationHashes different;
    different.parts[Participants] = 42;
    sessions[0].start(2, {}, sessions.network.now);
    sessions[0].poll(sessions.network.now);
    CHECK(!sessions[0].can_submit());
    sessions[2].start(2, different, sessions.network.now);
    sessions.pump();
    sessions.pump();
    for (const int slot : {0, 2}) {
        CHECK(sessions[slot].desync() && sessions[slot].desync()->initial && sessions[slot].desync()->tick == 1);
        CHECK(!sessions[slot].can_submit());
        CHECK(!sessions[slot].ready(2));
        CHECK(sessions[slot].recent_inputs(1).empty());
    }
}

TEST(arena_session_compares_the_same_checkpoint_and_keeps_the_consumed_inputs) {
    using namespace nf::solo_arena;
    Sessions sessions(slot_bit(0) | slot_bit(2));
    sessions.start(1);
    sessions.pump();
    sessions.pump();
    SimulationHashes matching;
    matching.parts[Participants] = 42;
    SimulationHashes changed = matching;
    changed.parts[Participants] = 84;
    for (uint32_t tick = 1; tick <= 60; ++tick) {
        PlayerTickInput guest;
        if (tick == 59) guest.actions[kActFire] = 1.0f;
        sessions[0].submit({}, sessions.network.now);
        sessions[2].submit(guest, sessions.network.now);
        sessions.pump();
        sessions.pump();
        TickInputs frame;
        sessions[2].take(tick, frame);
        if (tick == 60) {
            CHECK(sessions[2].should_hash(tick));
            sessions[2].report_hash(tick, changed, sessions.network.now);
            sessions[2].flush(sessions.network.now);
            sessions[0].poll(sessions.network.now);
            CHECK(!sessions[0].desync());
            CHECK(sessions[0].verified_through() == 30);
        }
        sessions[0].take(tick, frame);
        if (tick == 30) {
            sessions[0].report_hash(tick, matching, sessions.network.now);
            sessions[2].report_hash(tick, matching, sessions.network.now);
            sessions.pump();
            sessions.pump();
            CHECK(sessions[0].verified_through() == 30);
            CHECK(sessions[2].verified_through() == 30);
        }
    }
    sessions[0].report_hash(60, matching, sessions.network.now);
    sessions[0].poll(sessions.network.now);
    CHECK(sessions[0].desync() && sessions[0].desync()->tick == 60);
    sessions.network.deliver(0, 2, {TransportEvent::Kind::Disconnected});
    sessions[2].poll(sessions.network.now);
    CHECK(sessions[2].desync() && sessions[2].desync()->tick == 60);
    CHECK(!sessions[2].can_submit());
    const auto history = sessions[0].recent_inputs(60);
    CHECK(history.size() == 30);
    if (history.size() == 30) {
        CHECK(history.front().tick == 31);
        CHECK(history.back().tick == 60);
        CHECK(history[28].inputs[2].actions[kActFire] == 1.0f);
    }
}

TEST(arena_session_verifies_final_checkpoints_with_either_tick_alignment) {
    using namespace nf::solo_arena;
    for (uint32_t final_tick : {30u, 31u}) {
        Sessions sessions(slot_bit(0) | slot_bit(2));
        sessions.start(1);
        sessions.pump();
        sessions.pump();
        SimulationHashes outcome;
        outcome.parts[Match] = 37;
        for (uint32_t tick = 1; tick <= final_tick; ++tick) {
            for (int slot : {0, 2}) sessions[slot].submit({}, sessions.network.now);
            sessions.pump();
            sessions.pump();
            TickInputs frame;
            sessions[2].take(tick, frame);
            if (tick == final_tick) {
                sessions[2].finish(tick, outcome, sessions.network.now);
                sessions[2].flush(sessions.network.now);
                sessions[0].poll(sessions.network.now);
                CHECK(!sessions[0].final_verified() && !sessions[0].desync());
            }
            sessions[0].take(tick, frame);
            if (tick == final_tick) {
                sessions[0].finish(tick, outcome, sessions.network.now);
            } else if (tick == 30) {
                for (int slot : {0, 2}) sessions[slot].report_hash(tick, {}, sessions.network.now);
            }
        }
        sessions.pump();
        sessions.pump();
        for (int slot : {0, 2}) {
            CHECK(sessions[slot].final_verified());
            CHECK(sessions[slot].verified_through() == final_tick);
            CHECK(!sessions[slot].can_submit());
            sessions[slot].request_rematch(sessions.network.now);
        }
        sessions.pump();
        sessions.pump();
        CHECK(sessions[0].rematch_ready() && sessions[2].rematch_ready());
    }
}

TEST(arena_session_does_not_accept_a_rematch_for_different_final_scores) {
    using namespace nf::solo_arena;
    Sessions sessions(slot_bit(0) | slot_bit(2), 1);
    sessions.start(1);
    sessions.pump();
    sessions.pump();
    SimulationHashes otherwise_identical;
    otherwise_identical.parts[Match] = 73;
    TickInputs frame;
    for (int slot : {0, 2}) {
        sessions[slot].take(1, frame);
        sessions[slot].finish(1, slot == 0 ? SimulationHashes{} : otherwise_identical, sessions.network.now);
        sessions[slot].request_rematch(sessions.network.now);
    }
    sessions.pump();
    sessions.pump();
    for (int slot : {0, 2}) {
        const auto& mismatch = sessions[slot].desync();
        CHECK(mismatch && mismatch->final && !mismatch->initial && mismatch->tick == 1);
        CHECK(!sessions[slot].final_verified() && !sessions[slot].rematch_ready());
    }
}

TEST(arena_session_rejects_a_peer_finishing_while_local_play_continues) {
    Sessions sessions(slot_bit(0) | slot_bit(2), 3);
    sessions.start(1);
    sessions.pump();
    sessions.pump();
    TickInputs frame;
    sessions[2].take(1, frame);
    sessions[2].finish(1, {}, sessions.network.now);
    sessions[2].flush(sessions.network.now);
    sessions[0].poll(sessions.network.now);
    CHECK(!sessions[0].final_verified());
    sessions[0].take(1, frame);
    CHECK(reports_error([&] { sessions[0].poll(sessions.network.now); }, "finishing tick"));
}

TEST(arena_session_times_out_a_missing_final_checkpoint_while_votes_are_pending) {
    Sessions sessions(slot_bit(0) | slot_bit(2), 3);
    sessions.start(1);
    sessions.pump();
    sessions.pump();
    TickInputs frame;
    sessions[0].take(1, frame);
    sessions[0].finish(1, {}, sessions.network.now);
    sessions[0].request_rematch(sessions.network.now);
    sessions[0].poll(sessions.network.now);
    sessions.network.now += 14s;
    sessions.network.deliver(2, 0, {TransportEvent::Kind::Message, {MessageKind::Ping, 1, 77, {}}});
    sessions[0].poll(sessions.network.now);
    CHECK(!sessions[0].rematch_ready());
    sessions.network.now += 1s;
    CHECK(reports_error([&] { sessions[0].poll(sessions.network.now); }, "verifying the final Arena result"));
}

TEST(arena_session_times_out_periodic_checkpoints_even_when_valid_inputs_arrive) {
    Sessions sessions(slot_bit(0) | slot_bit(2));
    sessions.start(1);
    sessions.pump();
    sessions.pump();
    for (uint32_t tick = 1; tick <= 30; ++tick) {
        for (int slot : {0, 2}) sessions[slot].submit({}, sessions.network.now);
        sessions.pump();
        sessions.pump();
        TickInputs frame;
        for (int slot : {0, 2}) sessions[slot].take(tick, frame);
    }
    sessions[0].report_hash(30, {}, sessions.network.now);
    sessions.pump();
    sessions.network.now += 14s;
    for (int slot : {0, 2}) sessions[slot].submit({}, sessions.network.now);
    sessions.pump();
    sessions.pump();
    CHECK(sessions[0].ready(31));
    sessions.network.now += 1s;
    CHECK(reports_error([&] { sessions[0].poll(sessions.network.now); }, "waiting for an Arena state checkpoint"));
}

TEST(arena_session_times_out_a_blocked_send_despite_incoming_input) {
    Sessions sessions(slot_bit(0) | slot_bit(2));
    sessions.start(1);
    sessions.pump();
    sessions.pump();
    sessions.network.links[0][2].blocked = true;
    sessions[0].submit({}, sessions.network.now);
    sessions.network.now += 14s;
    sessions[2].submit({}, sessions.network.now);
    sessions[2].flush(sessions.network.now);
    sessions[0].poll(sessions.network.now);
    CHECK(sessions[0].input_wait().pending_sends == slot_bit(2));
    sessions.network.now += 1s;
    CHECK(reports_error([&] { sessions[0].poll(sessions.network.now); }, "sending Arena data"));
}

TEST(arena_session_bounds_time_waiting_for_the_local_simulation_to_consume_ready_input) {
    Sessions sessions(slot_bit(0) | slot_bit(2), 1);
    sessions.start(1);
    sessions.pump();
    sessions.pump();
    sessions[0].poll(sessions.network.now);
    CHECK(sessions[0].ready(1));
    sessions.network.now += 15s;
    CHECK(reports_error([&] { sessions[0].poll(sessions.network.now); }, "advancing the local Arena simulation"));
}

TEST(arena_tcp_endpoint_supports_loopback_lan_and_vpn_addresses) {
    const auto local = nf::parse_tcp_endpoint("24680");
    CHECK((local == nf::TcpEndpoint{nf::TcpEndpoint::kLoopback, 24680}));
    CHECK(local && local->text() == "127.0.0.1:24680");
    const auto lan = nf::parse_tcp_endpoint("192.168.1.20:65535");
    CHECK((lan == nf::TcpEndpoint{0xc0a80114, 65535}));
    CHECK(lan && lan->text() == "192.168.1.20:65535");
    const auto vpn = nf::parse_tcp_endpoint("100.64.0.21:1");
    CHECK(vpn && vpn->text() == "100.64.0.21:1");
}

TEST(arena_tcp_endpoint_rejects_invalid_and_wildcard_endpoints) {
    for (const std::string_view text : {"", "0", "65536", "+8000", " 8000", "127.0.0.1:",
                                         "localhost:8000", "[::1]:8000", "192.168.300.1:8000",
                                         "192.168.1.1.2:8000", "192.168..1:8000", "192.168.1.1:8000x",
                                         "0.0.0.0:8000", "224.0.0.1:8000", "255.255.255.255:8000"}) {
        CHECK(!nf::parse_tcp_endpoint(text));
    }
}

TEST(arena_state_history_reports_only_unverified_ticks) {
    using nf::solo_arena::ArenaStateHistory;
    const auto history = std::make_unique<ArenaStateHistory>();
    CHECK(history->lines(1, std::nullopt).empty() && history->at(0) == nullptr);
    for (uint32_t tick = 100; tick < 400; ++tick) {
        auto& state = history->record(tick);
        for (auto& player : state) player.clear();
        state[2].push_back({"health", -1, true, std::bit_cast<uint32_t>(float(tick) + 0.1f)});
        state[2].push_back({"pos", 1, true, 0});
        state[2].push_back({"ammo", 3, false, uint32_t(-5)});
    }
    CHECK(history->at(399) != nullptr && history->at(400) == nullptr);
    CHECK(history->at(400 - ArenaStateHistory::kCapacity) != nullptr);
    CHECK(history->at(399 - ArenaStateHistory::kCapacity) == nullptr);

    CHECK(history->lines(1, std::nullopt).size() == ArenaStateHistory::kCapacity);
    CHECK(history->lines(1, 389).size() == 10);
    CHECK(history->lines(1, 399).empty());
    const auto selected = history->lines(3, 389, 390);
    CHECK(selected.size() == 1);
    const auto& line = selected.front();
    CHECK(line.starts_with("arena_desync_state round=3 tick=390 slot=2 health="));
    CHECK(line.ends_with(" ammo[3]=-5\n") && line.find("pos") == line.npos);  // Zeros are left out.
    CHECK(std::stof(line.substr(line.find("health=") + 7)) == 390.1f);  // The text keeps the exact float.

    // A new round starts over. A long state continues on lines that each name the tick.
    auto& state = history->record(1000);
    CHECK(history->at(399) == nullptr && history->at(1000) != nullptr);
    for (auto& player : state) player.clear();
    for (int i = 0; i < 100; ++i) state[0].push_back({"weapon_rounds", i, false, 7});
    const auto wrapped = history->lines(1, 999);
    CHECK(wrapped.size() > 1);
    size_t values = 0;
    for (const auto& text : wrapped) {
        CHECK(text.size() <= ArenaStateHistory::kMaxLine && text.starts_with("arena_desync_state round=1 tick=1000 slot=0 "));
        CHECK(std::ranges::count(text, '\n') == 1 && text.back() == '\n');
        for (size_t at = 0; (at = text.find("weapon_rounds[", at)) != text.npos; ++at) ++values;
    }
    CHECK(values == 100);
}
