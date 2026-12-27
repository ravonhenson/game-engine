#include <algorithm>
#include <stdexcept>
#include <thread>

#include "engine/udp.h"

namespace {
void check(bool ok) {
    if (!ok) throw std::runtime_error("unexpected UDP batch result");
}
}  // namespace

int main() {
    using namespace engine::udp;
    SocketSet sender(2), receivers(2);
    std::array<std::uint8_t, max_payload> payload{};
    std::array<Outbound, max_send_batch + 1> packets;
    for (unsigned i = 0; i < packets.size(); ++i) {
        payload[i] = i;
        packets[i] = {{loopback, receivers.port(i % 2)}, std::span(payload).subspan(i)};
    }
    check(!receivers.try_receive(1));
    sender.send(1, packets[1].to, packets[1].bytes);
    check(!receivers.try_receive(0));
    // sendto can return before macOS makes the loopback packet readable.
    const auto stop = now() + 1'000'000;
    auto received   = receivers.try_receive(1);
    while (!received && now() < stop) {
        std::this_thread::yield();
        received = receivers.try_receive(1);
    }
    if (!received) throw std::runtime_error("timed out waiting for loopback packet");
    check(received->local == 1 && received->from.port == sender.port(1) &&
          std::ranges::equal(received->bytes, packets[1].bytes));
    check(!receivers.try_receive(1));
    auto reject = [&](std::span<const Outbound> batch) {
        try {
            (void)sender.try_send_batch(1, batch);
        } catch (const std::invalid_argument&) {
            return;
        }
        throw std::runtime_error("accepted invalid UDP batch");
    };
    reject({});
    reject(packets);
    auto batch = std::span(packets).first(max_send_batch);
#ifdef __linux__
    check(SocketSet::supports_send_batch());
    // Invalid tail must not send a valid prefix.
    auto last            = batch.back();
    batch.back().to.port = 0;
    reject(batch);
    batch.back() = {last.to, {}};
    reject(batch);
    batch.back()      = last;
    const auto result = sender.try_send_batch(1, batch);
    check(result.status && result.sent == batch.size());
    unsigned next[]     = {0, 1};
    const auto deadline = now() + 1'000'000;
    for (unsigned i = 0; i < batch.size(); ++i) {
        auto datagram = receivers.receive_until(deadline);
        check(datagram && datagram->from == Endpoint{loopback, sender.port(1)});
        auto& index = next[datagram->local];
        check(index < batch.size() && std::ranges::equal(datagram->bytes, batch[index].bytes));
        index += 2;
    }
    check(!receivers.receive_until(now() + 5'000));
#else
    check(!SocketSet::supports_send_batch());
    const auto result = sender.try_send_batch(1, batch);
    check(!result.sent && result.status.error == std::errc::operation_not_supported);
#endif
}
