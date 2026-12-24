#pragma once

#include <algorithm>
#include <cmath>
#include <span>
#include <vector>

#include "net/arena_protocol.h"

namespace nf::arena_net {

// Round trips measured to one guest in the lobby. The spread is the distance
// from the median to the 90th percentile, so a short burst of late packets
// (a Wi-Fi scan, for example) does not decide the buffer for the whole match.
struct LinkQuality {
    size_t sent = 0;
    size_t received = 0;
    double median_ms = 0.0;
    double spread_ms = 0.0;
};

inline LinkQuality summarize_link(size_t sent, std::vector<double> rtt_ms) {
    LinkQuality link{.sent = sent, .received = rtt_ms.size()};
    if (rtt_ms.empty()) return link;
    std::ranges::sort(rtt_ms);
    const auto percentile = [&](size_t percent) { return rtt_ms[(rtt_ms.size() - 1) * percent / 100]; };
    link.median_ms = percentile(50);
    link.spread_ms = percentile(90) - link.median_ms;
    return link;
}

// A peer that runs ahead of another slows its 60 Hz timeline by this fraction
// until they line up.
inline constexpr double kClockSlipRate = 0.25;

inline constexpr uint32_t kMinAutoInputDelayTicks = 3;

// Input has to cross one way before its tick is due. The spread of the round
// trip is charged to that single direction. Guest-to-guest input crosses two
// links through the host, whose spreads are independent. Without measurements
// the previous fixed delay is kept.
inline uint32_t choose_input_delay(std::span<const LinkQuality> guests) {
    constexpr double kTickMs = 1000.0 / 60.0;
    // Sampling, sending and polling happen at frame boundaries on both ends.
    constexpr double kFrameMs = 1.5 * kTickMs;
    double worst = 0.0;
    for (size_t i = 0; i < guests.size(); ++i) {
        const auto& a = guests[i];
        if (!a.received) continue;
        worst = std::max(worst, a.median_ms / 2 + a.spread_ms + kFrameMs);
        for (size_t j = i + 1; j < guests.size(); ++j) {
            const auto& b = guests[j];
            if (!b.received) continue;
            // The host relays on its own frame, which adds one more wait.
            worst = std::max(worst, (a.median_ms + b.median_ms) / 2 + std::hypot(a.spread_ms, b.spread_ms) + kFrameMs + kTickMs);
        }
    }
    const double ticks = std::ceil(std::min(worst / kTickMs, double(kMaxInputDelayTicks)));
    return std::clamp(uint32_t(ticks), kMinAutoInputDelayTicks, kMaxInputDelayTicks);
}

}  // namespace nf::arena_net
