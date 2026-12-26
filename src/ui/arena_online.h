#pragma once

#include "ui/modern_input.h"

namespace nf::ui {

class ArenaOnline {
public:
    // Lobby: connected players between two matches.
    enum class Page { Closed, Entry, Join, Hosting, Joining, Error, Lobby };
    enum class Action { None, Back, Local, Host, Join, Paste, Connect, Copy, CopySameComputer, CopyReturn, PasteReturn, Start, Cancel, Character,
                        NextMatch, ChangeCharacter, Disconnect, Propose, GiveUp };

    void show(Page page);
    bool active() const { return page_ != Page::Closed; }
    Page page() const { return page_; }
    Action frame(float dt, const UiInput& input, const Canvas& canvas, const Tokens& tokens);
    void draw(DrawList& list, const Frame& frame) const;

    void set_code(std::string code);
    void update(std::string status, std::string invitation, std::string same_computer_invitation,
                std::wstring details, bool ready);
    // Guest: the code to send back to the host. Host: whether it can take one.
    void set_return(std::string code, bool accepts);
    // `can_set_up`: nobody is setting up the next match. `starting`: only leaving is possible.
    void update_lobby(std::string status, std::wstring details, bool can_set_up, bool starting);
    const std::string& status() const { return status_; }
    const std::string& code() const { return code_; }
    const std::string& return_code() const { return return_code_; }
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
    bool accepts_return_ = false;
    bool returning_ = false;
    bool can_set_up_ = false;
    bool starting_ = false;
    std::string code_, status_, invitation_, same_computer_invitation_, return_code_;
    std::wstring details_;
};

}  // namespace nf::ui
