#pragma once

#include <optional>

#include "net/arena_protocol.h"

namespace nf::arena_net {

// Peer IDs are the human slots assigned by the host. Each logical link delivers
// messages reliably and in order, regardless of the physical network topology.
// Input batches are separate datagrams. They can be lost, repeated or reordered,
// also relative to messages.
struct TransportEvent {
    enum class Kind { Connected, Message, Disconnected, Inputs };
    Kind kind;
    Message message{};
    InputBatch inputs{};
};

class ArenaTransport {
public:
    enum class Send { Sent, Blocked, Disconnected };

    virtual ~ArenaTransport() = default;
    virtual void pump() {}
    virtual std::optional<TransportEvent> receive(int peer) = 0;
    // A blocked send must be retried with the same message before sending the next one.
    virtual Send send(int peer, const Message& message) = 0;
    // Without datagrams (TCP), the session sends each input as a message.
    virtual bool input_datagrams() const { return false; }
    // Sends the leading inputs that fit in one datagram and returns their count.
    virtual size_t send_inputs(int, const InputBatch&) { return 0; }
    // Puts queued data on the wire without waiting for the next pump.
    virtual void flush() {}
};

}  // namespace nf::arena_net
