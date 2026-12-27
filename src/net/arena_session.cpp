#include "net/arena_session.h"

#include <algorithm>
#include <cmath>
#include <span>
#include <stdexcept>
#include <utility>

#include "net/arena_input_delay.h"

namespace nf::arena_net {
namespace {

using solo_arena::ArenaTickBuffer;
using solo_arena::human_slot;
using solo_arena::kHumanMask;
using solo_arena::kMaxHumans;
using solo_arena::slot_bit;
using namespace std::chrono_literals;

constexpr auto kProgressTimeout = 15s;
constexpr auto kLoadTimeout = 45s;
constexpr auto kProbeInterval = 1s;
constexpr auto kProbeTimeout = 3s;
constexpr uint32_t kHashInterval = 30;
// Inputs do not wait for a retransmitted checkpoint, so play can run ahead of it
// until the progress timeout. That is 30 checkpoints, plus some margin.
constexpr size_t kMaxPendingHashes = 40;
// Longer than a tick, so a repeat does not go out right before fresh input.
constexpr auto kInputResend = 25ms;
constexpr int kMaxBatchesPerFlush = 3;
constexpr double kLeadScale = 16.0;
// Rounds can start a whole trip apart, so the first correction comes early. Later
// ones need a full window and a larger difference, or jitter would trigger them.
constexpr size_t kFirstLeadSamples = 32;
constexpr double kFirstSlipTicks = 1.5;
constexpr double kMinSlipTicks = 3.0;
constexpr double kMaxSlipTicks = 60.0;
// Older measurements leave the other peer's window during this time.
constexpr auto kSlipSettle = 2500ms;
// After a local freeze, clock values that waited in the socket say nothing about
// the offset.
constexpr auto kFreeze = 200ms;
constexpr auto kFreezeSettle = 500ms;
static_assert(kMaxInputDelayTicks < ArenaSession::kMaxInputLeadTicks &&
              ArenaSession::kMaxInputLeadTicks <= ArenaTickBuffer::kCapacity);

}  // namespace

ArenaSession::ArenaSession(ArenaTransport& transport, int local_slot, unsigned human_slots,
                           uint32_t input_delay_ticks, std::chrono::milliseconds test_send_delay,
                           uint32_t previous_round)
    : transport_(transport), local_slot_(local_slot), remote_slots_(human_slots & ~slot_bit(local_slot)),
      input_delay_ticks_(input_delay_ticks), test_send_delay_(test_send_delay),
      previous_round_(previous_round), round_(previous_round) {
    if (!human_slot(local_slot) || !(human_slots & slot_bit(local_slot)) || (human_slots & ~kHumanMask) ||
        remote_slots_ == 0) {
        throw std::runtime_error("Invalid Arena session roster.");
    }
    if (input_delay_ticks_ > kMaxInputDelayTicks) throw std::runtime_error("Invalid Arena input delay.");
}

void ArenaSession::start(uint32_t first_tick, const solo_arena::SimulationHashes& initial, Time now) {
    if (started() && !rematch_ready()) throw std::runtime_error("The Arena rematch has not been agreed.");
    ++round_;
    first_ = next_play_ = first_tick;
    next_local_ = first_tick + input_delay_ticks_;
    next_hash_ = first_tick + kHashInterval - 1;
    final_tick_.reset();
    final_verified_ = false;
    ready_since_.reset();
    rematch_requested_ = false;
    checkpoints_.clear();
    desync_.reset();
    verified_through_.reset();
    history_count_ = 0;
    const unsigned human_slots = remote_slots_ | slot_bit(local_slot_);
    buffer_.reset(first_tick, human_slots);
    // The shared setup defines a neutral prefix. Only sampled inputs go on the wire.
    for (uint32_t offset = 0; offset < input_delay_ticks_; ++offset) {
        for (int slot = 0; slot < kMaxHumans; ++slot) {
            if (human_slots & slot_bit(slot)) buffer_.submit(first_tick + offset, slot, PlayerTickInput{});
        }
    }
    auto& starting_state = checkpoint(first_ - 1);
    starting_state.local = initial;
    starting_state.reported_at = now;
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        if (!remote(slot)) continue;
        Peer& peer = peers_[slot];
        peer.ready = peer.next_round_ready.has_value();
        if (peer.ready) {
            if (peer.next_round_ready->tick != first_tick) throw std::runtime_error("Arena peers disagree on the starting frame.");
            starting_state.from_peer[slot] = peer.next_round_ready->hashes;
        }
        peer.next_round_ready.reset();
        peer.rematch_received = peer.rematch_sent = false;
        peer.next_input = peer.next_sent = next_local_;
        peer.next_hash = next_hash_;
        peer.last_input = peer.last_send = now;
        peer.final_tick.reset();
        peer.timing = {};
        peer.next_probe_at = now;
        peer.probe_sent_at.reset();
        peer.probe_id = 0;
        peer.previous_rtt_ms = 0.0;
        peer.probe_queued = peer.reply_queued = false;
        peer.unacked.clear();
        peer.last_batch.reset();
        peer.ack_due = false;
    }
    discard_leads(now);
    last_poll_.reset();
    input_clock_ = next_local_;
    aligned_once_ = false;
    queue_for_peers({MessageKind::Ready, round_, first_, {}, initial}, now);
}

