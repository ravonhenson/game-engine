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
thread_local bool unfinished_batch{};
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
bool SocketSet::supports_send_batch() {
    return true;
}

BatchResult SocketSet::try_send_batch(std::size_t local, std::span<const Outbound> packets) const {
    // Like sendmmsg, report progress before exposing an error on the next call.
    const auto* scenario = std::getenv("TEST_SEND_FAILURE");
    if (!scenario) throw std::logic_error("missing test scenario");
    for (std::size_t i = 0; i < packets.size(); ++i) {
        const auto& [to, bytes] = packets[i];
        if (auto result = try_send(local, to, bytes); !result)
            return {i, i ? SendResult{} : result};
        if (std::string_view(scenario) == "interleave" && i == 2 && packets.size() > 3) {
            unfinished_batch = true;
            return {3, {}};
        }
        if (std::string_view(scenario) == "short") {
            // Each first pass skips player one's first fragment. Repairs
            // include every fragment. Verify order across every short write.
            static unsigned next{};
            const auto msg   = decode(bytes);
            const auto* part = msg ? std::get_if<Fragment>(&*msg) : nullptr;
            if (!part) throw std::logic_error("batched a control packet");
            if (!next && now() == cutoff(part->session, part->tick)) ++next;
            if (to.port != next / 2 + 1 || part->index != next % 2)
                throw std::logic_error("skipped or duplicated a datagram");
            next = (next + 1) % (players * 2);
            if (i == 2) return {i + 1, {}};
        }
    }
    unfinished_batch = false;
    return {packets.size(), {}};
}

std::optional<Datagram> SocketSet::receive_until(Time deadline) {
    if (joined < players) {
        packet = encode(Join{100, ++joined, players, 3});
        return Datagram{0, {loopback, joined}, packet, now()};
    }
    // Only the interleaved read path supplies traffic in this fixture.
    clock_us = deadline;
    return {};
}

std::optional<Datagram> SocketSet::try_receive(std::size_t local) {
    const auto* scenario = std::getenv("TEST_SEND_FAILURE");
    if (!scenario || std::string_view(scenario) != "interleave")
        throw std::logic_error("unexpected read during fanout");
    if (unfinished_batch) throw std::logic_error("read before a batch finished");
    // First gap begins at the tick-one cutoff. Simulate a continuously
    // backlogged socket, charging one microsecond for each datagram read.
    static const auto session = now();
    static unsigned reads{};
    Endpoint from{loopback, 1};
    switch (++reads) {
        case 1: packet = encode(Input{session, 2, {1, 1, 0}}); break;
        case 2: packet = encode(Input{session, 1, {1, 1, 0}}); break;  // sealed
        case 3: packet = encode(Input{session, 2, {2, 1, 0}}); break;  // wrong owner
        case 4:
            from.port = 2;
            packet    = encode(Ack{session, 1, 2});
            break;
        default: packet = encode(Input{session, 2, {1, -1, 0}}); break;  // duplicate
    }
    return Datagram{local, from, packet, ++clock_us};
}

SendResult SocketSet::try_send(std::size_t, Endpoint to,
                               std::span<const std::uint8_t> bytes) const {
    if (to.port != 2 && to.port != 74) return {};
    const auto msg = decode(bytes);
    if (!msg) throw std::logic_error("unexpected datagram");
    const auto* part = std::get_if<Fragment>(&*msg);
    if (!part || part->index != 1) return {};
    const char* scenario = std::getenv("TEST_SEND_FAILURE");
    if (!scenario) throw std::logic_error("missing test scenario");
    const std::string_view mode(scenario);
    if (to.port == 74) {
        if (mode == "worker" && part->tick == 1) return {{ENOBUFS, std::generic_category()}};
        return {};
    }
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
