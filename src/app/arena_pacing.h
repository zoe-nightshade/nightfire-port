#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>

namespace nf::solo_arena {

// Input assignment and simulation share a 60 Hz timeline, but each keeps its own
// next tick. A missed deadline never advances either cursor.
class ArenaPacing {
public:
    using Time = std::chrono::steady_clock::time_point;
    using TickDuration = std::chrono::duration<int64_t, std::ratio<1, 60>>;
    static constexpr uint32_t kMaxBatch = 4;

    ArenaPacing(Time start, uint32_t first_tick) : start_(start), first_tick_(first_tick) {}

    uint32_t budget(Time now, uint32_t next_tick) const {
        if (now < start_) return 0;
        const auto due = std::chrono::duration_cast<TickDuration>(now - start_).count() + 1;
        const auto remaining = due - uint32_t(next_tick - first_tick_);
        return uint32_t(std::clamp<int64_t>(remaining, 0, kMaxBatch));
    }

    Time start() const { return start_; }
    uint32_t first_tick() const { return first_tick_; }

private:
    Time start_;
    uint32_t first_tick_;
};

}  // namespace nf::solo_arena
