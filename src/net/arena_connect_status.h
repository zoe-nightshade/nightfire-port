#pragma once

#include <chrono>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>

// What a player is told, and what nightfire.log records, when hosting or
// joining an online Arena match goes wrong. No sockets and no UI here.
namespace nf::arena_net {

// Why no router port is open. Ordered by how much each result proves about the
// router: a later value wins when UPnP and NAT-PMP fail in different ways.
enum class PortMappingFailure {
    None,
    Disabled,
    Cancelled,
    Error,                    // a local error that says nothing about the router
    NoAnswer,                 // requests went out and nothing came back
    LocalNetworkUnreachable,  // the system refused to send: "no route to host"
    Unsupported,              // the router answered that it has no such service
    Unusable,                 // the router answered, but its port cannot be used
    Refused,                  // the router rejected the request
};

struct PortMappingReport {
    PortMappingFailure failure = PortMappingFailure::None;
    std::string detail;  // for the log: each method and its error, no addresses
};

PortMappingFailure strongest(PortMappingFailure a, PortMappingFailure b);
std::string_view name(PortMappingFailure failure);

// A NATPMP_ERR_* code. `unreachable` tells whether the system error behind a
// failed send, connect or receive was "no route to host".
PortMappingFailure classify_natpmp_error(int code, bool unreachable);
// A UPNPCOMMAND_* or UPnP error code from a port mapping request.
PortMappingFailure classify_upnp_command(int code);

#ifdef __APPLE__
inline constexpr bool kLocalNetworkPermission = true;
#else
inline constexpr bool kLocalNetworkPermission = false;
#endif

// The lobby text when the invitation uses a public endpoint without a port
// opened by the router. A code is offered in every case.
std::string unmapped_lobby_status(PortMappingFailure failure, bool permission_exists = kLocalNetworkPermission);
// The router opened a port, but its own address is not public.
std::string private_router_status();

enum class ConnectIssue { Closed, TimedOut, DifferentBuild, DifferentData };

class ArenaConnectError : public std::runtime_error {
public:
    ArenaConnectError(ConnectIssue issue, const std::string& text) : std::runtime_error(text), issue(issue) {}
    const ConnectIssue issue;
};

enum class ConnectStage {
    GameData, OpenSocket, OpenPort, FindEndpoint,              // both sides or host
    WaitForGuests, MeasureLink, SendSetup, WaitForStart,       // host
    Connect, Admission, Character, ReceiveSetup, WaitForHost,  // guest
};
std::string_view name(ConnectStage stage);

// The text for the Connection page. `error` is what the code reported. It is
// kept when the evidence does not support anything more specific.
std::string connect_failure_text(bool host, ConnectStage stage, const std::exception& error);

// Carries the player's text next to the original error, which what() keeps.
class ArenaAttemptError : public std::runtime_error {
public:
    ArenaAttemptError(const std::string& error, std::string text) : std::runtime_error(error), player_text(std::move(text)) {}
    const std::string player_text;
};
std::string player_text(const std::exception& error);

// One hosting or joining attempt in the log. Each line has the time since the
// attempt began. Callers must never pass invitations, tokens or addresses.
class ArenaAttemptLog {
public:
    using Clock = std::chrono::steady_clock;
    using Sink = std::function<void(const std::string&)>;
    explicit ArenaAttemptLog(bool host, Sink sink = {}, Clock::time_point begin = Clock::now());

    void stage(ConnectStage stage);
    void note(std::string_view text);
    // The end of a failed attempt, logged once.
    void failed(const std::exception& error, bool cancelled);
    ConnectStage current() const { return stage_; }
    bool host() const { return host_; }

private:
    const bool host_;
    bool ended_ = false;
    ConnectStage stage_ = ConnectStage::GameData;
    Sink sink_;
    Clock::time_point begin_;
};

}  // namespace nf::arena_net
