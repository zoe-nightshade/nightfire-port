#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "engine/arena_hash.h"
#include "engine/input.h"
#include "engine/solo_arena.h"

namespace nf::arena_net {

inline constexpr uint32_t kMaxInputDelayTicks = 15;

// Identifies a map that comes from a plugin (docs/plugins.md). Empty for the disc's maps.
struct MapPlugin {
    std::string name;      // at most 31 bytes
    uint32_t version = 0;  // Plugin::version_number
    uint64_t hash = 0;     // of the map data
    bool operator==(const MapPlugin&) const = default;
};

struct Setup {
    uint32_t level = 0;
    solo_arena::Rules rules;
    bool test_duel = false;
    uint32_t input_delay_ticks = 0;
    MapPlugin map_plugin;
    bool operator==(const Setup&) const = default;
};

struct Compatibility {
    std::string simulation;
    std::array<uint64_t, 2> assets{};
    bool operator==(const Compatibility&) const = default;
};

enum class MessageKind : uint32_t { Ready = 1, Input, Rematch, Hash, Ping, Pong, Final };

struct Message {
    MessageKind kind = MessageKind::Ready;
    uint32_t round = 0;
    uint32_t tick = 0;
    PlayerTickInput input;
    solo_arena::SimulationHashes hashes{};
    bool operator==(const Message&) const = default;
};

// Consecutive inputs from the oldest one the peer has not acknowledged. Every
// packet repeats them, so the next one repairs a loss. `ack` is the next tick
// the sender expects from the receiver. `clock` is the sender's input clock when
// it sent the packet, and `lead` how far that clock was ahead of the receiver's
// arriving clock values, in 1/16 ticks.
struct InputBatch {
    static constexpr int16_t kNoLead = INT16_MIN;
    uint32_t round = 0;
    uint32_t first_tick = 0;
    uint32_t ack = 0;
    uint32_t clock = 0;
    int16_t lead = kNoLead;
    std::vector<PlayerTickInput> inputs;
    bool operator==(const InputBatch&) const = default;
};

// Fits an unfragmented datagram on any path ENet's default MTU works on.
inline constexpr size_t kMaxInputBatchBytes = 1100;

// The TCP prototype uses fixed-size frames. The session only uses Message.
using Packet = std::array<uint8_t, (2 + kActMenuStart + 6) * sizeof(uint32_t)>;
using SetupPacket = std::array<uint8_t, 576>;
using RoutedPacket = std::array<uint8_t, Packet{}.size() + 2>;

struct RoutedMessage {
    int from;
    int to;
    Message message;
    bool operator==(const RoutedMessage&) const = default;
};

Packet encode_compatibility(const Compatibility& identity);
Compatibility decode_compatibility(const Packet& packet);
void check_compatibility(const Compatibility& local, const Compatibility& peer);
SetupPacket encode_setup(const Setup& setup);
Setup decode_setup(const SetupPacket& packet);
Packet encode_setup_ack(bool accepted);
bool decode_setup_ack(const Packet& packet);
Packet encode_slot(int slot);
int decode_slot(const Packet& packet);
Packet encode_character(uint32_t character);
uint32_t decode_character(const Packet& packet);
Packet encode_message(const Message& message);
Message decode_message(const Packet& packet);
RoutedPacket encode_routed(const RoutedMessage& message);
RoutedMessage decode_routed(const RoutedPacket& packet);
// Encodes as many leading inputs as fit and reports the count.
std::vector<uint8_t> encode_input_batch(int from, int to, const InputBatch& batch, size_t* encoded = nullptr);
// Reads only the route, for the host's relay.
std::pair<int, int> decode_batch_route(std::span<const uint8_t> packet);
InputBatch decode_input_batch(std::span<const uint8_t> packet);
// Lobby round-trip probes. The guest echoes them unchanged.
using ProbePacket = std::array<uint8_t, 12>;
ProbePacket encode_probe(uint32_t id);
std::optional<uint32_t> decode_probe(std::span<const uint8_t> packet);
void validate_input(const PlayerTickInput& input);

}  // namespace nf::arena_net
