// The light-space rejection test has no device or external asset dependency.
#include "vulkan/shadow_tile.h"

#include <cmath>
#include <iostream>
#include <numbers>

#define CHECK(...)                                                                    \
    do {                                                                              \
        if (!(__VA_ARGS__)) {                                                         \
            std::cerr << "Shadow bounds line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                                 \
        }                                                                             \
    } while (false)

int main() {
    using namespace engine;
    Lighting light;
    light.sun_direction    = {0, 0, 3};
    light.shadow_center    = {-10, 20, 0};
    light.shadow_extent    = 10;
    light.cascaded_shadows = true;
    const Camera eye{{30, 5, 0}, std::numbers::pi_v<float> / 2};
    const gpu::ShadowTile nearTile(light, eye, 0, 1024), midTile(light, eye, 1, 1024),
        outerTile(light, eye, 2, 1024);
    const auto identity = affine::identity;
    // Projected centers are (30.8,5), (32,5), (-10,20). The first tile has
    // a texel pitch of 4/1024. Keep points that snapping could move inside.
    for (const float sign : {-1.f, 1.f}) {
        CHECK(!nearTile.excludes(identity, {30.8f + sign * 2.0018f, 5, 0}, {}));
        CHECK(nearTile.excludes(identity, {30.8f + sign * 2.02f, 5, 0}, {}));
        CHECK(!midTile.excludes(identity, {32 + sign * 5, 5, sign * 1000}, {}));
        CHECK(midTile.excludes(identity, {32, 5 + sign * 5.1f, 0}, {}));
        CHECK(!outerTile.excludes(identity, {-10, 20 + sign * 10, 0}, {}));
        CHECK(outerTile.excludes(identity, {-10 + sign * 10.1f, 20, 0}, {}));
    }

    // Offset local center, negative scale, shear and a large translation.
    // The projected x interval touches 0 even though the center is outside.
    auto model = model_matrix({200004, 20, 0}, {-2, 1, 1}, 0);
    model[4]   = 2;
    CHECK(!outerTile.excludes(model, {100000, 0, 0}, {1, 1, 0}));
    model[12] += 20;
    CHECK(outerTile.excludes(model, {100000, 0, 0}, {1, 1, 0}));

    light.cascaded_shadows = false;
    light.shadow_center    = {};
    for (float side : {-1.f, 1.f}) {
        light.sun_direction = {0, side, 0};
        const gpu::ShadowTile pole(light, eye, 0, 2048);
        CHECK(!pole.excludes(identity, {0, 1000, 0}, {}));
        CHECK(pole.excludes(identity, {0, 0, 11}, {}));
        // A normalization difference could flip the shader's up vector.
        light.sun_direction = {std::sqrt(1.f - .99f * .99f), side * .99f, 0};
        const gpu::ShadowTile ambiguous(light, eye, 0, 2048);
        CHECK(!ambiguous.excludes(identity, {100, 0, 100}, {}));
    }
    light.sun_direction = {1, 0, 1};
    const gpu::ShadowTile diagonal(light, eye, 0, 2048);
    CHECK(!diagonal.excludes(identity, {1000, 0, 1000}, {}));
    CHECK(diagonal.excludes(identity, {8, 0, -8}, {}));
}
