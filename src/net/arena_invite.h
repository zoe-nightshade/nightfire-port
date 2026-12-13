#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

#include "platform/tcp_endpoint.h"

namespace nf::arena_net {

using InviteToken = std::array<uint8_t, 16>;

struct Invitation {
    TcpEndpoint endpoint;
    InviteToken token;
    bool operator==(const Invitation&) const = default;
};

bool valid_invitation_endpoint(TcpEndpoint endpoint);
bool public_ipv4(uint32_t address);
std::string encode_invitation(const Invitation& invitation);
Invitation decode_invitation(std::string_view code);

}  // namespace nf::arena_net
