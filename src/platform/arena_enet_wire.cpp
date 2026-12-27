#include "platform/arena_enet_probe.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <deque>
#include <list>
#include <random>
#include <stdexcept>
#include <utility>

#include <enet/enet.h>
#ifdef _WIN32
#include <bcrypt.h>
#endif

#include "engine/arena_tick_buffer.h"
#include "net/arena_connect_status.h"
#include "net/arena_stun.h"

namespace nf::arena_net {
namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using Send = ArenaTransport::Send;
constexpr size_t kPeerLimit = solo_arena::kMaxHumans;
// A guest that redials after the probes get through can leave its earlier request
// half open on the host until ENet times it out. Those need their own room.
constexpr size_t kHostPeers = 2 * kPeerLimit;
constexpr size_t kPacketLimit = kPeerLimit * solo_arena::ArenaTickBuffer::kCapacity;
// Inputs have their own channel, so a reliable packet among them is a protocol error.
// They are unsequenced, so a lost checkpoint does not delay them.
constexpr enet_uint8 kReliableChannel = 0;
constexpr enet_uint8 kDatagramChannel = 1;
constexpr size_t kChannels = 2;
constexpr enet_uint32 kConnectTag = 0x4e46454e;
constexpr std::array<uint8_t, 4> kPunchHeader{'N', 'F', 'P', 1};
constexpr auto kProbeInterval = 150ms;
// Many routers drop an idle UDP mapping after 30 s. 15 s leaves room for one lost packet.
constexpr auto kMappingKeepalive = 15s;
constexpr auto kRedialAfter = 10s;
using PunchNonce = std::array<uint8_t, 8>;
constexpr size_t kPunchNonceOffset = 6 + InviteToken{}.size();
using PunchPacket = std::array<uint8_t, kPunchNonceOffset + PunchNonce{}.size()>;

ENetAddress enet_address(TcpEndpoint endpoint) {
    return {ENET_HOST_TO_NET_32(endpoint.address), endpoint.port};
}

TcpEndpoint tcp_endpoint(const ENetAddress& address) {
    return {ENET_NET_TO_HOST_32(address.host), address.port};
}

struct StunQuery {
    ENetAddress server;
    StunTransaction id{};
    std::optional<TcpEndpoint> result;
};

struct PunchAttempt {
    TcpEndpoint target;
    InviteToken token;
    Clock::time_point expires = Clock::time_point::max();
    ArenaPunchStats stats{};
    PunchNonce nonce{};
    Clock::time_point next_probe{};
    Clock::time_point next_reply{};
    bool confirmed = false;

    bool at(TcpEndpoint endpoint) const { return endpoint == target || stats.peer == endpoint; }
    PunchReport report(bool connected) const {
        return {connected, stats.sent, stats.received, stats.rejected, stats.send_errors, stats.peer && *stats.peer != target};
    }
};

bool stopped(const std::atomic<bool>* cancelled) { return cancelled && cancelled->load(); }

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
    std::deque<EnetPacketPtr> datagrams;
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
        state_.datagrams.clear();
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
        if (!packet || enet_peer_send(&peer_, kReliableChannel, packet.get()) != 0) {
            throw std::runtime_error("Could not queue Arena UDP data.");
        }
        packet.release();
        return Send::Sent;
    }

    bool closed() const override { return generation_ != state_.generation || !state_.connected; }
    bool datagrams() const override { return true; }

    void send_datagram(std::span<const uint8_t> bytes) override {
        if (closed()) return;
        // ENet turns the 65,536th unreliable packet in a row into a reliable one, which the other
        // side rejects. That ended a connection after 18 minutes of play. Unsequenced packets have
        // no such limit: their numbers wrap. They can arrive out of order, as WireLink allows.
        EnetPacketPtr packet(enet_packet_create(bytes.data(), bytes.size(), ENET_PACKET_FLAG_UNSEQUENCED));
        if (!packet || enet_peer_send(&peer_, kDatagramChannel, packet.get()) != 0) {
            throw std::runtime_error("Could not queue Arena UDP data.");
        }
        packet.release();
    }

    std::optional<std::vector<uint8_t>> read_datagram() override {
        if (generation_ != state_.generation || state_.datagrams.empty()) return std::nullopt;
        const auto packet = std::move(state_.datagrams.front());
        state_.datagrams.pop_front();
        return std::vector<uint8_t>(packet->data, packet->data + packet->dataLength);
    }

