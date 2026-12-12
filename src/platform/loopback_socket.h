#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <span>

namespace nf {

// One TCP connection restricted to 127.0.0.1. Construction connects or accepts
// with a timeout. Transfers return a byte count, 0 on disconnect, or -1 to retry.
class LoopbackSocket {
public:
    LoopbackSocket(bool host, uint16_t port);
    ~LoopbackSocket();
    LoopbackSocket(const LoopbackSocket&) = delete;
    LoopbackSocket& operator=(const LoopbackSocket&) = delete;
    bool wait_for(bool write, std::chrono::steady_clock::time_point deadline);
    int read(std::span<uint8_t> bytes);
    int write(std::span<const uint8_t> bytes);

private:
    struct State;
    std::unique_ptr<State> state_;
};

}  // namespace nf
