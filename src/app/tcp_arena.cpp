#include "app/tcp_arena.h"

#include <algorithm>
#include <bit>
#include <cstdio>
#include <deque>
#include <span>
#include <stdexcept>
#include <utility>

#include "data/plugin_map.h"
#include "data/plugin_modifier.h"
#include "engine/resetmap.h"
#include "game/menu_tables.h"
#include "net/arena_input_delay.h"
#include "net/arena_session.h"
#include "platform/arena_port_mapping.h"
#include "platform/arena_wire.h"

namespace nf::solo_arena {
namespace {

using namespace std::chrono_literals;
using namespace nf::arena_net;

constexpr auto kStartupTimeout = 30s;
constexpr auto kLobbyTimeout = 120s;
constexpr auto kInvitationTokenTimeout = 3s;
constexpr auto kInvitationFailureDelay = 500ms;
constexpr auto kCharacterTimeout = 2min;
constexpr int kMaxInvitationFailures = 16;
// The guest is already sending probes when its code arrives, so a path that can
// open does so within a few round trips.
constexpr auto kReturnCodeTimeout = 30s;
constexpr size_t kMaxQueuedPackets = kMaxHumans * ArenaTickBuffer::kCapacity;
using Deadline = std::chrono::steady_clock::time_point;

void validate_setup(const Setup& setup) {
    const auto& rules = setup.rules;
    check_plugin_modifiers(rules.modifiers);
    const unsigned slots = rules.human_slots();
    const int bots = rules.bot_count();
    const int humans = std::popcount(slots);
    if (!ResetMap_IsMultiplayerArena(setup.level) ||
        (setup.test_duel && (setup.level != (bots ? kTcpArenaBotTestMap : kTcpArenaSkyrail) ||
                            rules.score_limit != tcp_arena_test_score(rules) ||
                            rules.duration_minutes != tcp_arena_test_duration(rules)))) {
        throw std::runtime_error("Invalid network Arena map or test configuration.");
    }
    if (std::ranges::none_of(kTcpArenaModes, [&](const auto& mode) { return mode.scenario == rules.scenario; })) {
        throw std::runtime_error("This match mode is unavailable over the network.");
    }
    if (!(slots & slot_bit(kDefaultHuman)) || humans < 2) {
        throw std::runtime_error("Network matches require two to four human players.");
    }
    if (rules.team_game()) {
        for (int slot = 0; slot < kAgentCount; ++slot) {
            if (rules.occupied(slot) && rules.team_of(slot) == Team::None) {
                throw std::runtime_error("Every participant in a team match needs a team.");
            }
        }
        if (!rules.has_opponents(rules.occupied_slots())) {
            throw std::runtime_error("A team match requires both MI6 and Phoenix.");
        }
    }
    if (setup.test_duel && rules.mini_vehicles != MiniVehicles::Off &&
        (rules.scenario != kArenaScenario || humans != 2 || bots || rules.mini_vehicles == MiniVehicles::Random)) {
        throw std::runtime_error("The mini-vehicle test uses two human players in Arena with a fixed vehicle type.");
    }
    if (setup.test_duel && (rules.assassination_game() || rules.top_agent()) && !bots && humans != 2) {
        throw std::runtime_error("The scripted Assassination and Top Agent tests need two human players.");
    }
    if (setup.test_duel && rules.top_agent() && rules.lives != 2) {
        throw std::runtime_error("The scripted Top Agent test needs two lives per player.");
    }
    if (setup.test_duel && rules.assault_game() && (humans != 2 || bots)) {
        throw std::runtime_error("The scripted Demolition and Protection tests need two human players.");
    }
    const bool scripted_objectives = rules.hill_game() || rules.capture_the_flag() || rules.uplink_game() ||
                                     rules.espionage_game() || rules.goldeneye_game();
    if (setup.test_duel && scripted_objectives && !bots && humans != 2) {
        throw std::runtime_error("The scripted objective test needs two players.");
    }
    if (setup.test_duel && rules.scenario == kTeamArenaScenario && !bots && (humans == 3 || rules.friendly_fire)) {
        throw std::runtime_error("The scripted team duel needs two or four players and friendly fire off.");
    }
    if (setup.level == kRavine && rules.mini_vehicles != MiniVehicles::Off) {
        throw std::runtime_error("Ravine does not support mini-vehicles.");
    }
    if (setup.level == kRavine && bots) throw std::runtime_error("Ravine does not support Arena bots.");
    // MP_Start would leave the bots out, and the match would stop because its roster is incomplete.
    if (const PluginMap* map = find_plugin_map(setup.level); map != nullptr && !map->bots && bots) {
        throw std::runtime_error("The " + map->plugin.name + " map does not support bots. Turn them off and host again.");
    }
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        if (rules.occupied(slot) && !rules.human_controls[slot]) {
            throw std::runtime_error("Missing shared Arena player controls.");
        }
    }
}

MapPlugin map_plugin_of(uint32_t level) {
    if (!ResetMap_IsPluginArena(level)) return {};
    const PluginMap* map = find_plugin_map(level);
    if (map == nullptr) throw std::runtime_error("The plugin of this map is not installed.");
    return {map->plugin.name, map->plugin.version_number, plugin_map_hash(*map)};
}

// For the log: a report about a match that failed needs to say what was being played.
std::string setup_text(const Setup& setup) {
    char match[80];
    std::snprintf(match, sizeof(match), ", scenario %08x, %d players, bots: %d", setup.rules.scenario,
                  std::popcount(setup.rules.human_slots()), setup.rules.bot_count());
    char level[16];
    std::snprintf(level, sizeof(level), "map %08x", setup.level);
    const MapPlugin& plugin = setup.map_plugin;
    return level + (plugin.name.empty() ? "" : " (" + plugin.name + " " + plugin_version_text(plugin.version) + ")") + match;
}

// The guest needs the host's exact map: any difference puts the players out of sync.
void check_map_plugin(const Setup& setup) {
    if (!ResetMap_IsPluginArena(setup.level)) return;
    const MapPlugin& host = setup.map_plugin;
    const std::string wanted = host.name + " " + plugin_version_text(host.version);
    if (find_plugin_map(setup.level) == nullptr) {
        throw std::runtime_error("The host is playing " + wanted + ", a map you do not have. Install that plugin, restart the game and join again.");
    }
    const MapPlugin local = map_plugin_of(setup.level);
    if (local.hash == host.hash) return;
    if (local.version != host.version) {
        throw std::runtime_error("The host has " + wanted + " and you have version " + plugin_version_text(local.version) +
                                 ". Everyone needs the same version of the map.");
    }
    throw std::runtime_error("Your copy of " + wanted + " is not the same as the host's. Ask the host for their copy of the plugin.");
}

bool is_character(const ParticipantConfig& player, const ArenaMenuChoice& entry) {
    return entry.skin != 0 && player.skin == entry.skin && player.name_label == entry.name_label;
}

void check_characters(const Rules& rules) {
    for (int slot = 0; slot < kAgentCount; ++slot) {
        if (rules.occupied(slot) && std::ranges::none_of(arena_characters(), [&](const auto& entry) {
                return is_character(rules.roster[slot], entry);
            })) {
            throw std::runtime_error("The match uses a character that is not on this disc.");
        }
    }
}

const ArenaMenuChoice& get_character(uint32_t choice) {
    const auto& characters = arena_characters();
    const auto found = std::find_if(characters.begin(), characters.end(), [choice](const ArenaMenuChoice& character) {
        return character.value == choice && character.skin != 0;
    });
    if (found == characters.end()) throw std::runtime_error("Unknown Arena character ID " + std::to_string(choice) + ".");
    return *found;
}

void set_character(ParticipantConfig& player, const ArenaMenuChoice& character) {
    player.skin = character.skin;
    player.name_label = character.name_label;
}

void set_bot_characters(Rules& rules, bool preserve) {
    constexpr std::array<uint32_t, kMaxBots> defaults{1, 3, 2, 4};
    for (int slot = kFirstBot; slot < kAgentCount; ++slot) {
        if (!rules.occupied(slot)) continue;
        auto& bot = rules.roster[slot];
        if (preserve && std::ranges::any_of(arena_characters(), [&](const auto& entry) { return is_character(bot, entry); })) continue;
        set_character(bot, get_character(defaults[bot_index(slot)]));
    }
}

void transfer(ArenaWire& wire, WireLink& link, std::span<uint8_t> packet, bool write, Deadline deadline,
              const std::atomic<bool>* cancelled) {
    while (std::chrono::steady_clock::now() < deadline && !(cancelled && cancelled->load())) {
        wire.pump(0ms);
        if (write ? link.send(packet) == ArenaTransport::Send::Sent : link.read(packet)) {
            if (write) wire.pump(0ms);
            return;
        }
        if (link.closed()) throw ArenaConnectError(ConnectIssue::Closed, "Arena peer disconnected during setup.");
        wire.pump(2ms);
    }
    if (cancelled && cancelled->load()) throw std::runtime_error("Arena connection was cancelled.");
    throw ArenaConnectError(ConnectIssue::TimedOut, "Arena handshake timed out.");
}

void exchange_compatibility(ArenaWire& wire, WireLink& link, const Compatibility& identity, Deadline deadline,
                            const std::atomic<bool>* cancelled) {
    auto hello = encode_compatibility(identity);
    transfer(wire, link, hello, true, deadline, cancelled);
    transfer(wire, link, hello, false, deadline, cancelled);
    check_compatibility(identity, decode_compatibility(hello));
}

std::string punch_text(const PunchReport& punch) {
    char text[128];
    std::snprintf(text, sizeof(text), "punch result=%s sent=%u received=%u rejected=%u send_errors=%u source_changed=%d",
                  punch.connected ? "connected" : "failed", punch.sent, punch.received, punch.rejected,
                  punch.send_errors, int(punch.source_changed));
    return text;
}

// Waits for the match setup and echoes the host's round-trip probes.
void receive_setup(ArenaWire& wire, WireLink& link, SetupPacket& packet, Deadline deadline, const std::atomic<bool>* cancelled) {
    while (std::chrono::steady_clock::now() < deadline && !(cancelled && cancelled->load())) {
        wire.pump(0ms);
        while (const auto probe = link.read_datagram()) {
            if (decode_probe(*probe)) link.send_datagram(*probe);
        }
        wire.flush();
        if (link.read(packet)) return;
        if (link.closed()) throw ArenaConnectError(ConnectIssue::Closed, "Arena peer disconnected during setup.");
        wire.pump(2ms);
    }
    if (cancelled && cancelled->load()) throw std::runtime_error("Arena connection was cancelled.");
    throw ArenaConnectError(ConnectIssue::TimedOut, "Arena handshake timed out.");
}

// A guest between the connection and the match setup. The host moves every guest
// through the stages in one loop, so nobody waits for a slower guest.
struct LobbyGuest {
    enum class Stage { Token, SendHello, ReceiveHello, SendSlot, Character, Seated };
    std::unique_ptr<WireLink> link;
    Stage stage = Stage::Token;
    Deadline handshake_deadline;
    Deadline deadline;
    const ArenaMenuChoice* character = nullptr;

