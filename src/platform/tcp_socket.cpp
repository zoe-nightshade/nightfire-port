#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "platform/tcp_socket.h"

#include <cerrno>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <utility>

namespace nf {
namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
constexpr auto kStartupTimeout = 30s;

#ifdef _WIN32
using Handle = SOCKET;
constexpr Handle kInvalid = INVALID_SOCKET;
using SockLen = int;
int socket_error() { return WSAGetLastError(); }
bool disconnected(int error) { return error == WSAECONNRESET || error == WSAECONNABORTED; }
bool waitable(int error) { return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS || error == WSAEINTR; }
void close_socket(Handle s) { closesocket(s); }
void nonblocking(Handle s) {
    u_long enabled = 1;
    if (ioctlsocket(s, FIONBIO, &enabled) != 0) throw std::runtime_error("Cannot configure Arena socket.");
}
struct SocketRuntime {
    SocketRuntime() {
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0) throw std::runtime_error("Cannot initialize Winsock.");
    }
    ~SocketRuntime() { WSACleanup(); }
};
#else
using Handle = int;
constexpr Handle kInvalid = -1;
using SockLen = socklen_t;
int socket_error() { return errno; }
bool disconnected(int error) { return error == ECONNRESET || error == EPIPE; }
bool waitable(int error) { return error == EAGAIN || error == EWOULDBLOCK || error == EINPROGRESS || error == EINTR; }
void close_socket(Handle s) { close(s); }
void nonblocking(Handle s) {
    if (fcntl(s, F_SETFL, O_NONBLOCK) < 0) throw std::runtime_error("Cannot configure Arena socket.");
}
#endif

class Socket {
public:
    explicit Socket(Handle value) : handle(value) {
        if (handle == kInvalid) throw std::runtime_error("Cannot open Arena socket.");
    }
    Socket(Socket&& other) noexcept : handle(std::exchange(other.handle, kInvalid)) {}
    ~Socket() { if (handle != kInvalid) close_socket(handle); }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    Handle get() const { return handle; }

private:
    Handle handle;
};

bool socket_wait(Handle fd, bool write, Clock::time_point deadline) {
#ifndef _WIN32
    if (fd >= FD_SETSIZE) throw std::runtime_error("Too many open files for the Arena socket.");
#endif
    while (Clock::now() < deadline) {
        fd_set sockets;
        FD_ZERO(&sockets);
        FD_SET(fd, &sockets);
        timeval timeout{0, 20000};
#ifdef _WIN32
        constexpr int count = 0;  // Winsock ignores nfds.
#else
        const int count = fd + 1;
#endif
        fd_set exceptions = sockets;
        const int result = select(count, write ? nullptr : &sockets, write ? &sockets : nullptr, &exceptions, &timeout);
        if (result > 0) return true;
        if (result < 0 && !waitable(socket_error())) throw std::runtime_error("Arena socket wait failed.");
    }
    return false;
}

sockaddr_in socket_address(TcpEndpoint endpoint) {
#ifdef _WIN32
    static SocketRuntime winsock;
#endif
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(endpoint.port);
    address.sin_addr.s_addr = htonl(endpoint.address);
    return address;
}

