#include "replica_endpoint.hpp"

#include <algorithm>
#include <cerrno>
#include <span>
#include <system_error>
#include <utility>

#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>

namespace stratadb::replica {
namespace {
constexpr std::uint32_t magic = 0x53524442; // SRDB
constexpr std::uint32_t version = 1;
constexpr std::size_t max_connections = 16;
constexpr std::uint64_t lifetime_ms = 6000;

[[noreturn]] void fail(const char* operation) {
    throw std::system_error(errno, std::generic_category(), operation);
}

bool nonblocking(int fd) {
    return ::fcntl(fd, F_SETFL, O_NONBLOCK) == 0 && ::fcntl(fd, F_SETFD, FD_CLOEXEC) == 0;
}

bool would_retry() { return errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK; }
}  // namespace

Endpoint::Endpoint(std::uint16_t port) : listener_(port ? ::socket(AF_INET, SOCK_STREAM, 0) : -1) {
    if (!port) return;
    const int fd = listener_.get();
    if (fd < 0 || !nonblocking(fd)) fail("create replica client listener");
    const int enabled = 1;
    if (::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled)) != 0) {
        fail("configure replica client listener");
    }
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(port);
    if (::bind(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0 ||
        ::listen(fd, static_cast<int>(max_connections)) != 0) fail("bind replica client listener");
}

void Endpoint::accept(std::uint64_t now) {
    while (connections_.size() < max_connections) {
        net::Socket client(::accept(listener_.get(), nullptr, nullptr));
        if (client.get() < 0) {
            if (would_retry() || errno == ECONNABORTED) return;
            fail("accept replica client");
        }
        if (!nonblocking(client.get())) continue;
#ifdef SO_NOSIGPIPE
        const int enabled = 1;
        if (::setsockopt(client.get(), SOL_SOCKET, SO_NOSIGPIPE, &enabled, sizeof(enabled)) != 0) continue;
#endif
        connections_.push_back({std::move(client), ++next_ticket_, now + lifetime_ms});
    }
}

void Endpoint::reply(Ticket ticket, net::Encoder response) {
    if (!ticket) return;
    const auto it = std::ranges::find(connections_, ticket, &Connection::ticket);
    if (it == connections_.end() || it->closed) return;
    auto payload = std::move(response).take();
    net::Encoder header;
    header.u32(magic);
    header.u32(version);
    header.u32(static_cast<std::uint32_t>(payload.size()));
    header.u32(it->request_id);
    it->response = std::move(header).take();
    it->response.insert(it->response.end(), payload.begin(), payload.end());
}

void Endpoint::advance(Connection& c, const Dispatch& dispatch) {
    const int fd = c.socket.get();
    if (!c.response.empty()) {
        const auto data = std::span(c.response).subspan(c.sent);
#ifdef MSG_NOSIGNAL
        constexpr int send_flags = MSG_NOSIGNAL;
#else
        constexpr int send_flags = 0;
#endif
        const auto n = ::send(fd, data.data(), data.size(), send_flags);
        if (n > 0) c.sent += static_cast<std::size_t>(n);
        else if (n == 0 || !would_retry()) c.closed = true;
        if (c.sent == c.response.size()) c.closed = true;
        return;
    }
    if (c.dispatched) {
        std::byte probe{};
        if (const auto n = ::recv(fd, &probe, 1, MSG_PEEK); n >= 0 || !would_retry()) c.closed = true;
        return;
    }
    while (c.used < c.expected) {
        const auto data = std::span(c.request).subspan(c.used, c.expected - c.used);
        const auto n = ::recv(fd, data.data(), data.size(), 0);
        if (n <= 0) {
            if (n == 0 || !would_retry()) c.closed = true;
            return;
        }
        c.used += static_cast<std::size_t>(n);
        if (c.used != header_size) continue;
        net::Decoder header(std::span(c.request).first(header_size));
        const auto magic_value = header.u32();
        const auto version_value = header.u32();
        const auto length = header.u32();
        c.request_id = header.u32();
        if (magic_value != magic || version_value != version || !c.request_id || length == 0 ||
            length > request_limit) {
            c.closed = true;
            return;
        }
        c.expected += length;
    }
    c.dispatched = true;
    net::Decoder request(std::span(c.request).subspan(header_size, c.expected - header_size));
    dispatch(c.ticket, request);
}

void Endpoint::pump(std::uint64_t now, const Dispatch& dispatch) {
    if (listener_.get() < 0) return;
    for (auto& connection : connections_) {
        if (now >= connection.deadline) connection.closed = true;
        else advance(connection, dispatch);
    }
    std::erase_if(connections_, [](const Connection& connection) { return connection.closed; });
    accept(now);
}

}  // namespace stratadb::replica
