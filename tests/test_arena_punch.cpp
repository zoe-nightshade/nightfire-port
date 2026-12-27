#include "test_framework.h"

#include <algorithm>
#include <array>
#include <bit>
#include <future>
#include <stdexcept>
#include <thread>

#include "net/arena_connect_status.h"
#include "platform/arena_wire.h"

using namespace nf::arena_net;
using namespace std::chrono_literals;
using nf::TcpEndpoint;

namespace {

using Clock = std::chrono::steady_clock;
constexpr TcpEndpoint kAnyPort{TcpEndpoint::kLoopback, 0};
constexpr InviteToken kToken{1, 2, 3};

// A guest whose invitation leads to a port where nobody answers. The host reaches it
// from its real port, which is what a router that remaps the host's port looks like.
struct Guest {
    std::unique_ptr<ArenaWire> silent = make_enet_wire(kAnyPort);
    std::atomic<bool> cancelled{false};
    std::promise<ReturnPath> shown;
    PunchReport punch;
    std::future<std::string> result;

    Guest(InviteToken token, std::chrono::milliseconds limit) {
        result = std::async(std::launch::async, [this, token, limit]() -> std::string {
            try {
                auto wire = make_enet_wire(std::nullopt);
                GuestJoin join{.token = token, .stun_services = {}};
                join.direct_wait = 50ms;
                join.direct_limit = 300ms;
                join.return_limit = limit;
                join.test_loopback = true;
                join.no_answer = [this](const ReturnPath& path) { shown.set_value(path); };
                join.punched = [this](const PunchReport& report) { punch = report; };
                auto link = wire->join_lobby(silent->bound_endpoint(), join, &cancelled);
                std::array<uint8_t, 1> byte{42};
                link->send(byte);
                const auto end = Clock::now() + 5s;
                while (!link->read(byte) && !link->closed() && Clock::now() < end) wire->pump(2ms);
                return byte[0] == 43 ? "connected" : "no reply";
            } catch (const std::runtime_error& error) {
                return error.what();
            }
        });
    }
    ~Guest() { cancelled.store(true); }

    TcpEndpoint return_endpoint() { return shown.get_future().get().endpoint.value(); }
};

void pump_for(ArenaWire& wire, std::chrono::milliseconds time) {
    for (const auto end = Clock::now() + time; Clock::now() < end;) wire.pump(2ms);
}

std::unique_ptr<WireLink> accept(ArenaWire& host) {
    for (const auto end = Clock::now() + 5s; Clock::now() < end;) {
        host.pump(4ms);
        if (auto link = host.try_accept()) return link;
    }
    throw std::runtime_error("No guest connected.");
}

bool answer(ArenaWire& host, WireLink& link) {
    std::array<uint8_t, 1> byte{};
    for (const auto end = Clock::now() + 5s; Clock::now() < end;) {
        host.pump(2ms);
        if (!link.read(byte)) continue;
        byte[0] = 43;
        link.send(byte);
        pump_for(host, 100ms);
        return true;
    }
    return false;
}

}  // namespace

TEST(arena_return_codes_connect_guests_one_after_another_and_keep_the_lobby_open) {
    auto host = make_enet_wire(kAnyPort);
    unsigned serviced = 0;
    host->open_lobby(kToken, [&] { ++serviced; });

    // Both guests share an address. The first waits before its code arrives.
    Guest first(kToken, 20s), second(kToken, 20s);
    const auto first_code = first.return_endpoint();
    const auto second_code = second.return_endpoint();
    pump_for(*host, 400ms);
    CHECK(first.result.wait_for(0ms) == std::future_status::timeout);

    host->punch_guest(first_code, Clock::now() + 10s);
    auto first_link = accept(*host);
    CHECK(answer(*host, *first_link));
    CHECK(first.result.get() == "connected");
    CHECK(first.punch.connected && first.punch.source_changed && first.punch.received > 0);

    host->punch_guest(second_code, Clock::now() + 10s);
    auto second_link = accept(*host);
    CHECK(answer(*host, *second_link));
    CHECK(second.result.get() == "connected");

    // An ordinary guest still gets in, without seeing a return code.
    std::atomic<bool> accepted{false};
    auto direct = std::async(std::launch::async, [&, endpoint = host->bound_endpoint()] {
        auto wire = make_enet_wire(std::nullopt);
        GuestJoin join{.token = kToken, .stun_services = {}};
        bool asked = false;
        join.test_loopback = true;
        join.no_answer = [&](const ReturnPath&) { asked = true; };
        const auto link = wire->join_lobby(endpoint, join, nullptr);
        for (const auto end = Clock::now() + 5s; !accepted && Clock::now() < end;) wire->pump(2ms);
        return !asked;
    });
    const auto direct_link = accept(*host);
    accepted.store(true);
    CHECK(direct.get());

    const auto reports = host->take_punch_reports();
    CHECK(reports.size() == 2);
    for (const auto& report : reports) CHECK(report.connected);
    CHECK(serviced > 10);
}

