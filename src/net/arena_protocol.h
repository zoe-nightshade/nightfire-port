#pragma once

#include <array>
#include <cstdint>

#include "engine/arena_hash.h"
#include "engine/input.h"

namespace nf::arena_net {

struct Setup {
    uint32_t level;
    uint32_t seed;
    int score_limit;
    bool test_duel;
    bool operator==(const Setup&) const = default;
};

enum class MessageKind : uint32_t { Ready = 1, Input, Rematch, Hash };

struct Message {
    MessageKind kind = MessageKind::Ready;
    uint32_t round = 0;
    uint32_t tick = 0;
    PlayerTickInput input;
    solo_arena::SimulationHashes hashes{};
    bool operator==(const Message&) const = default;
};

// The TCP prototype uses fixed-size frames. The session only uses Message.
using Packet = std::array<uint8_t, (2 + kActMenuStart + 5) * sizeof(uint32_t)>;

Packet encode_setup(const Setup& setup);
Setup decode_setup(const Packet& packet);
Packet encode_message(const Message& message);
Message decode_message(const Packet& packet);
void validate_input(const PlayerTickInput& input);

}  // namespace nf::arena_net