void ArenaSession::queue(Peer& peer, const Message& message, Time send_at) {
    peer.outgoing.push_back({message, send_at});
    peer.timing.peak_send_queue = std::max(peer.timing.peak_send_queue, peer.outgoing.size());
}

void ArenaSession::queue_for_peers(const Message& message, Time send_at) {
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        if (remote(slot)) queue(peers_[slot], message, send_at);
    }
}

void ArenaSession::queue_probes(Time now) {
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        if (!remote(slot)) continue;
        auto& peer = peers_[slot];
        if (peer.closed || peer.rematch_received) continue;
        if (peer.probe_sent_at && now - *peer.probe_sent_at >= kProbeTimeout) peer.probe_sent_at.reset();
        if (peer.probe_queued || peer.probe_sent_at || now < peer.next_probe_at) continue;
        peer.probe_queued = true;
        queue(peer, {MessageKind::Ping, round_, ++peer.probe_id, {}}, now);
    }
}

void ArenaSession::receive_probe(Peer& peer, const Message& message, Time now) {
    // Probes are advisory and may still be in flight when a round ends.
    if (message.round != round_ || !peer.ready || peer.rematch_received || final_tick_) return;
    if (message.kind == MessageKind::Ping) {
        if (!peer.reply_queued) {
            peer.reply_queued = true;
            queue(peer, {MessageKind::Pong, round_, message.tick, {}}, now);
        }
        return;
    }
    if (!peer.probe_sent_at || message.tick != peer.probe_id) return;
    const auto elapsed = now - *peer.probe_sent_at;
    peer.probe_sent_at.reset();
    if (elapsed >= kProbeTimeout) return;
    const double rtt_ms = std::chrono::duration<double, std::milli>(elapsed).count();
    auto& timing = peer.timing;
    ++timing.rtt_samples;
    timing.mean_rtt_ms += (rtt_ms - timing.mean_rtt_ms) / timing.rtt_samples;
    if (timing.rtt_samples > 1) {
        const double variation = std::abs(rtt_ms - peer.previous_rtt_ms);
        timing.jitter_ms += (variation - timing.jitter_ms) / (timing.rtt_samples - 1);
    }
    peer.previous_rtt_ms = rtt_ms;
}

void ArenaSession::request_rematch(Time now) {
    if (rematch_requested_ || !final_tick_) return;
    rematch_requested_ = true;
    if (final_verified_) send_rematch_vote(now);
}

void ArenaSession::send_rematch_vote(Time now) {
    queue_for_peers({MessageKind::Rematch, round_, first_, {}}, now);
}

bool ArenaSession::rematch_ready() const {
    if (!rematch_requested_ || !final_verified_ || desync_) return false;
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        const Peer& peer = peers_[slot];
        if (remote(slot) && (peer.closed || !peer.rematch_sent || !peer.rematch_received)) return false;
    }
    return true;
}

