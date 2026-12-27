#include "net/arena_protocol.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <span>
#include <stdexcept>

#include "engine/player_weapon.h"
#include "net/arena_connect_status.h"
#include "platform/input_bindings.h"

namespace nf::arena_net {
namespace {

constexpr uint32_t kProtocol = 0x4e464a16;
constexpr size_t kMapNameWords = 8;
constexpr uint32_t kHello = 1;
constexpr uint32_t kSetup = 2;
constexpr uint32_t kSetupAck = 3;
constexpr uint32_t kPlayerSlot = 4;
constexpr uint32_t kCharacter = 5;
constexpr uint32_t kProbe = 6;
constexpr size_t kBuildDigits = 64;
constexpr size_t kAssetWord = 2 + kBuildDigits / sizeof(uint32_t);
constexpr unsigned kKindBits = 3;
constexpr uint32_t kKindMask = (1u << kKindBits) - 1;
static_assert(uint32_t(MessageKind::Final) <= kKindMask);
static_assert((2 + solo_arena::HashPartCount * 2) * sizeof(uint32_t) <= Packet{}.size());

void put(std::span<uint8_t> packet, size_t word, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) packet[word * 4 + i] = uint8_t(value >> (i * 8));
}

uint32_t get(std::span<const uint8_t> packet, size_t word) {
    uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i) value |= uint32_t(packet[word * 4 + i]) << (i * 8);
    return value;
}

void require_header(std::span<const uint8_t> packet, uint32_t kind) {
    if (get(packet, 0) != kProtocol) throw ArenaConnectError(ConnectIssue::DifferentBuild, "Incompatible Arena protocol version.");
    if (get(packet, 1) != kind) throw std::runtime_error("Unexpected Arena handshake message.");
}

void check_identity(const Compatibility& identity) {
    if (identity.simulation.size() != kBuildDigits ||
        !std::all_of(identity.simulation.begin(), identity.simulation.end(), [](char ch) {
            return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
        })) {
        throw std::runtime_error("Invalid Arena simulation build ID.");
    }
}

struct SetupWriter {
    SetupPacket packet{};
    size_t next = 0;
    void word(uint32_t value) {
        if (next >= packet.size() / sizeof(uint32_t)) throw std::runtime_error("Arena match setup is too large.");
        put(packet, next++, value);
    }
    template <class... Args> void write(Args... fields) { (word(uint32_t(fields)), ...); }
};

struct SetupReader {
    const SetupPacket& packet;
    size_t next = 2;

    uint32_t word() {
        if (next >= packet.size() / sizeof(uint32_t)) throw std::runtime_error("Incomplete Arena match setup.");
        return get(packet, next++);
    }
    int number() { return std::bit_cast<int32_t>(word()); }
    uint32_t bounded(uint32_t max) {
        const uint32_t value = word();
        if (value > max) throw std::runtime_error("Invalid Arena match option.");
        return value;
    }
    bool flag() { return bounded(1) != 0; }
};

void validate_rules(const solo_arena::Rules& rules) {
    using namespace solo_arena;
    constexpr std::array scenarios{kArenaScenario, kTeamArenaScenario, kCaptureTheFlagScenario,
        kKingOfTheHillScenario, kTeamKingOfTheHillScenario, kTopAgentScenario, kUplinkScenario,
        kIndustrialEspionageScenario, kDemolitionScenario, kProtectionScenario, kGoldenEyeScenario, kAssassinationScenario};
    if (!rules.seed || std::find(scenarios.begin(), scenarios.end(), rules.scenario) == scenarios.end() ||
        rules.score_limit < 1 || rules.score_limit > 120 || rules.duration_minutes < 0 || rules.duration_minutes > 60 ||
        rules.lives < 1 || rules.lives > 120 || unsigned(rules.weapon_set) > kCustomPickupSet ||
        unsigned(rules.spawn_mode) >= kSpawnModeCount || unsigned(rules.mini_vehicles) >= kMiniVehicleModeCount) {
        throw std::runtime_error("Invalid Arena match rules.");
    }
    if (!valid_modifiers(rules.modifiers)) throw std::runtime_error("Invalid Arena gameplay modifiers.");
    for (const auto& player : rules.roster) {
        if (unsigned(player.team) > unsigned(Team::None) || player.health < 1 || player.health > 150) {
            throw std::runtime_error("Invalid Arena participant settings.");
        }
    }
    for (const auto& bot : rules.bots) {
        if (unsigned(bot.move_speed) > 4 || unsigned(bot.personality) >= unsigned(BotPersonality::Count) ||
            unsigned(bot.aggression) > 4 || unsigned(bot.accuracy) > 4 ||
            unsigned(bot.reaction) > 200 || unsigned(bot.recovery) > 200) {
            throw std::runtime_error("Invalid Arena bot settings.");
        }
    }
    for (const auto weapon : rules.custom_weapons) {
        if (weapon < 0 || weapon >= kWeaponSlots) throw std::runtime_error("Invalid Arena weapon set.");
    }
}

}  // namespace

