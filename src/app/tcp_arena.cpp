#include "app/tcp_arena.h"

#include <algorithm>
#include <bit>
#include <cstdio>
#include <deque>
#include <span>
#include <stdexcept>
#include <utility>

#include "engine/resetmap.h"
#include "game/menu_tables.h"
#include "net/arena_session.h"
#include "platform/arena_wire.h"

namespace nf::solo_arena {
namespace {

using namespace std::chrono_literals;
using namespace nf::arena_net;

constexpr auto kStartupTimeout = 30s;
constexpr auto kLobbyTimeout = 120s;
constexpr size_t kMaxQueuedPackets = kMaxHumans * ArenaTickBuffer::kCapacity;
using Deadline = std::chrono::steady_clock::time_point;

void validate_setup(const Setup& setup) {
    const auto& rules = setup.rules;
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
    for (int slot = 0; slot < kMaxHumans; ++slot) {
        if (rules.occupied(slot) && !rules.human_controls[slot]) {
            throw std::runtime_error("Missing shared Arena player controls.");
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

void transfer(ArenaWire& wire, WireLink& link, std::span<uint8_t> packet, bool write, Deadline deadline) {
    while (std::chrono::steady_clock::now() < deadline) {
        wire.pump(0ms);
        if (write ? link.send(packet) == ArenaTransport::Send::Sent : link.read(packet)) {
            if (write) wire.pump(0ms);
            return;
        }
        if (link.closed()) throw std::runtime_error("Arena peer disconnected during setup.");
        wire.pump(2ms);
    }
    throw std::runtime_error("Arena handshake timed out.");
}

void exchange_compatibility(ArenaWire& wire, WireLink& link, const Compatibility& identity, Deadline deadline) {
    auto hello = encode_compatibility(identity);
    transfer(wire, link, hello, true, deadline);
    transfer(wire, link, hello, false, deadline);
    check_compatibility(identity, decode_compatibility(hello));
}

// The session sees a logical link to every player. Only the host accepts
// connections. It validates guest routes against the assigned socket and relays
// messages between guests without changing their tick or round.
class RoutedArenaTransport final : public ArenaTransport {
public:
    explicit RoutedArenaTransport(std::unique_ptr<ArenaWire> wire) : wire_(std::move(wire)) {}

    Setup host(Setup selected, const Compatibility& identity, uint32_t choice) {
        validate_setup(selected);
        local_ = kDefaultHuman;
        slots_ = selected.rules.human_slots();
        set_character(selected.rules.roster[local_], get_character(choice));
        constexpr std::array<uint32_t, kMaxBots> bot_characters{1, 3, 2, 4};
        for (int slot = kFirstBot; slot < kAgentCount; ++slot) {
            if (!selected.rules.occupied(slot)) continue;
            set_character(selected.rules.roster[slot], get_character(bot_characters[bot_index(slot)]));
        }
        const auto lobby_deadline = std::chrono::steady_clock::now() + kLobbyTimeout;
        std::array<std::unique_ptr<WireLink>, kMaxHumans> guests;
        int connected = 1;
        for (int slot : kTcpArenaSlots) {
            if (!remote(slot)) continue;
            auto& socket = guests[slot];
            socket = wire_->accept(lobby_deadline);
            const auto deadline = std::min(lobby_deadline, std::chrono::steady_clock::now() + kStartupTimeout);
            exchange_compatibility(*wire_, *socket, identity, deadline);
            auto assignment = encode_slot(slot);
            transfer(*wire_, *socket, assignment, true, deadline);
            Packet selection{};
            transfer(*wire_, *socket, selection, false, deadline);
            set_character(selected.rules.roster[slot], get_character(decode_character(selection)));
            std::printf("Arena lobby: %d of %d players connected.\n", ++connected, std::popcount(slots_));
            std::fflush(stdout);
        }
        auto setup = encode_setup(selected);
        const auto deadline = std::chrono::steady_clock::now() + kStartupTimeout;
        for (auto& socket : guests) {
            if (!socket) continue;
            transfer(*wire_, *socket, setup, true, deadline);
        }
        for (int slot : kTcpArenaSlots) {
            auto& socket = guests[slot];
            if (!socket) continue;
            Packet ack{};
            transfer(*wire_, *socket, ack, false, deadline);
            if (!decode_setup_ack(ack)) throw std::runtime_error("An Arena guest rejected the host's match setup.");
            links_[slot] = std::move(socket);
        }
        return selected;
    }

    Setup join(TcpEndpoint endpoint, const Compatibility& identity, uint32_t choice) {
        const auto& character = get_character(choice);
        auto socket = wire_->connect(endpoint, std::chrono::steady_clock::now() + kStartupTimeout);
        const auto deadline = std::chrono::steady_clock::now() + kStartupTimeout;
        exchange_compatibility(*wire_, *socket, identity, deadline);
        Packet assignment{};
        transfer(*wire_, *socket, assignment, false, deadline);
        local_ = decode_slot(assignment);
        if (local_ == kDefaultHuman) throw std::runtime_error("The host assigned an unavailable Arena slot.");
        auto selection = encode_character(choice);
        transfer(*wire_, *socket, selection, true, deadline);
        SetupPacket packet{};
        transfer(*wire_, *socket, packet, false, std::chrono::steady_clock::now() + kLobbyTimeout + kStartupTimeout);
        const auto ack_deadline = std::chrono::steady_clock::now() + kStartupTimeout;
        Setup setup;
        try {
            setup = decode_setup(packet);
            validate_setup(setup);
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
            transfer(*wire_, *socket, ack, true, ack_deadline);
            throw;
        }
        auto ack = encode_setup_ack(true);
        transfer(*wire_, *socket, ack, true, ack_deadline);
        links_[kDefaultHuman] = std::move(socket);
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
                const auto routed = decode_routed(packet);
                if (!remote(routed.from) || !(slots_ & slot_bit(routed.to)) ||
                    (local_ == kDefaultHuman ? routed.from != slot : routed.to != local_)) {
                    throw std::runtime_error("Unexpected Arena message route.");
                }
                if (routed.to == local_) {
                    auto& inbox = incoming_[routed.from];
                    if (inbox.size() >= kMaxQueuedPackets) throw std::runtime_error("Arena receive queue is full.");
                    inbox.push_back(routed.message);
                } else {
                    auto& queue = forwarding_[routed.to];
                    if (queue.size() >= kMaxQueuedPackets) throw std::runtime_error("Arena relay queue is full.");
                    queue.push_back(packet);
                }
            }
        }
        for (int slot = 0; slot < kMaxHumans; ++slot) {
            auto& queue = forwarding_[slot];
            while (!queue.empty() && links_[slot]->send(queue.front()) == Send::Sent) queue.pop_front();
        }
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
        if (link_to(peer).closed()) return TransportEvent{TransportEvent::Kind::Disconnected};
        return std::nullopt;
    }

    Send send(int peer, const Message& message) override {
        if (!remote(peer)) return Send::Disconnected;
        return link_to(peer).send(encode_routed({local_, peer, message}));
    }

private:
    bool remote(int slot) const { return slot != local_ && (slots_ & slot_bit(slot)); }
    WireLink& link_to(int peer) { return *links_[local_ == kDefaultHuman ? peer : kDefaultHuman]; }

    std::unique_ptr<ArenaWire> wire_;
    std::array<std::unique_ptr<WireLink>, kMaxHumans> links_;
    std::array<std::deque<RoutedPacket>, kMaxHumans> forwarding_;
    std::array<std::deque<Message>, kMaxHumans> incoming_;
    unsigned slots_ = 0;
    unsigned announced_ = 0;
    int local_ = kNoAgent;
};

}  // namespace

struct NetworkArena::State {
    RoutedArenaTransport transport;
    Setup setup;
    ArenaSession session;

