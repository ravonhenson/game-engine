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
    {
        DeliveryWindow window(session, 80, 3, Policy::strict);
        auto frame = spawn_state(80);
        frame.tick = 1;
        (void)window.publish(frame);
        for (unsigned i = 1; i <= 78; ++i)
            if (i != 3 && i != 37) CHECK(window.acknowledge({session, 1, i}, session));
        CHECK(window.early_repairs(2, 0, 0).players.empty());
        auto early = window.early_repairs(2, 5, 1);
        CHECK(early.frame->tick == 1 && early.players == std::vector<unsigned>{36});
        const auto post = window.repairs(2, 0);
        CHECK(post.size() == 1 && post[0].players == std::vector<unsigned>{2, 78, 79});
        frame.tick = 2;
        (void)window.publish(frame);
        for (unsigned i = 1; i <= 80; ++i)
            if (i != 37 && i != 5) CHECK(window.acknowledge({session, 2, i}, cutoff(session, 2)));
        // A repeat offender keeps the ordinary retry path. Age two is still eligible.
        CHECK(window.early_repairs(3, 0, 8).players == std::vector<unsigned>{4});
        const auto again = window.repairs(3, 0);
        CHECK(again.size() == 3 && again[1].frame->tick == 2 &&
              again[1].players == std::vector<unsigned>{36});
        CHECK(again[2].frame->tick == 1 && again[2].players == std::vector<unsigned>{36});
    }
    {
        DeliveryWindow jitter(session, 32, 6, Policy::strict);
        auto frame = spawn_state(32);
        for (Tick t = 1; t <= 6; ++t) {
            frame.tick = t;
            (void)jitter.publish(frame);
            for (unsigned i = 1; i <= 32; ++i)
                if (!(t == 1 && i == 16) && !((t <= 2 || t == 6) && i == 17))
                    CHECK(jitter.acknowledge({session, t, i}, cutoff(session, t)));
            // An adjacent pair is probably in flight. Even when all ACKs
            // arrive by the ordinary pass, remember the earlier delay.
            const auto pass = jitter.early_repairs(t + 1, 0, 8);
            CHECK(pass.players.empty());
            for (unsigned i : {16, 17})
                CHECK(jitter.acknowledge({session, t, i}, cutoff(session, t + 1)));
            CHECK(jitter.repairs(t + 1, 0).empty());
        }
    }
    const Time expiry = cutoff(session, 1 + retries + 1);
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

    // Resends go first to players who are usually on time, and a first attempt goes
    // before a second. Players whose ACKs keep missing the first resend come last.
    DeliveryWindow window(session, 5, 4, Policy::strict);
    auto crowd = spawn_state(5);
    auto send  = [&](Tick tick) {
        crowd.tick = tick;
        return window.publish(crowd).tick == tick;
    };
    auto ack = [&](Tick tick, PlayerId id) {
        return window.acknowledge({session, tick, id}, cutoff(session, tick) + 1);
    };
    using Players = std::vector<unsigned>;
    // Players 4 and 5 are late from the start. Player 2 loses tick 1.
    CHECK(send(1) && window.repairs(1, 0).empty() && ack(1, 1) && ack(1, 3) && send(2));
    auto passes = window.repairs(2, 0);
    CHECK(passes.size() == 1 && passes[0].frame->tick == 1);
    CHECK(passes[0].players == Players{1, 3, 4});
    // Player 3 now loses tick 2. Its first attempt precedes every other resend.
    CHECK(ack(2, 1) && ack(2, 2) && send(3));
    passes = window.repairs(3, 4);
    CHECK(passes.size() == 4);
    CHECK(passes[0].frame->tick == 2 && passes[0].players == Players{2});
    CHECK(passes[1].frame->tick == 1 && passes[1].players == Players{1});
    CHECK(passes[2].frame->tick == 2 && passes[2].players == Players{4, 3});
    CHECK(passes[3].frame->tick == 1 && passes[3].players == Players{4, 3});
    // An occasional on-time ACK does not make a slow client look reliable.
    CHECK(ack(3, 1) && ack(3, 2) && ack(3, 3) && ack(3, 4) && send(4));
    passes = window.repairs(4, 0);
    CHECK(passes.size() == 3 && passes[0].frame->tick == 2 && passes[0].players == Players{2});
    CHECK(passes[1].frame->tick == 3 && passes[1].players == Players{4});
    CHECK(passes[2].frame->tick == 2 && passes[2].players == Players{3, 4});
    // Three late ACKs fade after eight on-time ones, down to a single step.
    DeliveryWindow later(session, 2, 20, Policy::strict);
    auto pair = spawn_state(2);
    for (Tick t = 1; t <= 13; ++t) {
        pair.tick = t;
        CHECK(later.publish(pair).tick == t);
        passes = later.repairs(t, 0);
        CHECK(later.acknowledge({session, t, 1}, cutoff(session, t) + 1));
        if (t > 3 && t < 12) CHECK(later.acknowledge({session, t, 2}, cutoff(session, t) + 1));
    }
    // Only tick 12 is outstanding, for the client that used to be slow.
    CHECK(passes.size() == 1 && passes[0].players == Players{1});
}
