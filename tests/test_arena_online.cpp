#include "test_framework.h"

#include <algorithm>
#include <stdexcept>

#include "net/arena_connect_status.h"
#include "net/arena_invite.h"
#include "net/arena_stun.h"
#include "ui/arena_online.h"
#include "ui/modern_kit.h"
#include "platform/keys.h"

using namespace nf::arena_net;

TEST(arena_invitation_matches_network_bit_order_and_crc6_vectors) {
    struct Vector {
        Invitation invitation;
        std::string_view code;
    };
    const Vector vectors[]{
        {{{0x01020304, 65535}, {0x00, 0x11, 0x22}}, "0108-1G9Z-ZZ00-8J42"},
        {{{0xdfffffff, 1}, {0xff, 0xff, 0xff}}, "6ZZZ-ZZY0-01ZZ-ZZY3"},
        {{{nf::TcpEndpoint::kLoopback, 0x1234}, {0x89, 0xab, 0xcd}}, "3Z00-0024-HMH6-NWTY"},
    };
    for (const auto& vector : vectors) {
        const auto code = encode_invitation(vector.invitation);
        CHECK(code.size() == 19);
        CHECK(code == vector.code);
        CHECK(decode_invitation(code) == vector.invitation);
    }
    CHECK(decode_invitation(" \tOlO8\rIg9z-zzOO\v8j42\f\n") == vectors[0].invitation);
    CHECK(decode_invitation("01081G9ZZZ008J42") == vectors[0].invitation);
}

TEST(arena_invitation_rejects_typing_errors_and_invalid_ipv4_endpoints) {
    const auto rejects = [](std::string_view text, std::string_view reason = {}) {
        try {
            (void)decode_invitation(text);
            return false;
        } catch (const std::runtime_error& error) {
            return std::string_view(error.what()).find(reason) != std::string_view::npos;
        }
    };
    const std::string code = "3Z00-0024-HMH6-NWTY";
    CHECK(rejects(std::string_view(code).substr(1)));
    CHECK(rejects(code + "0"));
    auto mistyped = code;
    mistyped[6] = 'U';
    CHECK(rejects(mistyped, "invalid characters"));
    mistyped[6] = 'Z';
    CHECK(rejects(mistyped, "checksum"));
    CHECK(rejects("BZ00-0024-HMH6-NWV0", "version"));
    CHECK(rejects("0000-0004-HMH6-NWTF", "IPv4 endpoint"));
    CHECK(rejects("3Z00-0020-00H6-NWTE", "IPv4 endpoint"));
    CHECK(rejects("7000-0024-HMH6-NWVB", "IPv4 endpoint"));
    CHECK(rejects(std::string(10000, '-')));
    CHECK(!public_ipv4(0x64400001));
    CHECK(!public_ipv4(0xc0a80102));
    CHECK(public_ipv4(0x01020304));
}

TEST(arena_stun_checks_response_size_transaction_and_xor_endpoint) {
    const StunTransaction transaction{1, 8, 2, 0, 7, 13, 2, 16, 1, 15, 0, 25};
    const auto request = stun_binding_request(transaction);
    CHECK(request[1] == 1 && request[4] == 0x21);
    CHECK(stun_datagram(request));
    CHECK(!stun_binding_endpoint(request, transaction));

    std::array<uint8_t, 32> response{};
    std::copy(request.begin(), request.end(), response.begin());
    response[0] = 1;
    response[3] = 12;
    response[21] = 0x20;
    response[23] = 8;
    response[25] = 1;
    response[26] = 0x0d ^ 0x21;
    response[27] = 0x96 ^ 0x12;
    response[28] = 1 ^ 0x21;
    response[29] = 2 ^ 0x12;
    response[30] = 3 ^ 0xa4;
    response[31] = 4 ^ 0x42;
    CHECK((stun_binding_endpoint(response, transaction) == nf::TcpEndpoint{0x01020304, 3478}));
    CHECK(!stun_binding_endpoint(std::span(response).first(29), transaction));
    response[10] ^= 1;
    CHECK(!stun_binding_endpoint(response, transaction));
    response[10] ^= 1;
    response[23] = 9;
    CHECK(!stun_binding_endpoint(response, transaction));
}