    State(ArenaTransportKind kind, bool host, TcpEndpoint endpoint, const Setup& selected,
          const Compatibility& identity, uint32_t character, unsigned delay_ms)
        : transport((kind == ArenaTransportKind::Enet ? make_enet_wire : make_tcp_wire)(
              host ? std::optional(endpoint) : std::nullopt)),
          setup(host ? transport.host(selected, identity, character) : transport.join(endpoint, identity, character)),
          session(transport, transport.local_slot(), setup.rules.human_slots(), setup.input_delay_ticks,
                  std::chrono::milliseconds(delay_ms)) {}
};

const Rules& NetworkArena::rules() const { return setup().rules; }

NetworkArena::NetworkArena(ArenaTransportKind transport, bool host, TcpEndpoint endpoint, const Setup& setup,
                           const Compatibility& identity, uint32_t character, unsigned delay_ms)
    : state_(std::make_unique<State>(transport, host, endpoint, setup, identity, character, delay_ms)) {}

NetworkArena::~NetworkArena() = default;
const Setup& NetworkArena::setup() const { return state_->setup; }
ArenaSession& NetworkArena::session() { return state_->session; }
void NetworkArena::pump_loading() { state_->transport.pump(); }

void NetworkArena::log_desync(const Desync& mismatch) const {
    const auto display = [](uint64_t hash) { return static_cast<unsigned long long>(hash); };
    const auto& config = setup();
    const unsigned participants = round().participants;
    std::fprintf(stderr, "arena_desync round=%u tick=%u local=%d peer=%d level=%08x seed=%08x scenario=%08x "
                         "score_limit=%d slots=%02x phase=%s local_hash=%016llx peer_hash=%016llx\n",
                 mismatch.round, mismatch.tick, state_->session.local_slot(), mismatch.peer, config.level,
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
    for (const auto& record : state_->session.recent_inputs(mismatch.tick)) {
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
