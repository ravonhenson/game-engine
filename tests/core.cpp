#include <numbers>

#include "engine/profile.h"
#include "engine/transform.h"

using namespace engine;
bool near(float a, float b) {
    return std::abs(a - b) < 1e-5f;
}
int main() {
    const auto basis = camera_basis(std::numbers::pi_v<float> / 2);
    if (!near(basis.forward.x, 1) || !near(dot(basis.forward, basis.right), 0)) return 1;
    const auto model = model_matrix({4, 5, 6}, {2, 3, 4}, std::numbers::pi_v<float> / 2);
    if (!near(model[2], -2) || !near(model[8], 4) || model[13] != 5) return 2;
    const float s = std::sqrt(.5f);
    const auto rotated = model_matrix({{4, 5, 6}, {0, s, 0, s}, {2, 3, 4}});
    for (unsigned i = 0; i < 16; ++i)
        if (!near(model[i], rotated[i])) return 8;
    const auto tipped = model_matrix({{}, {s, 0, 0, s}, {2, 3, 4}});
    if (!near(tipped[6], 3) || !near(tipped[9], -4)) return 9;
    const auto vp = view_projection({0, 0, 2}, 0, 0, 2, 1, 10);
    auto depth    = [&](float z) { return (vp[10] * z + vp[14]) / (vp[11] * z + vp[15]); };
    if (!near(depth(1), 0) || !near(depth(-8), 1) || vp[5] >= 0 || !near(2 * vp[0], -vp[5]))
        return 3;
    profile::Allocations allocations;
    allocations.acquire(16);
    allocations.acquire(7);
    allocations.release(16);
    if (allocations.count != 2 || allocations.live != 1 || allocations.bytes != 7 ||
        allocations.peak_bytes != 23)
        return 4;
    if (profile::timestamp_ms(0, 1, 0, 1) || profile::timestamp_ms(254, 2, 8, 1e6) != 4.0 ||
        profile::timestamp_ms(UINT64_MAX, 2, 64, 1e6) != 3.0)
        return 5;
    double ms = 0;
    {
        profile::Scope timer(false, ms);
    }
    if (ms != 0) return 6;
    {
        profile::Scope timer(true, ms);
    }
    return ms >= 0 ? 0 : 7;
}