void ArenaSession::receive_message(int slot, const Message& message, Time now) {
    Peer& peer = peers_[slot];
    // A peer may finish loading first. Remember its next Ready during the votes.
    if (message.kind == MessageKind::Ready && message.round == round_ + 1 && peer.rematch_received &&
        !peer.next_round_ready) {
        peer.next_round_ready = message;
        return;
    }
    if (message.round != round_ || peer.rematch_received) {
        throw std::runtime_error("Unexpected Arena round message.");
    }
    switch (message.kind) {
        case MessageKind::Ready:
            if (peer.ready || message.tick != first_) throw std::runtime_error("Arena peers disagree on the starting frame.");
            peer.ready = true;
            checkpoint(first_ - 1).from_peer[slot] = message.hashes;
            return;
        case MessageKind::Rematch:
            if (!peer.final_tick || message.tick != first_) throw std::runtime_error("Unexpected Arena rematch vote.");
            peer.rematch_received = true;
            return;
        case MessageKind::Input:
            validate_input(message.input);
            if (!peer.ready || peer.final_tick || message.tick != peer.next_input ||
                buffer_.submit(message.tick, slot, message.input) != ArenaTickBuffer::Submit::Accepted) {
                throw std::runtime_error("Unexpected Arena input tick.");
            }
            ++peer.next_input;
            peer.last_input = now;
            return;
        case MessageKind::Hash:
        case MessageKind::Final: {
            const bool final = message.kind == MessageKind::Final;
            const uint32_t offset = message.tick - first_;
            const uint32_t scheduled = peer.next_hash - first_;
            const uint32_t earliest = scheduled >= kHashInterval ? scheduled - (kHashInterval - 1) : 0;
            if (!peer.ready || peer.final_tick || offset < earliest || offset > scheduled ||
                (!final && offset != scheduled) ||
                (!transport_.input_datagrams() && peer.next_input - (message.tick + 1) >= ArenaTickBuffer::kCapacity)) {
                throw std::runtime_error("Unexpected Arena state checkpoint.");
            }
            if (final) peer.final_tick = message.tick;
            else peer.next_hash += kHashInterval;
            checkpoint(message.tick).from_peer[slot] = message.hashes;
            return;
        }
        case MessageKind::Ping:
        case MessageKind::Pong:
            break;
    }
    throw std::runtime_error("Invalid Arena message type.");
}

// Batches from another round or from before this peer's Ready are dropped. The
// sender repeats them until they are acknowledged.
void ArenaSession::receive_inputs(int slot, const InputBatch& batch, Time now) {
    Peer& peer = peers_[slot];
    if (batch.round != round_ || !peer.ready || peer.rematch_received) return;
    if (int32_t(batch.ack - next_local_) > 0) throw std::runtime_error("Unexpected Arena input acknowledgement.");
    while (!peer.unacked.empty() && int32_t(peer.unacked.front().tick - batch.ack) < 0) peer.unacked.pop_front();
    // A batch that was overtaken says nothing new about the clocks.
    if (!peer.newest_clock || int32_t(batch.clock - *peer.newest_clock) >= 0) {
        if (batch.lead != InputBatch::kNoLead && now >= leads_valid_at_) peer.remote_lead = batch.lead / kLeadScale;
        peer.newest_clock = batch.clock;
    }
    if (batch.inputs.empty()) return;
    peer.ack_due = true;
    const uint32_t skip = peer.next_input - batch.first_tick;
    if (int32_t(skip) < 0) return;
    bool fresh = false;
    for (size_t i = skip; i < batch.inputs.size(); ++i) {
        validate_input(batch.inputs[i]);
        const auto result = buffer_.submit(peer.next_input, slot, batch.inputs[i]);
        if (result == ArenaTickBuffer::Submit::OutsideWindow) break;
        if (result != ArenaTickBuffer::Submit::Accepted) throw std::runtime_error("Unexpected Arena input tick.");
        ++peer.next_input;
        fresh = true;
    }
    if (fresh) peer.last_input = now;
}

