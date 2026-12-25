#include "net/arena_invite.h"

#include <stdexcept>

namespace nf::arena_net {
namespace {

constexpr std::string_view kAlphabet = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
constexpr uint32_t kVersion = 0;
constexpr size_t kAddressBit = 2;
constexpr size_t kPortBit = 34;
constexpr size_t kTokenBit = 50;
constexpr size_t kChecksumBit = 74;
constexpr size_t kSymbols = 16;
using Bytes = std::array<uint8_t, 10>;
static_assert(kSymbols * 5 == Bytes{}.size() * 8);

uint32_t read_bits(const Bytes& bytes, size_t offset, size_t width) {
    uint32_t value = 0;
    for (size_t bit = offset; bit < offset + width; ++bit) {
        value = (value << 1) | ((bytes[bit / 8] >> (7 - bit % 8)) & 1);
    }
    return value;
}

void write_bits(Bytes& bytes, size_t offset, size_t width, uint32_t value) {
    for (size_t i = 0; i < width; ++i) {
        const size_t bit = offset + i;
        const uint32_t digit = (value >> (width - 1 - i)) & 1;
        bytes[bit / 8] |= uint8_t(digit << (7 - bit % 8));
    }
}

uint32_t checksum(const Bytes& bytes) {
    uint32_t crc = 0;
    for (size_t bit = 0; bit < kChecksumBit; ++bit) {
        const bool feedback = ((crc >> 5) ^ read_bits(bytes, bit, 1)) != 0;
        crc = ((crc << 1) & 0x3f) ^ (feedback ? 0x2f : 0);
    }
    return crc ^ 0x3f;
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
    write_bits(bytes, 0, 2, kVersion);
    write_bits(bytes, kAddressBit, 32, invitation.endpoint.address);
    write_bits(bytes, kPortBit, 16, invitation.endpoint.port);
    for (size_t i = 0; i < invitation.token.size(); ++i) {
        write_bits(bytes, kTokenBit + i * 8, 8, invitation.token[i]);
    }
    write_bits(bytes, kChecksumBit, 6, checksum(bytes));

    std::string result;
    result.reserve(kSymbols + 3);
    for (size_t i = 0; i < kSymbols; ++i) {
        if (i != 0 && i % 4 == 0) result += '-';
        result += kAlphabet[read_bits(bytes, i * 5, 5)];
    }
    return result;
}

Invitation decode_invitation(std::string_view code) {
    if (code.size() > 256) throw std::runtime_error("The invitation is too long.");
    Bytes bytes{};
    size_t count = 0;
    for (char symbol : code) {
        if (symbol == '-' || std::string_view(" \t\r\n\v\f").find(symbol) != std::string_view::npos) continue;
        const int value = decode_symbol(symbol);
        if (value < 0 || count == kSymbols) throw std::runtime_error("The invitation contains invalid characters or is too long.");
        write_bits(bytes, count * 5, 5, uint32_t(value));
        ++count;
    }
    if (count != kSymbols) throw std::runtime_error("The invitation has the wrong length.");
    if (checksum(bytes) != read_bits(bytes, kChecksumBit, 6)) {
        throw std::runtime_error("The invitation checksum does not match.");
    }
    if (read_bits(bytes, 0, 2) != kVersion) throw std::runtime_error("Unsupported invitation version.");
    Invitation invitation{{read_bits(bytes, kAddressBit, 32), uint16_t(read_bits(bytes, kPortBit, 16))}, {}};
    if (!valid_invitation_endpoint(invitation.endpoint)) throw std::runtime_error("The invitation has an invalid IPv4 endpoint.");
    for (size_t i = 0; i < invitation.token.size(); ++i) {
        invitation.token[i] = uint8_t(read_bits(bytes, kTokenBit + i * 8, 8));
    }
    return invitation;
}

TcpEndpoint decode_return_code(std::string_view code, const Invitation& lobby, bool allow_private) {
    Invitation guest;
    try {
        guest = decode_invitation(code);
    } catch (const std::runtime_error&) {
        throw std::runtime_error("That is not a complete return code. Copy it again from the guest and paste it here.");
    }
    if (guest.token != lobby.token) {
        throw std::runtime_error("That code belongs to a different lobby. Ask the guest to join with this lobby's invitation.");
    }
    if (guest.endpoint == lobby.endpoint) {
        throw std::runtime_error("That is your own invitation. Paste the return code shown on the guest's screen.");
    }
    if (!allow_private && !public_ipv4(guest.endpoint.address)) {
        throw std::runtime_error("That return code has no public internet address, so it cannot be used.");
    }
    return guest.endpoint;
}

}  // namespace nf::arena_net