TEST(arena_return_codes_are_checked_against_the_lobby) {
    const Invitation lobby{{0x01020304, 5000}, {1, 2, 3}};
    const auto reason = [&](const std::string& code, bool allow_private = false) -> std::string {
        try {
            (void)decode_return_code(code, lobby, allow_private);
            return {};
        } catch (const std::runtime_error& error) {
            return error.what();
        }
    };
    const nf::TcpEndpoint guest{0x05060708, 6000};
    auto code = encode_invitation({guest, lobby.token});
    CHECK(decode_return_code(" " + code + "\n", lobby) == guest);
    CHECK(reason(encode_invitation({guest, {1, 2, 4}})).find("different lobby") != std::string::npos);
    CHECK(reason(encode_invitation(lobby)).find("your own invitation") != std::string::npos);
    CHECK(reason("").find("not a complete return code") != std::string::npos);
    code[0] = code[0] == '0' ? '1' : '0';
    CHECK(reason(code).find("not a complete return code") != std::string::npos);
    for (const uint32_t address : {0x7f000001u, 0x0a000001u, 0xc0a80102u, 0x64400001u}) {
        const auto inside = encode_invitation({{address, 6000}, lobby.token});
        CHECK(reason(inside).find("no public internet address") != std::string::npos);
        CHECK(reason(inside, true).empty());
    }
}

TEST(arena_return_path_reports_missing_and_disagreeing_public_endpoints) {
    using Seen = std::vector<std::optional<nf::TcpEndpoint>>;
    const nf::TcpEndpoint one{0x01020304, 5000}, other{0x01020304, 5001}, inside{0x0a000001, 5000};
    CHECK(!choose_return_path(Seen{}).endpoint);
    CHECK(!choose_return_path(Seen{std::nullopt, inside}).endpoint);
    CHECK(choose_return_path(Seen{inside}, true).endpoint == inside);
    const auto single = choose_return_path(Seen{std::nullopt, one});
    CHECK(single.endpoint == one && single.replies == 1 && !single.endpoints_differ);
    const auto same = choose_return_path(Seen{one, one});
    CHECK(same.replies == 2 && !same.endpoints_differ);
    const auto differ = choose_return_path(Seen{one, other});
    CHECK(differ.endpoint == one && differ.endpoints_differ);
}

TEST(arena_online_ui_enables_start_after_lobby_readiness) {
    using namespace nf::ui;
    ArenaOnline menu;
    bool keys[256]{};
    UiInput input{};
    input.keys = keys;
    const Canvas canvas = make_canvas(1280, 720);
    const auto press = [&](int key) {
        menu.frame(.016f, input, canvas, default_tokens());
        keys[key] = true;
        const auto action = menu.frame(.016f, input, canvas, default_tokens());
        keys[key] = false;
        return action;
    };
    menu.show(ArenaOnline::Page::Entry);
    CHECK(press(nf::key::Down) == ArenaOnline::Action::None);
    CHECK(press(nf::key::Return) == ArenaOnline::Action::Host);
    menu.show(ArenaOnline::Page::Hosting);
    const std::string same_computer = "3Z00-0024-HMH6-NWTY";
    const std::string internet = "0108-1G9Z-ZZ00-8J42";
    menu.update("Internet invitation unavailable", {}, same_computer, L"1 / 2", false);
    CHECK(press(nf::key::Return) == ArenaOnline::Action::None);
    CHECK(press(nf::key::Down) == ArenaOnline::Action::None);
    CHECK(press(nf::key::Return) == ArenaOnline::Action::CopySameComputer);
    CHECK(menu.same_computer_invitation() == same_computer);
    menu.update("Waiting", internet, same_computer, L"1 / 2", false);
    CHECK(press(nf::key::Up) == ArenaOnline::Action::None);
    CHECK(press(nf::key::Return) == ArenaOnline::Action::Copy);
    CHECK(menu.invitation() == internet);
    CHECK(press(nf::key::Down) == ArenaOnline::Action::None);
    CHECK(press(nf::key::Down) == ArenaOnline::Action::None);
    CHECK(press(nf::key::Return) == ArenaOnline::Action::None);
    menu.set_return({}, true);
    CHECK(press(nf::key::Return) == ArenaOnline::Action::PasteReturn);
    keys[nf::key::Control] = true;
    CHECK(press('V') == ArenaOnline::Action::PasteReturn);
    keys[nf::key::Control] = false;
    menu.set_return({}, false);
    CHECK(press(nf::key::Return) == ArenaOnline::Action::None);
    CHECK(press(nf::key::Down) == ArenaOnline::Action::None);
    CHECK(press(nf::key::Return) == ArenaOnline::Action::None);
    menu.update("All players are ready", internet, same_computer, L"2 / 2", true);
    CHECK(press(nf::key::Return) == ArenaOnline::Action::Start);
    CHECK(press(nf::key::Escape) == ArenaOnline::Action::Cancel);
    menu.show(ArenaOnline::Page::Join);
    CHECK(press(nf::key::Return) == ArenaOnline::Action::Paste);
    menu.set_code("3Z00-0024-HMH6-NWTY");
    CHECK(press(nf::key::Return) == ArenaOnline::Action::Connect);
    menu.show(ArenaOnline::Page::Joining);
    menu.set_return({}, false);
    CHECK(press(nf::key::Return) == ArenaOnline::Action::Cancel);
    menu.set_return(internet, false);
    CHECK(press(nf::key::Return) == ArenaOnline::Action::CopyReturn);
    CHECK(menu.return_code() == internet);
    // Once the guest connects, the button is disabled in place and Cancel does not move.
    menu.set_return({}, false);
    CHECK(press(nf::key::Return) == ArenaOnline::Action::None);
    CHECK(press(nf::key::Down) == ArenaOnline::Action::None);
    CHECK(press(nf::key::Return) == ArenaOnline::Action::Cancel);
}