std::optional<double> ArenaSession::local_lead(const Peer& peer) {
    if (peer.lead_samples < kFirstLeadSamples) return std::nullopt;
    auto window = peer.leads;
    const auto leads = std::span(window).first(std::min(peer.lead_samples, kLeadSamples));
    std::ranges::sort(leads);
    return (leads[(leads.size() - 1) / 2] + leads[leads.size() / 2]) / 2.0;
}

// Both peers see the other's clock late by the same trip. Half the difference
// between their leads is the offset between their clocks.
double ArenaSession::take_schedule_slip(Time now) {
    if (final_tick_ || desync_ || now < leads_valid_at_) return 0.0;
    double ahead = 0.0;
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        if (!remote(slot)) continue;
        if (aligned_once_ && peers_[slot].lead_samples < kLeadSamples) continue;
        const auto local = local_lead(peers_[slot]);
        if (local && peers_[slot].remote_lead) {
            ahead = std::max(ahead, (*local - *peers_[slot].remote_lead) / 2.0);
        }
    }
    if (ahead < (aligned_once_ ? kMinSlipTicks : kFirstSlipTicks)) {
        // The later rule also applies to a peer that never had to move.
        const auto full = [](const Peer& peer) { return peer.lead_samples >= kLeadSamples; };
        aligned_once_ = aligned_once_ || std::ranges::any_of(peers_, full);
        return 0.0;
    }
    aligned_once_ = true;
    ahead = std::min(ahead, kMaxSlipTicks);
    const std::chrono::duration<double, std::ratio<1, 60>> slipping(ahead / kClockSlipRate);
    discard_leads(now + std::chrono::duration_cast<Time::duration>(slipping) + kSlipSettle);
    return ahead;
}

void ArenaSession::discard_leads(Time valid_at) {
    leads_valid_at_ = valid_at;
    for (auto& peer : peers_) {
        peer.lead_samples = 0;
        peer.newest_clock.reset();
        peer.remote_lead.reset();
    }
}

void ArenaSession::receive(int slot, Time now) {
    Peer& peer = peers_[slot];
    while (!peer.closed) {
        const auto event = transport_.receive(slot);
        if (!event) return;
        switch (event->kind) {
            case TransportEvent::Kind::Connected:
                if (peer.connected) throw std::runtime_error("Arena peer connected twice.");
                peer.connected = true;
                break;
            case TransportEvent::Kind::Message:
                if (!peer.connected) throw std::runtime_error("Arena message arrived before connection.");
                if (event->message.kind == MessageKind::Ping || event->message.kind == MessageKind::Pong) {
                    receive_probe(peer, event->message, now);
                } else {
                    receive_message(slot, event->message, now);
                }
                break;
            case TransportEvent::Kind::Inputs:
                receive_inputs(slot, event->inputs, now);
                break;
            case TransportEvent::Kind::Disconnected:
                peer.closed = true;
                return;
        }
    }
}

// Sends new input at once and otherwise repeats what is unacknowledged when
// idle. An input batch is always answered, so a lost acknowledgement is replaced.
void ArenaSession::send_inputs(int slot, Time now) {
    Peer& peer = peers_[slot];
    if (!peer.connected || peer.closed) return;
    size_t available = 0;
    while (available < peer.unacked.size() && peer.unacked[available].send_at <= now) ++available;
    const bool fresh = available && int32_t(peer.unacked[available - 1].tick - peer.next_sent) >= 0;
    const bool repeat = (available || peer.ack_due) && (!peer.last_batch || now - *peer.last_batch >= kInputResend);
    if (!fresh && !repeat) return;
    const auto lead = local_lead(peer);
    size_t next = 0;
    for (int n = 0; n < kMaxBatchesPerFlush && (n == 0 || next < available); ++n) {
        InputBatch batch{round_, available ? peer.unacked[next].tick : next_local_, peer.next_input, input_clock_,
                         lead ? int16_t(std::lround(*lead * kLeadScale)) : InputBatch::kNoLead};
        for (size_t i = next; i < available; ++i) batch.inputs.push_back(peer.unacked[i].input);
        next += transport_.send_inputs(slot, batch);
    }
    if (next && int32_t(peer.unacked[next - 1].tick - peer.next_sent) >= 0) peer.next_sent = peer.unacked[next - 1].tick + 1;
    peer.last_batch = now;
    peer.ack_due = false;
}

