#include "platform/arena_port_mapping.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>

#include <miniupnpc.h>
#include <natpmp.h>
#include <upnpcommands.h>

namespace nf::arena_net {

using namespace std::chrono_literals;
namespace {

constexpr auto kLease = 5min;
constexpr auto kNatDeadline = 1600ms;

bool stopped(const std::atomic<bool>* cancelled) { return cancelled && cancelled->load(); }

struct Gateway {
    virtual ~Gateway() = default;
    virtual bool renew() = 0;
    virtual void remove() = 0;
    virtual std::string_view method() const = 0;

    TcpEndpoint endpoint{};
    std::chrono::seconds lease = kLease;
};

struct UpnpGateway final : Gateway {
    UPNPUrls urls{};
    IGDdatas data{};
    std::string external_port;
    std::string internal_port;
    char internal_address[64]{};

    ~UpnpGateway() override { FreeUPNPUrls(&urls); }
    std::string_view method() const override { return "UPnP"; }

    bool renew() override {
        return UPNP_AddPortMapping(urls.controlURL, data.first.servicetype, external_port.c_str(), internal_port.c_str(),
                                   internal_address, "Nightfire online", "UDP", nullptr, "300") == UPNPCOMMAND_SUCCESS;
    }
    void remove() override {
        UPNP_DeletePortMapping(urls.controlURL, data.first.servicetype, external_port.c_str(), "UDP", nullptr);
    }

    bool open(TcpEndpoint bound, const std::atomic<bool>* cancelled) {
        const std::string interface = bound.address ? TcpEndpoint{bound.address, 1}.text() : std::string{};
        const auto colon = interface.find(':');
        const std::string local = interface.substr(0, colon);
        int error = 0;
        const std::unique_ptr<UPNPDev, decltype(&freeUPNPDevlist)> devices(
            upnpDiscover(900, local.empty() ? nullptr : local.c_str(), nullptr, 0, 0, 2, &error), &freeUPNPDevlist);
        if (!devices || stopped(cancelled)) return false;
        char external_address[64]{};
        const int gateway = UPNP_GetValidIGD(devices.get(), &urls, &data, internal_address, sizeof(internal_address),
                                             external_address, sizeof(external_address));
        if (gateway != UPNP_CONNECTED_IGD && gateway != UPNP_PRIVATEIP_IGD) return false;
        if (stopped(cancelled) || (!local.empty() && local != internal_address)) return false;
        internal_port = std::to_string(bound.port);
        const auto external = nf::parse_tcp_endpoint(std::string(external_address) + ":" + internal_port);
        if (!external) return false;

        char assigned[6]{};
        if (std::string_view(data.first.servicetype).ends_with(":2") &&
            UPNP_AddAnyPortMapping(urls.controlURL, data.first.servicetype, internal_port.c_str(), internal_port.c_str(),
                                   internal_address, "Nightfire online", "UDP", nullptr, "300", assigned) == UPNPCOMMAND_SUCCESS) {
            const auto mapped = nf::parse_tcp_endpoint(std::string(external_address) + ":" + assigned);
            if (!mapped) return false;
            endpoint = *mapped;
            external_port = assigned;
            return true;
        }
        for (unsigned offset = 0; offset < 4 && !stopped(cancelled); ++offset) {
            // IGDv1 can assign only the requested port. Skip existing rules.
            const auto port = uint16_t(bound.port <= 65532 ? bound.port + offset : bound.port - offset);
            external_port = std::to_string(port);
            char client[64]{}, private_port[6]{}, label[80]{}, enabled[4]{}, duration[16]{};
            const int existing = UPNP_GetSpecificPortMappingEntry(urls.controlURL, data.first.servicetype, external_port.c_str(),
                                                                 "UDP", nullptr, client, private_port, label, enabled, duration);
            if (existing != 714) continue;  // NoSuchEntryInArray
            if (renew()) {
                endpoint = {external->address, port};
                return true;
            }
        }
        return false;
    }
};

struct NatPmpGateway final : Gateway {
    natpmp_t gateway{};
    uint16_t local_port = 0;
    bool open_socket = false;

    ~NatPmpGateway() override { if (open_socket) closenatpmp(&gateway); }
    std::string_view method() const override { return "NAT-PMP"; }

    bool response(natpmpresp_t& reply, const std::atomic<bool>* cancelled) {
        const auto end = std::chrono::steady_clock::now() + kNatDeadline;
        do {
            const int status = readnatpmpresponseorretry(&gateway, &reply);
            if (status != NATPMP_TRYAGAIN) return status == 0;
            std::this_thread::sleep_for(15ms);
        } while (!stopped(cancelled) && std::chrono::steady_clock::now() < end);
        return false;
    }

