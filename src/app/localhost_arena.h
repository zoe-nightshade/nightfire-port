#pragma once

#include <cstdint>
#include <memory>

#include "engine/input.h"
#include "engine/solo_arena.h"

namespace nf::solo_arena {

constexpr uint32_t kLocalhostSkyrail = 0x07000024;
constexpr int kLocalhostGuest = 2;

struct LocalhostSetup {
    uint32_t level = kLocalhostSkyrail;
    uint32_t seed = 0;
    int score_limit = kScoreLimit;
    bool test_duel = false;

    Rules rules() const;
};

// A two-player Arena session. Startup has a bounded handshake. During play the
// socket is polled on the app thread and never blocks the window or simulation.
class LocalhostArena {
public:
    LocalhostArena(bool host, uint16_t port, LocalhostSetup setup, unsigned delay_ms);
    ~LocalhostArena();
    LocalhostArena(const LocalhostArena&) = delete;
    LocalhostArena& operator=(const LocalhostArena&) = delete;

    const LocalhostSetup& setup() const;
    int local_slot() const;
    void start(uint32_t first_tick);
    void poll(bool round_finished);
    void request_rematch();
    bool rematch_pending() const;
    bool rematch_ready() const;
    bool can_submit() const;
    uint32_t next_local_tick() const;
    void submit(const PlayerTickInput& input);
    bool ready(uint32_t tick) const;
    void take(uint32_t tick, TickInputs& inputs);

private:
    struct State;
    std::unique_ptr<State> state_;
};

}  // namespace nf::solo_arena