    // Goes as far as the link allows without waiting. Throws if the guest has to leave the lobby.
    void advance(int slot, const Compatibility& identity, const std::optional<InviteToken>& token) {
        const auto sent = [&](const auto& packet) { return link->send(packet) == ArenaTransport::Send::Sent; };
        Packet packet{};
        switch (stage) {
            case Stage::Token:
                if (token) {
                    InviteToken supplied{};
                    if (!link->read(supplied)) break;
                    unsigned difference = 0;
                    for (size_t i = 0; i < supplied.size(); ++i) difference |= supplied[i] ^ (*token)[i];
                    if (difference) throw std::runtime_error("The guest sent an invalid Arena invitation.");
                }
                stage = Stage::SendHello;
                deadline = handshake_deadline;
                [[fallthrough]];
            case Stage::SendHello:
                if (!sent(encode_compatibility(identity))) break;
                stage = Stage::ReceiveHello;
                // The wire sends it on the next pump, so a mismatch must not close the link before that.
                break;
            case Stage::ReceiveHello:
                if (!link->read(packet)) break;
                check_compatibility(identity, decode_compatibility(packet));
                stage = Stage::SendSlot;
                [[fallthrough]];
            case Stage::SendSlot:
                if (!sent(encode_slot(slot))) break;
                stage = Stage::Character;
                if (token) deadline = std::chrono::steady_clock::now() + kCharacterTimeout;
                [[fallthrough]];
            case Stage::Character:
                if (!link->read(packet)) break;
                character = &get_character(decode_character(packet));
                stage = Stage::Seated;
                return;
            case Stage::Seated:
                // Reading is also how a TCP link notices that the guest left.
                if (link->read(packet)) throw std::runtime_error("An Arena guest sent data before the match setup.");
                break;
        }
        if (link->closed()) throw ArenaConnectError(ConnectIssue::Closed, "Arena peer disconnected during setup.");
        if (stage != Stage::Seated && std::chrono::steady_clock::now() >= deadline) {
            throw ArenaConnectError(ConnectIssue::TimedOut, "Arena handshake timed out.");
        }
    }
};

using GuestLinks = std::array<std::unique_ptr<WireLink>, kMaxHumans>;

// The session sees a logical link to every player. Only the host accepts
// connections. It validates guest routes against the assigned socket and relays
// messages between guests without changing their tick or round.
class RoutedArenaTransport final : public ArenaTransport {
public:
    explicit RoutedArenaTransport(std::unique_ptr<ArenaWire> wire) : wire_(std::move(wire)) {}

