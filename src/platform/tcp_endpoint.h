#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace nf {

struct TcpEndpoint {
    static constexpr uint32_t kLoopback = 0x7f000001;
    uint32_t address;  // IPv4 in host byte order (the first octet in the high byte)
    uint16_t port;

    std::string text() const;
    bool operator==(const TcpEndpoint&) const = default;
};

// A bare port uses loopback. An explicit address identifies one IPv4 interface.
std::optional<TcpEndpoint> parse_tcp_endpoint(std::string_view text);

}  // namespace nf
