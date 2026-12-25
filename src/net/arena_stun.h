#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>

#include "platform/tcp_endpoint.h"

namespace nf::arena_net {

using StunTransaction = std::array<uint8_t, 12>;
using StunRequest = std::array<uint8_t, 20>;
StunRequest stun_binding_request(const StunTransaction& transaction);
bool stun_datagram(std::span<const uint8_t> bytes);
std::optional<TcpEndpoint> stun_binding_endpoint(std::span<const uint8_t> bytes, const StunTransaction& transaction);

// What a guest can put in its return code, from one answer per STUN service.
struct ReturnPath {
    std::optional<TcpEndpoint> endpoint;  // empty: no usable public address
    unsigned replies = 0;
    // The router gave each service a different public endpoint, so the host may not
    // reach the one in the code.
    bool endpoints_differ = false;
};
ReturnPath choose_return_path(std::span<const std::optional<TcpEndpoint>> observations, bool allow_private = false);

}  // namespace nf::arena_net
