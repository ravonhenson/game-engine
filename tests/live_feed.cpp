#include <cmath>
#include <iostream>
#include <stdexcept>

#include "client.h"
#include "engine/udp.h"
#include "live_controls.h"

#define CHECK(...)                                                   \
    do {                                                             \
        if (!(__VA_ARGS__)) {                                        \
            std::cerr << "Live feed failed at " << __LINE__ << '\n'; \
            return 1;                                                \
        }                                                            \
    } while (false)

using namespace siege;

int main(int argc, char** argv) {
    constexpr wire::Time session = 1'000'000;
    battlefield::LiveFeed feed(1, 12);
    battlefield::LiveControls controls;
    engine::Camera camera{{0, 1, 3}};
    engine::Input keys;
    using engine::Key;
    if (argc == 3) {
        // The UDP test supplies a seeded two-player trace. Override the local
        // input with a straight retreat, away from the other player.
        experiment::ClientOptions opt;
        opt.replay = argv[1];
        opt.port   = std::stoi(argv[2]);
        keys.set(Key::Up, true);
        CHECK(controls.read(keys, feed, camera, .016f) && feed.manual());
        if (opt.replay == "--single")
            CHECK(!experiment::run_player(opt, 2, 12, feed));
        else
            CHECK(!experiment::run_clients(opt, &feed));
        const auto frame = feed.frame(engine::udp::now(), 0, false);
        CHECK(frame.local.confirmed == 12 && frame.local.position == Player{1, 375, -3100});
        CHECK(frame.latest && frame.latest->players[0] == frame.local.position);
        return 0;
    }

    // The other player vacates a blocked position. The confirmed movement was
    // 50 mm further than predicted and the two pending inputs must be replayed.
    const Snapshot spawn{0, {{1, 0, 0}, {2, 500, 0}}};
    Predictor p(1, spawn);
    for (unsigned t = 1; t <= 3; ++t)
        p.submit(t, {1, 1, 0});
    CHECK(p.status().position.x == 0);
    CHECK(p.reconcile({1, {{1, 50, 0}, {2, 600, 0}}}));
    auto status = p.status();
    CHECK(status.confirmed == 1 && status.sent == 3 && status.position.x == 100);
    CHECK(status.error_mm == 50 && status.corrections == 1 && status.replayed == 2);
    CHECK(!p.reconcile(spawn) && p.status().position == status.position);
    CHECK(p.reconcile({3, {{1, 150, 0}, {2, 700, 0}}}));
    CHECK(p.status().position.x == 150 && p.status().sent == p.status().confirmed);
    CHECK(p.status().corrections == 2 && p.status().peak_mm == 50);
    bool rejected = false;
    try {
        p.submit(5, {1, 1, 0});
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    CHECK(rejected && p.status().sent == 3);
    p.submit(4, {1, -1, 0});
    rejected = false;
    try {
        p.reconcile({4, {{1, 0, 0}, {2, 10, 0}}});
    } catch (const std::invalid_argument&) {
        rejected = true;
    }
    CHECK(rejected && p.status().confirmed == 3);
    p.submit(5, {1, -1, 0});
    CHECK(p.status().position.x == 50);
    CHECK(p.reconcile({4, {{1, 100, 0}, {2, 700, 0}}}));
    CHECK(p.status().position.x == 50);

    Predictor stalled(1, spawn);
    for (unsigned t = 1; t <= Predictor::capacity + 2; ++t)
        stalled.submit(t, {1, -1, 0});
    CHECK(stalled.status().suspended);
    CHECK(stalled.reconcile({1, spawn.players}) && stalled.status().suspended);
    CHECK(stalled.reconcile({2, spawn.players}) && !stalled.status().suspended);
    CHECK(stalled.status().position.x == -int(Predictor::capacity) * 50);

    // In the absence of other movers the same rules must hold at walls and boundaries.
    World single(1);
    Predictor exact(1, *single.snapshot());
    for (unsigned i = 0; i < 1800; ++i) {
        Movement m{1, i < 150 ? 1 : 0, i >= 150 && i < 300 ? 1 : -1};
        exact.submit(i + 1, m);
        CHECK(single.step({&m, 1}));
        CHECK(exact.status().position == single.players()[0]);
        if (i % 3 == 2) CHECK(exact.reconcile(*single.snapshot()));
    }
    CHECK(!exact.status().corrections);

    World world(2);
    auto initial = world.snapshot();
    feed.begin(session, initial);
    CHECK(!feed.frame(session, 2, true).holding);
    CHECK(feed.frame(session + 25000, 2, true).holding);
    std::array<PublishedSnapshot, 4> states;
    keys.set(Key::W, true);
    CHECK(controls.read(keys, feed, camera, .016f));
    CHECK(camera.position.z < 3 && !controls.follow && !feed.manual());
    keys.begin_frame();
    keys.set(Key::W, false);
    for (auto key : {Key::F, Key::Up, Key::H, Key::I, Key::P})
        keys.set(key, true);
    CHECK(controls.read(keys, feed, camera, .016f) && controls.follow && feed.manual());
    CHECK(!controls.predicted && !controls.smooth && !controls.overlay);
    for (unsigned i = 1; i <= 3; ++i) {
        if (i > 1) {
            keys.begin_frame();
            keys.set(Key::Space, i == 2);
            CHECK(controls.read(keys, feed, camera, .016f) && !feed.manual());
        }
        const auto move = feed.command(i, {1, 0, 1});
        CHECK(move.dz == (i == 1 ? -1 : 1));
        const Movement commands[] = {move, {2, 0, -1}};
        CHECK(world.step(commands));
        states[i] = world.snapshot();
    }
    feed.verified(states[1], session + 1000);
    feed.verified(states[3], session + 35000);
    auto frame = feed.frame(session + 40000, 2, true);  // playhead 1.4
    CHECK(frame.holding && frame.lower == states[1] && !frame.upper);
    CHECK(frame.latest == states[3]);
    std::array<engine::Instance, 2> units;
    frame.sample(units, true);
    CHECK(units[1].pose < battlefield::frames && std::abs(units[1].position.z - 2.45f) < 1e-5f);
    feed.verified(states[2], session + 39000);
    frame = feed.frame(session + 40000, 2, true);
    CHECK(!frame.holding && frame.lower == states[1] && frame.upper == states[2]);
    CHECK(std::abs(frame.alpha - .4) < 1e-6 && frame.latest == states[3]);
    CHECK(frame.local.confirmed == 3 && frame.received == session + 35000);
    const auto checksum = world.checksum();
    CHECK(feed.command(4, {1, 1, 0}).dx == 1);
    frame = feed.frame(session + 40000, 2, true);
    frame.sample(units, true);
    CHECK(std::abs(units[1].position.z - 2.43f) < 1e-5f);
    CHECK(std::abs(units[0].position.x - .425f) < 1e-5f);
    frame.sample(units, false);
    CHECK(std::abs(units[0].position.x - .375f) < 1e-5f);
    CHECK(feed.frame(session + 40000, 2, false).lower == states[3]);
    CHECK(feed.frame(session + 110000, 2, true).holding);
    keys.begin_frame();
    keys.set(Key::Right, true);
    CHECK(controls.read(keys, feed, camera, .016f) && feed.manual());
    keys.lose_focus();
    CHECK(controls.read(keys, feed, camera, .016f));
    CHECK(feed.command(5, {1, 0, 1}).dz == 0);
    feed.frame(session + 40000, 2, true).sample(units, true);
    CHECK(units[0].pose >= battlefield::frames);
    for (unsigned i = 6; i <= 12; ++i)
        feed.command(i, {1, 0, 0});
    feed.verified(std::make_shared<const Snapshot>(12, states[3]->players), session + 190000);
    const auto done = feed.frame(session + 400000, 8, true);
    CHECK(done.lower->tick == 12 && !done.holding);
    CHECK(world.checksum() == checksum && initial->players.front().z == -2500);
}
