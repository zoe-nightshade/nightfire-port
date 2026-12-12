#include "app/localhost_arena.h"

#include <span>
#include <stdexcept>

#include "engine/resetmap.h"
#include "net/arena_session.h"
#include "platform/loopback_socket.h"

namespace nf::solo_arena {
namespace {

using namespace std::chrono_literals;
using namespace nf::arena_net;

constexpr auto kStartupTimeout = 30s;
constexpr unsigned kHumanSlots = slot_bit(kDefaultHuman) | slot_bit(kLocalhostGuest);

// One ordered message link over a nonblocking TCP stream. Partial transfers
// stay here so the session can operate on complete messages.
class LoopbackArenaTransport final : public ArenaTransport {
public:
    LoopbackArenaTransport(bool host, uint16_t port, int peer)
        : socket_(host, port), peer_(peer) {}

    Setup exchange_setup(bool host, const Setup& selected) {
        Packet packet{};
        if (host) packet = encode_setup(selected);
        const auto deadline = std::chrono::steady_clock::now() + kStartupTimeout;
        size_t offset = 0;
        while (offset < packet.size()) {
            if (!socket_.wait_for(host, deadline)) throw std::runtime_error("Localhost Arena handshake timed out.");
            const auto rest = std::span(packet).subspan(offset);
            const int count = host ? socket_.write(rest) : socket_.read(rest);
            if (count == 0) throw std::runtime_error("Localhost Arena peer disconnected during setup.");
            if (count > 0) offset += size_t(count);
        }
        return host ? selected : decode_setup(packet);
    }

    std::optional<TransportEvent> receive(int peer) override {
        if (peer != peer_) return std::nullopt;
        if (!announced_) {
            announced_ = true;
            return TransportEvent{TransportEvent::Kind::Connected};
        }
        while (received_ < incoming_.size()) {
            const int count = socket_.read(std::span(incoming_).subspan(received_));
            if (count < 0) return std::nullopt;
            if (count == 0) return TransportEvent{TransportEvent::Kind::Disconnected};
            received_ += size_t(count);
        }
        received_ = 0;
        return TransportEvent{TransportEvent::Kind::Message, decode_message(incoming_)};
    }

    Send send(int peer, const Message& message) override {
        if (peer != peer_) return Send::Disconnected;
        if (written_ == 0) outgoing_ = encode_message(message);
        while (written_ < outgoing_.size()) {
            const int count = socket_.write(std::span(outgoing_).subspan(written_));
            if (count < 0) return Send::Blocked;
            if (count == 0) return Send::Disconnected;
            written_ += size_t(count);
        }
        written_ = 0;
        return Send::Sent;
    }

private:
    LoopbackSocket socket_;
    int peer_;
    Packet incoming_{};
    Packet outgoing_{};
    size_t received_ = 0;
    size_t written_ = 0;
    bool announced_ = false;
};

void validate_setup(const Setup& setup) {
    if (!ResetMap_IsMultiplayerArena(setup.level) ||
        (setup.test_duel && (setup.level != kLocalhostSkyrail || setup.score_limit != 2))) {
        throw std::runtime_error("Invalid localhost Arena setup.");
    }
}

}  // namespace

struct LocalhostArena::State {
    LoopbackArenaTransport transport;
    ArenaSession session;
    Setup setup{};

    State(bool host, uint16_t port, const Setup& selected, unsigned delay_ms)
        : transport(host, port, host ? kLocalhostGuest : kDefaultHuman),
          session(transport, host ? kDefaultHuman : kLocalhostGuest, kHumanSlots, std::chrono::milliseconds(delay_ms)) {
        if (host) validate_setup(selected);
        setup = transport.exchange_setup(host, selected);
        if (!host) validate_setup(setup);
    }
};

Rules LocalhostArena::rules() const {
    const Setup& config = setup();
    Rules result;
    result.seed = config.seed;
    result.score_limit = config.score_limit;
    result.roster[kFirstBot].enabled = false;
    result.roster[kLocalhostGuest].enabled = true;
    for (const int slot : {kDefaultHuman, kLocalhostGuest}) {
        result.human_controls[slot] = HumanControlOptions{};
        if (config.test_duel) result.roster[slot].health = 30;
    }
    return result;
}

LocalhostArena::LocalhostArena(bool host, uint16_t port, const Setup& setup, unsigned delay_ms)
    : state_(std::make_unique<State>(host, port, setup, delay_ms)) {}

LocalhostArena::~LocalhostArena() = default;
const Setup& LocalhostArena::setup() const { return state_->setup; }
ArenaSession& LocalhostArena::session() { return state_->session; }

}  // namespace nf::solo_arena
