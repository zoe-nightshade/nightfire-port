#include "ui/arena_online.h"

#include <algorithm>
#include <utility>

#include "platform/keys.h"

namespace nf::ui {
namespace {

Rect panel(const Canvas& canvas) {
    const float center = (canvas.left + canvas.right) * .5f;
    const float width = std::min(560.0f, (canvas.right - canvas.left) * .45f);
    return {center - width, 156, center + width, 922};
}

Rect button_rect(const Rect& panel, int index, size_t count) {
    const float pitch = count > 4 ? 69.0f : 74.0f;
    const float y = (count > 4 ? 552.0f : 565.0f) + pitch * index;
    return {panel.x0 + 38, y, panel.x1 - 38, y + pitch - 12};
}

}  // namespace

void ArenaOnline::show(Page page) {
    page_ = page;
    focus_ = 0;
    ready_ = paste_down_ = accepts_return_ = returning_ = can_set_up_ = starting_ = false;
    return_code_.clear();
    if (page == Page::Closed || page == Page::Entry) code_.clear();
    status_.clear();
    invitation_.clear();
    same_computer_invitation_.clear();
    details_.clear();
    nav_.reset();
}

void ArenaOnline::set_code(std::string code) {
    code_ = std::move(code);
    status_ = code_.empty() ? "Copy a Nightfire invitation first." : "";
    focus_ = code_.empty() ? 0 : 1;
}

void ArenaOnline::update(std::string status, std::string invitation, std::string same_computer_invitation,
                         std::wstring details, bool ready) {
    status_ = std::move(status);
    invitation_ = std::move(invitation);
    same_computer_invitation_ = std::move(same_computer_invitation);
    details_ = std::move(details);
    ready_ = ready;
}

void ArenaOnline::set_return(std::string code, bool accepts) {
    return_code_ = std::move(code);
    accepts_return_ = accepts;
    // The button stays, disabled, once the guest connects: Cancel must not move under a press.
    returning_ |= !return_code_.empty();
}

void ArenaOnline::update_lobby(std::string status, std::wstring details, bool can_set_up, bool starting) {
    status_ = std::move(status);
    details_ = std::move(details);
    can_set_up_ = can_set_up;
    starting_ = starting;
}

std::vector<ArenaOnline::Button> ArenaOnline::buttons() const {
    switch (page_) {
        case Page::Entry:
            return {{L"Local Match", Action::Local}, {L"Host Online Game", Action::Host},
                    {L"Join Online Game", Action::Join}, {L"Back", Action::Back}};
        case Page::Join:
            return {{L"Paste Invitation", Action::Paste}, {L"Connect", Action::Connect, !code_.empty()},
                    {L"Back", Action::Back}};
        case Page::Hosting:
            return {{L"Copy Internet Invitation", Action::Copy, !invitation_.empty()},
                    {L"Copy Same-Computer Invitation", Action::CopySameComputer, !same_computer_invitation_.empty()},
                    {L"Paste Guest's Return Code (optional)", Action::PasteReturn, accepts_return_},
                    {L"Start Match", Action::Start, ready_}, {L"Cancel", Action::Cancel}};
        case Page::Joining:
            if (returning_) {
                return {{L"Copy Return Code", Action::CopyReturn, !return_code_.empty()}, {L"Cancel", Action::Cancel}};
            }
            return {{L"Cancel", Action::Cancel}};
        case Page::Lobby:
            return {{L"Host Next Match", Action::NextMatch, can_set_up_ && !starting_},
                    {L"Change Character", Action::ChangeCharacter, !starting_}, {L"Disconnect", Action::Disconnect}};
        case Page::Error:
            return {{L"Back", Action::Back}};
        case Page::Closed:
            return {};
    }
    return {};
}

ArenaOnline::Action ArenaOnline::frame(float dt, const UiInput& input, const Canvas& canvas, const Tokens& tokens) {
    if (!active()) return Action::None;
    nav_.read(input, canvas, dt, tokens, true);
    if (nav_.fire(Nav::Back) || nav_.back) {
        // Leaving the others takes a deliberate choice.
        if (page_ == Page::Lobby) {
            focus_ = int(buttons().size()) - 1;
            return Action::None;
        }
        return page_ == Page::Hosting || page_ == Page::Joining ? Action::Cancel : Action::Back;
    }
    const auto* keys = input.keys;
    const bool host_paste = page_ == Page::Hosting && accepts_return_;
    const bool paste = (page_ == Page::Join || host_paste) && keys && keys['V'] &&
                       (keys[key::Control] || keys[key::LWin] || keys[key::RWin]);
    if (paste && !std::exchange(paste_down_, paste)) return host_paste ? Action::PasteReturn : Action::Paste;
    paste_down_ = paste;
    const auto actions = buttons();
    if (nav_.fire(Nav::Up)) focus_ = std::max(0, focus_ - 1);
    if (nav_.fire(Nav::Down)) focus_ = std::min(int(actions.size()) - 1, focus_ + 1);
    const Rect box = panel(canvas);
    for (int i = 0; i < int(actions.size()); ++i) {
        if (!nav_.inside || !button_rect(box, i, actions.size()).contains(nav_.mx, nav_.my)) continue;
        if (nav_.moved || nav_.pressed) focus_ = i;
        if (nav_.pressed && actions[i].enabled) return actions[i].action;
    }
    return nav_.fire(Nav::Select) && actions[focus_].enabled ? actions[focus_].action : Action::None;
}

void ArenaOnline::draw(DrawList& list, const Frame& frame) const {
    const Rect box = panel(frame.cv);
    const auto& tk = frame.tk;
    draw_background(list, frame, .8f);
    list.fill(box, tk.color.ground.with_alpha(.98f), 9);
    list.stroke(box, tk.color.hairline_2, 1, 9);
    const float left = box.x0 + 38;
    const float right = box.x1 - 38;
    const std::wstring title = page_ == Page::Entry ? L"Multiplayer" :
                               page_ == Page::Hosting ? L"Host Online Game" : page_ == Page::Error ? L"Connection" :
                               page_ == Page::Lobby ? L"Lobby" :
                               L"Join Online Game";
    list.text({left, 185, right, 275}, title, fit_style(frame, title, tk.type.page_title, right - left, 34), tk.color.text);
    if (!details_.empty()) {
        list.text({left, 284, right, 328}, details_,
                  fit_style(frame, details_, tk.type.body, right - left, 20), tk.color.text_2);
    }
    const std::wstring status = widen(status_);
    auto lines = wrap_lines(frame, status, tk.type.body, right - left);
    for (size_t i = 0; i < lines.size() && i < 3; ++i) {
        const float y = 338 + 39 * float(i);
        list.text({left, y, right, y + 39}, lines[i], tk.type.body, tk.color.text);
    }
    const auto actions = buttons();
    const std::string* code = page_ == Page::Joining && !return_code_.empty() ? &return_code_ : &code_;
    if (page_ == Page::Hosting) {
        const bool show_same_computer = invitation_.empty() ||
            (!same_computer_invitation_.empty() && actions[focus_].action == Action::CopySameComputer);
        code = show_same_computer ? &same_computer_invitation_ : &invitation_;
    }
    if (!code->empty() || page_ == Page::Join) {
        const auto shown = code->empty() ? std::wstring(L"Paste a 16-character invitation") : widen(*code);
        list.fill({left, 469, right, 532}, tk.color.hairline_2.with_alpha(.30f), 4);
        const Rect field{left + 14, 469, right - 14, 532};
        list.text(field, shown, fit_style(frame, shown, tk.type.body, field.w(), 20), tk.color.accent);
    }
    for (int i = 0; i < int(actions.size()); ++i) {
        Rect row = button_rect(box, i, actions.size());
        if (i == focus_) list.fill(row, tk.color.hairline_2.with_alpha(.36f), 4);
        row.x0 += 16;
        list.text(row, std::wstring(actions[i].label), tk.type.body,
                  !actions[i].enabled ? tk.color.text_2 : i == focus_ ? tk.color.accent : tk.color.text);
    }
}

}  // namespace nf::ui
