#pragma once

#include <array>
#include <cstdint>
#include <string>

#include "engine/arena_hash.h"
#include "engine/input.h"
#include "engine/solo_arena.h"

namespace nf::arena_net {

inline constexpr uint32_t kMaxInputDelayTicks = 15;

struct Setup {
    uint32_t level = 0;
    solo_arena::Rules rules;
    bool test_duel = false;
    uint32_t input_delay_ticks = 0;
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

// The TCP prototype uses fixed-size frames. The session only uses Message.
using Packet = std::array<uint8_t, (2 + kActMenuStart + 6) * sizeof(uint32_t)>;
using SetupPacket = std::array<uint8_t, 512>;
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
void validate_input(const PlayerTickInput& input);

}  // namespace nf::arena_net
