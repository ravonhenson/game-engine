#include "ui.h"

namespace editor::ui {
void theme() {
    auto& s              = ImGui::GetStyle();
    s.ItemSpacing        = {7, 8};
    s.FramePadding       = {8, 5};
    s.WindowPadding      = {14, 13};
    s.WindowBorderSize   = 0;
    s.WindowRounding     = 0;
    s.FrameRounding      = 5;
    s.GrabRounding       = 3;
    s.PopupRounding      = 6;
    s.ScrollbarSize      = 8;
    s.GrabMinSize        = 9;
    auto c               = s.Colors;
    c[ImGuiCol_WindowBg] = c[ImGuiCol_PopupBg] = panel;
    c[ImGuiCol_Text]                           = paper;
    c[ImGuiCol_TextDisabled]                   = muted;
    c[ImGuiCol_Separator] = c[ImGuiCol_Border] = line;
    c[ImGuiCol_Button] = c[ImGuiCol_FrameBg] = {.032f, .044f, .064f, 1};
    c[ImGuiCol_ButtonHovered]                = c[ImGuiCol_FrameBgHovered] =
        c[ImGuiCol_HeaderHovered]            = {.046f, .089f, .148f, 1};
    c[ImGuiCol_Header] = c[ImGuiCol_HeaderActive] = c[ImGuiCol_ButtonActive] =
        c[ImGuiCol_FrameBgActive]                 = active;
    c[ImGuiCol_SeparatorActive] = c[ImGuiCol_CheckMark] = accent;
    c[ImGuiCol_SliderGrab]                              = {.024f, .19f, .34f, 1};
    c[ImGuiCol_SliderGrabActive]                        = {.045f, .29f, .48f, 1};
}
void begin(const char* name, ImVec2 pos, ImVec2 size, ImVec4 color, bool scroll) {
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, color);
    ImGui::Begin(name, nullptr, scroll ? (flags & ~ImGuiWindowFlags_NoScrollbar) : flags);
    ImGui::PopStyleColor();
}
void label(const char* text, ImVec4 color, float size) {
    ImGui::PushFont(nullptr, size);
    ImGui::TextColored(color, "%s", text);
    ImGui::PopFont();
}
void caption(const char* text) {
    label(text, muted, 12);
}
bool button(const char* text, float width, bool on) {
    if (on) {
        ImGui::PushStyleColor(ImGuiCol_Button, active);
        ImGui::PushStyleColor(ImGuiCol_Text, accent);
    }
    const bool clicked = ImGui::Button(text, {width, 28});
    if (on) ImGui::PopStyleColor(2);
    return clicked;
}
}  // namespace editor::ui
