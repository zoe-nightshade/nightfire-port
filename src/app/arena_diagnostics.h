#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>

#include "net/arena_session.h"

namespace nf::arena_net {

struct ArenaRoundDiagnostics {
    using Duration = std::chrono::steady_clock::duration;
    using Time = ArenaSession::Time;

    std::array<Duration, solo_arena::kMaxHumans> missing_input{};
    std::array<Duration, solo_arena::kMaxHumans> pending_send{};
    Duration missing_local{};
    Duration total_stall{};
    Duration longest_stall{};
    uint32_t stalls = 0;
    uint32_t ticks = 0;
    uint64_t input_lead_total = 0;
    double longest_render_seconds = 0.0;

    void observe_wait(Time now, InputWait wait) {
        if (stall_started_) {
            const auto elapsed = now - last_observation_;
            total_stall += elapsed;
            if (previous_wait_.missing_local) missing_local += elapsed;
            for (int slot = 0; slot < solo_arena::kMaxHumans; ++slot) {
                const unsigned bit = solo_arena::slot_bit(slot);
                if (previous_wait_.missing_peers & bit) missing_input[slot] += elapsed;
                if (previous_wait_.pending_sends & bit) pending_send[slot] += elapsed;
            }
            if (!wait.blocked()) {
                longest_stall = std::max(longest_stall, now - *stall_started_);
                stall_started_.reset();
            }
        } else if (wait.blocked()) {
            stall_started_ = now;
            ++stalls;
        }
        last_observation_ = now;
        previous_wait_ = wait;
    }

    void record_tick(uint32_t input_lead) {
        ++ticks;
        input_lead_total += input_lead;
    }

    void record_render(double seconds) { longest_render_seconds = std::max(longest_render_seconds, seconds); }

private:
    std::optional<Time> stall_started_;
    Time last_observation_{};
    InputWait previous_wait_;
};

}  // namespace nf::arena_net
