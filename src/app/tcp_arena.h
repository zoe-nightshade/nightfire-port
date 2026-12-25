#pragma once

#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>
#include <vector>

#include "engine/solo_arena.h"
#include "net/arena_connect_status.h"
#include "net/arena_invite.h"
#include "net/arena_protocol.h"
#include "platform/tcp_endpoint.h"

namespace nf::arena_net { class ArenaSession; struct Desync; }

namespace nf::solo_arena {

constexpr uint32_t kTcpArenaSkyrail = 0x07000024;
constexpr uint32_t kTcpArenaBotTestMap = 0x07000026;
constexpr int kTcpArenaBotTestScore = 4;
constexpr int kTcpArenaBotTestMinutes = 1;
constexpr int kTcpArenaGuest = 2;
inline constexpr auto kTcpArenaSlots = kNetworkHumanSlots;

inline constexpr std::array<std::string_view, kMiniVehicleModeCount> kTcpMiniVehicles{
    "off", "tanks", "helicopters", "random",
};

struct TcpArenaMode {
    std::string_view name;
    uint32_t scenario;
};
inline constexpr std::array kTcpArenaModes{
    TcpArenaMode{"arena", kArenaScenario},
    TcpArenaMode{"team-arena", kTeamArenaScenario},
    TcpArenaMode{"king-of-the-hill", kKingOfTheHillScenario},
    TcpArenaMode{"team-king-of-the-hill", kTeamKingOfTheHillScenario},
    TcpArenaMode{"capture-the-flag", kCaptureTheFlagScenario},
    TcpArenaMode{"demolition", kDemolitionScenario},
    TcpArenaMode{"protection", kProtectionScenario},
    TcpArenaMode{"uplink", kUplinkScenario},
    TcpArenaMode{"industrial-espionage", kIndustrialEspionageScenario},
    TcpArenaMode{"goldeneye-strike", kGoldenEyeScenario},
    TcpArenaMode{"assassination", kAssassinationScenario},
    TcpArenaMode{"top-agent", kTopAgentScenario},
};

inline int tcp_arena_test_duration(const Rules& rules) {
    return rules.assault_game() || rules.bot_count() ? kTcpArenaBotTestMinutes : 5;
}

inline int tcp_arena_test_score(const Rules& rules) {
    if (rules.assassination_game()) return 5;
    if (rules.assault_game()) return 2;
    if (rules.bot_count()) return kTcpArenaBotTestScore;
    if (rules.capture_the_flag() || rules.goldeneye_game()) return 1;
    if (rules.scenario == kTeamArenaScenario && std::popcount(rules.human_slots()) == 4) return 3;
    return 2;
}

enum class ArenaTransportKind { Tcp, Enet };

struct ArenaLobbyUpdate {
    std::string status;
    std::string invitation;
    std::string same_computer_invitation;
    std::string return_code;  // guest: the host did not answer, and needs this to reach it
    int connected = 0;
    int expected = 0;
    bool can_start = false;
    bool choose_character = false;
    std::optional<arena_net::Setup> preview;
};

struct ArenaConnectOptions {
    bool create_invitation = false;
    bool port_mapping = true;
    bool preserve_bot_characters = false;
    // The host picks the input delay from round trips measured in the lobby.
    bool measure_input_delay = false;
    bool test_natpmp_loopback = false;
    bool test_punch_loopback = false;  // accept non-public endpoints in codes (CLI fixture only)
    std::optional<nf::TcpEndpoint> advertised;
    std::optional<arena_net::InviteToken> token;
    std::vector<std::string> stun_services{"stun.cloudflare.com:3478", "stun.l.google.com:19302"};
    const std::atomic<bool>* cancelled = nullptr;
    // Starts with the attempt. NetworkArena makes one if it is absent.
    std::shared_ptr<arena_net::ArenaAttemptLog> log;
    std::function<void(const ArenaLobbyUpdate&)> report;
    std::function<bool()> start_requested;
    // Takes a return code the host pasted since the last call.
    std::function<std::optional<std::string>()> take_return_code;
    std::function<std::optional<uint32_t>()> character_selection;
};

// Owns the host-relayed connection and deterministic session.
class NetworkArena {
public:
    NetworkArena(ArenaTransportKind transport, bool host, nf::TcpEndpoint endpoint, const nf::arena_net::Setup& setup,
             const nf::arena_net::Compatibility& identity, uint32_t character, unsigned delay_ms,
                 const ArenaConnectOptions& online = {});
    ~NetworkArena();
    NetworkArena(const NetworkArena&) = delete;
    NetworkArena& operator=(const NetworkArena&) = delete;

    const nf::arena_net::Setup& setup() const;
    const Rules& rules() const;
    nf::arena_net::ArenaSession& session();
    void pump_loading();
    // Adds a line to the attempt's log, for example when a round starts.
    void log_event(std::string_view text) const;
    void log_desync(const nf::arena_net::Desync& mismatch) const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

}  // namespace nf::solo_arena
