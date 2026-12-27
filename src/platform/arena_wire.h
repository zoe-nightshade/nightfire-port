#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include "net/arena_invite.h"
#include "net/arena_stun.h"
#include "net/arena_transport.h"
#include "platform/tcp_endpoint.h"

namespace nf::arena_net {

using WireDeadline = std::chrono::steady_clock::time_point;

// A physical connection. The handshake and host routing use the same packet
// formats on both transports.
class WireLink {
public:
    virtual ~WireLink() = default;
    virtual bool read(std::span<uint8_t> packet) = 0;
    virtual ArenaTransport::Send send(std::span<const uint8_t> packet) = 0;
    virtual bool closed() const = 0;
    // Unreliable packets, separate from the ordered stream above. They can be lost or reordered.
    virtual bool datagrams() const { return false; }
    virtual void send_datagram(std::span<const uint8_t>) {}
    virtual std::optional<std::vector<uint8_t>> read_datagram() { return std::nullopt; }
};

// Counts for the log. No addresses, codes or tokens.
struct PunchReport {
    bool connected = false;
    unsigned sent = 0;
    unsigned received = 0;
    unsigned rejected = 0;
    unsigned send_errors = 0;
    bool source_changed = false;  // the peer answered from another port than its code said
};

struct GuestJoin {
    InviteToken token;
    std::span<const std::string> stun_services;
    // ENet sends its request at 0, 0.5 and 1.5 s, so a reachable host has had three
    // chances (and two packets may be lost) before the return code comes up.
    std::chrono::milliseconds direct_wait{3000};
    std::chrono::milliseconds direct_limit{30000};  // without a return code
    std::chrono::milliseconds return_limit{300000};  // the life of an invitation lobby
    bool test_loopback = false;  // localhost fixtures only
    // Called once if the host has not answered. The direct attempt goes on.
    std::function<void(const ReturnPath&)> no_answer;
    std::function<void(const PunchReport&)> punched;
};

class ArenaWire {
public:
    virtual ~ArenaWire() = default;
    virtual void pump(std::chrono::milliseconds wait) = 0;
    // Sends what the links queued, without receiving.
    virtual void flush() {}
    // The next waiting connection, or null. Pump the wire between calls.
    virtual std::unique_ptr<WireLink> try_accept() = 0;
    virtual std::unique_ptr<WireLink> connect(TcpEndpoint endpoint, WireDeadline deadline,
                                              const std::atomic<bool>* cancelled) = 0;
    // Connects to an invitation. If the host does not answer, finds this socket's
    // public endpoint and sends probes to the host until it answers them.
    virtual std::unique_ptr<WireLink> join_lobby(TcpEndpoint host, const GuestJoin&, const std::atomic<bool>* cancelled) {
        return connect(host, std::chrono::steady_clock::now() + std::chrono::seconds(30), cancelled);
    }
    // Until seal_lobby(), every pump calls `service` and keeps the STUN mapping alive.
    virtual void open_lobby(const InviteToken&, std::function<void()>) {}
    // Sends probes to a guest's return endpoint while the lobby goes on accepting others.
    virtual void punch_guest(TcpEndpoint, WireDeadline) {}
    virtual std::vector<PunchReport> take_punch_reports() { return {}; }
    virtual void seal_lobby() {}
    virtual TcpEndpoint bound_endpoint() const { return {}; }
    virtual std::optional<TcpEndpoint> stun_endpoint(std::span<const std::string>, const std::atomic<bool>*) {
        return std::nullopt;
    }
};

void arena_secure_random(std::span<uint8_t> bytes);
std::unique_ptr<ArenaWire> make_tcp_wire(std::optional<TcpEndpoint> listen);
std::unique_ptr<ArenaWire> make_enet_wire(std::optional<TcpEndpoint> listen);

}  // namespace nf::arena_net
