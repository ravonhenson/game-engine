// Run the real replay client and session against a scripted peer. Only a
// receive advances time, so a suspended test process cannot miss the ACK window.
#include <iostream>
#include <stdexcept>

#include "client.h"
#include "siege/protocol.h"

namespace {
using namespace siege::wire;
constexpr Time offset = 9'000'000'000, cutoff_us = 1'000'000, epoch = cutoff_us + offset;
constexpr Time transit = 1'000, snapshot_at = cutoff_us + 5'000;
constexpr engine::udp::Endpoint server{engine::udp::loopback, 4040};
Time local_time = cutoff_us - 250'000;
std::optional<Time> arrival;
Bytes packet;
unsigned probes{};
bool acknowledged{};
}  // namespace

namespace engine::udp {
Time now() {
    return local_time;
}
SocketSet::SocketSet(std::size_t, Endpoint) {}
SocketSet::~SocketSet() = default;
int SocketSet::receive_buffer_bytes(std::size_t) const {
    return 8192;
}

void SocketSet::send(std::size_t local, Endpoint to, std::span<const std::uint8_t> data) const {
    const auto msg = decode(data);
    if (local || to != server || !msg || arrival)
        throw std::logic_error("unexpected client datagram");
    if (const auto* join = std::get_if<Join>(&*msg)) {
        packet  = encode(Start{join->nonce, join->id, epoch, Policy::strict});
        arrival = now() + transit;
    } else if (const auto* probe = std::get_if<ClockProbe>(&*msg)) {
        if (probe->session != epoch || probe->id != 1 || probe->client_send != now())
            throw std::logic_error("incorrect clock probe");
        if (++probes == 1) return;  // Lose the first probe.
        const Time at_server = now() + transit + offset;
        packet               = encode(ClockReply{*probe, at_server, at_server});
        arrival              = now() + 2 * transit;
    } else if (const auto* input = std::get_if<Input>(&*msg)) {
        if (probes < 2 || input->session != epoch || input->tick != 1 ||
            input->move != siege::Movement{1, 1, 1} ||
            now() != cutoff_us - 2 * 1'000'000 / siege::tick_rate)
            throw std::logic_error("input missed the translated two-tick lead");
        packet  = encode(epoch, siege::Snapshot{1, {{1, 410, -2465}}}).front();
        arrival = snapshot_at;
    } else if (const auto* ack = std::get_if<Ack>(&*msg)) {
        if (ack->session != epoch || ack->tick != 1 || ack->id != 1 || now() != snapshot_at)
            throw std::logic_error("incorrect snapshot ACK");
        acknowledged = true;
    } else {
        throw std::logic_error("unexpected message type");
    }
}

std::optional<Datagram> SocketSet::receive_until(Time deadline) {
    if (!arrival || *arrival >= deadline) {
        local_time = deadline;
        return {};
    }
    local_time = *arrival;
    arrival.reset();
    return Datagram{0, server, packet, now()};
}
}  // namespace engine::udp

int main(int argc, char** argv) try {
    if (argc != 3) throw std::invalid_argument("expected replay and trace paths");
    experiment::ClientOptions options;
    options.server   = server.address;
    options.port     = server.port;
    options.replay   = argv[1];
    options.trace    = argv[2];
    const int result = experiment::run_clients(options);
    if (!acknowledged) throw std::logic_error("missing snapshot ACK");
    return result;
} catch (const std::exception& e) {
    std::cerr << "shifted clock: " << e.what() << '\n';
    return 1;
}
