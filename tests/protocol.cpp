#include "siege/protocol.h"

#include <iostream>
#include <stdexcept>

#define CHECK(...)                                                  \
    do {                                                            \
        if (!(__VA_ARGS__)) {                                       \
            std::cerr << "Protocol failed at " << __LINE__ << '\n'; \
            return 1;                                               \
        }                                                           \
    } while (false)

int main() {
    using namespace siege;
    using namespace siege::wire;
    constexpr Time epoch = 100'000;
    {
        constexpr auto format = SnapshotFormat::delta8;
        CHECK(!baseline_tick(1) && !baseline_tick(2) && !baseline_tick(3));
        CHECK(baseline_tick(4) == 1 && !baseline_tick(11));
        CHECK(baseline_tick(13) == 1 && baseline_tick(14) == 11);
        auto anchor = spawn_state(577);
        anchor.tick = 1;
        auto moved  = anchor;
        moved.tick  = 13;
        moved.players[0].x += 600;
        moved.players[1].z -= 600;
        auto next    = anchor;
        next.tick    = 11;
        auto key     = encode(epoch, anchor, format);
        auto changes = encode(epoch, moved, format, &anchor);
        CHECK(key.size() == 3 && changes.size() == 2);
        CHECK(changes[0].size() == 1186 && changes[1].size() == 36);
        auto part = [](const Bytes& packet) { return std::get<Fragment>(*decode(packet)); };
        Assembler client(epoch, 577);
        CHECK(!client.receive(part(changes[0])));
        CHECK(!client.receive(part(key[2])) && !client.receive(part(key[0])));
        CHECK(!client.receive(part(changes[1])) && !client.latest());
        CHECK(client.receive(part(key[1])) && *client.latest() == anchor);
        // Tick 11 can arrive before a tick still relative to tick 1.
        for (const auto& packet : encode(epoch, next, format))
            (void)client.receive(part(packet));
        CHECK(*client.latest() == next);
        CHECK(!client.receive(part(changes[1])));
        CHECK(client.receive(part(changes[0])) && *client.latest() == moved);
        CHECK(client.verified(part(changes[0])));
        auto truncated = changes[1];
        truncated.pop_back();
        CHECK(!decode(truncated));
        auto rejects = [&](const Snapshot* base) {
            try {
                (void)encode(epoch, moved, format, base);
            } catch (const std::invalid_argument&) {
                return true;
            }
            return false;
        };
        CHECK(rejects(nullptr) && rejects(&next));
        moved.players[0].x += 40;
        CHECK(rejects(&anchor));
        moved.players[0].x -= 41;
        CHECK(rejects(&anchor));
        moved.tick = 14;
        moved.players[0].x -= 599;
        auto corrupt = encode(epoch, moved, format, &next);
        corrupt[0][34] ^= 1;
        CHECK(!client.receive(part(corrupt[0])));
        try {
            (void)client.receive(part(corrupt[1]));
            CHECK(false);
        } catch (const std::runtime_error&) {
            CHECK(client.latest()->tick == 13);
        }
    }
    CHECK(cutoff(epoch, 61) == epoch + 1'000'000);
    const auto input = encode(Input{epoch, 42, {7, -1, 1}});
    CHECK(input == Bytes{'S', 'G', 1, 3, 0, 0, 0,  0, 0, 1, 0x86, 0xa0, 0,
                         0,   0,   0, 0, 0, 0, 42, 0, 0, 0, 7,    6});
    const auto parsed = std::get<Input>(*decode(input));
    CHECK(parsed.session == epoch && parsed.tick == 42 && parsed.move == Movement{7, -1, 1});
    constexpr ClockProbe probe{epoch, 4, 900'000};
    const auto reply = encode(ClockReply{probe, 20, 39});
    CHECK(std::get<ClockProbe>(*decode(encode(probe))) == probe);
    const auto clock = std::get<ClockReply>(*decode(reply));
    CHECK(clock.probe == probe && clock.server_receive == 20 && clock.server_send == 39);
    CHECK(!decode(encode(ClockProbe{epoch, 0, 900'000})));
    CHECK(!decode(encode(ClockReply{probe, 81, 80})));
    for (auto bytes : {input, encode(Join{8, 1, 4, 60}), encode(Start{8, 1, epoch, Policy::strict}),
                       encode(Ack{epoch, 7, 1}), encode(probe), reply}) {
        CHECK(decode(bytes));
        for (unsigned n = 0; n < bytes.size(); ++n)
            CHECK(!decode(std::span(bytes).first(n)));
        bytes[2] = 2;
        CHECK(!decode(bytes));
        bytes[2] = 1;
        bytes.push_back(0);
        CHECK(!decode(bytes));
    }
    auto bad   = input;
    bad.back() = 9;
    CHECK(!decode(bad));
    CHECK(!decode(encode(Join{8, 5, 4, 60})));

    InputBuffer pending(epoch, 2);
    CHECK(pending.accept({epoch, 2, {2, 1, 0}}, epoch - 2));
    CHECK(!pending.accept({epoch, 2, {2, -1, 0}}, epoch - 2));
    CHECK(!pending.accept({epoch, 1, {2, 1, 0}}, epoch));  // Cutoff is exclusive.
    CHECK(!pending.accept({epoch, 1, {3}}, epoch - 2));
    CHECK(!pending.accept({epoch, 1, {1, 2, 0}}, epoch - 2));
    CHECK(!pending.accept({epoch + 1, 1, {1}}, epoch - 2));
    CHECK(!pending.accept({epoch, input_window + 1, {1}}, epoch - 2));
    CHECK(pending.accept({epoch, 1, {1, 0, -1}}, epoch - 1));
    auto batch = pending.seal();
    CHECK(pending.first_received() == epoch - 1);
    CHECK(batch[0] == Movement{1, 0, -1} && batch[1] == Movement{2} && pending.missing() == 1);
    CHECK(!pending.accept({epoch, 1, {2}}, epoch - 1));
    batch = pending.seal();
    CHECK(pending.first_received() == epoch - 2);
    CHECK(batch[0] == Movement{1} && batch[1] == Movement{2, 1, 0});
    for (unsigned t = 3; t <= input_window + 2; ++t) {
        pending.seal();
        CHECK(pending.missing() == 2 && !pending.first_received());
    }

    for (auto format :
         {SnapshotFormat::full32, SnapshotFormat::grid16_fixed, SnapshotFormat::grid16}) {
        const auto capacity = format == SnapshotFormat::grid16 ? 288u : 144u;
        for (auto n : {1u, 144u, 145u, 288u, 289u, max_players}) {
            World world(n);
            Snapshot state{7, {world.players().begin(), world.players().end()}};
            auto parts = encode(epoch, state, format);
            if (format == SnapshotFormat::full32) CHECK(parts == encode(epoch, state));
            CHECK(parts.size() == (n + capacity - 1) / capacity);
            Assembler reader(epoch, n);
            Assembler other(epoch + 1, n);
            for (auto i = parts.size(); i-- > 0;) {
                const auto& bytes = parts[i];
                CHECK(bytes.size() <= 1200 && !decode(std::span(bytes).first(bytes.size() - 1)));
                auto part = std::get<Fragment>(*decode(bytes));
                CHECK(part.format == format && part.index == i && !other.receive(part));
                auto complete = reader.receive(part);
                CHECK(!reader.receive(part));  // Duplicate cannot complete a partial snapshot.
                if (i)
                    CHECK(!complete);
                else
                    CHECK(complete && *complete == state);
            }
            Assembler corrupt(epoch, n);
            parts.back().back() ^= 1;
            bool failed = false;
            try {
                for (auto& bytes : parts)
                    (void)corrupt.receive(std::get<Fragment>(*decode(bytes)));
            } catch (const std::runtime_error&) {
                failed = true;
            }
            CHECK(failed);
        }
    }
    constexpr auto compact = SnapshotFormat::grid16;
    const Snapshot edge{1, {{1, -5, 10}, {2, -63750, 63750}}};
    auto packed = encode(epoch, edge, compact).front();
    CHECK(packed[3] == 8 && packed.size() == 42);
    CHECK(Bytes(packed.begin() + 34, packed.end()) ==
          Bytes{0xff, 0xff, 0, 2, 0xce, 0x32, 0x31, 0xce});
    Assembler limits(epoch, 2);
    auto outside   = packed;
    outside.back() = 0xcf;
    CHECK(!limits.receive(std::get<Fragment>(*decode(outside))));
    const auto exact = limits.receive(std::get<Fragment>(*decode(packed)));
    CHECK(exact && *exact == edge);
    for (int mm : {-63755, -1, 1, 63755, 327680}) {
        try {
            (void)encode(epoch, Snapshot{1, {{1, 0, mm}}}, compact);
            CHECK(false);
        } catch (const std::invalid_argument&) {
        }
    }
    // A valid checksum and slot do not make fragments with different layouts compatible.
    auto mixed       = spawn_state(289);
    mixed.tick       = 1;
    const auto small = encode(epoch, mixed, compact);
    const auto fixed = encode(epoch, mixed, SnapshotFormat::grid16_fixed);
    Assembler combined(epoch, 289);
    CHECK(!combined.receive(std::get<Fragment>(*decode(small.front()))));
    CHECK(!combined.receive(std::get<Fragment>(*decode(fixed.back()))));
    auto result = combined.receive(std::get<Fragment>(*decode(small.back())));
    CHECK(result && *result == mixed);
    CHECK(!combined.verified(std::get<Fragment>(*decode(fixed.front()))));
    // A missed snapshot can arrive after its successor and restore the interpolation pair.
    Assembler replica(epoch, 1);
    auto deliver = [&](Tick tick) {
        const auto packets = encode(epoch, Snapshot{tick, {{1, int(tick), 0}}});
        return replica.receive(std::get<Fragment>(*decode(packets.front())));
    };
    CHECK(deliver(1) && deliver(3));
    CHECK(!replica.previous() && replica.latest()->tick == 3);
    CHECK(deliver(2));
    CHECK(replica.previous()->tick == 2 && replica.latest()->tick == 3);
    CHECK(deliver(4));
    CHECK(replica.previous()->tick == 3 && replica.latest()->tick == 4);
}
