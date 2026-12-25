#include "net/arena_stun.h"

#include <algorithm>

#include "net/arena_invite.h"

namespace nf::arena_net {
namespace {

constexpr uint32_t kCookie = 0x2112a442;
uint16_t word(std::span<const uint8_t> bytes, size_t offset) {
    return uint16_t((unsigned(bytes[offset]) << 8) | bytes[offset + 1]);
}
uint32_t dword(std::span<const uint8_t> bytes, size_t offset) {
    return (uint32_t(word(bytes, offset)) << 16) | word(bytes, offset + 2);
}

}  // namespace

StunRequest stun_binding_request(const StunTransaction& transaction) {
    StunRequest request{0x00, 0x01, 0x00, 0x00, 0x21, 0x12, 0xa4, 0x42};
    std::ranges::copy(transaction, request.begin() + 8);
    return request;
}

bool stun_datagram(std::span<const uint8_t> bytes) {
    return bytes.size() >= StunRequest{}.size() && (bytes[0] & 0xc0) == 0 && dword(bytes, 4) == kCookie;
}

std::optional<TcpEndpoint> stun_binding_endpoint(std::span<const uint8_t> bytes, const StunTransaction& transaction) {
    if (!stun_datagram(bytes) || word(bytes, 0) != 0x0101 ||
        word(bytes, 2) != bytes.size() - StunRequest{}.size() || (bytes.size() & 3) != 0 ||
        !std::ranges::equal(transaction, bytes.subspan(8, transaction.size()))) return std::nullopt;

    std::optional<TcpEndpoint> endpoint;
    for (size_t offset = StunRequest{}.size(); offset < bytes.size();) {
        const auto type = word(bytes, offset);
        const size_t length = word(bytes, offset + 2);
        offset += 4;
        const size_t padded = (length + 3) & ~size_t(3);
        if (padded > bytes.size() - offset) return std::nullopt;
        if (type == 0x0020 && length == 8 && bytes[offset] == 0 && bytes[offset + 1] == 1) {
            const TcpEndpoint candidate{dword(bytes, offset + 4) ^ kCookie,
                                        uint16_t(word(bytes, offset + 2) ^ (kCookie >> 16))};
            if (!valid_invitation_endpoint(candidate) || (endpoint && candidate != *endpoint)) return std::nullopt;
            endpoint = candidate;
        }
        offset += padded;
    }
    return endpoint;
}

ReturnPath choose_return_path(std::span<const std::optional<TcpEndpoint>> observations, bool allow_private) {
    ReturnPath path;
    for (const auto& observed : observations) {
        if (!observed || (!allow_private && !public_ipv4(observed->address))) continue;
        ++path.replies;
        if (!path.endpoint) path.endpoint = observed;
        else path.endpoints_differ |= *path.endpoint != *observed;
    }
    return path;
}

}  // namespace nf::arena_net