void ArenaSession::send(int slot, Time now) {
    Peer& peer = peers_[slot];
    while (peer.connected && !peer.outgoing.empty() && now >= peer.outgoing.front().send_at) {
        const Message& message = peer.outgoing.front().message;
        switch (transport_.send(slot, message)) {
            case ArenaTransport::Send::Blocked:
                return;
            case ArenaTransport::Send::Disconnected:
                peer.closed = true;
                return;
            case ArenaTransport::Send::Sent:
                if (message.kind != MessageKind::Ping && message.kind != MessageKind::Pong) peer.last_send = now;
                if (message.kind == MessageKind::Input) ++peer.next_sent;
                if (message.kind == MessageKind::Rematch) peer.rematch_sent = true;
                if (message.kind == MessageKind::Ready) checkpoint(first_ - 1).sent |= slot_bit(slot);
                if (message.kind == MessageKind::Hash || message.kind == MessageKind::Final) checkpoint(message.tick).sent |= slot_bit(slot);
                if (message.kind == MessageKind::Ping) {
                    peer.probe_queued = false;
                    peer.probe_sent_at = now;
                    peer.next_probe_at = now + kProbeInterval;
                }
                if (message.kind == MessageKind::Pong) peer.reply_queued = false;
                peer.outgoing.pop_front();
                break;
        }
    }
}

bool ArenaSession::peer_closed() const {
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        if (remote(slot) && peers_[slot].closed) return true;
    }
    return false;
}

void ArenaSession::flush(Time now) {
    for (int slot = 0; slot < kMaxHumans && !peer_closed(); ++slot) {
        if (!remote(slot)) continue;
        send(slot, now);
        if (transport_.input_datagrams()) send_inputs(slot, now);
    }
    transport_.flush();
}

void ArenaSession::poll(Time now) {
    if (!started() || desync_) return;
    if (last_poll_ && now - *last_poll_ >= kFreeze) discard_leads(std::max(leads_valid_at_, now + kFreezeSettle));
    last_poll_ = now;
    transport_.pump();
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        if (!remote(slot)) continue;
        receive(slot, now);
        // Packets held up by the network arrive together. Only the newest counts.
        auto& peer = peers_[slot];
        if (const auto clock = std::exchange(peer.newest_clock, std::nullopt); clock && now >= leads_valid_at_) {
            peer.leads[peer.lead_samples++ % kLeadSamples] = int32_t(input_clock_ - *clock);
        }
    }
    if (!final_tick_ && verified_through_ && !peer_closed()) queue_probes(now);
    flush(now);
    // A peer that found a mismatch may close after sending its own checkpoint.
    verify_checkpoints(now);
    if (desync_) return;
    if (peer_closed()) {
        if (final_tick_ && !final_verified_) {
            throw std::runtime_error("The other player left before the Arena result could be verified.");
        }
        // Allow an input already on the wire to drain on disconnect.
        if (final_tick_ || next_play_ - first_ < input_delay_ticks_ || !ready(next_play_)) {
            throw std::runtime_error("The other player left the Arena match.");
        }
        return;
    }
    check_progress(now);
}

