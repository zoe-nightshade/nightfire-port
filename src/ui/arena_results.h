#pragma once

#include "engine/solo_arena.h"
#include "ui/modern_input.h"

namespace nf::ui {

class ArenaResults {
public:
    enum class Action { None, Replay, MatchOptions, MainMenu, Exit };

    void follow(const solo_arena::Round* round, bool exit_only = false);
    Action frame(float dt, const UiInput& input, const Canvas& canvas, const Tokens& tokens);
    void draw(DrawList& list, const Frame& frame) const;
    bool active() const { return round_ != nullptr && !dismissed_; }
    int focus() const { return focus_; }

private:
    Rect button(const Canvas& canvas, int index) const;
    int button_count() const;
    Action selected_action() const;

    const solo_arena::Round* round_ = nullptr;
    NavState nav_;
    int focus_ = 0;
    bool dismissed_ = false;
    bool exit_only_ = false;
};

void draw_arena_status(DrawList& list, const Canvas& canvas, const Tokens& tokens, const solo_arena::Round& round);

}  // namespace nf::ui
