#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>

#include "app/arena_pacing.h"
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
    std::array<uint32_t, ArenaSession::kMaxInputLeadTicks + 1> input_lead_counts{};
    uint32_t input_samples = 0;
    Duration input_latency_total{};
    Duration input_latency_max{};
    Duration schedule_lag_total{};
    Duration schedule_lag_max{};
    Duration behind_schedule{};
    Duration longest_catchup{};
    Duration tick_processing_total{};
    Duration tick_processing_max{};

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

    void record_capture(uint32_t tick, Time captured_at) {
        captures_[tick % captures_.size()] = Capture{tick, captured_at};
    }

    void record_consumption(uint32_t tick, Time consumed_at) {
        auto& capture = captures_[tick % captures_.size()];
        if (!capture || capture->tick != tick) return;
        const auto latency = consumed_at - capture->at;
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(latency).count();
        const auto bin = ms < kFineLatencyBins ? ms : kFineLatencyBins + (ms - kFineLatencyBins) / kWideBinMs;
        ++latency_counts_[std::min<size_t>(bin, latency_counts_.size() - 1)];
        ++input_samples;
        input_latency_total += latency;
        input_latency_max = std::max(input_latency_max, latency);
        capture.reset();
    }

    uint32_t latency_percentile_ms(unsigned percentile) const {
        const uint64_t rank = (uint64_t(input_samples) * percentile + 99) / 100;
        uint64_t count = 0;
        for (uint32_t i = 0; i < latency_counts_.size(); ++i) {
            count += latency_counts_[i];
            if (count >= rank) return i < kFineLatencyBins ? i : kFineLatencyBins + (i - kFineLatencyBins) * kWideBinMs;
        }
        return 0;
    }

    void record_tick(uint32_t input_lead, Time due_at, Time started_at, Time finished_at) {
        ++ticks;
        input_lead_total += input_lead;
        ++input_lead_counts[input_lead];
        const auto lag = std::max(Duration::zero(), started_at - due_at);
        schedule_lag_total += lag;
        schedule_lag_max = std::max(schedule_lag_max, lag);
        const auto processing = finished_at - started_at;
        tick_processing_total += processing;
        tick_processing_max = std::max(tick_processing_max, processing);
        record_behind(due_at, finished_at);
    }

    void record_behind(Time due_at, Time now) {
        // Ignore sub-tick scheduling jitter. Merge overlapping overdue intervals.
        const auto overdue_at = due_at + std::chrono::ceil<Duration>(solo_arena::ArenaPacing::TickDuration{1});
        if (now <= overdue_at) return;
        if (!behind_until_ || overdue_at > *behind_until_) {
            behind_since_ = overdue_at;
            behind_until_ = overdue_at;
        }
        behind_schedule += now - *behind_until_;
        behind_until_ = now;
        longest_catchup = std::max(longest_catchup, now - behind_since_);
    }

    void record_render(double seconds) { longest_render_seconds = std::max(longest_render_seconds, seconds); }

private:
    struct Capture {
        uint32_t tick;
        Time at;
    };
    static constexpr uint32_t kFineLatencyBins = 1000;
    static constexpr uint32_t kWideBinMs = 100;
    // One millisecond bins below one second, then wider bins up to sixteen seconds.
    std::array<uint32_t, kFineLatencyBins + 151> latency_counts_{};
    std::array<std::optional<Capture>, ArenaSession::kMaxInputLeadTicks> captures_{};
    Time behind_since_{};
    std::optional<Time> behind_until_;
    std::optional<Time> stall_started_;
    Time last_observation_{};
    InputWait previous_wait_;
};

}  // namespace nf::arena_net
