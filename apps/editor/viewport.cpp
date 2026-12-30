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
float& channel(Vec3& value, int axis) {
    return axis == 0 ? value.x : axis == 1 ? value.y : value.z;
}

float length(const DebugView& view, Vec3 p) {
    const auto delta = p + view.camera.position * (-1);
    return 156.f * dot(delta, camera_basis(view.camera.yaw, view.camera.pitch).forward) /
           (view.size.y * view_focal_length);
}

// Translation follows world axes. For scale and rotation, show the axis of the
// local parameter that actually changes, including the orientation of its parent.
std::optional<ImVec2> endpoint(const DebugView& view, const Hierarchy& tree, const Object& object,
                               Tool tool, int axis) {
    const auto& world = tree.at(object.id).world;
    const Vec3 p      = affine::origin(world);
    Vec3 d            = axes[axis];
    if (tool == Tool::scale || (tool == Tool::rotate && axis == 0)) d = affine::column(world, axis);
    if (tool == Tool::rotate && axis > 0) {
        const float z = object.pose().rotation.z * radians;
        if (axis == 1) d = {-std::sin(z), std::cos(z), 0};
        d = affine::vector(tree.at(object.parent).world, d);
    }
    return view.project(p + d * (length(view, p) / std::sqrt(dot(d, d))));
}
void icon(ImDrawList* list, ImVec2 center, const Object& object) {
    list->AddCircleFilled(center, 12, dark);
    if (object.components.contains("Camera")) {
        list->AddRectFilled({center.x - 7, center.y - 4}, {center.x + 2, center.y + 4},
                            IM_COL32_WHITE, 1);
        list->AddTriangleFilled({center.x + 2, center.y}, {center.x + 7, center.y - 4},
                                {center.x + 7, center.y + 4}, IM_COL32_WHITE);
    } else if (object.components.contains("Sun") || object.components.contains("PointLight") ||
               object.components.contains("SpotLight")) {
        list->AddCircleFilled(center, 4, amber);
        for (int i = 0; i < 8; ++i) {
            const float a = i * std::numbers::pi_v<float> / 4;
            auto at       = [&](float r) {
                return ImVec2(center.x + r * std::cos(a), center.y + r * std::sin(a));
            };
            list->AddLine(at(6), at(8), amber, 1.4f);
        }
    } else {
        list->AddQuad({center.x, center.y - 7}, {center.x + 7, center.y}, {center.x, center.y + 7},
                      {center.x - 7, center.y}, IM_COL32(110, 209, 245, 255), 1.7f);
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
    if (keys.pressed(K::F)) {
        if (const auto* obj = scene.find(selected)) {
            const auto box = picking_.bounds(*obj, Hierarchy(scene));
            float distance = 3;
            for (int i = 0; i < 3; ++i) {
                const auto edge = affine::column(box, i);
                distance        = std::max(distance, 2 * std::sqrt(dot(edge, edge)));
            }
            eye.position = affine::origin(box) + axis * (-distance);
        }
    }
}

std::optional<Pose> Viewport::interact(const Scene& scene, bool blocked) {
    const DebugView view{eye};
    const auto mouse = ImGui::GetMousePos();
    if (!ImGui::IsMouseDown(0)) cancel();
    if (blocked || !ImGui::IsMousePosValid()) return {};
    if (ImGui::IsMouseClicked(0)) {
        const Hierarchy tree(scene);
        if (const auto* object = scene.find(selected)) {
            const Vec3 center = affine::origin(tree.at(selected).world);
            auto pivot        = view.project(center);
            for (int i = 0; pivot && i < 3; ++i) {
                auto q = endpoint(view, tree, *object, tool, i);
                if (!q || distance(*pivot, *q) < 6) continue;
                ImVec2 d{q->x - pivot->x, q->y - pivot->y};
                const float s = ((mouse.x - pivot->x) * d.x + (mouse.y - pivot->y) * d.y) /
                                (d.x * d.x + d.y * d.y);
                if (distance(*q, mouse) > 11 &&
                    (s < .2f || s > 1 ||
                     distance(mouse, {pivot->x + s * d.x, pivot->y + s * d.y}) > 6))
                    continue;
                axis_           = i;
                start_          = object->pose();
                world_start_    = center;
                parent_inverse_ = tree.at(object->parent).inverse;
                mouse_          = mouse;
                direction_      = d;
                return {};
            }
        }
        if (guides)
            for (const auto& object : scene.objects) {
                if (object.components.contains("Mesh")) continue;
                auto q = view.project(affine::origin(tree.at(object.id).world));
                if (q && distance(mouse, *q) < 13) {
                    selected = object.id;
                    return {};
                }
            }
        selected = picking_.pick(scene, tree, eye.position, view.direction(mouse));
    }
    if (axis_ < 0) return {};
    const auto [x, y] = direction_;
    const float delta = ((mouse.x - mouse_.x) * x + (mouse.y - mouse_.y) * y) / (x * x + y * y);
    auto snapped      = [&](float value, float step) {
        return snap ? std::round(value / step) * step : value;
    };
    Pose p = start_;
    if (tool == Tool::move) {
        auto world = world_start_;
        auto& v    = channel(world, axis_);
        v          = snapped(v + delta * length(view, world_start_), move_step);
        // Apply only the world delta, keeping the original values exact for an unmoved handle.
        p.position = start_.position + affine::vector(parent_inverse_, world + world_start_ * (-1));
        for (int i = 0; i < 3; ++i)
            channel(p.position, i) = std::clamp(channel(p.position, i), -10000.f, 10000.f);
    } else if (tool == Tool::scale) {
        auto& v = channel(p.scale, axis_);
        v       = std::clamp(snapped(v + delta, scale_step), .01f, 1000.f);
    } else {
        auto& v = channel(p.rotation, axis_);
        v       = std::fmod(snapped(v + delta * 90, rotate_step), 360.f);
    }
    return p;
}

void Viewport::draw(const Scene& scene, const Hierarchy& tree) {
    const DebugView view{eye};
    auto* list = ImGui::GetBackgroundDrawList();
    for (const auto& object : scene.objects) {
        const auto position = affine::origin(tree.at(object.id).world);
        auto p              = view.project(position);
        if (!p) continue;
        if (guides && !object.components.contains("Mesh")) icon(list, *p, object);
        if (object.id != selected) continue;
        if (object.components.contains("Mesh")) view.box(picking_.bounds(object, tree), amber);
        for (int i = 0; i < 3; ++i) {
            const auto q = endpoint(view, tree, object, tool, i);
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
