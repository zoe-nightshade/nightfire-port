#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>

#include "net/arena_input_delay.h"

namespace nf::solo_arena {

// Input assignment and simulation share a 60 Hz timeline, but each keeps its own
// next tick. A missed deadline never advances either cursor.
class ArenaPacing {
public:
    using Time = std::chrono::steady_clock::time_point;
    using TickDuration = std::chrono::duration<int64_t, std::ratio<1, 60>>;
    static constexpr uint32_t kMaxBatch = 4;

    ArenaPacing(Time start, uint32_t first_tick, uint32_t input_delay_ticks = 0)
        : started_(start), start_(start), slipped_at_(start), first_tick_(first_tick), input_delay_ticks_(input_delay_ticks) {}

    // Gives back ticks to a peer that is behind. The timeline runs slightly slow
    // until done. Ticks keep their length in the simulation.
    void slip(double ticks) {
        pending_slip_ += std::chrono::duration_cast<Time::duration>(std::chrono::duration<double, std::ratio<1, 60>>(ticks));
    }
    void advance(Time now) {
        const auto elapsed = std::max(Time::duration::zero(), now - slipped_at_);
        slipped_at_ = now;
        const auto step = std::min(pending_slip_, std::chrono::duration_cast<Time::duration>(elapsed * arena_net::kClockSlipRate));
        pending_slip_ -= step;
        start_ += step;
    }

    uint32_t budget(Time now, uint32_t next_tick) const {
        if (now < start_) return 0;
        const auto due = std::chrono::duration_cast<TickDuration>(now - start_).count() + 1;
        const auto remaining = due - uint32_t(next_tick - first_tick_);
        return uint32_t(std::clamp<int64_t>(remaining, 0, kMaxBatch));
    }

    uint32_t input_budget(Time now, uint32_t next_input_tick) const {
        return budget(now, next_input_tick - input_delay_ticks_);
    }

    // The first input tick this clock has not reached yet.
    uint32_t scheduled_input_tick(Time now) const {
        const auto due = now < start_ ? 0 : std::chrono::duration_cast<TickDuration>(now - start_).count() + 1;
        return first_tick_ + input_delay_ticks_ + uint32_t(due);
    }

    Time deadline(uint32_t tick) const {
        return start_ + std::chrono::ceil<Time::duration>(TickDuration{uint32_t(tick - first_tick_)});
    }

    Time start() const { return started_; }
    uint32_t first_tick() const { return first_tick_; }

private:
    Time started_;
    // The start of the 60 Hz timeline, moved later by slips.
    Time start_;
    Time slipped_at_;
    Time::duration pending_slip_{};
    uint32_t first_tick_;
    uint32_t input_delay_ticks_;
};

}  // namespace nf::solo_arena
