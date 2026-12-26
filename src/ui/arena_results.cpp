#include "ui/arena_results.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cwchar>

#include "engine/arena_assault.h"
#include "engine/pc_text.h"

namespace nf::ui {
namespace {

// Online players are numbered in the order they joined, as in the lobby.
int join_number(int slot) {
    const auto& slots = solo_arena::kNetworkHumanSlots;
    return int(std::ranges::find(slots, slot) - slots.begin()) + 1;
}

PcText label(ArenaResults::Action action) {
    switch (action) {
        case ArenaResults::Action::Replay: return PcText::ArenaReplay;
        case ArenaResults::Action::MatchOptions: return PcText::ArenaOptions;
        case ArenaResults::Action::Lobby: return PcText::ArenaLobby;
        default: return PcText::ArenaMainMenu;
    }
}

std::wstring text(PcText label) { return widen(PcText_Utf8(label)); }

std::wstring outcome(const solo_arena::RoundResult& result) {
    using namespace solo_arena;
    if (result.draw()) return text(PcText::ArenaDraw);
    if (result.winner == local_human()) return text(PcText::ArenaYouWin);
    const char* name = result.team == Team::None ? agent_name(result.winner) : team_name(result.team);
    std::array<char, 160> message{};
    std::snprintf(message.data(), message.size(), PcText_Get(PcText::ArenaAgentWins), name);
    return widen(message.data());
}

PcText reason_text(solo_arena::FinishReason reason) {
    using enum solo_arena::FinishReason;
    if (reason == TimeLimit) return PcText::ArenaTimeExpired;
    if (reason == LastStanding) return PcText::ArenaLastStanding;
    if (reason == OutOfLives) return PcText::ArenaOutOfLives;
    return PcText::ArenaScoreReached;
}

Rect panel(const Canvas& canvas) {
    const float center = (canvas.left + canvas.right) * 0.5f;
    const float half = std::min(530.0f, (canvas.right - canvas.left) * 0.45f);
    return {center - half, 150.0f, center + half, 910.0f};
}

}  // namespace

void ArenaResults::follow(const solo_arena::Round* round, Mode mode) {
    if (round_ == round && mode_ == mode) return;
    round_ = round;
    mode_ = mode;
    dismissed_ = false;
    focus_ = 0;
    nav_.reset();
}

int ArenaResults::button_count() const {
    return mode_ == Mode::Solo || mode_ == Mode::Connected ? 3 : 2;
}

ArenaResults::Action ArenaResults::action_at(int index) const {
    if (index == button_count() - 1) return Action::MainMenu;
    if (mode_ == Mode::Solo) return index == 0 ? Action::Replay : Action::MatchOptions;
    return mode_ == Mode::Connected && index == 0 ? Action::Replay : Action::Lobby;
}

Rect ArenaResults::button(const Canvas& canvas, int index) const {
    const Rect box = panel(canvas);
    const float gap = 12.0f;
    const float width = (box.w() - float(button_count() + 1) * gap) / float(button_count());
    const float x = box.x0 + gap + index * (width + gap);
    return {x, 818.0f, x + width, 881.0f};
}

ArenaResults::Action ArenaResults::frame(float dt, const UiInput& input, const Canvas& canvas, const Tokens& tokens) {
    if (!active()) return Action::None;
    nav_.read(input, canvas, dt, tokens, true);
    if (nav_.fire(Nav::Back) || nav_.back) {
        dismissed_ = true;
        return mode_ == Mode::Solo ? Action::MatchOptions : Action::Lobby;
    }
    if (nav_.fire(Nav::Left)) focus_ = std::max(0, focus_ - 1);
    if (nav_.fire(Nav::Right)) focus_ = std::min(button_count() - 1, focus_ + 1);
    if (nav_.inside && (nav_.moved || nav_.pressed)) {
        for (int i = 0; i < button_count(); ++i) {
            if (!button(canvas, i).contains(nav_.mx, nav_.my)) continue;
            focus_ = i;
            if (nav_.pressed) {
                dismissed_ = true;
                return action_at(focus_);
            }
            break;
        }
    }
    if (!nav_.fire(Nav::Select)) return Action::None;
    dismissed_ = true;
    return action_at(focus_);
}

void ArenaResults::draw(DrawList& list, const Frame& frame) const {
    using namespace solo_arena;
    if (!active()) return;
    const Round& round = *round_;
    const auto& tk = frame.tk;
    const Rect box = panel(frame.cv);
    const float left = box.x0 + 34.0f;
    const float right = box.x1 - 34.0f;
    const float width = right - left;
    draw_background(list, frame, 0.75f);
    list.fill(box, tk.color.ground.with_alpha(0.93f), 8.0f);
    list.stroke(box, tk.color.hairline_2, 1.0f, 8.0f);
    list.text({left, 173.0f, right, 215.0f}, text(PcText::ArenaMatchResults), tk.type.header, tk.color.accent);
    const std::wstring title = outcome(round.result());
    list.text({left, 222.0f, right, 304.0f}, title, fit_style(frame, title, tk.type.page_title, width, 30.0f), tk.color.text);
    const auto status = mode_ == Mode::Verifying ? PcText::ArenaVerifyingResult : reason_text(round.result().reason);
    list.text({left, 307.0f, right, 351.0f}, text(status), tk.type.body, tk.color.text_2);
    if (round.team_game()) {
        const auto label = [&](Team team) {
            return widen(team_name(team)) + L"  " + std::to_wstring(round.team_scores[int(team)]);
        };
        list.text({left, 359.0f, left + width * 0.5f, 405.0f}, label(Team::MI6), tk.type.label, tk.color.text);
        list.text({left + width * 0.5f, 359.0f, right, 405.0f}, label(Team::Phoenix), tk.type.label, tk.color.text,
                  Align::Right);
    }

    const bool objective = round.capture_the_flag() || round.hill_game() || round.uplink_game() ||
                           round.espionage_game() || round.top_agent() ||
                           round.goldeneye_game() || round.assassination_game();
    const PcText points = round.top_agent() ? PcText::ArenaLivesLeft :
                          round.capture_the_flag() ? PcText::ArenaCaptures :
                          round.espionage_game() ? PcText::ArenaDeliveries :
                          round.goldeneye_game() ? PcText::ArenaStrikes : PcText::ArenaScore;
    const float kills_x = left + width * 0.56f;
    const float deaths_x = left + width * 0.70f;
    const float points_x = left + width * 0.84f;
    const auto cell = [&](float x0, float x1, float y, const std::wstring& value, const TextStyle& style, Color color,
                          Align align, float height = 54.0f) {
        list.text({x0, y, x1, y + height}, value, fit_style(frame, value, style, x1 - x0 - 8.0f, 17.0f), color, align);
    };
    cell(left, kills_x, 416.0f, text(PcText::ArenaPlayer), tk.type.header, tk.color.text_2, Align::Left);
    cell(kills_x, deaths_x, 416.0f, text(PcText::ArenaKills), tk.type.header, tk.color.text_2, Align::Centre);
    cell(deaths_x, points_x, 416.0f, text(PcText::ArenaDeaths), tk.type.header, tk.color.text_2, Align::Centre);
    if (objective) cell(points_x, right, 416.0f, text(points), tk.type.header, tk.color.text_2, Align::Centre);

    std::array<int, kAgentCount> order{};
    int count = 0;
    for (int slot = 0; slot < kAgentCount; ++slot) {
        if (round.participates(slot)) order[count++] = slot;
    }
    std::sort(order.begin(), order.begin() + count, [&](int a, int b) {
        const int first = round.standing_score(a);
        const int second = round.standing_score(b);
        return first != second ? first > second : a < b;
    });
    const float row_height = count > 5 ? 40.0f : 58.0f;
    for (int i = 0; i < count; ++i) {
        const int slot = order[i];
        const float y = 477.0f + i * row_height;
        const auto color = slot == local_human() ? tk.color.accent_hi : tk.color.text;
        const bool bot = round.kind(slot) == ParticipantKind::Bot;
        const std::wstring controller = slot == local_human() ? text(PcText::ArenaYou) :
                                        bot ? L"Bot " + std::to_wstring(bot_index(slot) + 1) :
                                              text(PcText::ArenaPlayer) + L" " + std::to_wstring(join_number(slot));
        std::wstring name = widen(agent_name(slot)) + L" (" + controller + L")";
        if (round.team_game()) name += L" · " + widen(team_name(round.teams[slot]));
        draw_hairline(list, frame, left, right, y, 0.7f);
        cell(left, kills_x, y, name, tk.type.label, color, Align::Left, row_height);
        cell(kills_x, deaths_x, y, std::to_wstring(round.score[slot]), tk.type.label, color, Align::Centre, row_height);
        cell(deaths_x, points_x, y, std::to_wstring(round.deaths[slot]), tk.type.label, color, Align::Centre, row_height);
        if (objective) cell(points_x, right, y, std::to_wstring(round.standing_score(slot)), tk.type.label, color,
                            Align::Centre, row_height);
    }
    if (mode_ == Mode::WaitingForPeer || mode_ == Mode::PeerInLobby) {
        const auto note = mode_ == Mode::PeerInLobby ? PcText::ArenaPeerInLobby : PcText::ArenaWaitingForRematch;
        list.text({left, 747.0f, right, 798.0f}, text(note), tk.type.body,
                  tk.color.text_2, Align::Centre);
    }
    for (int i = 0; i < button_count(); ++i) {
        const Rect row = button(frame.cv, i);
        const bool focused = i == focus_;
        list.fill(row, tk.color.accent.with_alpha(focused ? 0.25f : 0.07f), 4.0f);
        list.stroke(row, focused ? tk.color.accent : tk.color.hairline_2, 1.0f, 4.0f);
        const std::wstring name = text(label(action_at(i)));
        list.text(row, name, fit_style(frame, name, tk.type.label, row.w() - 14.0f, 17.0f),
                  focused ? tk.color.accent_hi : tk.color.text, Align::Centre);
    }
}

void draw_arena_status(DrawList& list, const Canvas& canvas, const Tokens& tk, const solo_arena::Round& round) {
    std::wstring label;
    if (round.duration_minutes != 0) {
        const int seconds = round.seconds_left();
        wchar_t time[32];
        std::swprintf(time, std::size(time), L"%d:%02d", seconds / 60, seconds % 60);
        label = time;
    }
    if (round.top_agent()) {
        if (!label.empty()) label += L"  ·  ";
        label += round.eliminated(solo_arena::local_human()) ? text(PcText::ArenaEliminated) :
                  text(PcText::ArenaLivesLeft) + L"  " + std::to_wstring(round.lives_left(solo_arena::local_human()));
    }
    if (round.assault_game()) {
        if (!label.empty()) label += L"  ·  ";
        char health[80];
        std::snprintf(health, sizeof(health), PcText_Get(PcText::ArenaTargetHealth), solo_arena::assault::target_percent());
        label += widen(health);
    }
    if (round.assassination_game() && (round.assassin == solo_arena::local_human() || round.target == solo_arena::local_human())) {
        if (!label.empty()) label += L"  ·  ";
        char name[120];
        const bool assassin = round.assassin == solo_arena::local_human();
        std::snprintf(name, sizeof(name), PcText_Get(assassin ? PcText::ArenaAssassinRole : PcText::ArenaTargetRole),
                      solo_arena::agent_name(assassin ? round.target : round.assassin));
        label += widen(name);
    }
    if (label.empty()) return;
    const float center = (canvas.left + canvas.right) * 0.5f;
    const float top = canvas.top + 26.0f;
    const Rect box{center - 183.0f, top, center + 183.0f, top + 48.0f};
    list.fill(box, tk.color.ground.with_alpha(0.85f), 5.0f);
    list.text(box, label, tk.type.prompt, tk.color.text, Align::Centre);
}

}  // namespace nf::ui
