#pragma once

#include <cstdint>
#include <memory>

#include "engine/solo_arena.h"
#include "net/arena_protocol.h"

namespace nf::arena_net { class ArenaSession; }

namespace nf::solo_arena {

constexpr uint32_t kLocalhostSkyrail = 0x07000024;
constexpr int kLocalhostGuest = 2;

// Sets up the two-player localhost app and owns its transport and session.
class LocalhostArena {
public:
    LocalhostArena(bool host, uint16_t port, const nf::arena_net::Setup& setup, unsigned delay_ms);
    ~LocalhostArena();
    LocalhostArena(const LocalhostArena&) = delete;
    LocalhostArena& operator=(const LocalhostArena&) = delete;

    const nf::arena_net::Setup& setup() const;
    Rules rules() const;
    nf::arena_net::ArenaSession& session();

private:
    struct State;
    std::unique_ptr<State> state_;
};

}  // namespace nf::solo_arena