    Setup host(Setup selected, const Compatibility& identity, uint32_t choice, const ArenaConnectOptions& online) {
        validate_setup(selected);
        selected.map_plugin = map_plugin_of(selected.level);
        online.log->note(setup_text(selected));
        local_ = kDefaultHuman;
        slots_ = selected.rules.human_slots();
        set_character(selected.rules.roster[local_], get_character(choice));
        set_bot_characters(selected.rules, online.preserve_bot_characters);
        ArenaLobbyUpdate update{.status = "Waiting for players", .connected = 1, .expected = std::popcount(slots_)};
        std::optional<InviteToken> token;
        std::optional<Invitation> invited;
        auto report = [&] { if (online.report) online.report(update); };
        auto& log = *online.log;
        PortMappingReport mapping_report{PortMappingFailure::Disabled, "disabled"};
        if (online.create_invitation) {
            const auto bound = wire_->bound_endpoint();
            token.emplace();
            arena_secure_random(*token);
            if (bound.address == 0 || bound.address == TcpEndpoint::kLoopback) {
                update.same_computer_invitation = encode_invitation({{TcpEndpoint::kLoopback, bound.port}, *token});
            }
            if (online.port_mapping) {
                update.status = "Discovering router and mapping the UDP port";
                report();
                log.stage(ConnectStage::OpenPort);
                mapping_report = {};
                mapping_ = ArenaPortMapping::create(bound, online.cancelled, online.test_natpmp_loopback, &mapping_report);
            }
            log.note(mapping_ ? "router port opened with " + std::string(mapping_->method()) :
                     "no router port: " + std::string(name(mapping_report.failure)) + " [" + mapping_report.detail + "]");
            if (online.cancelled && online.cancelled->load()) throw std::runtime_error("Arena hosting was cancelled.");
            std::optional<TcpEndpoint> observed;
            if (!online.stun_services.empty()) {
                update.status = "Discovering the public UDP endpoint";
                report();
                log.stage(ConnectStage::FindEndpoint);
                observed = wire_->stun_endpoint(online.stun_services, online.cancelled);
                log.note(observed ? "STUN found a public endpoint" : "no STUN service answered");
            }
            if (online.cancelled && online.cancelled->load()) throw std::runtime_error("Arena hosting was cancelled.");
            const auto mapped = mapping_ ? std::optional(mapping_->endpoint()) : std::nullopt;
            std::fprintf(stderr, "Arena reachability: udp_port=%u mapping=%s external=%s stun=%s%s\n",
                         unsigned(bound.port), mapping_ ? mapping_->method().data() : "none",
                         mapped ? mapped->text().c_str() : "none", observed ? observed->text().c_str() : "none",
                         mapped && observed && *mapped != *observed ? " endpoint_disagreement=1" : "");
            auto advertised = online.advertised;
            if (advertised) {
                update.status = "Using the configured endpoint. Waiting for players";
            } else if (mapped && public_ipv4(mapped->address)) {
                advertised = mapped;
                const bool disagreement = observed && *mapped != *observed;
                update.status = disagreement ? "Router and STUN disagree. Try connecting to confirm reachability" :
                                               "UDP port mapped. Waiting for players";
            } else if (observed && (online.test_punch_loopback || public_ipv4(observed->address))) {
                advertised = observed;
                update.status = mapped ? private_router_status() : unmapped_lobby_status(mapping_report.failure);
            } else if (bound.port && public_ipv4(bound.address)) {
                advertised = bound;
                update.status = "Using the listening endpoint. Reachability is unverified";
            } else if (!update.same_computer_invitation.empty()) {
                update.status = "Internet invitation unavailable. Use the same-computer invitation or have the other player host.";
            } else {
                throw std::runtime_error("Could not find a usable public UDP endpoint. Try having the other player host.");
            }
            if (advertised) {
                invited = Invitation{*advertised, *token};
                update.invitation = encode_invitation(*invited);
            }
        }
        // Runs on every pump until the lobby is sealed, so a code can arrive while
        // another guest is still choosing a character.
        const auto service_return_codes = [&] {
            for (const auto& punch : wire_->take_punch_reports()) {
                log.note(punch_text(punch));
                update.status = punch.connected ?
                    "A guest connected with a return code. Waiting for players" :
                    "Could not reach that guest. Ask for a new return code, or let the other player host.";
                report();
            }
            const auto code = online.take_return_code ? online.take_return_code() : std::nullopt;
            if (!code) return;
            try {
                wire_->punch_guest(decode_return_code(*code, *invited, online.test_punch_loopback),
                                   std::chrono::steady_clock::now() + kReturnCodeTimeout);
                log.note("return code accepted");
                update.status = "Return code accepted. Connecting to the guest";
            } catch (const std::runtime_error& error) {
                log.note("return code rejected: " + std::string(error.what()));
                update.status = error.what();
            }
            report();
        };
        if (invited) wire_->open_lobby(*token, service_return_codes);
        report();
        log.stage(ConnectStage::WaitForGuests);
        auto guests = seat_guests(selected, update, identity, token, online);
        wire_->seal_lobby();
        if (online.measure_input_delay) {
            update.status = "Measuring the connection";
            report();
            log.stage(ConnectStage::MeasureLink);
            selected.input_delay_ticks = measure_input_delay(guests, selected.input_delay_ticks, online.cancelled);
        }
        log.stage(ConnectStage::SendSetup);
        auto setup = encode_setup(selected);
        const auto deadline = std::chrono::steady_clock::now() + kStartupTimeout;
        for (auto& socket : guests) {
            if (!socket) continue;
            transfer(*wire_, *socket, setup, true, deadline, online.cancelled);
        }
        for (int slot : kTcpArenaSlots) {
            auto& socket = guests[slot];
            if (!socket) continue;
            Packet ack{};
            transfer(*wire_, *socket, ack, false, deadline, online.cancelled);
            if (!decode_setup_ack(ack)) {
                throw std::runtime_error(ResetMap_IsPluginArena(selected.level) ?
                    "A player could not join. Everyone needs the same version of the " + selected.map_plugin.name + " map." :
                    "An Arena guest rejected the host's match setup.");
            }
        }
        update.preview = selected;
        update.can_start = true;
        update.status = "All players are ready";
        report();
        log.stage(ConnectStage::WaitForStart);
        while (online.start_requested && !online.start_requested()) {
            if (online.cancelled && online.cancelled->load()) throw std::runtime_error("Arena hosting was cancelled.");
            wire_->pump(8ms);
            for (const auto& guest : guests) {
                if (guest && guest->closed()) throw ArenaConnectError(ConnectIssue::Closed, "A guest left the Arena lobby.");
            }
        }
        const auto start_deadline = std::chrono::steady_clock::now() + kStartupTimeout;
        for (int slot : kTcpArenaSlots) {
            auto& guest = guests[slot];
            if (!guest) continue;
            if (token) {
                auto start = encode_setup_ack(true);
                transfer(*wire_, *guest, start, true, start_deadline, online.cancelled);
            }
            links_[slot] = std::move(guest);
        }
        log.note("match started, loading the map");
        return selected;
    }

