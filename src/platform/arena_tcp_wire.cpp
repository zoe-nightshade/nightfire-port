#include "platform/arena_wire.h"

#include <algorithm>
#include <thread>

#include "platform/tcp_socket.h"

namespace nf::arena_net {
namespace {

class TcpWireLink final : public WireLink {
public:
    explicit TcpWireLink(std::unique_ptr<TcpSocket> socket) : socket_(std::move(socket)) {}

    bool read(std::span<uint8_t> packet) override {
        while (!closed_ && received_ < packet.size()) {
            const int count = socket_->read(std::span(incoming_).first(packet.size()).subspan(received_));
            if (count < 0) return false;
            if (count == 0) {
                closed_ = true;
                return false;
            }
            received_ += size_t(count);
        }
        if (closed_) return false;
        std::copy_n(incoming_.begin(), packet.size(), packet.begin());
        received_ = 0;
        return true;
    }

    ArenaTransport::Send send(std::span<const uint8_t> packet) override {
        using Send = ArenaTransport::Send;
        if (closed_) return Send::Disconnected;
        // Several logical participants can share this stream. Complete a
        // partially written frame before starting the next one.
        if (written_ && !std::ranges::equal(packet, std::span(pending_).first(pending_size_))) return Send::Blocked;
        if (!written_) {
            pending_size_ = packet.size();
            std::ranges::copy(packet, pending_.begin());
        }
        while (written_ < packet.size()) {
            const int count = socket_->write(packet.subspan(written_));
            if (count < 0) return Send::Blocked;
            if (count == 0) {
                closed_ = true;
                return Send::Disconnected;
            }
            written_ += size_t(count);
        }
        written_ = 0;
        return Send::Sent;
    }

    bool closed() const override { return closed_; }

private:
    static_assert(SetupPacket{}.size() >= RoutedPacket{}.size());
    std::unique_ptr<TcpSocket> socket_;
    SetupPacket incoming_{};
    SetupPacket pending_{};
    size_t pending_size_ = 0;
    size_t received_ = 0;
    size_t written_ = 0;
    bool closed_ = false;
};

class TcpWire final : public ArenaWire {
public:
    explicit TcpWire(std::optional<TcpEndpoint> listen) {
        if (listen) listener_ = std::make_unique<TcpListener>(*listen);
    }

    void pump(std::chrono::milliseconds wait) override {
        if (wait.count() > 0) std::this_thread::sleep_for(wait);
    }

    std::unique_ptr<WireLink> try_accept() override {
        auto socket = listener_->try_accept();
        if (!socket) return nullptr;
        return std::make_unique<TcpWireLink>(std::move(socket));
    }

    std::unique_ptr<WireLink> connect(TcpEndpoint endpoint, WireDeadline, const std::atomic<bool>*) override {
        return std::make_unique<TcpWireLink>(std::make_unique<TcpSocket>(endpoint));
    }

    void seal_lobby() override { listener_.reset(); }

private:
    std::unique_ptr<TcpListener> listener_;
};

}  // namespace

std::unique_ptr<ArenaWire> make_tcp_wire(std::optional<TcpEndpoint> listen) {
    return std::make_unique<TcpWire>(listen);
}

}  // namespace nf::arena_net
