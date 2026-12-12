#pragma once

#include <chrono>
#include <memory>
#include <span>

#include "platform/tcp_endpoint.h"

namespace nf {

// One IPv4 TCP connection. Construction connects to or listens on the supplied
// address with a timeout. Transfers return bytes, 0 on disconnect, or -1 to retry.
class TcpSocket {
public:
    TcpSocket(bool host, TcpEndpoint endpoint);
    ~TcpSocket();
    TcpSocket(const TcpSocket&) = delete;
    TcpSocket& operator=(const TcpSocket&) = delete;
    bool wait_for(bool write, std::chrono::steady_clock::time_point deadline);
    int read(std::span<uint8_t> bytes);
    int write(std::span<const uint8_t> bytes);

private:
    struct State;
    std::unique_ptr<State> state_;
};

}  // namespace nf
