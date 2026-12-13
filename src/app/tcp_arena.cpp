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
#include "platform/tcp_socket.h"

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

void transfer(TcpSocket& socket, std::span<uint8_t> packet, bool write, Deadline deadline) {
    while (!packet.empty()) {
        if (!socket.wait_for(write, deadline)) throw std::runtime_error("Arena handshake timed out.");
        const int count = write ? socket.write(packet) : socket.read(packet);
        if (count == 0) throw std::runtime_error("Arena peer disconnected during setup.");
        if (count > 0) packet = packet.subspan(size_t(count));
    }
}

void exchange_compatibility(TcpSocket& socket, const Compatibility& identity, Deadline deadline) {
    auto hello = encode_compatibility(identity);
    transfer(socket, hello, true, deadline);
    transfer(socket, hello, false, deadline);
    check_compatibility(identity, decode_compatibility(hello));
}

class TcpLink {
public:
    explicit TcpLink(std::unique_ptr<TcpSocket> socket) : socket_(std::move(socket)) {}

    bool closed() const { return closed_; }

    std::optional<RoutedPacket> read() {
        while (!closed_ && received_ < incoming_.size()) {
            const int count = socket_->read(std::span(incoming_).subspan(received_));
            if (count < 0) return std::nullopt;
            if (count == 0) {
                closed_ = true;
                return std::nullopt;
            }
            received_ += size_t(count);
        }
        if (closed_) return std::nullopt;
        received_ = 0;
        return incoming_;
    }

    void relay(const RoutedPacket& packet) {
        if (forwarding_.size() >= kMaxQueuedPackets) throw std::runtime_error("Arena relay queue is full.");
        forwarding_.push_back(packet);
    }

    void flush_relays() {
        if (written_ && !writing_relay_) return;
        while (!forwarding_.empty() && write(forwarding_.front(), true) == ArenaTransport::Send::Sent) {
            forwarding_.pop_front();
        }
    }

    ArenaTransport::Send send(const RoutedPacket& packet) { return write(packet, false); }

private:
    ArenaTransport::Send write(const RoutedPacket& packet, bool relay) {
        using Send = ArenaTransport::Send;
        if (closed_) return Send::Disconnected;
        // The guest uses one byte stream for several logical links. A partly
        // written packet must finish before another logical link can write.
        if (written_ && (writing_relay_ != relay || pending_ != packet)) return Send::Blocked;
        if (!written_) {
            pending_ = packet;
            writing_relay_ = relay;
        }
        while (written_ < pending_.size()) {
            const int count = socket_->write(std::span(pending_).subspan(written_));
            if (count < 0) return Send::Blocked;
            if (count == 0) {
                closed_ = true;
                return Send::Disconnected;
            }
            written_ += size_t(count);
        }
        written_ = 0;
        return Send::Sent;
    }

    std::unique_ptr<TcpSocket> socket_;
    RoutedPacket incoming_{};
    RoutedPacket pending_{};
    std::deque<RoutedPacket> forwarding_;
    size_t received_ = 0;
    size_t written_ = 0;
    bool writing_relay_ = false;
    bool closed_ = false;
};

// The session sees a logical link to every player. Only the host accepts
// connections. It validates guest routes against the assigned socket and relays
// messages between guests without changing their tick or round.
class TcpArenaTransport final : public ArenaTransport {
public:
    Setup host(TcpEndpoint endpoint, Setup selected, const Compatibility& identity, uint32_t choice) {
        validate_setup(selected);
        local_ = kDefaultHuman;
        slots_ = selected.rules.human_slots();
        set_character(selected.rules.roster[local_], get_character(choice));
        constexpr std::array<uint32_t, kMaxBots> bot_characters{1, 3, 2, 4};
        for (int slot = kFirstBot; slot < kAgentCount; ++slot) {
            if (!selected.rules.occupied(slot)) continue;
            set_character(selected.rules.roster[slot], get_character(bot_characters[bot_index(slot)]));
        }
        TcpListener listener(endpoint);
        const auto lobby_deadline = std::chrono::steady_clock::now() + kLobbyTimeout;
        std::array<std::unique_ptr<TcpSocket>, kMaxHumans> guests;
        int connected = 1;
        for (int slot : kTcpArenaSlots) {
            if (!remote(slot)) continue;
            auto& socket = guests[slot];
            socket = listener.accept(lobby_deadline);
            const auto deadline = std::min(lobby_deadline, std::chrono::steady_clock::now() + kStartupTimeout);
            exchange_compatibility(*socket, identity, deadline);
            auto assignment = encode_slot(slot);
            transfer(*socket, assignment, true, deadline);
            Packet selection{};
            transfer(*socket, selection, false, deadline);
            set_character(selected.rules.roster[slot], get_character(decode_character(selection)));
            std::printf("Arena lobby: %d of %d players connected.\n", ++connected, std::popcount(slots_));
            std::fflush(stdout);
        }
        auto setup = encode_setup(selected);
        const auto deadline = std::chrono::steady_clock::now() + kStartupTimeout;
        for (auto& socket : guests) {
            if (!socket) continue;
            transfer(*socket, setup, true, deadline);
        }
        for (int slot : kTcpArenaSlots) {
            auto& socket = guests[slot];
            if (!socket) continue;
            Packet ack{};
            transfer(*socket, ack, false, deadline);
            if (!decode_setup_ack(ack)) throw std::runtime_error("An Arena guest rejected the host's match setup.");
            links_[slot] = std::make_unique<TcpLink>(std::move(socket));
        }
        return selected;
    }