    Setup join(TcpEndpoint endpoint, const Compatibility& identity, uint32_t choice, const ArenaConnectOptions& online) {
        auto& log = *online.log;
        if (online.report) online.report({.status = "Connecting to the host"});
        log.stage(ConnectStage::Connect);
        std::unique_ptr<WireLink> socket;
        // Without a report there is nowhere to show a return code.
        if (online.token && online.report && (online.test_punch_loopback || public_ipv4(endpoint.address))) {
            GuestJoin join{.token = *online.token, .stun_services = online.stun_services};
            join.test_loopback = online.test_punch_loopback;
            join.punched = [&](const PunchReport& punch) { log.note(punch_text(punch)); };
            join.no_answer = [&](const ReturnPath& path) {
                log.note("the host has not answered, " + std::string(path.endpoint ? "return code shown" : "no return code") +
                         " (STUN replies " + std::to_string(path.replies) +
                         (path.endpoints_differ ? ", endpoints differ)" : ")"));
                ArenaLobbyUpdate update;
                if (path.endpoint) update.return_code = encode_invitation({*path.endpoint, *online.token});
                update.status = !path.endpoint ?
                    "The host did not answer, and your public address was not found, so there is no return code. Still trying. You can host instead." :
                    path.endpoints_differ ?
                    "The host did not answer. Send it this return code and keep this screen open. Your router may still block the connection. If so, host instead." :
                    "The host did not answer. Copy this return code, send it to the host, and keep this screen open.";
                online.report(update);
            };
            socket = wire_->join_lobby(endpoint, join, online.cancelled);
        } else {
            socket = wire_->connect(endpoint, std::chrono::steady_clock::now() + kStartupTimeout, online.cancelled);
        }
        // The host accepts a guest only while a slot is free, and guests still choosing a
        // character can hold them all. ENet reports a host that goes away.
        const auto deadline = std::chrono::steady_clock::now() + (online.token ? 5min : kStartupTimeout);
        if (online.report) online.report({.status = "Checking build and game data"});
        log.note("connected to the host");
        log.stage(ConnectStage::Admission);
        if (online.token) {
            auto token = *online.token;
            transfer(*wire_, *socket, token, true, deadline, online.cancelled);
        }
        exchange_compatibility(*wire_, *socket, identity, deadline, online.cancelled);
        Packet assignment{};
        transfer(*wire_, *socket, assignment, false, deadline, online.cancelled);
        local_ = decode_slot(assignment);
        if (local_ == kDefaultHuman) throw std::runtime_error("The host assigned an unavailable Arena slot.");
        log.note("admitted to the lobby");
        log.stage(ConnectStage::Character);
        if (online.character_selection) {
            if (online.report) online.report({.status = "Choose a character", .choose_character = true});
            const auto end = std::chrono::steady_clock::now() + 2min;
            while (true) {
                if (const auto selection = online.character_selection()) {
                    choice = *selection;
                    break;
                }
                if (online.cancelled && online.cancelled->load()) throw std::runtime_error("Arena joining was cancelled.");
                if (socket->closed()) throw ArenaConnectError(ConnectIssue::Closed, "The host closed the Arena lobby.");
                if (std::chrono::steady_clock::now() >= end) throw std::runtime_error("Arena character selection timed out.");
                wire_->pump(8ms);
            }
        }
        const auto& character = get_character(choice);
        auto selection = encode_character(choice);
        transfer(*wire_, *socket, selection, true, std::chrono::steady_clock::now() + kStartupTimeout, online.cancelled);
        SetupPacket packet{};
        log.stage(ConnectStage::ReceiveSetup);
        if (online.report) online.report({.status = "Waiting for the host to start the match"});
        const auto setup_deadline = std::chrono::steady_clock::now() + (online.token ? 5min : kLobbyTimeout) + kStartupTimeout;
        receive_setup(*wire_, *socket, packet, setup_deadline, online.cancelled);
        const auto ack_deadline = std::chrono::steady_clock::now() + kStartupTimeout;
        Setup setup;
        try {
            setup = decode_setup(packet);
            log.note(setup_text(setup));
            validate_setup(setup);
            check_map_plugin(setup);
            slots_ = setup.rules.human_slots();
            if (!setup.rules.occupied(local_)) {
                throw std::runtime_error("The host assigned an unavailable Arena slot.");
            }
            for (int slot = 0; slot < kAgentCount; ++slot) {
                if (!setup.rules.occupied(slot)) continue;
                const auto& player = setup.rules.roster[slot];
                const auto matches = [&](const ArenaMenuChoice& entry) {
                    return entry.skin != 0 && player.skin == entry.skin && player.name_label == entry.name_label;
                };
                if (slot == local_ ? !matches(character) : !std::ranges::any_of(arena_characters(), matches)) {
                    throw std::runtime_error("The host sent an invalid Arena character roster.");
                }
            }
        } catch (const std::runtime_error&) {
            auto ack = encode_setup_ack(false);
            transfer(*wire_, *socket, ack, true, ack_deadline, online.cancelled);
            // Closing at once could drop the answer, and the host would only see a lost connection.
            const auto delivered = std::chrono::steady_clock::now() + 500ms;
            while (!socket->closed() && std::chrono::steady_clock::now() < delivered) wire_->pump(8ms);
            throw;
        }
        auto ack = encode_setup_ack(true);
        transfer(*wire_, *socket, ack, true, ack_deadline, online.cancelled);
        log.note("match setup accepted");
        if (online.token) {
            log.stage(ConnectStage::WaitForHost);
            if (online.report) {
                const int players = std::popcount(slots_);
                online.report({.status = "Waiting for the host to start the match", .connected = players,
                               .expected = players, .preview = setup});
            }
            Packet start{};
            transfer(*wire_, *socket, start, false, std::chrono::steady_clock::now() + 5min, online.cancelled);
            if (!decode_setup_ack(start)) throw std::runtime_error("The host cancelled the match.");
        }
        links_[kDefaultHuman] = std::move(socket);
        log.note("match started, loading the map");
        return setup;
    }