Packet encode_compatibility(const Compatibility& identity) {
    check_identity(identity);
    Packet packet{};
    put(packet, 0, kProtocol);
    put(packet, 1, kHello);
    std::copy(identity.simulation.begin(), identity.simulation.end(), packet.begin() + 8);
    size_t word = kAssetWord;
    for (uint64_t hash : identity.assets) {
        put(packet, word++, uint32_t(hash));
        put(packet, word++, uint32_t(hash >> 32));
    }
    return packet;
}

Compatibility decode_compatibility(const Packet& packet) {
    require_header(packet, kHello);
    Compatibility identity;
    identity.simulation.assign(packet.begin() + 8, packet.begin() + 8 + kBuildDigits);
    check_identity(identity);
    size_t word = kAssetWord;
    for (auto& hash : identity.assets) {
        const uint32_t low = get(packet, word++);
        hash = low | (uint64_t(get(packet, word++)) << 32);
    }
    return identity;
}

void check_compatibility(const Compatibility& local, const Compatibility& peer) {
    if (local.simulation != peer.simulation) throw ArenaConnectError(ConnectIssue::DifferentBuild, "Arena peers use different simulation builds.");
    if (local.assets != peer.assets) {
        throw ArenaConnectError(ConnectIssue::DifferentData, "Arena peers use different game data (ACTION.ELF or FILES.BIN).");
    }
}

SetupPacket encode_setup(const Setup& setup) {
    const auto& rules = setup.rules;
    validate_rules(rules);
    if (setup.input_delay_ticks > kMaxInputDelayTicks) throw std::runtime_error("Invalid Arena input delay.");
    SetupWriter out;
    out.write(kProtocol, kSetup, setup.level, setup.test_duel, setup.input_delay_ticks, rules.scenario, *rules.seed,
              rules.score_limit, rules.duration_minutes, rules.lives);
    for (const auto& player : rules.roster) {
        out.write(player.enabled, player.team, player.skin, player.name_label, player.health);
    }
    for (const auto& options : rules.human_controls) {
        const auto control = options.value_or(solo_arena::HumanControlOptions{});
        out.write(options.has_value(), control.aim_toggle, control.crouch_toggle, control.auto_center,
                  control.keep_zoom, control.auto_switch, control.autoaim, control.modern_aim);
    }
    for (const auto& bot : rules.bots) {
        out.write(bot.move_speed, bot.personality, bot.aggression, bot.accuracy, bot.reaction, bot.recovery);
    }
    out.write(rules.end_top_agent_on_solo_elimination, rules.professional, rules.location_damage, rules.team_id,
              rules.fixed_gun_emplacements, rules.explosive_scenery, rules.grapple, rules.friendly_fire,
              rules.mini_vehicles, rules.weapon_set, rules.spawn_mode);
    out.write(rules.modifiers.size());
    for (const auto& modifier : rules.modifiers) {
        out.write(modifier.version, uint32_t(modifier.hash), uint32_t(modifier.hash >> 32), modifier.id.size());
        for (size_t i = 0; i < 40; i += 4) {
            uint32_t word = 0;
            for (size_t j = 0; j < 4 && i + j < modifier.id.size(); ++j) word |= uint32_t(modifier.id[i + j]) << (j * 8);
            out.write(word);
        }
    }
    for (const auto weapon : rules.custom_weapons) out.write(weapon);
    const auto& map = setup.map_plugin;
    if (map.name.size() >= kMapNameWords * sizeof(uint32_t)) throw std::runtime_error("The Arena map's name is too long.");
    out.write(map.version, uint32_t(map.hash), uint32_t(map.hash >> 32));
    std::array<uint32_t, kMapNameWords> name{};
    std::memcpy(name.data(), map.name.data(), map.name.size());
    for (const uint32_t word : name) out.write(word);
    return out.packet;
}