TEST(arena_lobby_page_offers_the_next_match_to_everyone) {
    using namespace nf::ui;
    using Action = ArenaOnline::Action;
    ArenaOnline menu;
    bool keys[256]{};
    UiInput input{};
    input.keys = keys;
    const Canvas canvas = make_canvas(1280, 720);
    const auto press = [&](int key) {
        menu.frame(.016f, input, canvas, default_tokens());
        keys[key] = true;
        const auto action = menu.frame(.016f, input, canvas, default_tokens());
        keys[key] = false;
        return action;
    };
    menu.show(ArenaOnline::Page::Lobby);
    menu.update_lobby("Player 2 is setting up the next match.", L"", false, false);
    CHECK(press(nf::key::Return) == Action::None);
    menu.update_lobby("", L"", true, false);
    CHECK(press(nf::key::Return) == Action::NextMatch);
    press(nf::key::Down);
    CHECK(press(nf::key::Return) == Action::ChangeCharacter);
    menu.update_lobby("Starting", L"", false, true);
    CHECK(press(nf::key::Return) == Action::None);
    // Escape only points at Disconnect.
    CHECK(press(nf::key::Escape) == Action::None);
    CHECK(menu.active());
    CHECK(press(nf::key::Return) == Action::Disconnect);
}

TEST(arena_port_mapping_failures_keep_the_strongest_evidence) {
    using enum PortMappingFailure;
    // The errors of the playtest: neither request could be sent.
    CHECK(classify_natpmp_error(-10, true) == LocalNetworkUnreachable);
    CHECK(classify_natpmp_error(-8, true) == LocalNetworkUnreachable);
    CHECK(classify_natpmp_error(-10, false) == Error);
    CHECK(classify_natpmp_error(-3, true) == Error);
    CHECK(classify_natpmp_error(-100, false) == NoAnswer);
    CHECK(classify_natpmp_error(-7, false) == Unsupported);
    CHECK(classify_natpmp_error(-51, false) == Refused);
    CHECK(classify_upnp_command(718) == Refused);
    CHECK(classify_upnp_command(-3) == NoAnswer);
    CHECK(classify_upnp_command(-1) == Error);
    CHECK(strongest(LocalNetworkUnreachable, NoAnswer) == LocalNetworkUnreachable);
    // Any reply proves that the router was reached.
    CHECK(strongest(LocalNetworkUnreachable, Unsupported) == Unsupported);
    CHECK(strongest(Refused, LocalNetworkUnreachable) == Refused);
}

TEST(arena_lobby_status_names_a_cause_only_with_evidence) {
    using enum PortMappingFailure;
    const auto has = [](const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; };
    for (const auto failure : {None, Disabled, Cancelled, Error, NoAnswer, LocalNetworkUnreachable, Unsupported, Unusable, Refused}) {
        for (const bool mac : {false, true}) {
            const auto text = unmapped_lobby_status(failure, mac);
            CHECK(has(text, "The code may still work.") && has(text, "return code"));
            CHECK(has(text, "Privacy & Security > Local Network") == (mac && failure == LocalNetworkUnreachable));
            CHECK(has(text, "did not answer") == (failure == NoAnswer));
            CHECK(has(text, "refused") == (failure == Refused));
        }
    }
    CHECK(has(private_router_status(), "The code may still work."));
}

