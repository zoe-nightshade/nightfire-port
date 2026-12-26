#pragma once

#include "engine/solo_arena.h"
#include "ui/modern_input.h"

namespace nf::ui {

class ArenaResults {
public:
    enum class Action { None, Replay, MatchOptions, MainMenu, Lobby };
    // PeerInLobby: another player went back to the lobby, so there is no rematch.
    enum class Mode { Solo, Connected, Verifying, WaitingForPeer, PeerInLobby };

    void follow(const solo_arena::Round* round, Mode mode = Mode::Solo);
    Action frame(float dt, const UiInput& input, const Canvas& canvas, const Tokens& tokens);
    void draw(DrawList& list, const Frame& frame) const;
    bool active() const { return round_ != nullptr && !dismissed_; }
    int focus() const { return focus_; }

private:
    Rect button(const Canvas& canvas, int index) const;
    int button_count() const;
    Action action_at(int index) const;

    const solo_arena::Round* round_ = nullptr;
    NavState nav_;
    int focus_ = 0;
    bool dismissed_ = false;
    Mode mode_ = Mode::Solo;
};

void draw_arena_status(DrawList& list, const Canvas& canvas, const Tokens& tokens, const solo_arena::Round& round);

}  // namespace nf::ui
