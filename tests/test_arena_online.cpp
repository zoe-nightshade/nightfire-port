#include "test_framework.h"

#include <algorithm>
#include <stdexcept>

#include "net/arena_invite.h"
#include "net/arena_stun.h"
#include "ui/arena_online.h"
#include "platform/keys.h"

using namespace nf::arena_net;

TEST(arena_invitation_round_trips_endpoint_and_full_token) {
    Invitation invite{{0x01020304, 65535}, {}};
    for (size_t i = 0; i < invite.token.size(); ++i) invite.token[i] = uint8_t(i * 17);
    const auto code = encode_invitation(invite);
    CHECK(code.size() == 48);
    CHECK(decode_invitation(code) == invite);
    std::string pasted = "\t";
    for (char digit : code) {
        if (digit == '0') pasted += 'o';
        else if (digit == '1') pasted += 'l';
        else if (digit >= 'A' && digit <= 'Z') pasted += char(digit + 'a' - 'A');
        else if (digit == '-') pasted += ' ';
        else pasted += digit;
    }
    pasted += "\r\n";
    CHECK(decode_invitation(pasted) == invite);
}

TEST(arena_invitation_rejects_typing_errors_and_invalid_ipv4_endpoints) {
    const auto rejects = [](std::string_view text) {
        try {
            (void)decode_invitation(text);
            return false;
        } catch (const std::runtime_error&) {
            return true;
        }
    };
    auto code = encode_invitation({{nf::TcpEndpoint::kLoopback, 1}, {}});
    CHECK(rejects(std::string_view(code).substr(1)));
    CHECK(rejects(code + "0"));
    code[6] = 'U';
    CHECK(rejects(code));
    code[6] = 'Z';
    CHECK(rejects(code));
    CHECK(rejects(std::string(10000, '-')));
    CHECK(!valid_invitation_endpoint({0, 1}));
    CHECK(!valid_invitation_endpoint({0xe0000001, 1}));
    CHECK(!valid_invitation_endpoint({0x01020304, 0}));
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
    menu.update("Waiting", "invitation", L"1 / 2", false);
    CHECK(press(nf::key::Return) == ArenaOnline::Action::Copy);
    CHECK(press(nf::key::Down) == ArenaOnline::Action::None);
    CHECK(press(nf::key::Return) == ArenaOnline::Action::None);
    menu.update("All players are ready", "invitation", L"2 / 2", true);
    CHECK(press(nf::key::Return) == ArenaOnline::Action::Start);
    CHECK(press(nf::key::Escape) == ArenaOnline::Action::Cancel);
    menu.show(ArenaOnline::Page::Join);
    CHECK(press(nf::key::Return) == ArenaOnline::Action::Paste);
    menu.set_code("invitation");
    CHECK(press(nf::key::Return) == ArenaOnline::Action::Connect);
}