private:
    ENetPeer& peer_;
    PeerState& state_;
    uint64_t generation_;
};

class EnetWire final : public ArenaEnetProbe {
public:
    EnetWire(bool hosting, std::optional<TcpEndpoint> bind) : hosting_(hosting) {
        (void)enet_runtime();
        ENetAddress address = enet_address(bind.value_or(TcpEndpoint{}));
        host_.reset(enet_host_create(bind ? &address : nullptr, hosting_ ? kHostPeers : 1, kChannels, 0, 0));
        if (!host_) throw std::runtime_error("Could not open the Arena UDP socket.");
        host_->maximumPacketSize = std::max(SetupPacket{}.size(), kMaxInputBatchBytes);
        host_->maximumWaitingData = kPacketLimit * host_->maximumPacketSize;
    }

    void pump(std::chrono::milliseconds wait) override {
        struct PumpScope {
            EnetWire* previous;
            ~PumpScope() { pump_owner_ = previous; }
        } scope{std::exchange(pump_owner_, this)};
        if (service_) service_();
        send_keepalive();
        send_probes();
        host_->intercept = stun_ || !punches_.empty() ? &EnetWire::intercept : nullptr;
        ENetEvent event{};
        int status = enet_host_service(host_.get(), &event, enet_uint32(wait.count()));
        for (size_t i = 0; status > 0 && i < kPacketLimit; ++i) {
            handle(event);
            if (i + 1 == kPacketLimit) break;
            status = enet_host_service(host_.get(), &event, 0);
        }
        if (status < 0) throw std::runtime_error("The Arena UDP socket reported an error.");
    }

    void flush() override { enet_host_flush(host_.get()); }

    std::unique_ptr<WireLink> try_accept() override { return take_accepted(); }

    std::unique_ptr<WireLink> accept(WireDeadline deadline, const std::atomic<bool>* cancelled) override {
        while (!stopped(cancelled) && Clock::now() < deadline) {
            pump(4ms);
            if (auto link = try_accept()) return link;
        }
        if (stopped(cancelled)) throw std::runtime_error("Arena hosting was cancelled.");
        throw ArenaConnectError(ConnectIssue::TimedOut, "Timed out waiting for Arena UDP guests.");
    }

    std::unique_ptr<WireLink> connect(TcpEndpoint endpoint, WireDeadline deadline,
                                      const std::atomic<bool>* cancelled) override {
        const auto address = enet_address(endpoint);
        auto* peer = enet_host_connect(host_.get(), &address, kChannels, kConnectTag);
        if (!peer) throw std::runtime_error("Could not start the Arena UDP connection.");
        auto& state = state_for(*peer);
        while (!state.connected && !stopped(cancelled) && Clock::now() < deadline) {
            pump(4ms);
            if (peer->state == ENET_PEER_STATE_DISCONNECTED) break;
        }
        if (stopped(cancelled)) throw std::runtime_error("Arena joining was cancelled.");
        if (!state.connected) throw ArenaConnectError(ConnectIssue::TimedOut, "Could not connect to the Arena UDP host.");
        return std::make_unique<EnetLink>(*peer, state);
    }

