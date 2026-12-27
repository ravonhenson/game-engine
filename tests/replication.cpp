#include "siege/replication.h"

#include <iostream>
#include <stdexcept>

#define CHECK(...)                                                     \
    do {                                                               \
        if (!(__VA_ARGS__)) {                                          \
            std::cerr << "Replication failed at " << __LINE__ << '\n'; \
            return 1;                                                  \
        }                                                              \
    } while (false)

int main() {
    using namespace siege;
    using namespace siege::wire;
    constexpr Time session = 123'456;
    const Time expiry      = cutoff(session, 1 + retries + 1);
    CHECK(expiry == session + 50'000);
    for (unsigned ticks : {1, 3, 4}) {
        DeliveryWindow deliveries(session, 2, ticks, Policy::strict);
        const Ack ack{session, 1, 1};
        CHECK(!deliveries.complete());
        CHECK(!deliveries.acknowledge(ack, session));
        const auto& first = deliveries.publish({1, {{1, 0, 0}, {2, 0, 0}}});
        CHECK(!deliveries.acknowledge({session, 0, 1}, session));
        CHECK(!deliveries.acknowledge({session, 2, 1}, session));
        CHECK(!deliveries.acknowledge({session + 1, 1, 1}, session));
        CHECK(!deliveries.acknowledge({session, 1, 0}, session));
        CHECK(!deliveries.acknowledge({session, 1, 3}, session));
        CHECK(!deliveries.acknowledge(ack, session - 1));
        CHECK(!deliveries.repair(1, 1));
        CHECK(deliveries.repair(2, 1) == &first);
        CHECK(deliveries.repair(3, 2) == &first);
        CHECK(!deliveries.repair(4, 3));
        for (Tick t = 2; t <= std::min(ticks, 3u); ++t) {
            CHECK(deliveries.publish({t, {{1, 0, 0}, {2, 0, 0}}}).tick == t);
            for (PlayerId id : {1, 2})
                CHECK(deliveries.acknowledge({session, t, id}, cutoff(session, t)));
        }
        CHECK(deliveries.acknowledge(ack, expiry - 1));
        CHECK(deliveries.acknowledge(ack, expiry - 1));
        CHECK(first.acknowledged[0] && !first.acknowledged[1]);
        CHECK(!deliveries.acknowledge({session, 1, 2}, expiry));
        CHECK(!deliveries.acknowledge({session, 1, 2}, expiry + 1));
        if (ticks == 4) {
            const auto& reused = deliveries.publish({4, {{1, 0, 0}, {2, 0, 0}}});
            CHECK(!deliveries.acknowledge(ack, expiry - 1));
            CHECK(!reused.acknowledged[0]);
            CHECK(deliveries.acknowledge({session, 4, 1}, expiry));
            CHECK(deliveries.acknowledge({session, 4, 2}, expiry));
        }
        CHECK(!deliveries.acknowledge({session, 1, 2}, session + 70'000));
        CHECK(deliveries.acknowledged() == 2 * ticks - 1);
        CHECK(!deliveries.complete());
    }
    for (auto policy : {Policy::strict, Policy::eventual}) {
        DeliveryWindow deliveries(session, 1, 2, policy);
        CHECK(deliveries.publish({1, {{1, 0, 0}}}).tick == 1);
        const auto& last = deliveries.publish({2, {{1, 0, 0}}});
        CHECK(bool(deliveries.repair(2, 1)) == (policy == Policy::strict));
        CHECK(deliveries.repair(3, 1) == &last);
        CHECK(deliveries.repair(4, 2) == &last);
        CHECK(!deliveries.repair(4, 1));
        CHECK(!deliveries.complete());
        CHECK(deliveries.acknowledge({session, 2, 1}, cutoff(session, 5) - 1));
        CHECK(deliveries.complete() == (policy == Policy::eventual));
    }

    // A player only needs its own commands. A reordered two-part state
    // is acknowledged once on completion, then only on a repeated first part.
    constexpr auto players = group_size + 1;
    Replica replica(session, 2, players, 5);
    const auto input = replica.input(1, {2, -1, 0});
    CHECK(input.session == session && input.tick == 1 && input.move.id == 2);
    try {
        (void)replica.input(1, {1, 0, 0});
        CHECK(false);
    } catch (const std::invalid_argument&) {
    }
    Snapshot state;
    for (PlayerId id = 1; id <= players; ++id)
        state.players.push_back({id, 0, 0});
    auto publish = [&](Tick tick) {
        state.tick = tick;
        return encode(session, state);
    };
    const auto packets = publish(1);
    auto a             = std::get<Fragment>(*decode(packets.front()));
    const auto b       = std::get<Fragment>(*decode(packets.back()));
    CHECK(!replica.receive(b).ack);
    CHECK(!replica.receive(b).ack);
    auto once = replica.receive(a);
    CHECK(once.state && *once.state == state && !once.duplicate);
    CHECK(once.ack && once.ack->tick == 1 && once.ack->id == 2);
    auto again = replica.receive(a);
    CHECK(!again.state && again.duplicate && again.ack);
    CHECK(!replica.receive(b).ack);
    auto invalid = a;
    ++invalid.session;
    CHECK(!replica.receive(invalid).ack);
    invalid = a;
    ++invalid.checksum;
    CHECK(!replica.receive(invalid).ack);
    const auto next = publish(5);
    CHECK(!replica.receive(std::get<Fragment>(*decode(next.front()))).ack);
    CHECK(!replica.receive(a).ack);
    CHECK(replica.receive(std::get<Fragment>(*decode(next.back()))).state);
    CHECK(!replica.receive(a).ack);

    // Repair the first compact fragment while retaining the second.
    DeliveryWindow compact(session, 289, 1, Policy::strict, SnapshotFormat::grid16);
    auto initial      = spawn_state(289);
    initial.tick      = 1;
    const auto& frame = compact.publish(initial);
    CHECK(frame.packets.size() == 2 && frame.packets[0].size() == 1186);
    Replica player(session, 289, 289, 1);
    CHECK(!player.receive(std::get<Fragment>(*decode(frame.packets[1]))).ack);
    const auto* retry = compact.repair(2, 1);
    CHECK(retry == &frame);
    auto restored = player.receive(std::get<Fragment>(*decode(retry->packets[0])));
    CHECK(restored.ack && restored.state && *restored.state == initial);
    CHECK(compact.acknowledge(*restored.ack, cutoff(session, 2)));
    CHECK(frame.acknowledged[288] && compact.acknowledged() == 1);
}