    int local_slot() const { return local_; }

    void pump() override {
        wire_->pump(0ms);
        for (int slot = 0; slot < kMaxHumans; ++slot) {
            auto& link = links_[slot];
            if (!link) continue;
            for (size_t i = 0; i < kMaxQueuedPackets; ++i) {
                RoutedPacket packet;
                if (!link->read(packet)) break;
                const auto [from, to] = decode_route(packet);
                // Sent before the sender heard that a player had left.
                if ((departed_ & slot_bit(from)) || (departed_ & slot_bit(to))) continue;
                if (!remote(from) || !(slots_ & slot_bit(to)) ||
                    (local_ == kDefaultHuman ? from != slot : to != local_)) {
                    throw std::runtime_error("Unexpected Arena message route.");
                }
                if (to != local_) {
                    enqueue(to, packet);
                } else if (is_lobby_packet(packet)) {
                    const auto message = decode_lobby(packet);
                    if (message.match < match_) continue;
                    if (lobby_inbox_.size() >= kMaxQueuedPackets) throw std::runtime_error("Arena receive queue is full.");
                    lobby_inbox_.emplace_back(from, message);
                } else {
                    const auto message = decode_routed(packet).message;
                    if (stale(message.round)) continue;
                    auto& inbox = incoming_[from];
                    if (inbox.size() >= kMaxQueuedPackets) throw std::runtime_error("Arena receive queue is full.");
                    inbox.push_back(message);
                }
            }
        }
        bool relayed = false;
        for (int slot = 0; slot < kMaxHumans; ++slot) {
            auto& queue = forwarding_[slot];
            if (links_[slot] && links_[slot]->closed()) queue.clear();
            while (!queue.empty() && links_[slot] && links_[slot]->send(queue.front()) == Send::Sent) {
                queue.pop_front();
                relayed = true;
            }
        }
        for (int slot = 0; slot < kMaxHumans; ++slot) {
            if (!links_[slot]) continue;
            while (const auto packet = links_[slot]->read_datagram()) {
                // A lobby probe can arrive after the setup.
                if (decode_probe(*packet)) continue;
                const auto [from, to] = decode_batch_route(*packet);
                if ((departed_ & slot_bit(from)) || (departed_ & slot_bit(to))) continue;
                if (!remote(from) || !(slots_ & slot_bit(to)) ||
                    (local_ == kDefaultHuman ? from != slot : to != local_)) {
                    throw std::runtime_error("Unexpected Arena message route.");
                }
                if (to == local_) {
                    auto batch = decode_input_batch(*packet);
                    if (stale(batch.round)) continue;
                    auto& inbox = incoming_inputs_[from];
                    if (inbox.size() >= kMaxQueuedPackets) inbox.pop_front();
                    inbox.push_back(std::move(batch));
                } else {
                    links_[to]->send_datagram(*packet);
                    relayed = true;
                }
            }
        }
        if (relayed) wire_->flush();
    }

    std::optional<TransportEvent> receive(int peer) override {
        if (!remote(peer)) return std::nullopt;
        if (!(announced_ & slot_bit(peer))) {
            announced_ |= slot_bit(peer);
            return TransportEvent{TransportEvent::Kind::Connected};
        }
        auto& inbox = incoming_[peer];
        if (!inbox.empty()) {
            const auto message = inbox.front();
            inbox.pop_front();
            return TransportEvent{TransportEvent::Kind::Message, message};
        }
        auto& inputs = incoming_inputs_[peer];
        if (!inputs.empty()) {
            TransportEvent event{TransportEvent::Kind::Inputs};
            event.inputs = std::move(inputs.front());
            inputs.pop_front();
            return event;
        }
        if (link_to(peer).closed()) return TransportEvent{TransportEvent::Kind::Disconnected};
        return std::nullopt;
    }

    Send send(int peer, const Message& message) override {
        if (!remote(peer)) return Send::Disconnected;
        // Queued packets go first, so that a peer sees the end of the lobby before the match.
        if (!forwarding_[link_slot(peer)].empty()) return link_to(peer).closed() ? Send::Disconnected : Send::Blocked;
        return link_to(peer).send(encode_routed({local_, peer, message}));
    }

    bool input_datagrams() const override {
        const auto link = std::ranges::find_if(links_, [](const auto& entry) { return entry != nullptr; });
        return link != links_.end() && (*link)->datagrams();
    }

    size_t send_inputs(int peer, const InputBatch& batch) override {
        if (!remote(peer)) return 0;
        size_t encoded = 0;
        const auto packet = encode_input_batch(local_, peer, batch, &encoded);
        link_to(peer).send_datagram(packet);
        return encoded;
    }

    void flush() override { wire_->flush(); }

    // The current match, or the one before the current lobby. The first is 1.
    uint32_t match() const { return match_; }
    uint32_t previous_round() const { return (match_ - 1) * kRoundsPerMatch; }

    void send_lobby(int peer, const LobbyMessage& message) {
        if (remote(peer)) enqueue(link_slot(peer), encode_lobby(local_, peer, message));
    }

    // Tells everyone that this player's match is over. From here on, its late messages are dropped.
    void leave_match(LeaveReason reason) {
        playing_ = false;
        for (auto& inbox : incoming_) std::erase_if(inbox, [&](const Message& message) { return stale(message.round); });
        for (auto& inbox : incoming_inputs_) std::erase_if(inbox, [&](const InputBatch& batch) { return stale(batch.round); });
        for (int slot = 0; slot < kMaxHumans; ++slot) {
            if (remote(slot)) send_lobby(slot, {LobbyKind::Leave, match_, uint32_t(reason)});
        }
    }

