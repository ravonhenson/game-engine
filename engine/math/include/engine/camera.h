#pragma once

#include <algorithm>
#include <cmath>
#include <limits>

#include "engine/math.h"

namespace engine {
struct Camera {
    Vec3 position;
    float yaw = 0, pitch = 0;  // radians, zero looks down -Z
    // Raise both together. Depth is precise near the first and coarse near the second.
    float nearest = view_near, farthest = view_far;
    float focal_length = view_focal_length;  // cotangent of half the vertical field of view
};

// Directional axes are rates. Look deltas are accumulated over the frame.
struct CameraMotion {
    float forward = 0, right = 0, up = 0;
    float look_x = 0, look_y = 0;
    bool fast = false;
};

struct FlyCamera {
    static constexpr float unlimited = std::numeric_limits<float>::infinity();
    float speed = 3, fast_speed = 7, sensitivity = .004f;
    bool normalize_diagonal = false;
    Vec3 min{-unlimited, -unlimited, -unlimited};
    Vec3 max{unlimited, unlimited, unlimited};

    void move(Camera& eye, CameraMotion motion, float seconds) const {
        eye.yaw += motion.look_x * sensitivity;
        eye.pitch = std::clamp(eye.pitch - motion.look_y * sensitivity, -1.5f, 1.5f);
        // Travel parallel to the ground even when looking up or down.
        const auto basis = camera_basis(eye.yaw);
        float distance   = (motion.fast ? fast_speed : speed) * seconds;
        if (normalize_diagonal) distance /= std::max(1.f, std::hypot(motion.forward, motion.right));
        auto& p = eye.position;
        p       = p +
            (basis.forward * motion.forward + basis.right * motion.right + Vec3{0, motion.up, 0}) *
                distance;
        p.x = std::clamp(p.x, min.x, max.x);
        p.y = std::clamp(p.y, min.y, max.y);
        p.z = std::clamp(p.z, min.z, max.z);
    }
};
}  // namespace engine
