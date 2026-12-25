#include "net/arena_connect_status.h"

#include <algorithm>
#include <cstdio>

namespace nf::arena_net {

// Without an open port the invitation often gets no answer, and the guest's screen offers a return code.
const std::string kShareAnyway = " The code may still work. If a guest's game shows a return code, paste it here.";

PortMappingFailure strongest(PortMappingFailure a, PortMappingFailure b) { return std::max(a, b); }

std::string_view name(PortMappingFailure failure) {
    switch (failure) {
        case PortMappingFailure::None: return "none";
        case PortMappingFailure::Disabled: return "disabled";
        case PortMappingFailure::Cancelled: return "cancelled";
        case PortMappingFailure::Error: return "local error";
        case PortMappingFailure::NoAnswer: return "no answer from the router";
        case PortMappingFailure::LocalNetworkUnreachable: return "local network unreachable";
        case PortMappingFailure::Unsupported: return "not offered by the router";
        case PortMappingFailure::Unusable: return "router port unusable";
        case PortMappingFailure::Refused: return "refused by the router";
    }
    return "unknown";
}

PortMappingFailure classify_natpmp_error(int code, bool unreachable) {
    switch (code) {
        case -5:   // NATPMP_ERR_RECVFROM
        case -8:   // NATPMP_ERR_CONNECTERR
        case -10:  // NATPMP_ERR_SENDERR
            return unreachable ? PortMappingFailure::LocalNetworkUnreachable : PortMappingFailure::Error;
        case -7:   // NATPMP_ERR_NOGATEWAYSUPPORT: the router closed the port
        case -14:  // NATPMP_ERR_UNSUPPORTEDVERSION
        case -15:  // NATPMP_ERR_UNSUPPORTEDOPCODE
            return PortMappingFailure::Unsupported;
        case -49:  // NATPMP_ERR_UNDEFINEDERROR
        case -51:  // NATPMP_ERR_NOTAUTHORIZED
        case -52:  // NATPMP_ERR_NETWORKFAILURE
        case -53:  // NATPMP_ERR_OUTOFRESOURCES
            return PortMappingFailure::Refused;
        case -100:  // NATPMP_TRYAGAIN when the deadline passed
            return PortMappingFailure::NoAnswer;
        default:
            return PortMappingFailure::Error;
    }
}

PortMappingFailure classify_upnp_command(int code) {
    if (code > 0) return PortMappingFailure::Refused;  // an error number from the router
    if (code == -3) return PortMappingFailure::NoAnswer;  // UPNPCOMMAND_HTTP_ERROR
    if (code == -4) return PortMappingFailure::Unusable;  // UPNPCOMMAND_INVALID_RESPONSE
    return PortMappingFailure::Error;
}

std::string unmapped_lobby_status(PortMappingFailure failure, bool permission_exists) {
    const std::string router_help = " Turn on UPnP or NAT-PMP in the router and host again, or have another player host." +
                                    kShareAnyway;
    switch (failure) {
        case PortMappingFailure::LocalNetworkUnreachable:
            if (permission_exists) {
                return "No router port is open: the game could not reach your local network. Check System Settings > "
                       "Privacy & Security > Local Network, then host again." + kShareAnyway;
            }
            return "No router port is open: the game could not reach your local network. Check the network connection "
                   "and firewall, then host again." + kShareAnyway;
        case PortMappingFailure::NoAnswer:
            return "No router port is open: the router did not answer." + router_help;
        case PortMappingFailure::Unsupported:
            return "No router port is open: the router does not offer it." + router_help;
        case PortMappingFailure::Refused:
            return "No router port is open: the router refused." + router_help;
        case PortMappingFailure::Unusable:
            return "No router port is open: the router's reply was not usable." + router_help;
        case PortMappingFailure::Disabled:
            return "Router port opening is off. Others can join only if the port is already open." + kShareAnyway;
        default:
            return "No router port is open, so others may not reach you. Host again, or have another player host." +
                   kShareAnyway;
    }
}

std::string private_router_status() {
    return "The router opened a port, but it has no public address, so others may not reach you. "
           "Have another player host if they cannot join." + kShareAnyway;
}

std::string_view name(ConnectStage stage) {
    switch (stage) {
        case ConnectStage::GameData: return "checking game data";
        case ConnectStage::OpenSocket: return "opening the socket";
        case ConnectStage::OpenPort: return "opening a router port";
        case ConnectStage::FindEndpoint: return "finding the public endpoint";
        case ConnectStage::WaitForGuests: return "waiting for players";
        case ConnectStage::MeasureLink: return "measuring the connection";
        case ConnectStage::SendSetup: return "sending the match setup";
        case ConnectStage::WaitForStart: return "ready, waiting for Start Match";
        case ConnectStage::Connect: return "connecting to the host";
        case ConnectStage::Admission: return "waiting to be admitted";
        case ConnectStage::Character: return "choosing a character";
        case ConnectStage::ReceiveSetup: return "waiting for the match setup";
        case ConnectStage::WaitForHost: return "waiting for the host to start";
    }
    return "unknown";
}

std::string connect_failure_text(bool host, ConnectStage stage, const std::exception& error) {
    const auto* known = dynamic_cast<const ArenaConnectError*>(&error);
    if (!known) return error.what();
    if (known->issue == ConnectIssue::DifferentBuild) {
        return "The players have different versions of the game. Everyone needs the same version.";
    }
    if (known->issue == ConnectIssue::DifferentData) {
        return "The players have different game data. Everyone needs the same disc version, without modified files.";
    }
    const bool closed = known->issue == ConnectIssue::Closed;
    if (host) {
        if (stage == ConnectStage::WaitForGuests && !closed) {
            return "The lobby expired before everyone joined. Host again and share the new code.";
        }
        return closed ? "A player left or lost the connection. Host again and share the new code." :
                        "A player stopped responding. Host again and share the new code.";
    }
    switch (stage) {
        case ConnectStage::Connect:
            return "The host did not respond. The lobby may be closed, the code may be old, or a router may be blocking "
                   "the connection. Ask for a new code, or host the game yourself.";
        case ConnectStage::Admission:
            // The host closes the link in the same way for a wrong code and for a
            // lobby that is no longer open, so the text cannot choose one.
            return closed ? "The host did not let you in. The code may be wrong or expired, or the lobby may be full or "
                            "already started. Ask the host for a new code." :
                            "The host answered but did not let you in. It may be busy with another player. Try again in a moment.";
        default:
            return closed ? "The host closed the lobby or the connection was lost." :
                            "The host stopped responding. Ask the host for a new code and join again.";
    }
}

std::string player_text(const std::exception& error) {
    const auto* attempt = dynamic_cast<const ArenaAttemptError*>(&error);
    return attempt ? attempt->player_text : error.what();
}

ArenaAttemptLog::ArenaAttemptLog(bool host, Sink sink, Clock::time_point begin)
    : host_(host), sink_(std::move(sink)), begin_(begin) {
    note("attempt started");
}

void ArenaAttemptLog::note(std::string_view text) {
    char prefix[48];
    std::snprintf(prefix, sizeof(prefix), "Arena %s +%.1fs: ", host_ ? "host" : "join",
                  std::chrono::duration<double>(Clock::now() - begin_).count());
    const auto line = prefix + std::string(text) + "\n";
    if (sink_) sink_(line);
    else std::fputs(line.c_str(), stderr);
}

void ArenaAttemptLog::stage(ConnectStage stage) {
    stage_ = stage;
    note(name(stage));
}

void ArenaAttemptLog::failed(const std::exception& error, bool cancelled) {
    if (ended_) return;
    ended_ = true;
    const auto where = std::string(name(stage_));
    note(cancelled ? "cancelled while " + where : "failed while " + where + ": " + error.what());
}

}  // namespace nf::arena_net