void ArenaSession::check_progress(Time now) {
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        if (!remote(slot)) continue;
        const Peer& peer = peers_[slot];
        if (peer.final_tick &&
            (final_tick_ ? *peer.final_tick != *final_tick_ : *peer.final_tick - first_ < next_play_ - first_)) {
            throw std::runtime_error("Arena peers disagree on the finishing tick.");
        }
        const uint32_t scheduled = peer.next_hash - first_;
        if (final_tick_ && !peer.final_tick && scheduled >= kHashInterval &&
            scheduled - kHashInterval >= *final_tick_ - first_) {
            throw std::runtime_error("Arena peers disagree on the finishing tick.");
        }
    }
    if (!checkpoints_.empty()) {
        const auto& pending = checkpoints_.front();
        if (pending.reported_at) {
            const bool initial = pending.tick == first_ - 1;
            if (now - *pending.reported_at >= (initial ? kLoadTimeout : kProgressTimeout)) {
                if (initial) {
                    if (pending.sent != remote_slots_) throw std::runtime_error("Timed out sending the initial Arena state.");
                    if (round_ > previous_round_ + 1) throw std::runtime_error("Timed out loading the Arena rematch and verifying its initial state.");
                    throw std::runtime_error("Timed out waiting for the other player to load Arena and verify its initial state.");
                }
                if (pending.tick == final_tick_) throw std::runtime_error("Timed out verifying the final Arena result.");
                throw std::runtime_error("Timed out waiting for an Arena state checkpoint.");
            }
        }
    }
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        if (!remote(slot)) continue;
        const Peer& peer = peers_[slot];
        if (verified_through_ && !peer.outgoing.empty() &&
            now - std::max(peer.outgoing.front().send_at, peer.last_send) >= kProgressTimeout) {
            const auto required = std::ranges::find_if(peer.outgoing, [](const Outgoing& outgoing) {
                return outgoing.message.kind != MessageKind::Ping && outgoing.message.kind != MessageKind::Pong;
            });
            if (required != peer.outgoing.end() && now - required->send_at >= kProgressTimeout) {
                throw std::runtime_error("Timed out sending Arena data to the other player.");
            }
        }
        if (!final_tick_ && verified_through_ && peer.next_input == next_play_ && now - peer.last_input >= kProgressTimeout) {
            throw std::runtime_error("Timed out waiting for Arena input from the other player.");
        }
    }
    const bool tick_ready = ready(next_play_);
    if (!tick_ready) ready_since_.reset();
    else if (!ready_since_) ready_since_ = now;
    else if (now - *ready_since_ >= kProgressTimeout) {
        throw std::runtime_error("Timed out advancing the local Arena simulation.");
    }
}

bool ArenaSession::can_submit() const {
    if (!verified_through_ || final_tick_ || desync_ || local_input_lead() >= kMaxInputLeadTicks) return false;
    // A faster loader should not begin play with a backlog of input sampled during the wait.
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        if (remote(slot) && (!peers_[slot].ready || peers_[slot].closed)) return false;
    }
    return true;
}

InputWait ArenaSession::input_wait() const {
    InputWait wait{.missing_local = next_local_ == next_play_};
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        if (!remote(slot)) continue;
        const Peer& peer = peers_[slot];
        if (peer.next_input == next_play_) wait.missing_peers |= slot_bit(slot);
        if (!wait.missing_local && peer.next_sent == next_play_) wait.pending_sends |= slot_bit(slot);
    }
    return wait;
}

void ArenaSession::submit(const PlayerTickInput& input, Time now) {
    if (!can_submit()) throw std::runtime_error("Cannot queue local Arena input.");
    validate_input(input);
    if (buffer_.submit(next_local_, local_slot_, input) != ArenaTickBuffer::Submit::Accepted) {
        throw std::runtime_error("Cannot queue local Arena input.");
    }
    if (transport_.input_datagrams()) {
        for (int slot = 0; slot < kMaxHumans; ++slot) {
            if (remote(slot)) peers_[slot].unacked.push_back({next_local_, input, now + test_send_delay_});
        }
    } else {
        queue_for_peers({MessageKind::Input, round_, next_local_, input}, now + test_send_delay_);
    }
    ++next_local_;
}

bool ArenaSession::ready(uint32_t tick) const {
    if (final_tick_ || desync_ || !verified_through_ || !buffer_.ready(tick)) return false;
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        const Peer& peer = peers_[slot];
        // An instance may leave after its last tick. Send its input before consuming it locally.
        if (remote(slot) && (!peer.ready || tick - first_ >= peer.next_sent - first_)) return false;
    }
    return true;
}