TEST(arena_punching_rejects_another_lobbys_token_and_stops_on_time_and_on_cancel) {
    auto host = make_enet_wire(kAnyPort);
    host->open_lobby({9, 9, 9}, [] {});
    Guest stranger(kToken, 1s), cancelled(kToken, 20s);
    host->punch_guest(stranger.return_endpoint(), Clock::now() + 600ms);
    (void)cancelled.return_endpoint();
    pump_for(*host, 200ms);
    CHECK(host->take_punch_reports().empty());
    cancelled.cancelled.store(true);
    CHECK(cancelled.result.wait_for(2s) == std::future_status::ready);
    CHECK(cancelled.result.get().find("cancelled") != std::string::npos);
    pump_for(*host, 1200ms);
    CHECK(stranger.result.get().find("return code expired") != std::string::npos);
    CHECK(!stranger.punch.connected && stranger.punch.received == 0 && stranger.punch.rejected > 0);

    const auto reports = host->take_punch_reports();
    CHECK(reports.size() == 1 && !reports[0].connected && reports[0].received == 0);
    // About one probe every 150 ms, and none after the limit.
    CHECK(reports[0].sent >= 2 && reports[0].sent <= 5);

    // A full lobby takes no more codes.
    host->seal_lobby();
    host->punch_guest({TcpEndpoint::kLoopback, 9}, Clock::now());
    pump_for(*host, 20ms);
    CHECK(host->take_punch_reports().empty());
}

TEST(arena_guest_without_a_public_address_reports_it_and_gives_up_as_before) {
    auto silent = make_enet_wire(kAnyPort);
    auto wire = make_enet_wire(std::nullopt);
    GuestJoin join{.token = kToken, .stun_services = {}};
    join.direct_wait = 50ms;
    join.direct_limit = 300ms;
    int asked = 0;
    join.no_answer = [&](const ReturnPath& path) { asked += path.endpoint ? 100 : 1; };
    std::string message;
    try {
        (void)wire->join_lobby(silent->bound_endpoint(), join, nullptr);
    } catch (const ArenaConnectError& error) {
        CHECK(error.issue == ConnectIssue::TimedOut);
        message = error.what();
    }
    CHECK(asked == 1);
    CHECK(message == "Could not connect to the Arena UDP host.");
}

// ENet numbers packets with 16 bits. A match sends about 60 input datagrams a second, and the
// lobby keeps its connection between matches.
TEST(arena_connection_outlives_the_packet_numbers_of_enet) {
    constexpr uint32_t kDatagrams = 140000, kMessages = kDatagrams / 2;  // two wraps and one
    constexpr uint32_t kDatagramsPerPump = 8;
    auto host = make_enet_wire(kAnyPort);
    auto guest = make_enet_wire(std::nullopt);
    auto joined = std::async(std::launch::async, [&, endpoint = host->bound_endpoint()] {
        return guest->connect(endpoint, Clock::now() + 5s, nullptr);
    });
    const auto host_link = accept(*host);
    while (joined.wait_for(0ms) != std::future_status::ready) host->pump(1ms);
    const auto guest_link = joined.get();

    struct Side {
        ArenaWire& wire;
        WireLink& link;
        uint32_t datagrams_sent = 0, messages_sent = 0, datagrams_read = 0, messages_read = 0, newest = 0;
        bool in_order = true;
    };
    std::array<Side, 2> sides{Side{*host, *host_link}, Side{*guest, *guest_link}};
    using Number = std::array<uint8_t, 4>;
    const auto done = [&] {
        return std::ranges::all_of(sides, [&](const Side& side) {
            return side.messages_read == kMessages && side.newest == kDatagrams;
        });
    };
    for (const auto end = Clock::now() + 60s; !done() && Clock::now() < end;) {
        for (auto& side : sides) {
            for (uint32_t i = 0; i < kDatagramsPerPump && side.datagrams_sent < kDatagrams; ++i) {
                side.link.send_datagram(std::bit_cast<Number>(++side.datagrams_sent));
            }
            while (side.messages_sent * 2 < side.datagrams_sent &&
                   side.link.send(std::bit_cast<Number>(side.messages_sent + 1)) == ArenaTransport::Send::Sent) {
                ++side.messages_sent;
            }
            side.wire.flush();
        }
        for (auto& side : sides) {
            side.wire.pump(0ms);
            while (const auto packet = side.link.read_datagram()) {
                Number number{};
                CHECK(packet->size() == number.size());
                std::ranges::copy(*packet, number.begin());
                side.newest = std::max(side.newest, std::bit_cast<uint32_t>(number));
                ++side.datagrams_read;
            }
            for (Number number{}; side.link.read(number);) {
                side.in_order = side.in_order && std::bit_cast<uint32_t>(number) == ++side.messages_read;
            }
        }
        if (host_link->closed() || guest_link->closed()) break;
    }
    for (const auto& side : sides) {
        CHECK(!side.link.closed());
        CHECK(side.datagrams_sent == kDatagrams && side.newest == kDatagrams);
        // Loopback should not lose any, but nothing promises that.
        CHECK(side.datagrams_read <= kDatagrams && side.datagrams_read > kDatagrams / 100 * 99);
        CHECK(side.in_order && side.messages_read == kMessages);
    }
}