    Setup join(TcpEndpoint endpoint, const Compatibility& identity, uint32_t choice) {
        const auto& character = get_character(choice);
        auto socket = std::make_unique<TcpSocket>(endpoint);
        const auto deadline = std::chrono::steady_clock::now() + kStartupTimeout;
        exchange_compatibility(*socket, identity, deadline);
        Packet assignment{};
        transfer(*socket, assignment, false, deadline);
        local_ = decode_slot(assignment);
        if (local_ == kDefaultHuman) throw std::runtime_error("The host assigned an unavailable Arena slot.");
        auto selection = encode_character(choice);
        transfer(*socket, selection, true, deadline);
        SetupPacket packet{};
        transfer(*socket, packet, false, std::chrono::steady_clock::now() + kLobbyTimeout + kStartupTimeout);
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
            transfer(*socket, ack, true, ack_deadline);
            throw;
        }
        auto ack = encode_setup_ack(true);
        transfer(*socket, ack, true, ack_deadline);
        links_[kDefaultHuman] = std::make_unique<TcpLink>(std::move(socket));
        return setup;
    }

    int local_slot() const { return local_; }

    void pump() override {
        for (int slot = 0; slot < kMaxHumans; ++slot) {
            auto& link = links_[slot];
            if (!link) continue;
            for (size_t i = 0; i < kMaxQueuedPackets; ++i) {
                const auto packet = link->read();
                if (!packet) break;
                const auto routed = decode_routed(*packet);
                if (!remote(routed.from) || !(slots_ & slot_bit(routed.to)) ||
                    (local_ == kDefaultHuman ? routed.from != slot : routed.to != local_)) {
                    throw std::runtime_error("Unexpected Arena message route.");
                }
                if (routed.to == local_) {
                    auto& inbox = incoming_[routed.from];
                    if (inbox.size() >= kMaxQueuedPackets) throw std::runtime_error("Arena receive queue is full.");
                    inbox.push_back(routed.message);
                } else {
                    links_[routed.to]->relay(*packet);
                }
            }
        }
        for (auto& link : links_) {
            if (link) link->flush_relays();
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
    TcpLink& link_to(int peer) { return *links_[local_ == kDefaultHuman ? peer : kDefaultHuman]; }

    std::array<std::unique_ptr<TcpLink>, kMaxHumans> links_;
    std::array<std::deque<Message>, kMaxHumans> incoming_;
    unsigned slots_ = 0;
    unsigned announced_ = 0;
    int local_ = kNoAgent;
};

}  // namespace

struct TcpArena::State {
    TcpArenaTransport transport;
    Setup setup;
    ArenaSession session;

    State(bool host, TcpEndpoint endpoint, const Setup& selected, const Compatibility& identity, uint32_t character,
          unsigned delay_ms)
        : setup(host ? transport.host(endpoint, selected, identity, character) : transport.join(endpoint, identity, character)),
          session(transport, transport.local_slot(), setup.rules.human_slots(), setup.input_delay_ticks,
                  std::chrono::milliseconds(delay_ms)) {}
};

const Rules& TcpArena::rules() const { return setup().rules; }

TcpArena::TcpArena(bool host, TcpEndpoint endpoint, const Setup& setup, const Compatibility& identity, uint32_t character,
                   unsigned delay_ms)
    : state_(std::make_unique<State>(host, endpoint, setup, identity, character, delay_ms)) {}

TcpArena::~TcpArena() = default;
const Setup& TcpArena::setup() const { return state_->setup; }
ArenaSession& TcpArena::session() { return state_->session; }

void TcpArena::log_desync(const Desync& mismatch) const {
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