    bool request(uint16_t external, uint32_t lifetime, natpmpresp_t& reply, const std::atomic<bool>* cancelled) {
        return sendnewportmappingrequest(&gateway, NATPMP_PROTOCOL_UDP, local_port, external, lifetime) >= 0 &&
               response(reply, cancelled) && reply.type == NATPMP_RESPTYPE_UDPPORTMAPPING &&
               reply.pnu.newportmapping.privateport == local_port;
    }

    bool open(TcpEndpoint bound, const std::atomic<bool>* cancelled, bool loopback_test) {
        if (initnatpmp(&gateway, loopback_test ? 1 : 0, loopback_test ? htonl(TcpEndpoint::kLoopback) : 0) < 0) return false;
        open_socket = true;
        local_port = bound.port;
        natpmpresp_t reply{};
        if (sendpublicaddressrequest(&gateway) < 0 || !response(reply, cancelled) ||
            reply.type != NATPMP_RESPTYPE_PUBLICADDRESS || stopped(cancelled)) return false;
        const uint32_t address = ntohl(reply.pnu.publicaddress.addr.s_addr);
        if (!request(local_port, uint32_t(std::chrono::seconds(kLease).count()), reply, nullptr) ||
            reply.pnu.newportmapping.lifetime == 0 || reply.pnu.newportmapping.mappedpublicport == 0) return false;
        endpoint = {address, reply.pnu.newportmapping.mappedpublicport};
        lease = std::chrono::seconds(reply.pnu.newportmapping.lifetime);
        return true;
    }

    bool renew() override {
        natpmpresp_t reply{};
        if (!request(endpoint.port, uint32_t(std::chrono::seconds(kLease).count()), reply, nullptr) ||
            !reply.pnu.newportmapping.lifetime) return false;
        lease = std::chrono::seconds(reply.pnu.newportmapping.lifetime);
        if (reply.pnu.newportmapping.mappedpublicport == endpoint.port) return true;
        // An invitation already names the original port.
        remove();
        return false;
    }

    void remove() override {
        natpmpresp_t ignored{};
        request(0, 0, ignored, nullptr);
    }
};

}  // namespace

struct ArenaPortMapping::State {
    explicit State(std::unique_ptr<Gateway> network_gateway)
        : gateway(std::move(network_gateway)), worker([this] { maintain(); }) {}

    ~State() {
        {
            std::lock_guard lock(mutex);
            stopping = true;
        }
        wake.notify_one();
        worker.join();
    }

    void maintain() {
        std::unique_lock lock(mutex);
        while (!wake.wait_for(lock, std::max(1s, gateway->lease / 2), [this] { return stopping; })) {
            lock.unlock();
            if (!gateway->renew()) std::fprintf(stderr, "Arena UDP mapping renewal failed.\n");
            lock.lock();
        }
        lock.unlock();
        gateway->remove();
    }

    std::unique_ptr<Gateway> gateway;
    std::mutex mutex;
    std::condition_variable wake;
    bool stopping = false;
    std::thread worker;
};

ArenaPortMapping::ArenaPortMapping(std::unique_ptr<State> state) : state_(std::move(state)) {}
ArenaPortMapping::~ArenaPortMapping() = default;

std::unique_ptr<ArenaPortMapping> ArenaPortMapping::create(TcpEndpoint bound, const std::atomic<bool>* cancelled,
                                                          bool loopback_test) {
    if (stopped(cancelled)) return nullptr;
    if (!loopback_test) {
        auto upnp = std::make_unique<UpnpGateway>();
        if (upnp->open(bound, cancelled)) return std::unique_ptr<ArenaPortMapping>(
            new ArenaPortMapping(std::make_unique<State>(std::move(upnp))));
    }
    if (stopped(cancelled)) return nullptr;
    auto natpmp = std::make_unique<NatPmpGateway>();
    if (natpmp->open(bound, cancelled, loopback_test)) return std::unique_ptr<ArenaPortMapping>(
        new ArenaPortMapping(std::make_unique<State>(std::move(natpmp))));
    return nullptr;
}

TcpEndpoint ArenaPortMapping::endpoint() const { return state_->gateway->endpoint; }
std::string_view ArenaPortMapping::method() const { return state_->gateway->method(); }

}  // namespace nf::arena_net