Setup decode_setup(const SetupPacket& packet) {
    using namespace solo_arena;
    require_header(packet, kSetup);
    SetupReader in{packet};
    Setup setup;
    setup.level = in.word();
    setup.test_duel = in.flag();
    setup.input_delay_ticks = in.bounded(kMaxInputDelayTicks);
    auto& rules = setup.rules;
    rules.scenario = in.word();
    rules.seed = in.word();
    rules.score_limit = in.number();
    rules.duration_minutes = in.number();
    rules.lives = in.number();
    for (auto& player : rules.roster) {
        player = {in.flag(), Team(in.bounded(unsigned(Team::None))), in.word(), in.word(), in.number()};
    }
    for (auto& options : rules.human_controls) {
        const bool present = in.flag();
        const HumanControlOptions control{in.flag(), in.flag(), in.flag(), in.flag(), in.flag(), in.flag(), in.flag()};
        if (present) options = control;
    }
    for (auto& bot : rules.bots) {
        bot = {in.number(), BotPersonality(in.bounded(unsigned(BotPersonality::Count) - 1)),
               in.number(), in.number(), in.number(), in.number()};
    }
    rules.end_top_agent_on_solo_elimination = in.flag();
    rules.professional = in.flag();
    rules.location_damage = in.flag();
    rules.team_id = in.flag();
    rules.fixed_gun_emplacements = in.flag();
    rules.explosive_scenery = in.flag();
    rules.grapple = in.flag();
    rules.friendly_fire = in.flag();
    rules.mini_vehicles = MiniVehicles(in.bounded(kMiniVehicleModeCount - 1));
    rules.weapon_set = in.number();
    rules.spawn_mode = SpawnMode(in.bounded(kSpawnModeCount - 1));
    const auto count = in.bounded(kMaxMatchModifiers);
    for (uint32_t i = 0; i < count; ++i) {
        ModifierIdentity modifier;
        modifier.version = in.word();
        modifier.hash = in.word();
        modifier.hash |= uint64_t(in.word()) << 32;
        const size_t size = in.bounded(40);
        for (size_t j = 0; j < 40; j += 4) {
            const uint32_t word = in.word();
            for (size_t k = 0; k < 4 && j + k < size; ++k) modifier.id += char(word >> (k * 8));
        }
        rules.modifiers.push_back(std::move(modifier));
    }
    for (auto& weapon : rules.custom_weapons) weapon = int16_t(in.bounded(kWeaponSlots - 1));
    auto& map = setup.map_plugin;
    map.version = in.word();
    map.hash = in.word();
    map.hash |= uint64_t(in.word()) << 32;
    std::array<uint32_t, kMapNameWords> name;
    for (uint32_t& word : name) word = in.word();
    std::array<char, sizeof(name)> text;
    std::memcpy(text.data(), name.data(), sizeof(name));
    const auto end = std::find(text.begin(), text.end(), '\0');
    if (end == text.end() || std::any_of(text.begin(), end, [](char c) { return uint8_t(c) < 0x20 || c == 0x7f; })) {
        throw std::runtime_error("Invalid Arena map name.");
    }
    map.name.assign(text.begin(), end);
    validate_rules(rules);
    return setup;
}

Packet encode_setup_ack(bool accepted) {
    Packet packet{};
    put(packet, 0, kProtocol);
    put(packet, 1, kSetupAck);
    put(packet, 2, accepted);
    return packet;
}

