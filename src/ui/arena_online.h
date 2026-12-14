#pragma once

#include "ui/modern_input.h"

namespace nf::ui {

class ArenaOnline {
public:
    enum class Page { Closed, Entry, Join, Hosting, Joining, Error };
    enum class Action { None, Back, Local, Host, Join, Paste, Connect, Copy, CopySameComputer, Start, Cancel, Character };

    void show(Page page);
    bool active() const { return page_ != Page::Closed; }
    Page page() const { return page_; }
    Action frame(float dt, const UiInput& input, const Canvas& canvas, const Tokens& tokens);
    void draw(DrawList& list, const Frame& frame) const;

    void set_code(std::string code);
    void update(std::string status, std::string invitation, std::string same_computer_invitation,
                std::wstring details, bool ready);
    const std::string& code() const { return code_; }
    const std::string& invitation() const { return invitation_; }
    const std::string& same_computer_invitation() const { return same_computer_invitation_; }

private:
    struct Button {
        std::wstring_view label;
        Action action;
        bool enabled = true;
    };
    std::vector<Button> buttons() const;

    Page page_ = Page::Closed;
    NavState nav_;
    int focus_ = 0;
    bool paste_down_ = false;
    bool ready_ = false;
    std::string code_, status_, invitation_, same_computer_invitation_;
    std::wstring details_;
};

}  // namespace nf::ui
