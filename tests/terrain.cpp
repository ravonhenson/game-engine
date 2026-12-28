#include "engine/terrain.h"

#include <algorithm>
#include <iostream>
#include <limits>

#define CHECK(...)                                                                \
    do {                                                                          \
        if (!(__VA_ARGS__)) {                                                     \
            std::cerr << "Failed at line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                             \
        }                                                                         \
    } while (false)
int main() {
    using namespace engine;
    using namespace terrain;
    Settings s{.erosion = 0};
    Heightmap base(s), other(s);
    CHECK(valid(min_settings) && valid(max_settings));
    CHECK(!valid({.frequency = std::numeric_limits<float>::quiet_NaN()}));
    CHECK(!valid({.erosion = -1}));
    for (int i = 0; i < side; i += 4)
        for (int j = 0; j < side; j += 4)
            CHECK(base.vertex(i, j).y == other.vertex(i, j).y);
    s.erosion = 18;
    other.generate(s);
    double diff = 0, total = 0;
    for (int i = 0; i < side; ++i)
        for (int j = 0; j < side; ++j) {
            float d = base.vertex(i, j).y - other.vertex(i, j).y;
            diff += std::abs(d);
            total += d;
        }
    CHECK(diff > .1 && std::abs(total) < .001);
    CHECK(other.sculpt(0, 0, 1.5f, 2));
    CHECK(other.edits()[index(48, 48)] == 2 && other.edits()[index(51, 48)] == 0);
    s.seed += 1;
    base.generate(s);
    other.generate(s);
    CHECK(other.height(0, 0) == base.height(0, 0) + 2);
    for (auto x : {-24.f, -5.08f, 0.f, .24f, 15.95f, 24.f}) {
        const float h = other.height(x, .32f);
        auto hit      = other.intersect({x, 20, .32f}, {0, -1, 0});
        CHECK(hit && std::abs(hit->y - h) < .0001f);
    }
    CHECK(!other.intersect({30, 20, 0}, {0, -1, 0}));
    CHECK(!other.intersect({0, 20, 0}, {0, 1, 0}));
    Grid edits{};
    edits.front() = -max_offset;
    edits.back()  = max_offset;
    CHECK(other.set_edits(edits) && other.edits() == edits);
    edits.front() = 0;
    edits.back()  = std::numeric_limits<float>::quiet_NaN();
    CHECK(!other.set_edits(edits) && other.edits().front() == -max_offset);
    edits.back() = max_offset + 1;
    CHECK(!other.set_edits(edits) && other.edits().back() == max_offset);
}