bool decode_setup_ack(const Packet& packet) {
    require_header(packet, kSetupAck);
    const auto accepted = get(packet, 2);
    if (accepted > 1) throw std::runtime_error("Invalid Arena setup acknowledgement.");
    return accepted != 0;
}

Packet encode_slot(int slot) {
    if (!solo_arena::human_slot(slot)) throw std::runtime_error("Invalid Arena player slot.");
    Packet packet{};
    put(packet, 0, kProtocol);
    put(packet, 1, kPlayerSlot);
    put(packet, 2, uint32_t(slot));
    return packet;
}

int decode_slot(const Packet& packet) {
    require_header(packet, kPlayerSlot);
    const auto slot = get(packet, 2);
    if (slot >= solo_arena::kMaxHumans) throw std::runtime_error("Invalid Arena player slot.");
    return int(slot);
}

Packet encode_character(uint32_t character) {
    Packet packet{};
    put(packet, 0, kProtocol);
    put(packet, 1, kCharacter);
    put(packet, 2, character);
    return packet;
}

uint32_t decode_character(const Packet& packet) {
    require_header(packet, kCharacter);
    return get(packet, 2);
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
    if (input.mouse_aim_scale != -1.0f && !(input.mouse_aim_scale >= 0.05f && input.mouse_aim_scale <= 4.0f)) {
        throw std::runtime_error("Invalid Arena mouse aim scale.");
    }
    if (input.pressed >= (1u << nf::kPortWeaponWheel) || input.weapon < -1 || input.weapon >= kWeaponSlots) {
        throw std::runtime_error("Invalid Arena input command.");
    }
}

namespace {

constexpr size_t kInputWords = kActMenuStart + 6;
static_assert(kInputWords < 32);
using InputWords = std::array<uint32_t, kInputWords>;

InputWords pack_input(const PlayerTickInput& input) {
    InputWords words{};
    size_t word = 0;
    for (float action : input.actions) words[word++] = std::bit_cast<uint32_t>(action);
    for (float value : {input.yaw, input.pitch, input.zoom_steps}) words[word++] = std::bit_cast<uint32_t>(value);
    words[word++] = input.pressed;
    words[word++] = uint32_t(input.weapon);
    words[word] = std::bit_cast<uint32_t>(input.mouse_aim_scale);
    return words;
}

PlayerTickInput unpack_input(const InputWords& words) {
    PlayerTickInput input;
    size_t word = 0;
    for (float& action : input.actions) action = std::bit_cast<float>(words[word++]);
    input.yaw = std::bit_cast<float>(words[word++]);
    input.pitch = std::bit_cast<float>(words[word++]);
    input.zoom_steps = std::bit_cast<float>(words[word++]);
    input.pressed = words[word++];
    const uint32_t weapon = words[word++];
    if (weapon != UINT32_MAX && weapon >= kWeaponSlots) throw std::runtime_error("Invalid Arena weapon command.");
    input.weapon = weapon == UINT32_MAX ? -1 : int16_t(weapon);
    input.mouse_aim_scale = std::bit_cast<float>(words[word]);
    validate_input(input);
    return input;
}

// Route, input count, a spare byte, round, first tick, ack, clock and lead.
constexpr size_t kBatchHeader = 4 + 5 * sizeof(uint32_t);
constexpr size_t kMaxBatchInputs = 128;

}  // namespace

