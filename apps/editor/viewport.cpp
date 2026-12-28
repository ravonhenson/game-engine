#include "viewport.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "scene_view.h"

namespace editor {
using namespace engine;
using namespace engine::project;
namespace {
constexpr std::array<Vec3, 3> axes{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
constexpr ImU32 colors[]{IM_COL32(255, 99, 86, 255), IM_COL32(100, 226, 141, 255),
                         IM_COL32(87, 159, 255, 255)};
constexpr ImU32 amber = IM_COL32(255, 181, 77, 255);
constexpr ImU32 dark  = IM_COL32(11, 17, 26, 220);
float distance(ImVec2 a, ImVec2 b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}
Mat4 matrix(const Pose& p) {
    return model_matrix(Transform{p.position, project_view::rotation(p.rotation), p.scale});
}
float& channel(Vec3& value, int axis) {
    return axis == 0 ? value.x : axis == 1 ? value.y : value.z;
}

float length(const DebugView& view, Vec3 p) {
    const auto delta = p + view.camera.position * (-1);
    return 156.f * dot(delta, camera_basis(view.camera.yaw, view.camera.pitch).forward) /
           (view.size.y * view_focal_length);
}

// Transform the ray into the same local unit box used by the renderer.
std::optional<float> hit(const Pose& pose, Vec3 origin, Vec3 direction, bool sphere) {
    const auto m     = matrix(pose);
    const Vec3 delta = origin + pose.position * (-1);
    float lo = view_near, hi = view_far;
    float a = 0, b = 0, c = -.25f;
    for (int i : {0, 4, 8}) {
        const Vec3 axis{m[i], m[i + 1], m[i + 2]};
        const float k = 1 / dot(axis, axis);
        const float p = dot(delta, axis) * k, d = dot(direction, axis) * k;
        if (sphere) {
            a += d * d;
            b += p * d;
            c += p * p;
            continue;
        }
        if (std::abs(d) < 1.e-7f) {
            if (std::abs(p) > .5f) return {};
        } else {
            const float l = (-.5f - p) / d, h = (.5f - p) / d;
            lo = std::max(lo, std::min(l, h));
            hi = std::min(hi, std::max(l, h));
        }
    }
    if (sphere) {
        const float disc = b * b - a * c;
        if (disc < 0 || !(a > 0)) return {};
        lo = std::max(lo, (-b - std::sqrt(disc)) / a);
        hi = std::min(hi, (-b + std::sqrt(disc)) / a);
    }
    if (lo > hi) return {};
    return lo;
}

std::optional<ImVec2> endpoint(const DebugView& view, Vec3 p, int axis) {
    return view.project(p + axes[axis] * length(view, p));
}
void icon(ImDrawList* list, ImVec2 center, bool camera) {
    list->AddCircleFilled(center, 12, dark);
    if (camera) {
        list->AddRectFilled({center.x - 7, center.y - 4}, {center.x + 2, center.y + 4},
                            IM_COL32_WHITE, 1);
        list->AddTriangleFilled({center.x + 2, center.y}, {center.x + 7, center.y - 4},
                                {center.x + 7, center.y + 4}, IM_COL32_WHITE);
    } else {
        list->AddCircleFilled(center, 4, amber);
        for (int i = 0; i < 8; ++i) {
            const float a = i * std::numbers::pi_v<float> / 4;
            auto at       = [&](float r) {
                return ImVec2(center.x + r * std::cos(a), center.y + r * std::sin(a));
            };
            list->AddLine(at(6), at(8), amber, 1.4f);
        }
    }
}
}  // namespace

void Viewport::navigate(const Input& keys, float seconds, const Scene& scene) {
    using K = Key;
    if (keys.pressed(K::C)) eye = project_view::home;
    const auto look = keys.drag(MouseButton::Right);
    const FlyCamera flight{.speed = 5, .fast_speed = 15, .normalize_diagonal = true};
    flight.move(eye,
                {.forward = AxisBinding{K::W, K::S}.read(keys),
                 .right   = AxisBinding{K::D, K::A}.read(keys),
                 .up      = AxisBinding{K::E, K::Q}.read(keys),
                 .look_x  = look.x,
                 .look_y  = look.y,
                 .fast    = keys.held(K::Shift)},
                seconds);
    const auto axis = camera_basis(eye.yaw, eye.pitch).forward;
    eye.position    = eye.position + axis * std::clamp(keys.scroll() * .45f, -3.f, 3.f);
    if (keys.pressed(K::F))
        for (const auto& obj : scene.objects)
            if (obj.id == selected) {
                const Vec3 k = obj.pose().scale;
                eye.position = obj.pose().position +
                               axis * (-std::max({3.f, 2.f * k.x, 2.f * k.y, 2.f * k.z}));
            }
}

std::optional<Pose> Viewport::interact(const Scene& scene, bool blocked) {
    const DebugView view{eye};
    const auto mouse = ImGui::GetMousePos();
    if (!ImGui::IsMouseDown(0)) cancel();
    if (blocked || !ImGui::IsMousePosValid()) return {};
    if (ImGui::IsMouseClicked(0)) {
        for (const auto& object : scene.objects) {
            if (object.id != selected) continue;
            const auto& pose = object.pose();
            auto pivot       = view.project(pose.position);
            if (!pivot) break;
            for (int i = 0; i < 3; ++i) {
                auto q = endpoint(view, pose.position, i);
                if (!q || distance(*pivot, *q) < 6) continue;
                ImVec2 d{q->x - pivot->x, q->y - pivot->y};
                const float s = ((mouse.x - pivot->x) * d.x + (mouse.y - pivot->y) * d.y) /
                                (d.x * d.x + d.y * d.y);
                if (distance(*q, mouse) > 11 &&
                    (s < .2f || s > 1 ||
                     distance(mouse, {pivot->x + s * d.x, pivot->y + s * d.y}) > 6))
                    continue;
                axis_      = i;
                start_     = pose;
                mouse_     = mouse;
                direction_ = d;
                return {};
            }
        }
        selected   = 0;
        float best = view_far;
        for (const auto& object : scene.objects) {
            auto m = object.get<MeshRenderer>("Mesh");
            if (m && m->visible) {
                auto t = hit(object.pose(), eye.position, view.direction(mouse),
                             m->shape == 1 && !*m->model.path);
                if (t && *t < best) {
                    best     = *t;
                    selected = object.id;
                }
            } else if (guides) {
                auto q = view.project(object.pose().position);
                if (q && distance(mouse, *q) < 13) {
                    selected = object.id;
                    break;
                }
            }
        }
    }
    if (axis_ < 0) return {};
    const auto [x, y] = direction_;
    const float delta = ((mouse.x - mouse_.x) * x + (mouse.y - mouse_.y) * y) / (x * x + y * y);
    Pose p            = start_;
    if (tool == Tool::move) {
        float& v = channel(p.position, axis_);
        v        = std::clamp(v + delta * length(view, p.position), -10000.f, 10000.f);
    } else if (tool == Tool::scale) {
        float& v = channel(p.scale, axis_);
        v        = std::clamp(v + delta, .01f, 1000.f);
    } else {
        float& v = channel(p.rotation, axis_);
        v        = std::fmod(v + delta * 90, 360.f);
    }
    return p;
}

void Viewport::draw(const Scene& scene) const {
    const DebugView view{eye};
    auto* list = ImGui::GetBackgroundDrawList();
    for (const auto& object : scene.objects) {
        const auto& pose = object.pose();
        auto p           = view.project(pose.position);
        if (!p) continue;
        if (guides && !object.components.contains("Mesh"))
            icon(list, *p, object.components.contains("Camera"));
        if (object.id != selected) continue;
        if (object.components.contains("Mesh")) view.box(matrix(pose), amber);
        for (int i = 0; i < 3; ++i) {
            const auto q = endpoint(view, pose.position, i);
            if (!q) continue;
            const auto color = axis_ == i ? IM_COL32_WHITE : colors[i];
            list->AddLine(*p, *q, dark, 5);
            list->AddLine(*p, *q, color, 2.6f);
            if (tool == Tool::scale)
                list->AddRectFilled({q->x - 9, q->y - 9}, {q->x + 9, q->y + 9}, color, 2);
            else {
                list->AddCircleFilled(*q, 10, color);
                if (tool == Tool::rotate) list->AddCircle(*q, 13, color, 24, 1.5f);
            }
            list->AddText({q->x - 5, q->y - 8}, dark, i == 0 ? "X" : i == 1 ? "Y" : "Z");
        }
        list->AddCircleFilled(*p, 5, IM_COL32_WHITE);
    }
}
}  // namespace editor