void ArenaSession::take(uint32_t tick, TickInputs& inputs) {
    if (!ready(tick) || !buffer_.take(tick, inputs)) return;
    history_[tick % kHistorySize] = inputs;
    history_count_ = std::min(history_count_ + 1, kHistorySize);
    ++next_play_;
    ready_since_.reset();
}

ArenaSession::Checkpoint& ArenaSession::checkpoint(uint32_t tick) {
    const auto pos = std::lower_bound(checkpoints_.begin(), checkpoints_.end(), tick,
        [this](const Checkpoint& value, uint32_t key) { return value.tick - (first_ - 1) < key - (first_ - 1); });
    if (pos != checkpoints_.end() && pos->tick == tick) return *pos;
    if (checkpoints_.size() >= kMaxPendingHashes) throw std::runtime_error("Too many unverified Arena checkpoints.");
    return *checkpoints_.insert(pos, Checkpoint{tick, std::nullopt});
}

void ArenaSession::verify_checkpoints(Time now) {
    while (!checkpoints_.empty()) {
        const auto& current = checkpoints_.front();
        if (!current.local || current.sent != remote_slots_) return;
        for (int slot = 0; slot < kMaxHumans; ++slot) {
            if (remote(slot) && !current.from_peer[slot]) return;
        }
        const bool initial = current.tick == first_ - 1;
        const bool final = current.tick == final_tick_;
        for (int slot = 0; slot < kMaxHumans; ++slot) {
            if (!remote(slot)) continue;
            if (final != (peers_[slot].final_tick == current.tick)) {
                throw std::runtime_error("Arena peers disagree on the finishing tick.");
            }
            const auto& remote_hash = current.from_peer[slot];
            if (remote_hash && *current.local != *remote_hash) {
                desync_ = Desync{round_, current.tick, slot, initial, final, *current.local, *remote_hash};
                return;
            }
        }
        verified_through_ = current.tick;
        checkpoints_.pop_front();
        if (initial) {
            for (int slot = 0; slot < kMaxHumans; ++slot) {
                if (remote(slot)) peers_[slot].last_input = now;
            }
        }
        if (final) {
            final_verified_ = true;
            if (rematch_requested_) send_rematch_vote(now);
        }
    }
}

bool ArenaSession::should_hash(uint32_t tick) const {
    return started() && !final_tick_ && tick == next_hash_ && tick + 1 == next_play_;
}

void ArenaSession::report_hash(uint32_t tick, const solo_arena::SimulationHashes& hashes, Time now) {
    if (!should_hash(tick)) throw std::runtime_error("Invalid local Arena state checkpoint.");
    auto& report = checkpoint(tick);
    report.local = hashes;
    report.reported_at = now;
    queue_for_peers({MessageKind::Hash, round_, tick, {}, hashes}, now);
    next_hash_ += kHashInterval;
}

void ArenaSession::finish(uint32_t tick, const solo_arena::SimulationHashes& hashes, Time now) {
    if (!verified_through_ || final_tick_ || tick + 1 != next_play_ || tick - first_ > next_hash_ - first_) {
        throw std::runtime_error("Invalid local final Arena checkpoint.");
    }
    auto& report = checkpoint(tick);
    if (report.local) throw std::runtime_error("An Arena checkpoint was already reported for the final tick.");
    final_tick_ = tick;
    report.local = hashes;
    report.reported_at = now;
    queue_for_peers({MessageKind::Final, round_, tick, {}, hashes}, now);
}

std::vector<RecordedInput> ArenaSession::recent_inputs(uint32_t through_tick) const {
    std::vector<RecordedInput> result;
    const uint32_t behind = next_play_ - (through_tick + 1);
    if (behind >= history_count_) return result;
    const uint32_t count = std::min(kHashInterval, history_count_ - behind);
    result.reserve(count);
    for (uint32_t i = count; i != 0; --i) {
        const uint32_t tick = through_tick + 1 - i;
        result.push_back({tick, history_[tick % kHistorySize]});
    }
    return result;
}

}  // namespace nf::arena_net