    std::unique_ptr<WireLink> join_lobby(TcpEndpoint host, const GuestJoin& join,
                                         const std::atomic<bool>* cancelled) override {
        ENetPeer* peer = nullptr;
        uint64_t generation = 0;
        Clock::time_point dialed;
        const auto dial = [&](TcpEndpoint endpoint) {
            if (peer) enet_peer_reset(peer);
            const auto address = enet_address(endpoint);
            peer = enet_host_connect(host_.get(), &address, kChannels, kConnectTag);
            if (!peer) throw std::runtime_error("Could not start the Arena UDP connection.");
            generation = state_for(*peer).generation;
            dialed = Clock::now();
        };
        PunchAttempt* attempt = nullptr;
        bool connected = false;
        struct Finish {
            std::function<void()> run;
            ~Finish() { run(); }
        } finish{[&] {
            if (attempt && join.punched) join.punched(attempt->report(connected));
            punches_.clear();
        }};
        const auto started = Clock::now();
        auto deadline = started + join.direct_limit;
        bool waiting = true;  // for a direct answer
        bool dialed_peer = false;
        dial(host);
        while (!stopped(cancelled) && Clock::now() < deadline) {
            pump(4ms);
            // A host that refuses the guest connects and closes. The link reports that.
            if (state_for(*peer).generation != generation) {
                connected = state_for(*peer).connected;
                return std::make_unique<EnetLink>(*peer, state_for(*peer));
            }
            const auto now = Clock::now();
            if (waiting && now >= started + join.direct_wait) {
                waiting = false;
                // The request in flight goes on: this pumps the same socket.
                auto observed = stun_observations(join.stun_services, cancelled);
                if (join.test_loopback && observed.empty()) observed.push_back(TcpEndpoint{TcpEndpoint::kLoopback, bound_endpoint().port});
                if (stopped(cancelled) || state_for(*peer).generation != generation) continue;
                const auto path = choose_return_path(observed, join.test_loopback);
                if (path.endpoint) {
                    attempt = &add_punch(host, join.token);
                    deadline = Clock::now() + join.return_limit;
                }
                if (join.no_answer) join.no_answer(path);
                continue;
            }
            // Once the probes get through, dial the address they came from at once: ENet
            // may be many seconds from resending the first request.
            const bool confirmed = attempt && attempt->confirmed;
            const bool gave_up = peer->state == ENET_PEER_STATE_DISCONNECTED && now >= dialed + 1s;
            if ((confirmed && (!dialed_peer || now >= dialed + kRedialAfter)) || gave_up) {
                dialed_peer = confirmed;
                dial(confirmed ? *attempt->stats.peer : host);
            }
        }
        if (stopped(cancelled)) throw std::runtime_error("Arena joining was cancelled.");
        if (attempt) throw std::runtime_error("The return code expired before the host connected. Ask for a new invitation and try again.");
        throw ArenaConnectError(ConnectIssue::TimedOut, "Could not connect to the Arena UDP host.");
    }

    void open_lobby(const InviteToken& token, std::function<void()> service) override {
        lobby_token_ = token;
        service_ = std::move(service);
        next_keepalive_ = Clock::now() + kMappingKeepalive;
    }

    void punch_guest(TcpEndpoint endpoint, WireDeadline expires) override {
        if (sealed_ || !lobby_token_) return;
        // Pasting the same code again restarts its time.
        std::erase_if(punches_, [&](const auto& attempt) { return attempt.target == endpoint; });
        if (punches_.size() >= kPeerLimit) {
            reports_.push_back(punches_.front().report(false));
            punches_.pop_front();
        }
        add_punch(endpoint, *lobby_token_).expires = expires;
    }

    std::vector<PunchReport> take_punch_reports() override { return std::exchange(reports_, {}); }

    void seal_lobby() override {
        sealed_ = true;
        service_ = nullptr;
        lobby_token_.reset();
        punches_.clear();
        for (const auto& [peer, generation] : accepted_) {
            auto& state = state_for(*peer);
            if (state.generation != generation || !state.connected) continue;
            enet_peer_disconnect_now(peer, 0);
            state.connected = false;
            state.inbox.clear();
            state.datagrams.clear();
        }
        accepted_.clear();
    }

