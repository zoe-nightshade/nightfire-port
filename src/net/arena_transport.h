#pragma once

#include <optional>

#include "net/arena_protocol.h"

namespace nf::arena_net {

// Peer IDs are the human slots assigned by the host. Each logical link delivers
// messages reliably and in order, regardless of the physical network topology.
struct TransportEvent {
    enum class Kind { Connected, Message, Disconnected };
    Kind kind;
    Message message{};
};

class ArenaTransport {
public:
    enum class Send { Sent, Blocked, Disconnected };

    virtual ~ArenaTransport() = default;
    virtual void pump() {}
    virtual std::optional<TransportEvent> receive(int peer) = 0;
    // A blocked send must be retried with the same message before sending the next one.
    virtual Send send(int peer, const Message& message) = 0;
};

}  // namespace nf::arena_net
