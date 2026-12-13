#pragma once

#include <atomic>
#include <memory>
#include <string_view>

#include "platform/tcp_endpoint.h"

namespace nf::arena_net {

class ArenaPortMapping {
public:
    struct State;

    // The bound address may be wildcard. The returned endpoint is assigned by
    // the gateway for the actual bound UDP port.
    static std::unique_ptr<ArenaPortMapping> create(TcpEndpoint bound, const std::atomic<bool>* cancelled,
                                                    bool loopback_test = false);
    ~ArenaPortMapping();

    TcpEndpoint endpoint() const;
    std::string_view method() const;

private:
    explicit ArenaPortMapping(std::unique_ptr<State> state);
    std::unique_ptr<State> state_;
};

}  // namespace nf::arena_net
