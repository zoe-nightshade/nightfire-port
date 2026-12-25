#pragma once

#include <vector>

#include "net/arena_invite.h"
#include "platform/arena_wire.h"

namespace nf::arena_net {

struct ArenaPunchStats {
    unsigned sent = 0;
    unsigned received = 0;
    unsigned rejected = 0;
    unsigned send_errors = 0;
    std::optional<TcpEndpoint> peer;
};

class ArenaEnetProbe : public ArenaWire {
public:
    virtual std::unique_ptr<WireLink> accept(WireDeadline deadline, const std::atomic<bool>* cancelled) = 0;

    virtual std::vector<std::optional<TcpEndpoint>> stun_observations(
        std::span<const std::string> services, const std::atomic<bool>* cancelled) = 0;

    virtual std::unique_ptr<WireLink> punch(TcpEndpoint endpoint, const InviteToken& token, WireDeadline deadline,
                                            const std::atomic<bool>* cancelled, ArenaPunchStats& stats) = 0;
};

std::unique_ptr<ArenaEnetProbe> make_enet_probe_wire(bool hosting, TcpEndpoint bind);

}  // namespace nf::arena_net
