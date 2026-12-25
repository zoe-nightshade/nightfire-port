#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

#include "platform/tcp_endpoint.h"

namespace nf::arena_net {

using InviteToken = std::array<uint8_t, 3>;

struct Invitation {
    TcpEndpoint endpoint;
    InviteToken token;
    bool operator==(const Invitation&) const = default;
};

bool valid_invitation_endpoint(TcpEndpoint endpoint);
bool public_ipv4(uint32_t address);
std::string encode_invitation(const Invitation& invitation);
Invitation decode_invitation(std::string_view code);
// A return code has the invitation format: the guest's public endpoint and the
// lobby's token. Throws a message for the player if it does not belong to `lobby`.
// `allow_private` exists only for the localhost fixtures.
TcpEndpoint decode_return_code(std::string_view code, const Invitation& lobby, bool allow_private = false);

}  // namespace nf::arena_net
