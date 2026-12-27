// Link the real server against a scripted transport. No kernel buffer size,
// sleep or production fault-injection switch is needed to interrupt a send.
#include <cerrno>
#include <cstdlib>
#include <stdexcept>

#include "engine/udp.h"
#include "siege/protocol.h"

namespace engine::udp {
namespace {
using namespace siege::wire;
constexpr unsigned players = group_size + 1;
Time clock_us              = 10'000;
std::uint16_t joined{};
Bytes packet;
}  // namespace

Time now() {
    return clock_us;
}
IPv4 parse_ipv4(std::string_view) {
    return loopback;
}
SocketSet::SocketSet(std::size_t, Endpoint) {}
SocketSet::~SocketSet() = default;
std::uint16_t SocketSet::port(std::size_t) const {
    return 4040;
}
int SocketSet::receive_buffer_bytes(std::size_t) const {
    return 8192;
}
int SocketSet::send_buffer_bytes(std::size_t) const {
    return 4096;
}
void SocketSet::request_receive_buffer(int, std::size_t) {}

std::optional<Datagram> SocketSet::receive_until(Time deadline) {
    if (joined < players) {
        packet = encode(Join{100, ++joined, players, 3});
        return Datagram{0, {loopback, joined}, packet, now()};
    }
    // No ACKs, so each prior tick will need repairs.
    clock_us = deadline;
    return {};
}

SendResult SocketSet::try_send(std::size_t, Endpoint to,
                               std::span<const std::uint8_t> bytes) const {
    if (to.port != 2) return {};
    const auto msg = decode(bytes);
    if (!msg) throw std::logic_error("unexpected datagram");
    const auto* part = std::get_if<Fragment>(&*msg);
    if (!part || part->index != 1) return {};
    const char* scenario = std::getenv("TEST_SEND_FAILURE");
    if (!scenario) throw std::logic_error("missing test scenario");
    const std::string_view mode(scenario);
    if (mode == "first" && part->tick == 1) return {{EWOULDBLOCK, std::generic_category()}};
    if (now() == cutoff(part->session, 2)) {
        if (mode == "initial" && part->tick == 2) return {{ENOBUFS, std::generic_category()}};
        if (mode == "repair" && part->tick == 1) return {{EAGAIN, std::generic_category()}};
    }
    if (mode == "drain" && now() == cutoff(part->session, 4) && part->tick == 3)
        return {{EACCES, std::generic_category()}};
    return {};
}
}  // namespace engine::udp
