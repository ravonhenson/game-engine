#pragma once
#include <poll.h>

#include <array>
#include <compare>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <system_error>
#include <vector>

namespace engine::udp {
using Time = std::uint64_t;  // Microseconds on this host's monotonic clock.
[[nodiscard]] Time now();
inline constexpr std::size_t max_payload = 1200;

using IPv4                     = std::uint32_t;  // Host byte order.
inline constexpr IPv4 loopback = 0x7f000001;
[[nodiscard]] IPv4 parse_ipv4(std::string_view address);

struct Endpoint {
    IPv4 address = loopback;
    std::uint16_t port{};
    auto operator<=>(const Endpoint&) const = default;
};

struct Datagram {
    std::size_t local;
    Endpoint from;
    std::span<const std::uint8_t> bytes;
    Time received;
};

struct SendResult {
    std::error_code error;
    explicit operator bool() const { return !error; }
    [[nodiscard]] bool temporary() const {
        return error == std::errc::operation_would_block ||
               error == std::errc::resource_unavailable_try_again ||
               error == std::errc::no_buffer_space;
    }
};

// One socket per local endpoint. Default to ephemeral ports on 127.0.0.1.
class SocketSet {
public:
    explicit SocketSet(std::size_t count = 1, Endpoint bind_to = {});
    ~SocketSet();
    SocketSet(const SocketSet&)            = delete;
    SocketSet& operator=(const SocketSet&) = delete;
    [[nodiscard]] std::uint16_t port(std::size_t local = 0) const;
    // Kernel-reported sizes, including any platform accounting overhead.
    [[nodiscard]] int receive_buffer_bytes(std::size_t local = 0) const;
    [[nodiscard]] int send_buffer_bytes(std::size_t local = 0) const;
    // The OS may cap or adjust this request. Query receive_buffer_bytes afterwards.
    void request_receive_buffer(int bytes, std::size_t local = 0);
    // Retry interrupts only. The caller owns the policy for socket backpressure.
    [[nodiscard]] SendResult try_send(std::size_t local, Endpoint to,
                                      std::span<const std::uint8_t> bytes) const;
    void send(std::size_t local, Endpoint to, std::span<const std::uint8_t> bytes) const;
    // The payload is borrowed until the next receive.
    [[nodiscard]] std::optional<Datagram> receive_until(Time deadline);

private:
    std::vector<pollfd> sockets_;
    std::size_t next_ = 0;
    std::array<std::uint8_t, max_payload + 1> buffer_;
    void close_all();
};
}  // namespace engine::udp