// Each input is a mask of the words that differ from the previous input,
// followed by those words. The first input is compared with a neutral one.
std::vector<uint8_t> encode_input_batch(int from, int to, const InputBatch& batch, size_t* encoded) {
    if (!solo_arena::human_slot(from) || !solo_arena::human_slot(to) || from == to || batch.round == 0) {
        throw std::runtime_error("Invalid Arena input batch.");
    }
    std::vector<uint8_t> packet(kBatchHeader);
    packet[0] = uint8_t(from);
    packet[1] = uint8_t(to);
    put(packet, 1, batch.round);
    put(packet, 2, batch.first_tick);
    put(packet, 3, batch.ack);
    put(packet, 4, batch.clock);
    put(packet, 5, uint32_t(int32_t(batch.lead)));
    auto previous = pack_input({});
    size_t count = 0;
    for (const auto& input : batch.inputs) {
        const auto words = pack_input(input);
        uint32_t mask = 0;
        for (size_t i = 0; i < words.size(); ++i) mask |= uint32_t(words[i] != previous[i]) << i;
        const size_t size = (1 + size_t(std::popcount(mask))) * sizeof(uint32_t);
        if (count == kMaxBatchInputs || packet.size() + size > kMaxInputBatchBytes) break;
        size_t word = packet.size() / sizeof(uint32_t);
        packet.resize(packet.size() + size);
        put(packet, word++, mask);
        for (size_t i = 0; i < words.size(); ++i) {
            if (mask & (1u << i)) put(packet, word++, words[i]);
        }
        previous = words;
        ++count;
    }
    packet[2] = uint8_t(count);
    if (encoded) *encoded = count;
    return packet;
}

std::pair<int, int> decode_batch_route(std::span<const uint8_t> packet) {
    if (packet.size() < kBatchHeader || packet.size() > kMaxInputBatchBytes || packet.size() % sizeof(uint32_t)) {
        throw std::runtime_error("Invalid Arena input batch size.");
    }
    const int from = packet[0];
    const int to = packet[1];
    if (!solo_arena::human_slot(from) || !solo_arena::human_slot(to) || from == to) {
        throw std::runtime_error("Invalid Arena message route.");
    }
    return {from, to};
}

InputBatch decode_input_batch(std::span<const uint8_t> packet) {
    (void)decode_batch_route(packet);
    InputBatch batch{get(packet, 1), get(packet, 2), get(packet, 3), get(packet, 4), int16_t(get(packet, 5))};
    const size_t count = packet[2];
    if (batch.round == 0 || count > kMaxBatchInputs) throw std::runtime_error("Invalid Arena input batch.");
    const size_t end = packet.size() / sizeof(uint32_t);
    size_t word = kBatchHeader / sizeof(uint32_t);
    auto words = pack_input({});
    batch.inputs.reserve(count);
    for (size_t n = 0; n < count; ++n) {
        if (word >= end) throw std::runtime_error("Incomplete Arena input batch.");
        const uint32_t mask = get(packet, word++);
        if ((mask >> kInputWords) || size_t(std::popcount(mask)) > end - word) {
            throw std::runtime_error("Incomplete Arena input batch.");
        }
        for (size_t i = 0; i < words.size(); ++i) {
            if (mask & (1u << i)) words[i] = get(packet, word++);
        }
        batch.inputs.push_back(unpack_input(words));
    }
    if (word != end) throw std::runtime_error("Invalid Arena input batch size.");
    return batch;
}

ProbePacket encode_probe(uint32_t id) {
    ProbePacket packet{};
    put(packet, 0, kProtocol);
    put(packet, 1, kProbe);
    put(packet, 2, id);
    return packet;
}

std::optional<uint32_t> decode_probe(std::span<const uint8_t> packet) {
    if (packet.size() != ProbePacket{}.size() || get(packet, 0) != kProtocol || get(packet, 1) != kProbe) return std::nullopt;
    return get(packet, 2);
}

