#include "net/arena_session.h"

#include <stdexcept>

namespace nf::arena_net {
namespace {

using solo_arena::ArenaTickBuffer;
using solo_arena::human_slot;
using solo_arena::kHumanMask;
using solo_arena::kMaxHumans;
using solo_arena::slot_bit;
using namespace std::chrono_literals;

constexpr auto kInputTimeout = 15s;
constexpr uint32_t kLead = 32;

}  // namespace

ArenaSession::ArenaSession(ArenaTransport& transport, int local_slot, unsigned human_slots,
                           std::chrono::milliseconds test_send_delay)
    : transport_(transport), local_slot_(local_slot), remote_slots_(human_slots & ~slot_bit(local_slot)),
      test_send_delay_(test_send_delay) {
    if (!human_slot(local_slot) || !(human_slots & slot_bit(local_slot)) || (human_slots & ~kHumanMask) ||
        remote_slots_ == 0) {
        throw std::runtime_error("Invalid Arena session roster.");
    }
}

void ArenaSession::start(uint32_t first_tick, Time now) {
    if (round_ != 0 && !rematch_ready()) throw std::runtime_error("The Arena rematch has not been agreed.");
    ++round_;
    first_ = next_local_ = next_play_ = first_tick;
    rematch_requested_ = false;
    buffer_.reset(first_tick, remote_slots_ | slot_bit(local_slot_));
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        if (!remote(slot)) continue;
        Peer& peer = peers_[slot];
        peer.ready = peer.next_round_ready.has_value();
        if (peer.ready && *peer.next_round_ready != first_tick) {
            throw std::runtime_error("Arena peers disagree on the starting frame.");
        }
        peer.next_round_ready.reset();
        peer.rematch_received = peer.rematch_sent = false;
        peer.next_input = peer.next_sent = first_tick;
        peer.last_receive = now;
    }
    queue_for_peers({MessageKind::Ready, round_, first_, {}}, now);
}

void ArenaSession::queue_for_peers(const Message& message, Time send_at) {
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        if (remote(slot)) peers_[slot].outgoing.push_back({message, send_at});
    }
}

void ArenaSession::request_rematch(Time now) {
    if (rematch_requested_ || round_ == 0) return;
    rematch_requested_ = true;
    // Each vote follows all input already queued for its round.
    queue_for_peers({MessageKind::Rematch, round_, first_, {}}, now);
}

bool ArenaSession::rematch_ready() const {
    if (!rematch_requested_) return false;
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        const Peer& peer = peers_[slot];
        if (remote(slot) && (peer.closed || !peer.rematch_sent || !peer.rematch_received)) return false;
    }
    return true;
}

void ArenaSession::receive_message(int slot, const Message& message) {
    Peer& peer = peers_[slot];
    // A peer may finish loading first. Remember its next Ready during the votes.
    if (message.kind == MessageKind::Ready && message.round == round_ + 1 && peer.rematch_received &&
        !peer.next_round_ready) {
        peer.next_round_ready = message.tick;
        return;
    }
    if (message.round != round_ || peer.rematch_received) {
        throw std::runtime_error("Unexpected Arena round message.");
    }
    switch (message.kind) {
        case MessageKind::Ready:
            if (peer.ready || message.tick != first_) throw std::runtime_error("Arena peers disagree on the starting frame.");
            peer.ready = true;
            return;
        case MessageKind::Rematch:
            if (!peer.ready || message.tick != first_) throw std::runtime_error("Unexpected Arena rematch vote.");
            peer.rematch_received = true;
            return;
        case MessageKind::Input:
            validate_input(message.input);
            if (!peer.ready || message.tick != peer.next_input ||
                buffer_.submit(message.tick, slot, message.input) != ArenaTickBuffer::Submit::Accepted) {
                throw std::runtime_error("Unexpected Arena input tick.");
            }
            ++peer.next_input;
            return;
    }
    throw std::runtime_error("Invalid Arena message type.");
}

void ArenaSession::receive(int slot, Time now) {
    Peer& peer = peers_[slot];
    while (!peer.closed) {
        const auto event = transport_.receive(slot);
        if (!event) return;
        peer.last_receive = now;
        switch (event->kind) {
            case TransportEvent::Kind::Connected:
                if (peer.connected) throw std::runtime_error("Arena peer connected twice.");
                peer.connected = true;
                break;
            case TransportEvent::Kind::Message:
                if (!peer.connected) throw std::runtime_error("Arena message arrived before connection.");
                receive_message(slot, event->message);
                break;
            case TransportEvent::Kind::Disconnected:
                peer.closed = true;
                return;
        }
    }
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
                if (message.kind == MessageKind::Input) ++peer.next_sent;
                if (message.kind == MessageKind::Rematch) peer.rematch_sent = true;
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
        if (remote(slot)) send(slot, now);
    }
}

void ArenaSession::poll(Time now, bool round_finished) {
    if (round_ == 0) return;
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        if (remote(slot)) receive(slot, now);
    }
    flush(now);
    if (peer_closed()) {
        // A peer can leave after sending its final input. Let the buffered tick finish.
        if (round_finished || !ready(next_play_)) throw std::runtime_error("The other player left the Arena match.");
        return;
    }
    if (round_finished) return;
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        const Peer& peer = peers_[slot];
        const bool waiting = !peer.ready || peer.next_input == next_play_ || peer.next_sent == next_play_;
        if (remote(slot) && waiting && now - peer.last_receive >= kInputTimeout) {
            throw std::runtime_error("Timed out waiting for the other player.");
        }
    }
}

bool ArenaSession::can_submit() const {
    if (round_ == 0 || rematch_requested_ || next_local_ - next_play_ >= kLead) return false;
    // A faster loader should not begin play with a backlog of input sampled during the wait.
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        if (remote(slot) && (!peers_[slot].ready || peers_[slot].closed)) return false;
    }
    return true;
}

void ArenaSession::submit(const PlayerTickInput& input, Time now) {
    if (!can_submit()) throw std::runtime_error("Cannot queue local Arena input.");
    validate_input(input);
    if (buffer_.submit(next_local_, local_slot_, input) != ArenaTickBuffer::Submit::Accepted) {
        throw std::runtime_error("Cannot queue local Arena input.");
    }
    queue_for_peers({MessageKind::Input, round_, next_local_, input}, now + test_send_delay_);
    ++next_local_;
}

bool ArenaSession::ready(uint32_t tick) const {
    if (!buffer_.ready(tick)) return false;
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        const Peer& peer = peers_[slot];
        // An instance may leave after its last tick. Send its input before consuming it locally.
        if (remote(slot) && (!peer.ready || tick - first_ >= peer.next_sent - first_)) return false;
    }
    return true;
}

void ArenaSession::take(uint32_t tick, TickInputs& inputs) {
    if (ready(tick) && buffer_.take(tick, inputs)) ++next_play_;
}

}  // namespace nf::arena_net
