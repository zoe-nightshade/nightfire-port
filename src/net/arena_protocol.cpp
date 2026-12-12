#include "net/arena_protocol.h"

#include <bit>
#include <cmath>
#include <stdexcept>

#include "engine/player_weapon.h"
#include "platform/input_bindings.h"

namespace nf::arena_net {
namespace {

constexpr uint32_t kProtocol = 0x4e464a04;
constexpr unsigned kKindBits = 3;
constexpr uint32_t kKindMask = (1u << kKindBits) - 1;
static_assert((2 + solo_arena::HashPartCount * 2) * sizeof(uint32_t) <= Packet{}.size());

void put(Packet& packet, size_t word, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) packet[word * 4 + i] = uint8_t(value >> (i * 8));
}

uint32_t get(const Packet& packet, size_t word) {
    uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i) value |= uint32_t(packet[word * 4 + i]) << (i * 8);
    return value;
}

}  // namespace

Packet encode_setup(const Setup& setup) {
    if (setup.score_limit < 1 || setup.score_limit > 100) throw std::runtime_error("Invalid Arena score limit.");
    Packet packet{};
    put(packet, 0, kProtocol);
    put(packet, 1, setup.level);
    put(packet, 2, setup.seed);
    put(packet, 3, uint32_t(setup.score_limit));
    put(packet, 4, setup.test_duel ? 1 : 0);
    return packet;
}

Setup decode_setup(const Packet& packet) {
    if (get(packet, 0) != kProtocol) throw std::runtime_error("Incompatible Arena protocol version.");
    const uint32_t score_limit = get(packet, 3);
    if (score_limit < 1 || score_limit > 100 || get(packet, 4) > 1) {
        throw std::runtime_error("Invalid Arena match setup.");
    }
    return {get(packet, 1), get(packet, 2), int(score_limit), get(packet, 4) != 0};
}

void validate_input(const PlayerTickInput& input) {
    const auto check_float = [](float value, float limit) {
        if (!std::isfinite(value) || std::abs(value) > limit) {
            throw std::runtime_error("Invalid Arena input value.");
        }
    };
    for (float value : input.actions) check_float(value, 1.0f);
    check_float(input.yaw, 1024.0f);
    check_float(input.pitch, 1024.0f);
    check_float(input.zoom_steps, 256.0f);
    if (input.pressed >= (1u << nf::kPortWeaponWheel) || input.weapon < -1 || input.weapon >= kWeaponSlots) {
        throw std::runtime_error("Invalid Arena input command.");
    }
}

Packet encode_message(const Message& message) {
    if (message.round == 0 || message.round > (UINT32_MAX >> kKindBits)) {
        throw std::runtime_error("Invalid Arena round number.");
    }
    Packet packet{};
    put(packet, 0, (message.round << kKindBits) | uint32_t(message.kind));
    put(packet, 1, message.tick);
    size_t word = 2;
    if (message.kind == MessageKind::Hash) {
        for (uint64_t part : message.hashes.parts) {
            put(packet, word++, uint32_t(part));
            put(packet, word++, uint32_t(part >> 32));
        }
    }
    if (message.kind != MessageKind::Input) return packet;
    const PlayerTickInput& input = message.input;
    for (float action : input.actions) put(packet, word++, std::bit_cast<uint32_t>(action));
    for (float value : {input.yaw, input.pitch, input.zoom_steps}) put(packet, word++, std::bit_cast<uint32_t>(value));
    put(packet, word++, input.pressed);
    put(packet, word, uint32_t(input.weapon));
    return packet;
}

Message decode_message(const Packet& packet) {
    const uint32_t header = get(packet, 0);
    const uint32_t kind = header & kKindMask;
    if (kind == 0 || kind > uint32_t(MessageKind::Hash) || (header >> kKindBits) == 0) {
        throw std::runtime_error("Invalid Arena message header.");
    }
    Message message{MessageKind(kind), header >> kKindBits, get(packet, 1), {}};
    size_t word = 2;
    if (message.kind == MessageKind::Hash) {
        for (auto& part : message.hashes.parts) {
            const uint32_t low = get(packet, word++);
            part = low | (uint64_t(get(packet, word++)) << 32);
        }
    }
    if (message.kind != MessageKind::Input) return message;
    auto& input = message.input;
    for (float& action : input.actions) action = std::bit_cast<float>(get(packet, word++));
    input.yaw = std::bit_cast<float>(get(packet, word++));
    input.pitch = std::bit_cast<float>(get(packet, word++));
    input.zoom_steps = std::bit_cast<float>(get(packet, word++));
    input.pressed = get(packet, word++);
    const uint32_t weapon = get(packet, word);
    if (weapon != UINT32_MAX && weapon >= kWeaponSlots) throw std::runtime_error("Invalid Arena weapon command.");
    input.weapon = weapon == UINT32_MAX ? -1 : int16_t(weapon);
    validate_input(input);
    return message;
}

}  // namespace nf::arena_net
