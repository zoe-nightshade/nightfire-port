#include "test_framework.h"

#include <algorithm>
#include <stdexcept>

#include "net/arena_invite.h"
#include "net/arena_stun.h"
#include "ui/arena_online.h"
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
    menu.update("All players are ready", internet, same_computer, L"2 / 2", true);
    CHECK(press(nf::key::Return) == ArenaOnline::Action::Start);
    CHECK(press(nf::key::Escape) == ArenaOnline::Action::Cancel);
    menu.show(ArenaOnline::Page::Join);
    CHECK(press(nf::key::Return) == ArenaOnline::Action::Paste);
    menu.set_code("3Z00-0024-HMH6-NWTY");
    CHECK(press(nf::key::Return) == ArenaOnline::Action::Connect);
}
