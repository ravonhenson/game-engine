#include "playback.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <sstream>

#define CHECK(...)                                                                \
    do {                                                                          \
        if (!(__VA_ARGS__)) {                                                     \
            std::cerr << "Failed at line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                             \
        }                                                                         \
    } while (false)

int main() {
    using namespace battlefield;
    siege::World world(2);
    std::stringstream stream;
    stream << "BREACH1 2 8 7\n";
    const siege::Movement walk[] = {{1, 0, 1}, {2, 0, -1}};
    const auto initial           = world.snapshot();
    siege::PublishedSnapshot first;
    for (unsigned i = 0; i < 8; ++i) {
        CHECK(world.step(walk));
        if (i == 0) first = world.snapshot();
        stream << "71 " << i + 1 << ' ' << world.checksum() << '\n';
    }
    siege::Replay trace(stream);
    const Recording view(trace);
    CHECK(view.checksum() == world.checksum() && view.ticks() == 8 && view.seed() == 7);
    CHECK(view.bytes() == 9 * 2 * sizeof(siege::Player));
    std::array<engine::Instance, 2> units;
    // Two retained frames suffice for live presentation even after the world has advanced.
    for (double alpha : {0., .5, 1.}) {
        std::array<engine::Instance, 2> live;
        CHECK(interpolate(*initial, *first, alpha, live));
        view.sample(alpha / siege::tick_rate, units);
        for (unsigned i = 0; i < live.size(); ++i) {
            CHECK(live[i].position.z == units[i].position.z && live[i].pose == units[i].pose);
            CHECK(live[i].yaw == units[i].yaw && live[i].model == i);
            CHECK(live[i].object_id == units[i].object_id && units[i].object_id.value == i + 1);
        }
    }
    auto malformed              = *first;
    malformed.players.back().id = 1;
    units[0].pose               = 1234;
    CHECK(!interpolate(*initial, malformed, .5, units));
    CHECK(!interpolate(*initial, *initial, .5, units));
    CHECK(!interpolate(*first, *initial, .5, units));
    CHECK(!interpolate(*first, *world.snapshot(), .5, units));
    CHECK(!interpolate(*initial, *first, .5, std::span(units).first(1)));
    for (double alpha : {-1., 1.1, std::numeric_limits<double>::quiet_NaN()})
        CHECK(!interpolate(*initial, *first, alpha, units));
    CHECK(units[0].pose == 1234);
    // Seek in both directions. Sampling never steps or filters the verified recording.
    for (int i : {0, 1, 16, 3, 4, 7, 8, -2, 30}) {
        view.sample(i / 120., units);
        const float z = 2.5f - .025f * std::clamp(i, 0, 16);
        CHECK(std::abs(units[0].position.z + z) < 1e-5f);
        CHECK(std::abs(units[1].position.z - z) < 1e-5f);
        CHECK(units[0].pose < frames && units[1].pose < frames);
        CHECK(units[0].pose != units[1].pose && units[0].model == 0 && units[1].model == 1);
    }
    CHECK(view.checksum() == world.checksum());
    try {
        view.sample(0, std::span(units).first(1));
        CHECK(false);
    } catch (const std::invalid_argument&) {
    }
    std::istringstream broken("BREACH1 2 1 7\n71 1 42\n");
    try {
        siege::Replay mismatch(broken);
        const Recording invalid(mismatch);
        CHECK(false);
    } catch (const std::runtime_error&) {
    }
    siege::World standing(2);
    const siege::Movement idle[] = {{1}, {2}};
    CHECK(standing.step(idle));
    std::stringstream wait;
    wait << "BREACH1 2 1 1\n44 1 " << standing.checksum();
    siege::Replay rest(wait);
    Recording(rest).sample(0, units);
    CHECK(units[0].pose >= frames && units[1].pose >= frames);
    const auto poses = gait();
    CHECK(poses.size() == 2 * frames * joints);
    for (const auto& transform : poses) {
        for (auto value : transform)
            CHECK(std::isfinite(value));
        CHECK(transform[15] == 1);
    }
    // Knees inherit the hip motion. Adjacent phases move the two legs in opposition.
    const unsigned stride = frames / 4 * joints;
    CHECK(poses[stride + 6][6] * poses[stride + 8][6] < 0);
    CHECK(poses[stride + 9] != poses[stride + 8]);
    CHECK(poses[stride + 6] != poses[stride + frames * joints + 6]);
    const Recording generated(7, 60, 37);
    std::array<engine::Instance, 7> crowd;
    for (auto rate : {24, 60, 144}) {
        for (int i = 0; i <= rate; ++i)
            generated.sample(double(i) / rate, crowd);
        CHECK(crowd.back().model == 0);
        const auto last = crowd[6];
        generated.sample(1, crowd);
        CHECK(last.position.x == crowd[6].position.x && last.pose == crowd[6].pose);
    }
}