    TcpEndpoint bound_endpoint() const override {
        ENetAddress address{};
        if (enet_socket_get_address(host_->socket, &address) != 0 || !address.port) {
            throw std::runtime_error("Could not read the bound Arena UDP port.");
        }
        return tcp_endpoint(address);
    }

    std::optional<TcpEndpoint> stun_endpoint(std::span<const std::string> services,
                                             const std::atomic<bool>* cancelled) override {
        for (const auto& service : services) {
            if (stopped(cancelled)) break;
            if (const auto result = query_stun(service, cancelled)) return result;
        }
        return std::nullopt;
    }

    std::vector<std::optional<TcpEndpoint>> stun_observations(
        std::span<const std::string> services, const std::atomic<bool>* cancelled) override {
        std::vector<std::optional<TcpEndpoint>> results;
        results.reserve(services.size());
        for (const auto& service : services) {
            results.push_back(stopped(cancelled) ? std::nullopt : query_stun(service, cancelled));
        }
        return results;
    }

    std::unique_ptr<WireLink> punch(TcpEndpoint endpoint, const InviteToken& token, WireDeadline deadline,
                                    const std::atomic<bool>* cancelled, ArenaPunchStats& stats) override {
        auto& attempt = add_punch(endpoint, token);
        struct PunchScope {
            std::list<PunchAttempt>& attempts;
            ArenaPunchStats& stats;
            ~PunchScope() {
                stats = attempts.back().stats;
                attempts.clear();
            }
        } scope{punches_, stats};
        while (!stopped(cancelled) && Clock::now() < deadline) {
            pump(10ms);
            if (hosting_) {
                if (auto link = take_accepted(&attempt)) return link;
            } else if (attempt.confirmed) {
                return connect(*attempt.stats.peer, std::min(deadline, Clock::now() + 15s), cancelled);
            }
        }
        if (stopped(cancelled)) throw std::runtime_error("Arena punch probe was cancelled.");
        if (attempt.stats.peer) throw std::runtime_error("Peer probes arrived, but ENet did not connect before the deadline.");
        throw std::runtime_error("No valid peer probes arrived. Check the return-code exchange and try separate networks.");
    }

private:
    std::unique_ptr<WireLink> take_accepted(const PunchAttempt* only = nullptr) {
        while (!accepted_.empty()) {
            const auto [peer, generation] = accepted_.front();
            accepted_.pop_front();
            auto& state = state_for(*peer);
            if (!state.connected || state.generation != generation) continue;
            auto link = std::make_unique<EnetLink>(*peer, state);
            if (!only || only->stats.peer == tcp_endpoint(peer->address)) return link;
        }
        return {};
    }

    std::optional<TcpEndpoint> query_stun(const std::string& service, const std::atomic<bool>* cancelled) {
        const auto colon = service.find(':');
        if (colon == std::string::npos || colon == 0 || colon != service.rfind(':')) return std::nullopt;
        const auto port = parse_tcp_endpoint(std::string_view(service).substr(colon + 1));
        if (!port) return std::nullopt;
        ENetAddress server{};
        server.port = port->port;
        if (enet_address_set_host(&server, service.substr(0, colon).c_str()) != 0) return std::nullopt;
        stun_ = StunQuery{server};
        arena_secure_random(stun_->id);
        auto request = stun_binding_request(stun_->id);
        ENetBuffer bytes{};
        bytes.data = request.data();
        bytes.dataLength = request.size();
        const auto deadline = Clock::now() + 900ms;
        auto next_send = Clock::now();
        while (!stun_->result && !stopped(cancelled) && Clock::now() < deadline) {
            if (Clock::now() >= next_send) {
                if (enet_socket_send(host_->socket, &server, &bytes, 1) < 0) break;
                next_send += 300ms;
            }
            pump(10ms);
        }
        const auto result = stun_->result;
        if (result) mapping_server_ = server;
        stun_.reset();
        return result;
    }

