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
using Deadline = std::chrono::steady_clock::time_point;

void validate_setup(const Setup& setup) {
    const auto& rules = setup.rules;
    if (!ResetMap_IsMultiplayerArena(setup.level) ||
        (setup.test_duel && (setup.level != kTcpArenaSkyrail || rules.score_limit != 2))) {
        throw std::runtime_error("Invalid network Arena map or test configuration.");
    }
    if (rules.scenario != kArenaScenario || rules.occupied_slots() != kHumanSlots) {
        throw std::runtime_error("This network build supports Arena with two human players.");
    }
    for (const int slot : {kDefaultHuman, kTcpArenaGuest}) {
        if (!rules.human_controls[slot]) throw std::runtime_error("Missing shared Arena player controls.");
    }
}

// One ordered message link over a nonblocking TCP stream. Partial transfers
// stay here so the session can operate on complete messages.
class TcpArenaTransport final : public ArenaTransport {
public:
    TcpArenaTransport(bool host, TcpEndpoint endpoint, int peer)
        : socket_(host, endpoint), peer_(peer) {}

    Setup exchange_setup(bool host, const Setup& selected, const Compatibility& identity) {
        const auto deadline = std::chrono::steady_clock::now() + kStartupTimeout;
        auto hello = encode_compatibility(identity);
        transfer(hello, true, deadline);
        transfer(hello, false, deadline);
        check_compatibility(identity, decode_compatibility(hello));

        if (host) {
            validate_setup(selected);
            auto packet = encode_setup(selected);
            transfer(packet, true, deadline);
            Packet ack{};
            transfer(ack, false, deadline);
            if (!decode_setup_ack(ack)) throw std::runtime_error("The Arena guest rejected the host's match setup.");
            return selected;
        }

        SetupPacket packet{};
        transfer(packet, false, deadline);
        Setup setup;
        try {
            setup = decode_setup(packet);
            validate_setup(setup);
        } catch (const std::runtime_error&) {
            auto ack = encode_setup_ack(false);
            transfer(ack, true, deadline);
            throw;
        }
        auto ack = encode_setup_ack(true);
        transfer(ack, true, deadline);
        return setup;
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
    void transfer(std::span<uint8_t> packet, bool write, Deadline deadline) {
        while (!packet.empty()) {
            if (!socket_.wait_for(write, deadline)) throw std::runtime_error("Arena handshake timed out.");
            const int count = write ? socket_.write(packet) : socket_.read(packet);
            if (count == 0) throw std::runtime_error("Arena peer disconnected during setup.");
            if (count > 0) packet = packet.subspan(size_t(count));
        }
    }

    TcpSocket socket_;
    int peer_;
    Packet incoming_{};
    Packet outgoing_{};
    size_t received_ = 0;
    size_t written_ = 0;
    bool announced_ = false;
};

}  // namespace

struct TcpArena::State {
    TcpArenaTransport transport;
    Setup setup;
    ArenaSession session;

    State(bool host, TcpEndpoint endpoint, const Setup& selected, const Compatibility& identity, unsigned delay_ms)
        : transport(host, endpoint, host ? kTcpArenaGuest : kDefaultHuman),
          setup(transport.exchange_setup(host, selected, identity)),
          session(transport, host ? kDefaultHuman : kTcpArenaGuest,
                  setup.rules.occupied_slots(), std::chrono::milliseconds(delay_ms)) {}
};

const Rules& TcpArena::rules() const { return setup().rules; }

TcpArena::TcpArena(bool host, TcpEndpoint endpoint, const Setup& setup, const Compatibility& identity, unsigned delay_ms)
    : state_(std::make_unique<State>(host, endpoint, setup, identity, delay_ms)) {}

TcpArena::~TcpArena() = default;
const Setup& TcpArena::setup() const { return state_->setup; }
ArenaSession& TcpArena::session() { return state_->session; }

void TcpArena::log_desync(const Desync& mismatch) const {
    const auto display = [](uint64_t hash) { return static_cast<unsigned long long>(hash); };
    const auto& config = setup();
    const unsigned participants = round().participants;
    std::fprintf(stderr, "arena_desync round=%u tick=%u local=%d peer=%d level=%08x seed=%08x scenario=%08x "
                         "score_limit=%d slots=%02x phase=%s local_hash=%016llx peer_hash=%016llx\n",
                 mismatch.round, mismatch.tick, state_->session.local_slot(), mismatch.peer, config.level,
                 config.rules.seed.value_or(0), round().scenario, config.rules.score_limit, participants,
                 mismatch.initial ? "initial" : "play",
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
