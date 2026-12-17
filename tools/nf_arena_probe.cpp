#include <algorithm>
#include <array>
#include <charconv>
#include <csignal>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

#include "platform/arena_enet_probe.h"

namespace {

using namespace nf;
using namespace nf::arena_net;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

std::atomic<bool> cancelled{false};
static_assert(std::atomic<bool>::is_always_lock_free);

void interrupt(int) { cancelled.store(true); }

constexpr auto kUsage =
    "nf_arena_probe host [--return-file PATH | --direct] [options]\n"
    "nf_arena_probe join HOST_CODE [--direct] [options]\n"
    "Options: --loopback, --stun HOST:PORT (repeatable), --timeout SECONDS\n"
    "In punch mode, write the guest's Return code to the host's return file.\n";

struct Options {
    bool host;
    bool direct = false;
    bool loopback = false;
    std::chrono::seconds timeout{120};
    std::optional<Invitation> invitation;
    std::filesystem::path return_file;
    std::vector<std::string> services;
};

Options parse_options(int argc, char** argv) {
    if (argc < 2) throw std::runtime_error(kUsage);
    const std::string_view role = argv[1];
    if (role != "host" && role != "join") throw std::runtime_error(kUsage);
    Options options{.host = role == "host"};
    int i = 2;
    const auto value = [&](std::string_view option) {
        if (i >= argc) throw std::runtime_error("Supply a value for " + std::string(option) + ".");
        return std::string_view(argv[i++]);
    };
    if (!options.host) options.invitation = decode_invitation(value("join"));
    while (i < argc) {
        const std::string_view arg = argv[i++];
        if (arg == "--direct") options.direct = true;
        else if (arg == "--loopback") options.loopback = true;
        else if (arg == "--return-file") options.return_file = value(arg);
        else if (arg == "--stun") {
            if (options.services.size() == 4) throw std::runtime_error("Use up to four STUN services.");
            options.services.emplace_back(value(arg));
        } else if (arg == "--timeout") {
            auto text = value(arg);
            unsigned seconds = 0;
            const auto end = text.data() + text.size();
            const auto result = std::from_chars(text.data(), end, seconds);
            if (result.ec != std::errc{} || result.ptr != end || seconds < 1 || seconds > 300) {
                throw std::runtime_error("Set the timeout to 1 through 300 seconds.");
            }
            options.timeout = std::chrono::seconds(seconds);
        } else {
            throw std::runtime_error("Unknown probe option: " + std::string(arg));
        }
    }
    if ((options.host && !options.direct) != !options.return_file.empty()) {
        throw std::runtime_error("A punch host requires --return-file PATH.");
    }
    if (options.services.empty() && !options.loopback) {
        options.services = {"stun.cloudflare.com:3478", "stun.l.google.com:19302"};
    }
    return options;
}

void check_cancelled() {
    if (cancelled.load()) throw std::runtime_error("Arena probe was cancelled.");
}

TcpEndpoint discover(ArenaEnetProbe& wire, const Options& options) {
    const auto bound = wire.bound_endpoint();
    std::cout << "Bound UDP endpoint: " << bound.text() << '\n';
    const auto observations = wire.stun_observations(options.services, &cancelled);
    check_cancelled();
    std::optional<TcpEndpoint> selected;
    unsigned responses = 0;
    bool disagreement = false;
    for (size_t i = 0; i < observations.size(); ++i) {
        const auto endpoint = observations[i];
        std::cout << "STUN " << options.services[i] << ": " << (endpoint ? endpoint->text() : "no response") << '\n';
        if (!endpoint) continue;
        ++responses;
        disagreement |= selected && selected != endpoint;
        if (!selected) selected = endpoint;
    }
    if (responses > 1) std::cout << "STUN mappings: " << (disagreement ? "differ" : "agree") << '\n';
    else if (!options.services.empty()) std::cout << "STUN mappings: fewer than two responses\n";
    if (options.loopback && options.services.empty()) return {TcpEndpoint::kLoopback, bound.port};
    if (selected && valid_invitation_endpoint(*selected)) return *selected;
    throw std::runtime_error("No usable IPv4 endpoint was returned by STUN. Check the network or specify another STUN service.");
}

Invitation wait_for_return(ArenaEnetProbe& wire, const Options& options, const InviteToken& token) {
    std::cout << "Waiting for return code in " << options.return_file.string() << '\n';
    std::string last;
    const auto deadline = Clock::now() + options.timeout;
    while (!cancelled.load() && Clock::now() < deadline) {
        std::error_code error;
        if (std::filesystem::is_regular_file(options.return_file, error)) {
            std::ifstream file(options.return_file);
            std::array<char, 257> bytes{};
            file.read(bytes.data(), bytes.size());
            const std::string code(bytes.data(), size_t(file.gcount()));
            if (!code.empty() && code != last) {
                last = code;
                try {
                    const auto guest = decode_invitation(code);
                    if (guest.token != token) throw std::runtime_error("Return code belongs to a different host invitation.");
                    return guest;
                } catch (const std::runtime_error& fault) {
                    std::cerr << "Return code rejected: " << fault.what() << '\n';
                }
            }
        }
        wire.pump(50ms);
    }
    check_cancelled();
    throw std::runtime_error("Timed out waiting for a valid return code.");
}

std::unique_ptr<WireLink> punch(ArenaEnetProbe& wire, const Invitation& peer, const Options& options) {
    ArenaPunchStats stats;
    const auto report = [&](bool success) {
        std::cout << "Punch: " << (success ? "connected" : "failed")
                  << ", sent=" << stats.sent << ", received=" << stats.received
                  << ", rejected=" << stats.rejected << ", send_errors=" << stats.send_errors
                  << ", observed_peer=" << (stats.peer ? stats.peer->text() : "none") << '\n';
    };
    try {
        auto link = wire.punch(peer.endpoint, peer.token, Clock::now() + options.timeout, &cancelled, stats);
        report(true);
        return link;
    } catch (...) {
        report(false);
        throw;
    }
}

void transfer(ArenaWire& wire, WireLink& link, std::span<uint8_t> packet, bool send, WireDeadline deadline) {
    while (!cancelled.load() && Clock::now() < deadline) {
        wire.pump(0ms);
        if (send ? link.send(packet) == ArenaTransport::Send::Sent : link.read(packet)) {
            if (send) wire.pump(0ms);
            return;
        }
        if (link.closed()) throw std::runtime_error("ENet peer closed before the probe handshake completed.");
        wire.pump(5ms);
    }
    check_cancelled();
    throw std::runtime_error("Timed out exchanging reliable ENet probe data.");
}

void verify_link(ArenaWire& wire, WireLink& link, bool host, InviteToken token) {
    const auto deadline = Clock::now() + 10s;
    InviteToken packet = token;
    transfer(wire, link, packet, !host, deadline);
    if (packet != token) throw std::runtime_error("ENet invitation proof did not match.");
    packet[0] ^= 0xff;
    const auto response = packet;
    transfer(wire, link, packet, host, deadline);
    if (packet != response) throw std::runtime_error("ENet reply did not match the invitation proof.");

    const auto close_at = Clock::now() + 750ms;
    while (!cancelled.load() && !link.closed() && Clock::now() < close_at) wire.pump(10ms);
    check_cancelled();
    std::cout << "ENet: reliable invitation proof verified\n";
}

void run_probe(const Options& options) {
    auto wire = make_enet_probe_wire(options.host, {options.loopback ? TcpEndpoint::kLoopback : 0u, 0});
    if (options.host) {
        InviteToken token{};
        arena_secure_random(token);
        const auto endpoint = discover(*wire, options);
        std::cout << "Host invitation: " << encode_invitation({endpoint, token}) << '\n';
        auto link = options.direct ? wire->accept(Clock::now() + options.timeout, &cancelled) :
                                      punch(*wire, wait_for_return(*wire, options, token), options);
        wire->seal_lobby();
        verify_link(*wire, *link, true, token);
        return;
    }

    if (!options.direct) {
        const auto endpoint = discover(*wire, options);
        std::cout << "Return code: " << encode_invitation({endpoint, options.invitation->token}) << '\n';
    }
    auto link = options.direct ? wire->connect(options.invitation->endpoint, Clock::now() + options.timeout, &cancelled) :
                                  punch(*wire, *options.invitation, options);
    verify_link(*wire, *link, false, options.invitation->token);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--help") {
        std::cout << kUsage;
        return 0;
    }
    std::cout << std::unitbuf;
    std::signal(SIGINT, interrupt);
    try {
        run_probe(parse_options(argc, argv));
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return cancelled.load() ? 130 : 1;
    }
}