TEST(arena_join_failures_tell_apart_what_the_protocol_shows) {
    const auto text = [](ConnectStage stage, ConnectIssue issue, bool host = false) {
        return connect_failure_text(host, stage, ArenaConnectError(issue, "detail"));
    };
    const auto has = [](const std::string& text, std::string_view part) { return text.find(part) != std::string::npos; };
    CHECK(has(text(ConnectStage::Connect, ConnectIssue::TimedOut), "did not respond"));
    // A wrong code and a closed lobby look the same to a guest.
    const auto rejected = text(ConnectStage::Admission, ConnectIssue::Closed);
    CHECK(has(rejected, "wrong or expired") && has(rejected, "full"));
    CHECK(has(text(ConnectStage::Admission, ConnectIssue::TimedOut), "busy"));
    CHECK(has(text(ConnectStage::Admission, ConnectIssue::DifferentBuild), "different versions"));
    CHECK(has(text(ConnectStage::Admission, ConnectIssue::DifferentData), "different game data"));
    CHECK(has(text(ConnectStage::ReceiveSetup, ConnectIssue::Closed), "closed the lobby"));
    CHECK(has(text(ConnectStage::WaitForGuests, ConnectIssue::TimedOut, true), "expired"));
    CHECK(connect_failure_text(false, ConnectStage::Connect, std::runtime_error("detail")) == "detail");
    CHECK(player_text(ArenaAttemptError("detail", "shown")) == "shown");
    CHECK(player_text(std::runtime_error("detail")) == "detail");
}

TEST(arena_attempt_log_times_each_stage_and_ends_once) {
    std::vector<std::string> lines;
    const auto begin = ArenaAttemptLog::Clock::now() - std::chrono::seconds(12);
    ArenaAttemptLog log(false, [&](const std::string& line) { lines.push_back(line); }, begin);
    log.stage(ConnectStage::Connect);
    log.failed(ArenaConnectError(ConnectIssue::TimedOut, "no reply"), false);
    log.failed(std::runtime_error("again"), true);
    CHECK(lines.size() == 3);
    CHECK(lines[0].starts_with("Arena join +12.") && lines[0].ends_with("s: attempt started\n"));
    CHECK(lines[1].ends_with(": connecting to the host\n"));
    CHECK(lines[2].ends_with(": failed while connecting to the host: no reply\n"));
    ArenaAttemptLog cancelled(true, [&](const std::string& line) { lines.push_back(line); });
    cancelled.stage(ConnectStage::WaitForGuests);
    cancelled.failed(std::runtime_error("stopped"), true);
    CHECK(lines.back().starts_with("Arena host +0.") && lines.back().ends_with(": cancelled while waiting for players\n"));
}

TEST(arena_online_ui_has_room_for_every_status) {
    using namespace nf::ui;
    // Wider than the body font's average (measured in a screenshot), at the narrowest supported shape.
    const Measure measure = [](const std::wstring& text, const TextStyle& style) { return float(text.size()) * style.size * .52f; };
    std::vector<std::string> texts{private_router_status()};
    for (int failure = 0; failure <= int(PortMappingFailure::Refused); ++failure) {
        for (const bool mac : {false, true}) texts.push_back(unmapped_lobby_status(PortMappingFailure(failure), mac));
    }
    for (int stage = 0; stage <= int(ConnectStage::WaitForHost); ++stage) {
        for (int issue = 0; issue <= int(ConnectIssue::DifferentData); ++issue) {
            for (const bool host : {false, true}) {
                texts.push_back(connect_failure_text(host, ConnectStage(stage), ArenaConnectError(ConnectIssue(issue), "detail")));
            }
        }
    }
    for (const auto [width, height] : {std::pair{1024, 768}, std::pair{1920, 1080}}) {
        const Canvas canvas = make_canvas(width, height);
        const Frame frame{default_tokens(), canvas, measure};
        const float room = std::min(1120.0f, (canvas.right - canvas.left) * .9f) - 76.0f;
        for (const auto& text : texts) {
            CHECK(wrap_lines(frame, std::wstring(text.begin(), text.end()), default_tokens().type.body, room).size() <= 3);
        }
    }
}