    // Messages of the new match can already be waiting: a player who heard the start first may load faster.
    void start_match() {
        ++match_;
        playing_ = true;
        announced_ = 0;
        std::erase_if(lobby_inbox_, [&](const auto& entry) { return entry.second.match < match_; });
        for (auto& inbox : incoming_) std::erase_if(inbox, [&](const Message& message) { return stale(message.round); });
        for (auto& inbox : incoming_inputs_) std::erase_if(inbox, [&](const InputBatch& batch) { return stale(batch.round); });
    }

    LobbyCall lobby_call() const {
        auto call = LobbyCall::None;
        for (const auto& [from, message] : lobby_inbox_) {
            if (message.match != match_) continue;
            if (message.kind == LobbyKind::Claim || message.kind == LobbyKind::SetupPart) return LobbyCall::Needed;
            call = LobbyCall::Waiting;
        }
        return call;
    }

    std::optional<LeaveReason> peer_leave_reason() const {
        for (const auto& [from, message] : lobby_inbox_) {
            if (message.match == match_ && message.kind == LobbyKind::Leave && message.a <= uint32_t(LeaveReason::Error)) {
                return LeaveReason(message.a);
            }
        }
        return std::nullopt;
    }

    std::optional<std::pair<int, LobbyMessage>> receive_lobby() {
        if (lobby_inbox_.empty() || lobby_inbox_.front().second.match != match_) return std::nullopt;
        const auto entry = lobby_inbox_.front();
        lobby_inbox_.pop_front();
        return entry;
    }

    // The players whose connection ended, or everybody on a guest whose host is gone.
    unsigned remove_closed() {
        unsigned removed = 0;
        for (int slot = 0; slot < kMaxHumans; ++slot) {
            if (!links_[slot] || !links_[slot]->closed()) continue;
            removed |= local_ == kDefaultHuman ? slot_bit(slot) : slots_ & ~slot_bit(local_);
            links_[slot].reset();
            forwarding_[slot].clear();
        }
        set_members(slots_ & ~removed);
        return removed;
    }

    unsigned members() const { return slots_; }
    void set_members(unsigned members) {
        departed_ |= slots_ & ~members;
        slots_ = members;
    }

private:
    static constexpr uint32_t kRoundsPerMatch = 1u << 16;

    // A message of a match that this player finished or left.
    bool stale(uint32_t round) const {
        const uint32_t match = (round - 1) / kRoundsPerMatch + 1;
        return match < match_ || (match == match_ && !playing_);
    }

    int link_slot(int peer) const { return local_ == kDefaultHuman ? peer : kDefaultHuman; }

    void enqueue(int link, const RoutedPacket& packet) {
        auto& queue = forwarding_[link];
        if (queue.size() >= kMaxQueuedPackets) throw std::runtime_error("Arena relay queue is full.");
        queue.push_back(packet);
    }

    // Fills every guest slot. A guest who leaves before the lobby is full frees the slot for the next one.
    GuestLinks seat_guests(Setup& selected, ArenaLobbyUpdate& update, const Compatibility& identity,
                           const std::optional<InviteToken>& token, const ArenaConnectOptions& online) {
        using Clock = std::chrono::steady_clock;
        using Stage = LobbyGuest::Stage;
        auto& log = *online.log;
        const auto vacant_roster = selected.rules.roster;
        const auto lobby_deadline = Clock::now() + (token ? 5min : kLobbyTimeout);
        Deadline next_token_check{};
        int invitation_failures = 0;
        std::array<LobbyGuest, kMaxHumans> guests;
        const auto report = [&](std::string status) {
            update.status = std::move(status);
            if (online.report) online.report(update);
        };
        const auto report_players = [&](std::string status) {
            update.preview = selected;
            report(std::move(status));
            std::printf("Arena lobby: %d of %d players connected.\n", update.connected, update.expected);
            std::fflush(stdout);
        };
        const auto players = [&] {
            return std::to_string(update.connected) + " of " + std::to_string(update.expected) + " players";
        };
        // Takes one connection at a time through the token check, so parallel
        // connections cannot get around the delay after a wrong token.
        const auto accept_next = [&] {
            if (Clock::now() < next_token_check) return;
            LobbyGuest* vacant = nullptr;
            for (int slot : kTcpArenaSlots) {
                if (!remote(slot)) continue;
                auto& guest = guests[slot];
                if (guest.link && guest.stage == Stage::Token) return;
                if (!guest.link && !vacant) vacant = &guest;
            }
            if (!vacant) return;
            auto link = wire_->try_accept();
            if (!link) return;
            const auto now = Clock::now();
            log.note("a guest connected");
            vacant->link = std::move(link);
            vacant->handshake_deadline = now + kStartupTimeout;
            vacant->deadline = now + kInvitationTokenTimeout;
        };
        const auto full = [&] {
            return std::ranges::all_of(kTcpArenaSlots, [&](int slot) {
                const auto& guest = guests[slot];
                return !remote(slot) || (guest.link && guest.stage == Stage::Seated && !guest.link->closed());
            });
        };
        while (!full()) {
            if (online.cancelled && online.cancelled->load()) throw std::runtime_error("Arena hosting was cancelled.");
            if (Clock::now() >= lobby_deadline) {
                throw ArenaConnectError(ConnectIssue::TimedOut, "Timed out waiting for Arena players.");
            }
            wire_->pump(2ms);
            accept_next();
            for (int slot : kTcpArenaSlots) {
                auto& guest = guests[slot];
                if (!guest.link) continue;
                const bool was_seated = guest.stage == Stage::Seated;
                try {
                    guest.advance(slot, identity, token);
                } catch (const std::runtime_error& error) {
                    if (was_seated) {
                        guest = {};
                        selected.rules.roster[slot] = vacant_roster[slot];
                        --update.connected;
                        log.note("a seated guest left, " + players());
                        report_players("A guest left. Waiting for players");
                        continue;
                    }
                    if (!token) throw;
                    std::fprintf(stderr, "Arena lobby rejected a guest: %s\n", error.what());
                    const bool authenticating = guest.stage == Stage::Token;
                    log.note(authenticating ? "guest dropped while checking its code" : "guest dropped after its code was accepted");
                    guest = {};
                    if (authenticating) {
                        if (++invitation_failures >= kMaxInvitationFailures) {
                            throw std::runtime_error("Too many invalid invitation attempts. Open a new lobby for a fresh code.");
                        }
                        next_token_check = Clock::now() + kInvitationFailureDelay;
                    }
                    report(error.what());
                    continue;
                }
                if (was_seated || guest.stage != Stage::Seated) continue;
                set_character(selected.rules.roster[slot], *guest.character);
                ++update.connected;
                log.note("guest admitted, " + players());
                report_players(update.connected == update.expected ? "All players are ready" : "Waiting for players");
            }
        }
        GuestLinks links;
        for (int slot : kTcpArenaSlots) links[slot] = std::move(guests[slot].link);
        return links;
    }

