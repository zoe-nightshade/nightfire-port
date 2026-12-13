#include "platform/arena_wire.h"

#include <algorithm>
#include <array>
#include <deque>
#include <stdexcept>

#include <enet/enet.h>

#include "engine/arena_tick_buffer.h"

namespace nf::arena_net {
namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using Send = ArenaTransport::Send;
constexpr size_t kPeerLimit = solo_arena::kMaxHumans;
constexpr size_t kPacketLimit = kPeerLimit * solo_arena::ArenaTickBuffer::kCapacity;
constexpr enet_uint32 kConnectTag = 0x4e46454e;

struct EnetRuntime {
    EnetRuntime() {
        if (enet_initialize() != 0) throw std::runtime_error("Could not initialize ENet.");
    }
    ~EnetRuntime() { enet_deinitialize(); }
};

const EnetRuntime& enet_runtime() {
    static const EnetRuntime runtime;
    return runtime;
}

struct PacketDeleter {
    void operator()(ENetPacket* packet) const { enet_packet_destroy(packet); }
};
using EnetPacketPtr = std::unique_ptr<ENetPacket, PacketDeleter>;

struct PeerState {
    std::deque<EnetPacketPtr> inbox;
    uint64_t generation = 0;
    bool connected = false;
};

class EnetLink final : public WireLink {
public:
    EnetLink(ENetPeer& peer, PeerState& state) : peer_(peer), state_(state), generation_(state.generation) {}
    ~EnetLink() override {
        if (generation_ != state_.generation) return;
        if (state_.connected) enet_peer_disconnect_now(&peer_, 0);
        state_.connected = false;
        state_.inbox.clear();
    }

    bool read(std::span<uint8_t> packet) override {
        if (generation_ != state_.generation || state_.inbox.empty()) return false;
        auto incoming = std::move(state_.inbox.front());
        state_.inbox.pop_front();
        if (incoming->dataLength != packet.size()) throw std::runtime_error("Invalid Arena UDP packet length.");
        std::copy_n(incoming->data, incoming->dataLength, packet.begin());
        return true;
    }

    Send send(std::span<const uint8_t> bytes) override {
        if (closed()) return Send::Disconnected;
        if (enet_list_size(&peer_.outgoingCommands) + enet_list_size(&peer_.sentReliableCommands) >= kPacketLimit) {
            return Send::Blocked;
        }
        EnetPacketPtr packet(enet_packet_create(bytes.data(), bytes.size(), ENET_PACKET_FLAG_RELIABLE));
        if (!packet || enet_peer_send(&peer_, 0, packet.get()) != 0) {
            throw std::runtime_error("Could not queue Arena UDP data.");
        }
        packet.release();
        return Send::Sent;
    }

    bool closed() const override { return generation_ != state_.generation || !state_.connected; }

private:
    ENetPeer& peer_;
    PeerState& state_;
    uint64_t generation_;
};

class EnetWire final : public ArenaWire {
public:
    explicit EnetWire(std::optional<TcpEndpoint> listen) : hosting_(listen.has_value()) {
        (void)enet_runtime();
        ENetAddress address{};
        if (listen) {
            address.host = ENET_HOST_TO_NET_32(listen->address);
            address.port = listen->port;
        }
        host_.reset(enet_host_create(listen ? &address : nullptr, hosting_ ? kPeerLimit : 1, 1, 0, 0));
        if (!host_) throw std::runtime_error("Could not open the Arena UDP socket.");
        host_->maximumPacketSize = SetupPacket{}.size();
        host_->maximumWaitingData = kPacketLimit * host_->maximumPacketSize;
    }

    void pump(std::chrono::milliseconds wait) override {
        ENetEvent event{};
        int status = enet_host_service(host_.get(), &event, enet_uint32(wait.count()));
        for (size_t i = 0; status > 0 && i < kPacketLimit; ++i) {
            handle(event);
            if (i + 1 == kPacketLimit) break;
            status = enet_host_service(host_.get(), &event, 0);
        }
        if (status < 0) throw std::runtime_error("The Arena UDP socket reported an error.");
    }

    std::unique_ptr<WireLink> accept(WireDeadline deadline) override {
        while (Clock::now() < deadline) {
            pump(4ms);
            while (!accepted_.empty()) {
                const auto [peer, generation] = accepted_.front();
                accepted_.pop_front();
                auto& state = state_for(*peer);
                if (state.connected && state.generation == generation) return std::make_unique<EnetLink>(*peer, state);
            }
        }
        throw std::runtime_error("Timed out waiting for Arena UDP guests.");
    }

    std::unique_ptr<WireLink> connect(TcpEndpoint endpoint, WireDeadline deadline) override {
        const ENetAddress address{ENET_HOST_TO_NET_32(endpoint.address), endpoint.port};
        auto* peer = enet_host_connect(host_.get(), &address, 1, kConnectTag);
        if (!peer) throw std::runtime_error("Could not start the Arena UDP connection.");
        auto& state = state_for(*peer);
        while (!state.connected && Clock::now() < deadline) {
            pump(4ms);
            if (peer->state == ENET_PEER_STATE_DISCONNECTED) break;
        }
        if (!state.connected) throw std::runtime_error("Could not connect to the Arena UDP host.");
        return std::make_unique<EnetLink>(*peer, state);
    }

private:
    PeerState& state_for(ENetPeer& peer) { return peers_[size_t(&peer - host_->peers)]; }

    void handle(const ENetEvent& event) {
        auto& state = state_for(*event.peer);
        switch (event.type) {
            case ENET_EVENT_TYPE_CONNECT:
                if ((hosting_ && event.data != kConnectTag) || (hosting_ && accepted_.size() >= kPeerLimit)) {
                    enet_peer_disconnect_now(event.peer, 0);
                    return;
                }
                state.inbox.clear();
                ++state.generation;
                state.connected = true;
                if (hosting_) accepted_.emplace_back(event.peer, state.generation);
                break;
            case ENET_EVENT_TYPE_RECEIVE: {
                EnetPacketPtr packet(event.packet);
                if (!state.connected || event.channelID != 0 || !(packet->flags & ENET_PACKET_FLAG_RELIABLE) ||
                    state.inbox.size() >= kPacketLimit) {
                    enet_peer_disconnect_now(event.peer, 0);
                    state.connected = false;
                    return;
                }
                state.inbox.push_back(std::move(packet));
                break;
            }
            case ENET_EVENT_TYPE_DISCONNECT:
                state.connected = false;
                break;
            default:
                break;
        }
    }

    const bool hosting_;
    std::unique_ptr<ENetHost, decltype(&enet_host_destroy)> host_{nullptr, &enet_host_destroy};
    std::array<PeerState, kPeerLimit> peers_;
    std::deque<std::pair<ENetPeer*, uint64_t>> accepted_;
};

}  // namespace

std::unique_ptr<ArenaWire> make_enet_wire(std::optional<TcpEndpoint> listen) {
    return std::make_unique<EnetWire>(listen);
}

}  // namespace nf::arena_net
