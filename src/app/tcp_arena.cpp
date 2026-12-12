#include "app/tcp_arena.h"

#include <bit>
#include <cstdio>
#include <span>
#include <stdexcept>

#include "engine/resetmap.h"
#include "net/arena_session.h"
#include "platform/tcp_socket.h"

namespace nf::solo_arena {
namespace {

using namespace std::chrono_literals;
using namespace nf::arena_net;

constexpr auto kStartupTimeout = 30s;
constexpr unsigned kHumanSlots = slot_bit(kDefaultHuman) | slot_bit(kTcpArenaGuest);

// One ordered message link over a nonblocking TCP stream. Partial transfers
// stay here so the session can operate on complete messages.
class TcpArenaTransport final : public ArenaTransport {
public:
    TcpArenaTransport(bool host, TcpEndpoint endpoint, int peer)
        : socket_(host, endpoint), peer_(peer) {}

    Setup exchange_setup(bool host, const Setup& selected) {
        Packet packet{};
        if (host) packet = encode_setup(selected);
        const auto deadline = std::chrono::steady_clock::now() + kStartupTimeout;
        size_t offset = 0;
        while (offset < packet.size()) {
            if (!socket_.wait_for(host, deadline)) throw std::runtime_error("Arena handshake timed out.");
            const auto rest = std::span(packet).subspan(offset);
            const int count = host ? socket_.write(rest) : socket_.read(rest);
            if (count == 0) throw std::runtime_error("Arena peer disconnected during setup.");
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
    TcpSocket socket_;
    int peer_;
    Packet incoming_{};
    Packet outgoing_{};
    size_t received_ = 0;
    size_t written_ = 0;
    bool announced_ = false;
};

void validate_setup(const Setup& setup) {
    if (!ResetMap_IsMultiplayerArena(setup.level) ||
        (setup.test_duel && (setup.level != kTcpArenaSkyrail || setup.score_limit != 2))) {
        throw std::runtime_error("Invalid network Arena setup.");
    }
}

}  // namespace

struct TcpArena::State {
    TcpArenaTransport transport;
    ArenaSession session;
    Setup setup{};

    State(bool host, TcpEndpoint endpoint, const Setup& selected, unsigned delay_ms)
        : transport(host, endpoint, host ? kTcpArenaGuest : kDefaultHuman),
          session(transport, host ? kDefaultHuman : kTcpArenaGuest, kHumanSlots, std::chrono::milliseconds(delay_ms)) {
        if (host) validate_setup(selected);
        setup = transport.exchange_setup(host, selected);
        if (!host) validate_setup(setup);
    }
};

Rules TcpArena::rules() const {
    const Setup& config = setup();
    Rules result;
    result.seed = config.seed;
    result.score_limit = config.score_limit;
    result.roster[kFirstBot].enabled = false;
    result.roster[kTcpArenaGuest].enabled = true;
    for (const int slot : {kDefaultHuman, kTcpArenaGuest}) {
        result.human_controls[slot] = HumanControlOptions{};
        if (config.test_duel) result.roster[slot].health = 30;
    }
    return result;
}

TcpArena::TcpArena(bool host, TcpEndpoint endpoint, const Setup& setup, unsigned delay_ms)
    : state_(std::make_unique<State>(host, endpoint, setup, delay_ms)) {}

TcpArena::~TcpArena() = default;
const Setup& TcpArena::setup() const { return state_->setup; }
ArenaSession& TcpArena::session() { return state_->session; }

void TcpArena::log_desync(const Desync& mismatch) const {
    const auto display = [](uint64_t hash) { return static_cast<unsigned long long>(hash); };
    const auto& config = setup();
    const unsigned participants = round().participants;
    std::fprintf(stderr, "arena_desync round=%u tick=%u local=%d peer=%d level=%08x seed=%08x scenario=%08x "
                         "score_limit=%d slots=%02x local_hash=%016llx peer_hash=%016llx\n",
                 mismatch.round, mismatch.tick, state_->session.local_slot(), mismatch.peer, config.level, config.seed,
                 round().scenario, config.score_limit, participants,
                 display(mismatch.local.combined()), display(mismatch.remote.combined()));
    for (size_t i = 0; i < kHashPartNames.size(); ++i) {
        const auto local = mismatch.local.parts[i];
        const auto peer = mismatch.remote.parts[i];
        std::fprintf(stderr, "arena_desync_component %s %s local=%016llx peer=%016llx\n",
                     kHashPartNames[i], local == peer ? "match" : "mismatch", display(local), display(peer));
    }
    const auto bits = [](float value) { return std::bit_cast<uint32_t>(value); };
    for (const auto& record : state_->session.recent_inputs(mismatch.tick)) {
        for (int slot = 0; slot < kMaxHumans; ++slot) {
            if (!(participants & slot_bit(slot))) continue;
            const auto& input = record.inputs[slot];
            std::fprintf(stderr, "arena_desync_input tick=%u slot=%d yaw=%08x pitch=%08x zoom=%08x pressed=%08x weapon=%d actions=",
                         record.tick, slot, bits(input.yaw), bits(input.pitch), bits(input.zoom_steps), input.pressed, input.weapon);
            const char* separator = "";
            for (float value : input.actions) {
                std::fprintf(stderr, "%s%08x", separator, bits(value));
                separator = ",";
            }
            std::fputc('\n', stderr);
        }
    }
}

}  // namespace nf::solo_arena
