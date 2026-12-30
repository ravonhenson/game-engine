#include "engine/overlay.h"

#include <algorithm>
#include <cfloat>
#include <cstdlib>
#include <filesystem>
#include <numbers>

#include "overlay_renderer.h"

namespace engine {
Overlay::Overlay(Engine& app) {
    IMGUI_CHECKVERSION();
    context_.reset(ImGui::CreateContext());
    ImGui::SetCurrentContext(context_.get());
    auto& io         = ImGui::GetIO();
    io.IniFilename   = nullptr;
    io.LogFilename   = nullptr;
#ifdef _WIN32
    const auto* root = std::getenv("SystemRoot");
    const auto font = std::filesystem::path(root ? root : "C:/Windows") / "Fonts/arial.ttf";
#else
    const std::filesystem::path font = "/System/Library/Fonts/Supplemental/Arial.ttf";
#endif
    if (std::filesystem::exists(font)) io.Fonts->AddFontFromFileTTF(font.string().c_str(), 16);
    renderer_ = std::make_unique<OverlayRenderer>(app, context_.get());
}
Overlay::~Overlay() = default;

void Overlay::begin(const Input& input, float seconds) {
    ImGui::SetCurrentContext(context_.get());
    auto& io         = ImGui::GetIO();
    const auto mouse = input.pointer();
    io.DisplaySize   = {std::max(1.f, mouse.width), std::max(1.f, mouse.height)};
    io.DeltaTime     = std::clamp(seconds, .0001f, .1f);
    io.AddFocusEvent(mouse.focused);
    if (!input.text().empty()) io.AddInputCharactersUTF8(input.text().c_str());
    if (input.scroll()) io.AddMouseWheelEvent(0, input.scroll());
    io.AddKeyEvent(ImGuiMod_Shift, input.held(Key::Shift));
    const bool select_all = io.WantTextInput && input.shortcut(Key::A);
    const bool undo = io.WantTextInput && (input.shortcut(Key::Z) || input.shifted_shortcut(Key::Z));
    io.AddKeyEvent(io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl, select_all || undo);
    io.AddKeyEvent(ImGuiKey_A, select_all);
    io.AddKeyEvent(ImGuiKey_Z, undo);
    auto key = [&](Key from, ImGuiKey to) {
        if (input.pressed(from)) io.AddKeyEvent(to, true);
        io.AddKeyEvent(to, input.held(from));
    };
    key(Key::Backspace, ImGuiKey_Backspace);
    key(Key::Delete, ImGuiKey_Delete);
    key(Key::Enter, ImGuiKey_Enter);
    key(Key::Escape, ImGuiKey_Escape);
    key(Key::Left, ImGuiKey_LeftArrow);
    key(Key::Right, ImGuiKey_RightArrow);
    key(Key::Up, ImGuiKey_UpArrow);
    key(Key::Down, ImGuiKey_DownArrow);
    io.AddMousePosEvent(mouse.focused ? mouse.x : -FLT_MAX, mouse.focused ? mouse.y : -FLT_MAX);
    for (auto button : {MouseButton::Left, MouseButton::Right}) {
        if (input.pressed(button)) io.AddMouseButtonEvent(int(button), true);
        io.AddMouseButtonEvent(int(button), input.held(button));
    }
    renderer_->begin();
    ImGui::NewFrame();
}

bool Overlay::wants_keyboard() const {
    ImGui::SetCurrentContext(context_.get());
    return ImGui::GetIO().WantCaptureKeyboard;
}
bool Overlay::wants_mouse() const {
    ImGui::SetCurrentContext(context_.get());
    return ImGui::GetIO().WantCaptureMouse;
}
void Overlay::end() {
    ImGui::Render();
    renderer_->submit(ImGui::GetDrawData());
}

std::optional<ImVec2> DebugView::project(Vec3 world) const {
    const auto basis = camera_basis(camera.yaw, camera.pitch);
    const auto delta = world + camera.position * -1;
    const auto z     = dot(delta, basis.forward);
    if (z < camera.nearest || z > camera.farthest) return {};
    const float scale = .5f * size.y * view_focal_length / z;
    return ImVec2{.5f * size.x + scale * dot(delta, basis.right),
                  .5f * size.y - scale * dot(delta, basis.up)};
}

Vec3 DebugView::direction(ImVec2 pixel) const {
    const auto basis  = camera_basis(camera.yaw, camera.pitch);
    const float scale = 2 / (size.y * view_focal_length);
    return basis.forward + basis.right * ((pixel.x - .5f * size.x) * scale) +
           basis.up * ((.5f * size.y - pixel.y) * scale);
}

void DebugView::line(Vec3 a, Vec3 b, ImU32 color, float width) const {
    const auto start = project(a), finish = project(b);
    if (start && finish) ImGui::GetBackgroundDrawList()->AddLine(*start, *finish, color, width);
}
void DebugView::box(Vec3 low, Vec3 high, ImU32 color) const {
    box(model_matrix((low + high) * .5f, high + low * (-1), 0), color);
}
void DebugView::box(const Mat4& m, ImU32 color) const {
    Vec3 corners[8];
    for (int i = 0; i < 8; ++i) {
        Vec3 p{m[12], m[13], m[14]};
        for (int axis = 0; axis < 3; ++axis) {
            const auto j = axis * 4;
            p            = p + Vec3{m[j], m[j + 1], m[j + 2]} * ((i & (1 << axis)) ? .5f : -.5f);
        }
        corners[i] = p;
        for (int bit : {1, 2, 4})
            if (i & bit) line(corners[i ^ bit], p, color);
    }
}
void DebugView::sphere(Vec3 center, float radius, ImU32 color) const {
    for (int axis = 0; axis < 3; ++axis) {
        Vec3 previous{};
        for (int i = 0; i <= 32; ++i) {
            const auto angle = i * (2 * std::numbers::pi_v<float> / 32);
            const float x = radius * std::cos(angle), y = radius * std::sin(angle);
            const auto point = center + (axis == 0   ? Vec3{x, y, 0}
                                         : axis == 1 ? Vec3{0, x, y}
                                                     : Vec3{x, 0, y});
            if (i) line(previous, point, color);
            previous = point;
        }
    }
}
void DebugView::label(Vec3 anchor, const char* text, ImU32 color) const {
    if (auto p = project(anchor)) {
        auto* draw     = ImGui::GetBackgroundDrawList();
        const auto dim = ImGui::CalcTextSize(text);
        const ImVec2 start{p->x - dim.x * .5f - 9, p->y - dim.y - 32};
        draw->AddLine(*p, {p->x, p->y - 18}, color, 1.5f);
        draw->AddRectFilled(start, {start.x + dim.x + 18, p->y - 18}, IM_COL32(2, 4, 7, 228), 5);
        draw->AddText({start.x + 9, start.y + 7}, color, text);
    }
}
}  // namespace engine
