#pragma once

#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <span>
#include <vector>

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
    // Unreliable packets, separate from the ordered stream above.
    virtual bool datagrams() const { return false; }
    virtual void send_datagram(std::span<const uint8_t>) {}
    virtual std::optional<std::vector<uint8_t>> read_datagram() { return std::nullopt; }
};

class ArenaWire {
public:
    virtual ~ArenaWire() = default;
    virtual void pump(std::chrono::milliseconds wait) = 0;
    // Sends what the links queued, without receiving.
    virtual void flush() {}
    virtual std::unique_ptr<WireLink> accept(WireDeadline deadline, const std::atomic<bool>* cancelled) = 0;
    virtual std::unique_ptr<WireLink> connect(TcpEndpoint endpoint, WireDeadline deadline,
                                              const std::atomic<bool>* cancelled) = 0;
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
