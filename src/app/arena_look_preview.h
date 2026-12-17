#pragma once

#include <algorithm>

#include "net/arena_session.h"

namespace nf::solo_arena {

// Projects local look input onto the presented camera. The session remains
// the owner of the recorded inputs and its simulation cursor.
class ArenaLookPreview {
public:
    void update(uint32_t next_local_tick, int deaths, bool yaw, bool pitch, bool aiming, float zoom) {
        if ((!yaw && !pitch) || yaw != yaw_ || pitch != pitch_ || deaths != deaths_) first_tick_ = next_local_tick;
        deaths_ = deaths;
        yaw_ = yaw;
        pitch_ = pitch;
        aiming_ = aiming;
        zoom_ = zoom;
    }

    bool active() const { return yaw_ || pitch_; }
    bool aiming() const { return aiming_; }
    float zoom() const { return zoom_; }

    PlayerLookDelta offset(const arena_net::ArenaSession& session, uint32_t next_play, float elevation,
                           PlayerLookDelta interpolated_remainder, PlayerLookDelta fresh) const {
        if (!active()) return {};
        constexpr float limit = 1.5707964f;
        float yaw = interpolated_remainder.yaw;
        float pitch = std::clamp(elevation + interpolated_remainder.pitch, -limit, limit);
        const auto add = [&](PlayerLookDelta look) {
            if (yaw_) yaw += look.yaw;
            if (pitch_) pitch = std::clamp(pitch + look.pitch, -limit, limit);
        };
        const uint32_t lead = session.local_input_lead();
        // The play cursor ranges at most one queue window behind the local cursor.
        // Unsigned subtraction keeps the cutoff valid across tick wraparound.
        const uint32_t excluded = first_tick_ - next_play;
        for (uint32_t n = excluded <= lead ? excluded : 0; n < lead; ++n) {
            if (const auto* input = session.pending_local_input(next_play + n)) {
                add(Input_ResolveLook(*input, aiming_, zoom_));
            }
        }
        add(fresh);
        return {yaw, pitch - elevation};
    }

private:
    uint32_t first_tick_ = 0;
    int deaths_ = -1;
    bool yaw_ = false;
    bool pitch_ = false;
    bool aiming_ = false;
    float zoom_ = 1.0f;
};

}  // namespace nf::solo_arena
