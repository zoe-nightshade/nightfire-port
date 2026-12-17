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

}  // namespace nf::arena_net