    // The answer is not needed. ENet ignores it, like any other datagram without a valid peer.
    void send_keepalive() {
        if (!service_ || !mapping_server_ || Clock::now() < next_keepalive_) return;
        next_keepalive_ = Clock::now() + kMappingKeepalive;
        StunTransaction id{};
        arena_secure_random(id);
        auto request = stun_binding_request(id);
        ENetBuffer bytes{};
        bytes.data = request.data();
        bytes.dataLength = request.size();
        (void)enet_socket_send(host_->socket, &*mapping_server_, &bytes, 1);
    }

    PunchAttempt& add_punch(TcpEndpoint endpoint, const InviteToken& token) {
        auto& attempt = punches_.emplace_back(PunchAttempt{endpoint, token});
        arena_secure_random(attempt.nonce);
        return attempt;
    }

    void send_probes() {
        const auto now = Clock::now();
        std::erase_if(punches_, [&](const auto& attempt) {
            if (now < attempt.expires) return false;
            reports_.push_back(attempt.report(false));
            return true;
        });
        for (auto& attempt : punches_) {
            if (now < attempt.next_probe) continue;
            send_punch(attempt, attempt.stats.peer.value_or(attempt.target), false, attempt.nonce);
            attempt.next_probe = now + kProbeInterval;
        }
    }

    void finish_punch(TcpEndpoint guest) {
        const auto found = std::ranges::find_if(punches_, [&](const auto& attempt) { return attempt.at(guest); });
        if (found == punches_.end()) return;
        reports_.push_back(found->report(true));
        punches_.erase(found);
    }

    void send_punch(PunchAttempt& attempt, TcpEndpoint endpoint, bool reply, std::span<const uint8_t> nonce) {
        PunchPacket packet{};
        std::ranges::copy(kPunchHeader, packet.begin());
        packet[4] = uint8_t(hosting_);
        packet[5] = uint8_t(reply);
        std::ranges::copy(attempt.token, packet.begin() + 6);
        std::ranges::copy(nonce, packet.begin() + kPunchNonceOffset);
        const auto dest = enet_address(endpoint);
        ENetBuffer data{};
        data.data = packet.data();
        data.dataLength = packet.size();
        const int sent = enet_socket_send(host_->socket, &dest, &data, 1);
        if (sent > 0) ++attempt.stats.sent;
        else if (sent < 0) ++attempt.stats.send_errors;
    }

    void receive_punch(TcpEndpoint from, std::span<const uint8_t> bytes) {
        const bool valid = bytes.size() == PunchPacket{}.size() && bytes[3] == kPunchHeader[3] &&
                           bytes[4] == uint8_t(!hosting_) && bytes[5] <= 1 && from.port != 0;
        const auto nonce = valid ? bytes.subspan(kPunchNonceOffset) : bytes;
        const bool reply = valid && bytes[5] == 1;
        PunchAttempt* match = nullptr;
        for (auto& attempt : punches_) {
            if (!valid || from.address != attempt.target.address ||
                !std::equal(attempt.token.begin(), attempt.token.end(), bytes.begin() + 6)) continue;
            // Two guests can share an address. The nonce tells their replies apart.
            if (reply ? std::ranges::equal(nonce, attempt.nonce) : !match || attempt.at(from)) match = &attempt;
        }
        if (!match) {
            for (auto& attempt : punches_) ++attempt.stats.rejected;
            return;
        }
        auto& attempt = *match;
        ++attempt.stats.received;
        if (!attempt.confirmed || reply) attempt.stats.peer = from;
        if (reply) attempt.confirmed = true;
        else if (Clock::now() >= attempt.next_reply) {
            send_punch(attempt, from, true, nonce);
            attempt.next_reply = Clock::now() + 100ms;
        }
    }

