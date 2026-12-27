#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include "engine/udp.h"

#include <arpa/inet.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <stdexcept>
#include <string>
#include <system_error>

namespace engine::udp {
namespace {
[[noreturn]] void fail(const char* operation) {
    throw std::system_error(errno, std::generic_category(), operation);
}
int buffer_bytes(int socket, int option) {
    int bytes{};
    socklen_t size = sizeof(bytes);
    if (getsockopt(socket, SOL_SOCKET, option, &bytes, &size))
        fail(option == SO_SNDBUF ? "UDP SO_SNDBUF" : "UDP SO_RCVBUF");
    return bytes;
}
sockaddr_in address(Endpoint endpoint) {
    sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(endpoint.address);
    addr.sin_port        = htons(endpoint.port);
    return addr;
}
void validate(Endpoint to, std::span<const std::uint8_t> bytes) {
    if (!to.address || !to.port || bytes.empty() || bytes.size() > max_payload)
        throw std::invalid_argument("invalid UDP destination or datagram length");
}
}  // namespace

IPv4 parse_ipv4(std::string_view address) {
    in_addr parsed{};
    if (address.find('\0') != std::string_view::npos ||
        inet_pton(AF_INET, std::string(address).c_str(), &parsed) != 1)
        throw std::invalid_argument("expected an IPv4 address");
    return ntohl(parsed.s_addr);
}

Time now() {
    timespec value{};
    if (clock_gettime(CLOCK_MONOTONIC, &value)) fail("clock_gettime");
    return Time(value.tv_sec) * 1'000'000 + value.tv_nsec / 1000;
}

SocketSet::SocketSet(std::size_t count, Endpoint bind_to) {
    if (!count || (count > 1 && bind_to.port))
        throw std::invalid_argument("invalid endpoint count");
    sockets_.reserve(count);
    const auto addr = address(bind_to);
    try {
        for (std::size_t i = 0; i < count; ++i) {
            int fd = socket(AF_INET, SOCK_DGRAM, 0);
            if (fd < 0) fail("UDP socket");
            sockets_.push_back({fd, POLLIN, 0});
            if (bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr))) fail("UDP bind");
        }
    } catch (...) {
        close_all();
        throw;
    }
}
void SocketSet::close_all() {
    for (const auto& s : sockets_)
        close(s.fd);
}
SocketSet::~SocketSet() {
    close_all();
}

std::uint16_t SocketSet::port(std::size_t local) const {
    sockaddr_in addr{};
    socklen_t size = sizeof(addr);
    if (getsockname(sockets_.at(local).fd, reinterpret_cast<sockaddr*>(&addr), &size))
        fail("UDP getsockname");
    return ntohs(addr.sin_port);
}

int SocketSet::receive_buffer_bytes(std::size_t local) const {
    return buffer_bytes(sockets_.at(local).fd, SO_RCVBUF);
}

int SocketSet::send_buffer_bytes(std::size_t local) const {
    return buffer_bytes(sockets_.at(local).fd, SO_SNDBUF);
}

void SocketSet::request_receive_buffer(int bytes, std::size_t local) {
    if (bytes <= 0) throw std::invalid_argument("expected a positive receive buffer size");
    if (setsockopt(sockets_.at(local).fd, SOL_SOCKET, SO_RCVBUF, &bytes, sizeof(bytes)))
        fail("UDP SO_RCVBUF request");
}

SendResult SocketSet::try_send(std::size_t local, Endpoint to,
                               std::span<const std::uint8_t> bytes) const {
    validate(to, bytes);
    const auto addr = address(to);
    ssize_t n;
    do {
        n = sendto(sockets_.at(local).fd, bytes.data(), bytes.size(), MSG_DONTWAIT,
                   reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
    } while (n < 0 && errno == EINTR);
    if (n < 0) return {{errno, std::generic_category()}};
    if (std::size_t(n) != bytes.size()) return {std::make_error_code(std::errc::io_error)};
    return {};
}

bool SocketSet::supports_send_batch() {
#ifdef __linux__
    return true;
#else
    return false;
#endif
}

BatchResult SocketSet::try_send_batch(std::size_t local, std::span<const Outbound> packets) const {
    if (packets.empty() || packets.size() > max_send_batch)
        throw std::invalid_argument("invalid UDP batch size");
#ifdef __linux__
    const auto fd = sockets_.at(local).fd;
    std::array<sockaddr_in, max_send_batch> addresses;
    std::array<iovec, max_send_batch> payloads;
    std::array<mmsghdr, max_send_batch> messages;
    for (std::size_t i = 0; i < packets.size(); ++i) {
        const auto& [to, bytes] = packets[i];
        validate(to, bytes);
        addresses[i] = address(to);
        // The POSIX iovec type is shared with receive. sendmmsg only reads payloads.
        payloads[i]        = {const_cast<std::uint8_t*>(bytes.data()), bytes.size()};
        messages[i]        = {};
        auto& header       = messages[i].msg_hdr;
        header.msg_name    = &addresses[i];
        header.msg_namelen = sizeof(addresses[i]);
        header.msg_iov     = &payloads[i];
        header.msg_iovlen  = 1;
    }
    int n;
    do {
        n = sendmmsg(fd, messages.data(), static_cast<unsigned>(packets.size()), MSG_DONTWAIT);
    } while (n < 0 && errno == EINTR);
    if (n < 0) return {0, {{errno, std::generic_category()}}};
    if (!n) return {0, {std::make_error_code(std::errc::io_error)}};
    return {static_cast<std::size_t>(n), {}};
#else
    (void)local;
    return {0, {std::make_error_code(std::errc::operation_not_supported)}};
#endif
}

void SocketSet::send(std::size_t local, Endpoint to, std::span<const std::uint8_t> bytes) const {
    if (auto result = try_send(local, to, bytes); !result)
        throw std::system_error(result.error, "UDP sendto");
}

std::optional<Datagram> SocketSet::try_receive(std::size_t local) {
    sockaddr_in addr{};
    socklen_t size = sizeof(addr);
    const auto n   = recvfrom(sockets_.at(local).fd, buffer_.data(), buffer_.size(), MSG_DONTWAIT,
                              reinterpret_cast<sockaddr*>(&addr), &size);
    if (n < 0) {
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) return {};
        fail("UDP recvfrom");
    }
    if (!addr.sin_port || !n || std::size_t(n) > max_payload) return {};
    return Datagram{local,
                    {ntohl(addr.sin_addr.s_addr), ntohs(addr.sin_port)},
                    std::span(buffer_).first(n),
                    now()};
}

std::optional<Datagram> SocketSet::receive_until(Time deadline) {
    for (;;) {
        const auto start = now();
        if (start >= deadline) return {};
        if (next_ == sockets_.size()) next_ = 0;
        if (next_ == 0) {
            const int timeout = int(std::min<Time>(60'000, (deadline - start + 999) / 1000));
            const auto ready  = poll(sockets_.data(), sockets_.size(), timeout);
            if (ready < 0 && errno != EINTR) fail("UDP poll");
            if (ready <= 0) continue;
        }
        // Drain one datagram per ready socket before polling again.
        while (next_ < sockets_.size()) {
            const auto index = next_++;
            const auto& s    = sockets_[index];
            if (s.revents & (POLLERR | POLLNVAL | POLLHUP))
                throw std::runtime_error("UDP poll error");
            if (!(s.revents & POLLIN)) continue;
            if (auto packet = try_receive(index)) return packet;
        }
    }
}
}  // namespace engine::udp