    // Probes use the same unreliable packets as input, so a loss is a missing sample
    // and not a late one. The probing lasts longer than a typical Wi-Fi hiccup.
    uint32_t measure_input_delay(const GuestLinks& guests, uint32_t fallback,
                                 const std::atomic<bool>* cancelled) {
        constexpr uint32_t kProbes = 80;
        constexpr auto kProbeGap = 50ms;
        constexpr auto kLastReply = 1s;
        using Clock = std::chrono::steady_clock;
        std::array<Clock::time_point, kProbes> sent_at;
        std::array<std::array<bool, kProbes>, kMaxHumans> answered{};
        std::array<std::vector<double>, kMaxHumans> samples;
        for (const auto& guest : guests) {
            if (guest && !guest->datagrams()) return fallback;
        }
        const auto begin = Clock::now();
        uint32_t sent = 0;
        const auto waiting = [&] {
            return std::ranges::any_of(kTcpArenaSlots, [&](int slot) { return guests[slot] && samples[slot].size() < sent; });
        };
        while (sent < kProbes || (waiting() && Clock::now() < sent_at.back() + kLastReply)) {
            if (cancelled && cancelled->load()) throw std::runtime_error("Arena hosting was cancelled.");
            if (sent < kProbes && Clock::now() >= begin + sent * kProbeGap) {
                sent_at[sent] = Clock::now();
                const auto probe = encode_probe(sent++);
                for (const auto& guest : guests) {
                    if (guest) guest->send_datagram(probe);
                }
                wire_->flush();
            }
            wire_->pump(1ms);
            for (int slot : kTcpArenaSlots) {
                if (!guests[slot]) continue;
                if (guests[slot]->closed()) throw ArenaConnectError(ConnectIssue::Closed, "A guest left the Arena lobby.");
                while (const auto reply = guests[slot]->read_datagram()) {
                    const auto id = decode_probe(*reply);
                    if (!id || *id >= sent || std::exchange(answered[slot][*id], true)) continue;
                    samples[slot].push_back(std::chrono::duration<double, std::milli>(Clock::now() - sent_at[*id]).count());
                }
            }
        }
        std::vector<LinkQuality> links;
        for (int slot : kTcpArenaSlots) {
            if (!guests[slot]) continue;
            const auto& link = links.emplace_back(summarize_link(sent, samples[slot]));
            std::printf("Arena connection: slot=%d rtt_median_ms=%.1f rtt_spread_ms=%.1f probes=%zu/%zu\n", slot,
                        link.median_ms, link.spread_ms, link.received, link.sent);
        }
        const uint32_t ticks = choose_input_delay(links);
        std::printf("Arena input delay chosen from the connection: %u ticks.\n", ticks);
        std::fflush(stdout);
        return ticks;
    }

    bool remote(int slot) const { return slot != local_ && (slots_ & slot_bit(slot)); }
    // A link goes away only together with its slot (remove_closed), so every remote() slot has one.
    WireLink& link_to(int peer) { return *links_[link_slot(peer)]; }

    std::unique_ptr<ArenaPortMapping> mapping_;
    std::unique_ptr<ArenaWire> wire_;
    GuestLinks links_;
    std::array<std::deque<RoutedPacket>, kMaxHumans> forwarding_;
    std::array<std::deque<Message>, kMaxHumans> incoming_;
    std::array<std::deque<InputBatch>, kMaxHumans> incoming_inputs_;
    std::deque<std::pair<int, LobbyMessage>> lobby_inbox_;
    unsigned slots_ = 0;
    unsigned departed_ = 0;  // left while others stayed
    unsigned announced_ = 0;
    uint32_t match_ = 1;
    bool playing_ = true;
    int local_ = kNoAgent;
};

}  // namespace

struct NetworkArena::State {
    std::shared_ptr<ArenaAttemptLog> log;
    RoutedArenaTransport transport;
    Setup setup;
    std::unique_ptr<ArenaSession> session;
    std::unique_ptr<ArenaLobby> lobby;
    std::chrono::milliseconds test_send_delay;

    State(ArenaTransportKind kind, bool host, TcpEndpoint endpoint, const Setup& selected,
          const Compatibility& identity, uint32_t character, unsigned delay_ms, const ArenaConnectOptions& online)
        : log(online.log), transport((kind == ArenaTransportKind::Enet ? make_enet_wire : make_tcp_wire)(
              host ? std::optional(endpoint) : std::nullopt)),
          setup(host ? transport.host(selected, identity, character, online) : transport.join(endpoint, identity, character, online)),
          test_send_delay(delay_ms) {
        make_session();
    }

    void make_session() {
        session = std::make_unique<ArenaSession>(transport, transport.local_slot(), setup.rules.human_slots(),
                                                 setup.input_delay_ticks, test_send_delay, transport.previous_round());
    }

    // The parts of a proposal the owner has no say in.
    void prepare(Setup& next, unsigned members, const LobbyCharacters& characters) const {
        next.test_duel = false;
        next.input_delay_ticks = setup.input_delay_ticks;
        next.rules.end_top_agent_on_solo_elimination = false;
        for (int slot = 0; slot < kMaxHumans; ++slot) {
            auto& player = next.rules.roster[slot];
            player.enabled = (members & slot_bit(slot)) != 0;
            next.rules.human_controls[slot].reset();
            if (!player.enabled) continue;
            set_character(player, get_character(characters[slot]));
            next.rules.human_controls[slot] = HumanControlOptions{};
        }
        set_bot_characters(next.rules, true);
        check(next);
    }

    static void check(const Setup& next) {
        validate_setup(next);
        check_map_plugin(next);
        check_characters(next.rules);
    }
};

const Rules& NetworkArena::rules() const { return setup().rules; }

