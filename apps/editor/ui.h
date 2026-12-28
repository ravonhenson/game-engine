#pragma once
#include <imgui.h>

namespace editor::ui {
inline constexpr ImVec4 paper{.82f, .88f, .97f, 1}, muted{.32f, .4f, .51f, 1},
    accent{.21f, .72f, .98f, 1}, active{.032f, .119f, .22f, 1}, panel{.014f, .019f, .03f, 1},
    strip{.009f, .012f, .019f, 1}, line{.048f, .061f, .087f, 1}, green{.19f, .84f, .53f, 1},
    warning{1, .46f, .16f, 1};
constexpr float top = 54, bottom = 31;
inline constexpr auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                              ImGuiWindowFlags_NoSavedSettings |
                              ImGuiWindowFlags_NoBringToFrontOnFocus;
void theme();
void begin(const char* name, ImVec2 pos, ImVec2 size, ImVec4 color = panel, bool scroll = false);
void caption(const char* label);
bool button(const char* text, float width = 0, bool on = false);
void label(const char* text, ImVec4 color = paper, float size = 14);
}  // namespace editor::ui
