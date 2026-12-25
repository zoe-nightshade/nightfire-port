#pragma once

#include <chrono>
#include <memory>
#include <span>

#include "platform/tcp_endpoint.h"

namespace nf {

// One IPv4 TCP connection. Transfers return bytes, 0 on disconnect, or -1 to retry.
class TcpSocket {
public:
    explicit TcpSocket(TcpEndpoint endpoint);
    ~TcpSocket();
    TcpSocket(const TcpSocket&) = delete;
    TcpSocket& operator=(const TcpSocket&) = delete;
    bool wait_for(bool write, std::chrono::steady_clock::time_point deadline);
    int read(std::span<uint8_t> bytes);
    int write(std::span<const uint8_t> bytes);

private:
    friend class TcpListener;
    struct State;
    explicit TcpSocket(std::unique_ptr<State> state);
    std::unique_ptr<State> state_;
};

class TcpListener {
public:
    explicit TcpListener(TcpEndpoint endpoint);
    ~TcpListener();
    std::unique_ptr<TcpSocket> accept(std::chrono::steady_clock::time_point deadline);

private:
    struct State;
    std::unique_ptr<State> state_;
};

// The last socket error on this thread, and whether it means "no route to host".
int last_socket_error();
bool host_unreachable(int error);
// Sends one datagram from a new socket and returns the system error, or 0. The
// interface address may be zero to use the default one.
int udp_send_error(uint32_t interface_address, TcpEndpoint to, std::span<const uint8_t> bytes);

}  // namespace nf
