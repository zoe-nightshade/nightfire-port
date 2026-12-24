#pragma once

#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

#include "engine/arena_hash.h"

namespace nf::solo_arena {

// Keeps the players' values after each recent tick. A mismatch is only known
// about a round trip later, when the live state has already moved on.
class ArenaStateHistory {
public:
    static constexpr uint32_t kCapacity = 128;
    static constexpr size_t kMaxLine = 512;  // PIPE_BUF on macOS.

    void clear() { count_ = 0; }

    // Records consecutive ticks. The caller fills the returned state.
    ParticipantState& record(uint32_t tick) {
        if (count_ != 0 && tick != last_ + 1) clear();
        last_ = tick;
        if (count_ < kCapacity) ++count_;
        return states_[tick % kCapacity];
    }

    const ParticipantState* at(uint32_t tick) const {
        return last_ - tick < count_ ? &states_[tick % kCapacity] : nullptr;
    }

    // Lists the ticks after `verified`, or all of them when nothing was verified. Zero values are
    // left out. Nine digits identify every float exactly. A player's values continue on more lines
    // with the same prefix: the app log only keeps a line whole if it fits an atomic pipe write.
    std::vector<std::string> lines(uint32_t round, std::optional<uint32_t> verified,
                                   std::optional<uint32_t> through = {}) const {
        std::vector<std::string> out;
        for (uint32_t age = count_; age-- != 0;) {
            const uint32_t tick = last_ - age;
            if (verified && int32_t(tick - *verified) <= 0) continue;
            if (through && int32_t(tick - *through) > 0) break;
            const auto& players = states_[tick % kCapacity];
            for (size_t slot = 0; slot < players.size(); ++slot) {
                if (players[slot].empty()) continue;
                const std::string prefix = piece("arena_desync_state round=%u tick=%u slot=%u", round, tick, unsigned(slot));
                std::string line = prefix;
                for (const auto& field : players[slot]) {
                    if (field.bits == 0) continue;
                    std::string value = std::string(" ") + field.name;
                    if (field.index >= 0) value += piece("[%d]", field.index);
                    if (field.real) value += piece("=%.9g", double(std::bit_cast<float>(field.bits)));
                    else value += piece("=%d", int32_t(field.bits));
                    if (line.size() + value.size() >= kMaxLine) {
                        out.push_back(line + '\n');
                        line = prefix;
                    }
                    line += value;
                }
                out.push_back(line + '\n');
            }
        }
        return out;
    }

private:
    template <class... T> static std::string piece(const char* format, T... values) {
        char text[96];
        std::snprintf(text, sizeof(text), format, values...);
        return text;
    }

    std::array<ParticipantState, kCapacity> states_;
    uint32_t last_ = 0;
    uint32_t count_ = 0;
};

}  // namespace nf::solo_arena
