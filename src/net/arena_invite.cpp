#include "net/arena_invite.h"

#include <algorithm>
#include <stdexcept>

namespace nf::arena_net {
namespace {

constexpr std::string_view kAlphabet = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
constexpr uint8_t kVersion = 1;
constexpr size_t kPayload = 24;
constexpr size_t kSymbols = 42;
using Bytes = std::array<uint8_t, kPayload + 2>;

uint16_t checksum(const Bytes& bytes) {
    uint16_t crc = 0xffff;
    for (size_t i = 0; i < kPayload; ++i) {
        crc ^= uint16_t(bytes[i]) << 8;
        for (int bit = 0; bit < 8; ++bit) crc = uint16_t((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0));
    }
    return crc;
}

int decode_symbol(char symbol) {
    if (symbol >= 'a' && symbol <= 'z') symbol = char(symbol - 'a' + 'A');
    if (symbol == 'O') symbol = '0';
    if (symbol == 'I' || symbol == 'L') symbol = '1';
    const auto found = kAlphabet.find(symbol);
    return found == kAlphabet.npos ? -1 : int(found);
}

}  // namespace

bool valid_invitation_endpoint(TcpEndpoint endpoint) {
    const unsigned first = endpoint.address >> 24;
    return endpoint.port != 0 && first != 0 && first < 224;
}

bool public_ipv4(uint32_t address) {
    return valid_invitation_endpoint({address, 1}) && (address >> 24) != 10 && (address >> 24) != 127 &&
           (address >> 22) != (0x64400000u >> 22) && (address >> 16) != 0xa9fe &&
           (address >> 20) != 0xac1 && (address >> 16) != 0xc0a8;
}

std::string encode_invitation(const Invitation& invitation) {
    if (!valid_invitation_endpoint(invitation.endpoint)) throw std::runtime_error("The invitation has an invalid IPv4 endpoint.");
    Bytes bytes{};
    bytes[0] = kVersion;
    const auto [address, port] = invitation.endpoint;
    for (int i = 0; i < 4; ++i) bytes[2 + i] = uint8_t(address >> (24 - i * 8));
    bytes[6] = uint8_t(port >> 8);
    bytes[7] = uint8_t(port);
    std::ranges::copy(invitation.token, bytes.begin() + 8);
    const uint16_t crc = checksum(bytes);
    bytes[kPayload] = uint8_t(crc >> 8);
    bytes[kPayload + 1] = uint8_t(crc);

    std::string result;
    result.reserve(kSymbols + kSymbols / 6);
    for (size_t symbol = 0; symbol < kSymbols; ++symbol) {
        if (symbol != 0 && symbol % 6 == 0) result += '-';
        unsigned value = 0;
        for (size_t bit = symbol * 5; bit < (symbol + 1) * 5; ++bit) {
            value <<= 1;
            if (bit < bytes.size() * 8) value |= (bytes[bit / 8] >> (7 - bit % 8)) & 1;
        }
        result += kAlphabet[value];
    }
    return result;
}

Invitation decode_invitation(std::string_view code) {
    if (code.size() > 256) throw std::runtime_error("The invitation is too long.");
    Bytes bytes{};
    size_t count = 0;
    for (char symbol : code) {
        if (symbol == '-' || symbol == ' ' || symbol == '\t' || symbol == '\r' || symbol == '\n') continue;
        const int value = decode_symbol(symbol);
        if (value < 0 || count == kSymbols) throw std::runtime_error("The invitation contains invalid characters or is too long.");
        for (unsigned n = 0; n < 5; ++n) {
            if ((value & (1 << (4 - n))) == 0) continue;
            const size_t bit = count * 5 + n;
            if (bit >= bytes.size() * 8) throw std::runtime_error("The invitation has invalid padding.");
            bytes[bit / 8] |= uint8_t(1u << (7 - bit % 8));
        }
        ++count;
    }
    if (count != kSymbols) throw std::runtime_error("The invitation has the wrong length.");
    if (checksum(bytes) != (uint16_t(bytes[kPayload]) << 8 | bytes[kPayload + 1])) {
        throw std::runtime_error("The invitation checksum does not match.");
    }
    if (bytes[0] != kVersion || bytes[1] != 0) throw std::runtime_error("Unsupported invitation version or flags.");
    const uint32_t address = (uint32_t(bytes[2]) << 24) | (uint32_t(bytes[3]) << 16) |
                             (uint32_t(bytes[4]) << 8) | bytes[5];
    Invitation invitation{{address, uint16_t((unsigned(bytes[6]) << 8) | bytes[7])}, {}};
    if (!valid_invitation_endpoint(invitation.endpoint)) throw std::runtime_error("The invitation has an invalid IPv4 endpoint.");
    std::copy_n(bytes.begin() + 8, invitation.token.size(), invitation.token.begin());
    return invitation;
}

}  // namespace nf::arena_net
