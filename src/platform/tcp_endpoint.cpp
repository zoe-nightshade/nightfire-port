#include "platform/tcp_endpoint.h"

#include <charconv>

namespace nf {
namespace {

bool parse_number(std::string_view text, unsigned max, unsigned& value) {
    if (text.empty()) return false;
    const auto end = text.data() + text.size();
    const auto [ptr, error] = std::from_chars(text.data(), end, value);
    return error == std::errc{} && ptr == end && value <= max;
}

}  // namespace

std::optional<TcpEndpoint> parse_tcp_endpoint(std::string_view text) {
    const auto colon = text.find(':');
    unsigned port = 0;
    const auto port_text = colon == text.npos ? text : text.substr(colon + 1);
    if (!parse_number(port_text, UINT16_MAX, port) || port == 0) return std::nullopt;
    if (colon == text.npos) return TcpEndpoint{TcpEndpoint::kLoopback, uint16_t(port)};

    uint32_t address = 0;
    auto ipv4 = text.substr(0, colon);
    for (int octet = 0; octet < 4; ++octet) {
        const auto dot = ipv4.find('.');
        const bool last = octet == 3;
        unsigned value = 0;
        if (last != (dot == ipv4.npos) || !parse_number(ipv4.substr(0, dot), 255, value)) return std::nullopt;
        address = (address << 8) | value;
        if (!last) ipv4.remove_prefix(dot + 1);
    }
    if (address == 0 || (address >> 28) >= 0xe) return std::nullopt;
    return TcpEndpoint{address, uint16_t(port)};
}

std::string TcpEndpoint::text() const {
    return std::to_string(address >> 24) + "." + std::to_string((address >> 16) & 255) + "." +
           std::to_string((address >> 8) & 255) + "." + std::to_string(address & 255) + ":" + std::to_string(port);
}

}  // namespace nf