Socket connect_to_peer(TcpEndpoint endpoint) {
    const auto address = socket_address(endpoint);
    const auto* addr = reinterpret_cast<const sockaddr*>(&address);
    const auto deadline = Clock::now() + kStartupTimeout;
    while (Clock::now() < deadline) {
        Socket peer(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
        nonblocking(peer.get());
        if (connect(peer.get(), addr, sizeof(address)) == 0) return peer;
        if (waitable(socket_error()) && socket_wait(peer.get(), true, deadline)) {
            int error = 0;
            SockLen size = sizeof(error);
            if (getsockopt(peer.get(), SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &size) == 0 && error == 0) {
                return peer;
            }
        }
        std::this_thread::sleep_for(50ms);
    }
    throw std::runtime_error("Could not connect to the Arena host at " + endpoint.text() + " within 30 seconds.");
}

Socket listen_for_peers(TcpEndpoint endpoint) {
    const auto address = socket_address(endpoint);
    Socket listener(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
    nonblocking(listener.get());
    if (bind(listener.get(), reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
        listen(listener.get(), SOMAXCONN) != 0) {
        const int error = socket_error();
        throw std::system_error(error, std::system_category(), "Cannot listen for Arena on " + endpoint.text());
    }
    return listener;
}

int transferred(int n) {
    if (n >= 0) return n;
    const int error = socket_error();
    if (waitable(error)) return -1;
    if (disconnected(error)) return 0;
    throw std::runtime_error("Arena TCP connection failed.");
}

}  // namespace

struct TcpSocket::State {
    Socket socket;
    explicit State(Socket link) : socket(std::move(link)) {}
};

TcpSocket::TcpSocket(TcpEndpoint endpoint) : TcpSocket(std::make_unique<State>(connect_to_peer(endpoint))) {}

TcpSocket::TcpSocket(std::unique_ptr<State> state) : state_(std::move(state)) {
    const Handle fd = state_->socket.get();
    nonblocking(fd);
    const int enabled = 1;
    if (setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&enabled), sizeof(enabled)) != 0) {
        throw std::runtime_error("Cannot configure Arena TCP connection.");
    }
#ifdef SO_NOSIGPIPE
    if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled)) != 0) {
        throw std::runtime_error("Cannot configure Arena socket signals.");
    }
#endif
}
TcpSocket::~TcpSocket() = default;

struct TcpListener::State {
    TcpEndpoint endpoint;
    Socket listener;
    explicit State(TcpEndpoint address) : endpoint(address), listener(listen_for_peers(address)) {}
};

TcpListener::TcpListener(TcpEndpoint endpoint) : state_(std::make_unique<State>(endpoint)) {}
TcpListener::~TcpListener() = default;

std::unique_ptr<TcpSocket> TcpListener::accept(Clock::time_point deadline) {
    const Handle listener = state_->listener.get();
    while (socket_wait(listener, false, deadline)) {
        const Handle peer = ::accept(listener, nullptr, nullptr);
        if (peer != kInvalid) {
            return std::unique_ptr<TcpSocket>(new TcpSocket(std::make_unique<TcpSocket::State>(Socket(peer))));
        }
        if (!waitable(socket_error())) throw std::runtime_error("Cannot accept Arena peer.");
    }
    throw std::runtime_error("Timed out waiting for Arena players on " + state_->endpoint.text() + ".");
}

bool TcpSocket::wait_for(bool write, Clock::time_point deadline) {
    return socket_wait(state_->socket.get(), write, deadline);
}

int TcpSocket::read(std::span<uint8_t> bytes) {
    return transferred(int(recv(state_->socket.get(), reinterpret_cast<char*>(bytes.data()), int(bytes.size()), 0)));
}

int TcpSocket::write(std::span<const uint8_t> bytes) {
#ifdef MSG_NOSIGNAL
    constexpr int flags = MSG_NOSIGNAL;
#else
    constexpr int flags = 0;
#endif
    return transferred(int(send(state_->socket.get(), reinterpret_cast<const char*>(bytes.data()), int(bytes.size()), flags)));
}

int last_socket_error() { return socket_error(); }

bool host_unreachable(int error) {
#ifdef _WIN32
    return error == WSAEHOSTUNREACH;
#else
    return error == EHOSTUNREACH;
#endif
}

int udp_send_error(uint32_t interface_address, TcpEndpoint to, std::span<const uint8_t> bytes) {
    const auto address = socket_address(to);
    const Handle handle = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (handle == kInvalid) return socket_error();
    Socket sender(handle);
    if (interface_address) {
        const auto local = socket_address({interface_address, 0});
        if (setsockopt(sender.get(), IPPROTO_IP, IP_MULTICAST_IF, reinterpret_cast<const char*>(&local.sin_addr),
                       sizeof(local.sin_addr)) != 0) return socket_error();
    }
    const auto sent = sendto(sender.get(), reinterpret_cast<const char*>(bytes.data()), int(bytes.size()), 0,
                             reinterpret_cast<const sockaddr*>(&address), sizeof(address));
    return sent < 0 ? socket_error() : 0;
}

}  // namespace nf
