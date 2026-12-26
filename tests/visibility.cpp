#include "engine/visibility.h"

#include <iostream>
#include <numbers>

#define CHECK(...)                                                                \
    do {                                                                          \
        if (!(__VA_ARGS__)) {                                                     \
            std::cerr << "Failed at line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                             \
        }                                                                         \
    } while (false)

int main() {
    using namespace engine;
    const Frustum camera(view_projection({}, 0, 0, 1, 1, 10, 1));
    CHECK(camera.intersects({0, 0, -2}, .1f));
    CHECK(!camera.intersects({0, 0, 1}, .5f));
    CHECK(!camera.intersects({0, 0, -.2f}, .5f));
    CHECK(camera.intersects({0, 0, -.8f}, .5f));
    CHECK(!camera.intersects({0, 0, -11}, .5f));
    CHECK(camera.intersects({0, 0, -10.3f}, .5f));
    for (float s : {-1.f, 1.f}) {
        CHECK(!camera.intersects({0, s * 3, -2}, .1f));
        CHECK(!camera.intersects({s * 3, 0, -2}, .1f));
        CHECK(camera.intersects({s * 3, 0, -2}, 1));
    }
    const Frustum side(view_projection({1, 3, 2}, std::numbers::pi_v<float> / 2, 0, 2));
    CHECK(side.intersects({8, 3, 2}, 1));
    CHECK(!side.intersects({-8, 3, 2}, 1));
    const Occluder wall{4, 0, 64, 4.6f, 0};
    for (float s : {-1.f, 1.f}) {
        const Vec3 eye{6, 2, s * 10};
        CHECK(wall.hides(eye, {6, 1, -s * 10}, 1));
        CHECK(!wall.hides(eye, {6, 1, s * 5}, 1));
        CHECK(!wall.hides(eye, {6, 1, -s}, 1));
        CHECK(!wall.hides(eye, {6, 8, -s * 10}, 1));
        CHECK(!wall.hides(eye, {2.5f, 1, -s * 10}, 1));
        CHECK(!wall.hides(eye, {6, 1, -s * 10}, 5));
    }
    CHECK(!wall.hides({6, 1, 0}, {6, 1, -3}, 1));
}