NetworkArena::NetworkArena(ArenaTransportKind transport, bool host, TcpEndpoint endpoint, const Setup& setup,
                           const Compatibility& identity, uint32_t character, unsigned delay_ms, const ArenaConnectOptions& online) {
    auto options = online;
    if (!options.log) options.log = std::make_shared<ArenaAttemptLog>(host);
    options.log->stage(ConnectStage::OpenSocket);
    try {
        state_ = std::make_unique<State>(transport, host, endpoint, setup, identity, character, delay_ms, options);
    } catch (const std::exception& error) {
        options.log->failed(error, options.cancelled && options.cancelled->load());
        throw ArenaAttemptError(error.what(), connect_failure_text(host, options.log->current(), error));
    }
}

NetworkArena::~NetworkArena() = default;
const Setup& NetworkArena::setup() const { return state_->setup; }
ArenaSession& NetworkArena::session() { return *state_->session; }
void NetworkArena::pump_loading() { state_->transport.pump(); }
LobbyCall NetworkArena::lobby_call() const { return state_->transport.lobby_call(); }
std::optional<LeaveReason> NetworkArena::peer_leave_reason() const { return state_->transport.peer_leave_reason(); }
unsigned NetworkArena::connected_slots() const { return state_->transport.members(); }
bool NetworkArena::in_lobby() const { return state_->lobby != nullptr; }
ArenaLobby& NetworkArena::lobby() { return *state_->lobby; }

bool NetworkArena::still_connected() {
    const unsigned removed = state_->transport.remove_closed();
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        if (!(removed & slot_bit(slot))) continue;
        log_event("player " + std::to_string(player_number(slot)) + " disconnected");
        if (state_->lobby) state_->lobby->remove(slot);
    }
    return std::popcount(state_->transport.members()) > 1;
}

void NetworkArena::enter_lobby(LeaveReason reason) {
    if (in_lobby()) return;
    auto& transport = state_->transport;
    transport.leave_match(reason);
    LobbyCharacters characters{};
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        const auto& entries = arena_characters();
        const auto found = std::ranges::find_if(entries, [&](const auto& entry) { return is_character(rules().roster[slot], entry); });
        if (found != entries.end()) characters[slot] = found->value;
    }
    State& state = *state_;
    state.lobby = std::make_unique<ArenaLobby>(transport.local_slot(), transport.members(), characters, transport.match(), ArenaLobby::Hooks{
        [&transport](int peer, const LobbyMessage& message) { transport.send_lobby(peer, message); },
        [&state](Setup& next, unsigned members, const LobbyCharacters& ids) { state.prepare(next, members, ids); },
        [](const Setup& next) { State::check(next); }});
    transport.pump();
    transport.flush();
    log_event("in the lobby after match " + std::to_string(transport.match()));
}

void NetworkArena::propose(uint32_t level, const Rules& view) {
    auto& lobby = *state_->lobby;
    Setup next;
    next.level = level;
    next.rules = rules_from_owner(view, lobby.local(), lobby.members());
    // The setup screen includes this player's character.
    const auto& entries = arena_characters();
    const auto found = std::ranges::find_if(entries, [&](const auto& entry) {
        return is_character(next.rules.roster[lobby.local()], entry);
    });
    if (found != entries.end()) lobby.choose_character(found->value);
    next.map_plugin = map_plugin_of(level);
    state_->prepare(next, lobby.members(), lobby.characters());
    lobby.propose(next, std::chrono::steady_clock::now());
}

bool NetworkArena::poll_lobby(std::chrono::steady_clock::time_point now) {
    auto& transport = state_->transport;
    transport.pump();
    auto& lobby = *state_->lobby;
    while (!lobby.started()) {
        const auto entry = transport.receive_lobby();
        if (!entry) break;
        lobby.receive(entry->first, entry->second, now);
        transport.set_members(lobby.members());
    }
    // A match that everyone accepted starts even if a player has just left. The session reports it.
    if (!lobby.started()) {
        if (!still_connected()) throw std::runtime_error("The other player left the Arena lobby.");
        lobby.poll(now);
    }
    transport.pump();
    transport.flush();
    if (!lobby.started()) return false;
    state_->setup = *lobby.started();
    state_->lobby.reset();
    transport.start_match();
    state_->make_session();
    log_event("match " + std::to_string(transport.match()) + " started, loading the map");
    return true;
}

void NetworkArena::log_event(std::string_view text) const { state_->log->note(text); }

void NetworkArena::log_desync(const Desync& mismatch) const {
    const auto display = [](uint64_t hash) { return static_cast<unsigned long long>(hash); };
    const auto& config = setup();
    const unsigned participants = round().participants;
    std::fprintf(stderr, "arena_desync round=%u tick=%u local=%d peer=%d level=%08x seed=%08x scenario=%08x "
                         "score_limit=%d slots=%02x phase=%s local_hash=%016llx peer_hash=%016llx\n",
                 mismatch.round, mismatch.tick, state_->session->local_slot(), mismatch.peer, config.level,
                 config.rules.seed.value_or(0), round().scenario, config.rules.score_limit, participants,
                 mismatch.initial ? "initial" : mismatch.final ? "final" : "play",
                 display(mismatch.local.combined()), display(mismatch.remote.combined()));
    for (size_t i = 0; i < kHashPartNames.size(); ++i) {
        const auto local = mismatch.local.parts[i];
        const auto peer = mismatch.remote.parts[i];
        std::fprintf(stderr, "arena_desync_component %s %s local=%016llx peer=%016llx\n",
                     kHashPartNames[i], local == peer ? "match" : "mismatch", display(local), display(peer));
    }
    const auto bits = [](float value) { return std::bit_cast<uint32_t>(value); };
    for (const auto& record : state_->session->recent_inputs(mismatch.tick)) {
        for (int slot = 0; slot < kMaxHumans; ++slot) {
            if (!(participants & slot_bit(slot))) continue;
            const auto& input = record.inputs[slot];
            std::string actions;
            actions.reserve(input.actions.size() * 9);
            for (float value : input.actions) {
                char word[9];
                std::snprintf(word, sizeof(word), "%08x", bits(value));
                if (!actions.empty()) actions += ',';
                actions += word;
            }
            std::fprintf(stderr, "arena_desync_input tick=%u slot=%d yaw=%08x pitch=%08x mouse_aim_scale=%08x "
                                  "zoom=%08x pressed=%08x weapon=%d actions=%s\n",
                         record.tick, slot, bits(input.yaw), bits(input.pitch), bits(input.mouse_aim_scale),
                         bits(input.zoom_steps), input.pressed, input.weapon, actions.c_str());
        }
    }
}

}  // namespace nf::solo_arena