Packet encode_message(const Message& message) {
    if (message.round == 0 || message.round > (UINT32_MAX >> kKindBits)) {
        throw std::runtime_error("Invalid Arena round number.");
    }
    Packet packet{};
    put(packet, 0, (message.round << kKindBits) | uint32_t(message.kind));
    put(packet, 1, message.tick);
    size_t word = 2;
    if (message.kind == MessageKind::Hash || message.kind == MessageKind::Ready || message.kind == MessageKind::Final) {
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
    put(packet, word++, uint32_t(input.weapon));
    put(packet, word, std::bit_cast<uint32_t>(input.mouse_aim_scale));
    return packet;
}

Message decode_message(const Packet& packet) {
    const uint32_t header = get(packet, 0);
    const uint32_t kind = header & kKindMask;
    if (kind == 0 || kind > uint32_t(MessageKind::Final) || (header >> kKindBits) == 0) {
        throw std::runtime_error("Invalid Arena message header.");
    }
    Message message{MessageKind(kind), header >> kKindBits, get(packet, 1), {}};
    size_t word = 2;
    if (message.kind == MessageKind::Hash || message.kind == MessageKind::Ready || message.kind == MessageKind::Final) {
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
    const uint32_t weapon = get(packet, word++);
    if (weapon != UINT32_MAX && weapon >= kWeaponSlots) throw std::runtime_error("Invalid Arena weapon command.");
    input.weapon = weapon == UINT32_MAX ? -1 : int16_t(weapon);
    input.mouse_aim_scale = std::bit_cast<float>(get(packet, word));
    validate_input(input);
    return message;
}

RoutedPacket encode_routed(const RoutedMessage& routed) {
    if (!solo_arena::human_slot(routed.from) || !solo_arena::human_slot(routed.to) || routed.from == routed.to) {
        throw std::runtime_error("Invalid Arena message route.");
    }
    RoutedPacket packet{uint8_t(routed.from), uint8_t(routed.to)};
    const Packet payload = encode_message(routed.message);
    std::copy(payload.begin(), payload.end(), packet.begin() + 2);
    return packet;
}

std::pair<int, int> decode_route(const RoutedPacket& packet) {
    const int from = packet[0];
    const int to = packet[1];
    if (!solo_arena::human_slot(from) || !solo_arena::human_slot(to) || from == to) {
        throw std::runtime_error("Invalid Arena message route.");
    }
    return {from, to};
}

RoutedMessage decode_routed(const RoutedPacket& packet) {
    const auto [from, to] = decode_route(packet);
    Packet payload;
    std::copy(packet.begin() + 2, packet.end(), payload.begin());
    return {from, to, decode_message(payload)};
}

// A lobby message has the kind bits of a match message at zero, which no match message uses.
bool is_lobby_packet(const RoutedPacket& packet) {
    return (get(std::span(packet).subspan(2), 0) & kKindMask) == 0;
}

RoutedPacket encode_lobby(int from, int to, const LobbyMessage& message) {
    if (!solo_arena::human_slot(from) || !solo_arena::human_slot(to) || from == to) {
        throw std::runtime_error("Invalid Arena message route.");
    }
    if (message.match == 0 || message.match > (UINT32_MAX >> kKindBits)) throw std::runtime_error("Invalid Arena match number.");
    RoutedPacket packet{uint8_t(from), uint8_t(to)};
    const auto payload = std::span(packet).subspan(2);
    put(payload, 0, message.match << kKindBits);
    put(payload, 1, uint32_t(message.kind));
    put(payload, 2, message.a);
    put(payload, 3, message.b);
    for (size_t i = 0; i < message.data.size(); ++i) put(payload, 4 + i, message.data[i]);
    return packet;
}

LobbyMessage decode_lobby(const RoutedPacket& packet) {
    const auto payload = std::span(packet).subspan(2);
    const uint32_t kind = get(payload, 1);
    LobbyMessage message{LobbyKind(kind), get(payload, 0) >> kKindBits, get(payload, 2), get(payload, 3)};
    if (!is_lobby_packet(packet) || message.match == 0 || kind == 0 || kind > uint32_t(LobbyKind::Start)) {
        throw std::runtime_error("Invalid Arena lobby message.");
    }
    for (size_t i = 0; i < message.data.size(); ++i) message.data[i] = get(payload, 4 + i);
    return message;
}

std::array<uint32_t, kLobbyWords> setup_part(const SetupPacket& packet, size_t index) {
    std::array<uint32_t, kLobbyWords> data{};
    const size_t first = index * kLobbyWords;
    for (size_t i = 0; i < data.size() && (first + i) * sizeof(uint32_t) < packet.size(); ++i) data[i] = get(packet, first + i);
    return data;
}

void store_setup_part(SetupPacket& packet, size_t index, const std::array<uint32_t, kLobbyWords>& data) {
    const size_t first = index * kLobbyWords;
    for (size_t i = 0; i < data.size() && (first + i) * sizeof(uint32_t) < packet.size(); ++i) put(packet, first + i, data[i]);
}

}  // namespace nf::arena_net