    static int ENET_CALLBACK intercept(ENetHost* host, ENetEvent*) {
        auto* wire = pump_owner_;
        if (wire == nullptr || wire->host_.get() != host) return 0;
        const auto& source = host->receivedAddress;
        const std::span bytes(host->receivedData, host->receivedDataLength);
        if (!wire->punches_.empty() && bytes.size() >= 3 &&
            std::equal(kPunchHeader.begin(), kPunchHeader.begin() + 3, bytes.begin())) {
            wire->receive_punch(tcp_endpoint(source), bytes);
            return 1;
        }
        auto& stun = wire->stun_;
        if (!stun || source.host != stun->server.host || source.port != stun->server.port || !stun_datagram(bytes)) return 0;
        if (const auto result = stun_binding_endpoint(bytes, stun->id)) stun->result = result;
        return 1;
    }

    PeerState& state_for(ENetPeer& peer) { return peers_[size_t(&peer - host_->peers)]; }

    void handle(const ENetEvent& event) {
        auto& state = state_for(*event.peer);
        switch (event.type) {
            case ENET_EVENT_TYPE_CONNECT:
                if (hosting_ && (sealed_ || event.data != kConnectTag || accepted_.size() >= kPeerLimit)) {
                    enet_peer_disconnect_now(event.peer, 0);
                    return;
                }
                state.inbox.clear();
                state.datagrams.clear();
                ++state.generation;
                state.connected = true;
                // ENet discards unreliable packets when the round trip varies. With no
                // deceleration it keeps sending all of them.
                enet_peer_throttle_configure(event.peer, ENET_PEER_PACKET_THROTTLE_INTERVAL, ENET_PEER_PACKET_THROTTLE_SCALE, 0);
                if (hosting_) accepted_.emplace_back(event.peer, state.generation);
                if (lobby_token_) finish_punch(tcp_endpoint(event.peer->address));
                break;
            case ENET_EVENT_TYPE_RECEIVE: {
                EnetPacketPtr packet(event.packet);
                if (state.connected && event.channelID == kDatagramChannel && !(packet->flags & ENET_PACKET_FLAG_RELIABLE)) {
                    if (state.datagrams.size() >= kPacketLimit) state.datagrams.pop_front();
                    state.datagrams.push_back(std::move(packet));
                    break;
                }
                if (!state.connected || event.channelID != kReliableChannel || !(packet->flags & ENET_PACKET_FLAG_RELIABLE) ||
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

    inline static thread_local EnetWire* pump_owner_ = nullptr;
    std::optional<StunQuery> stun_;
    std::list<PunchAttempt> punches_;
    std::vector<PunchReport> reports_;
    std::optional<InviteToken> lobby_token_;
    std::function<void()> service_;
    std::optional<ENetAddress> mapping_server_;
    Clock::time_point next_keepalive_{};
    const bool hosting_;
    bool sealed_ = false;
    std::unique_ptr<ENetHost, decltype(&enet_host_destroy)> host_{nullptr, &enet_host_destroy};
    std::array<PeerState, kHostPeers> peers_;
    std::deque<std::pair<ENetPeer*, uint64_t>> accepted_;
};

}  // namespace

void arena_secure_random(std::span<uint8_t> bytes) {
#ifdef _WIN32
    if (BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) {
        throw std::runtime_error("Could not generate a random Arena invitation.");
    }
#elif defined(__APPLE__)
    arc4random_buf(bytes.data(), bytes.size());
#else
    std::random_device random;
    for (auto& byte : bytes) byte = uint8_t(random());
#endif
}

std::unique_ptr<ArenaWire> make_enet_wire(std::optional<TcpEndpoint> listen) {
    return std::make_unique<EnetWire>(listen.has_value(), listen);
}

std::unique_ptr<ArenaEnetProbe> make_enet_probe_wire(bool hosting, TcpEndpoint bind) {
    return std::make_unique<EnetWire>(hosting, bind);
}

}  // namespace nf::arena_net
