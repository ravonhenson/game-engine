#include <cmath>
#include <numbers>

#include "ui.h"
#include "workspace.h"

namespace editor {
namespace fs = std::filesystem;
using namespace ui;
namespace {
void star(ImDrawList* draw, ImVec2 p, bool start, bool hover) {
    const auto ink =
        start ? IM_COL32(255, 191, 65, 255) : ImGui::GetColorU32(hover ? paper : muted);
    ImVec2 outline[10];
    for (int i = 0; i < 10; ++i) {
        const float angle = std::numbers::pi_v<float> * (i * .2f - .5f);
        const float r     = i % 2 ? 4.f : 8.f;
        outline[i]        = {p.x + std::cos(angle) * r, p.y + std::sin(angle) * r};
    }
    if (start)
        for (int i = 0; i < 10; ++i)
            draw->AddTriangleFilled(p, outline[i], outline[(i + 1) % 10], ink);
    draw->AddPolyline(outline, 10, ink, ImDrawFlags_Closed, 1.3f);
}
}  // namespace

bool Workspace::change_scene(const SceneRequest& request, Unsaved unsaved) {
    if (play_) return false;
    const auto old_path = doc_.path();
    action([&] {
        if (request.create)
            doc_.create_scene(request.path.string(), *request.create, unsaved);
        else
            doc_.open_scene(request.path, unsaved);
    });
    if (!problem_.empty()) return false;

    views_.insert_or_assign(old_path, SceneView{viewport_.eye, selection(), collapsed_});
    viewport_.cancel();
    if (request.create != SceneTemplate::copy) {
        // Drop meshes and textures from the previous scene, including CPU picking data.
        view_.refresh();
        viewport_.refresh();
        auto it = views_.find(doc_.path());
        if (it != views_.end()) {
            viewport_.eye      = it->second.eye;
            viewport_.selected = scene().find(it->second.selected) ? it->second.selected : 0;
            collapsed_         = it->second.collapsed;
        } else {
            viewport_.eye      = project_view::scene_camera(scene(), Hierarchy(scene()));
            viewport_.selected = scene().objects.empty() ? 0 : scene().objects.back().id;
            collapsed_.clear();
        }
    }
    notice_       = (request.create ? "Created " : "Opened ") + doc_.path().filename().string();
    check_files_  = 0;
    reveal_scene_ = true;
    return true;
}

void Workspace::new_scene(SceneTemplate type) {
    if (play_) return;
    template_        = type;
    new_scene_popup_ = true;
    scene_name_[0]   = 0;
    problem_.clear();
}

void Workspace::scene_dialog() {
    constexpr auto title = "New scene";
    if (new_scene_popup_) {
        ImGui::OpenPopup(title);
        new_scene_popup_ = false;
    }
    ImGui::SetNextWindowSize({390, 0});
    if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    caption("SCENE NAME");
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(-1);
    const bool enter =
        ImGui::InputTextWithHint("##scene", "Name in scenes/", scene_name_, sizeof(scene_name_),
                                 ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::Spacing();
    if (ImGui::RadioButton("Blank", template_ == SceneTemplate::blank))
        template_ = SceneTemplate::blank;
    ImGui::SameLine();
    if (ImGui::RadioButton("Starter", template_ == SceneTemplate::starter))
        template_ = SceneTemplate::starter;
    ImGui::SameLine();
    if (ImGui::RadioButton("Copy current", template_ == SceneTemplate::copy))
        template_ = SceneTemplate::copy;
    ImGui::TextDisabled("%s", template_ == SceneTemplate::copy
                                  ? "Save edits to a new file and leave the original alone."
                              : template_ == SceneTemplate::starter
                                  ? "Start with the camera, sun, ground and spinning cube."
                                  : "Start with an empty scene.");
    ImGui::Separator();
    const bool copy = template_ == SceneTemplate::copy;
    ImGui::BeginDisabled(!*scene_name_);
    const bool submit = button(copy ? "Save copy" : "Create", 108, true);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (button("Cancel", 90) || ImGui::IsKeyPressed(ImGuiKey_Escape) || next_ == Next::close) {
        problem_.clear();
        ImGui::CloseCurrentPopup();
    } else if ((enter || submit) && *scene_name_) {
        const SceneRequest request{scene_name_, template_};
        if (doc_.dirty() && !copy) {
            pending_scene_ = request;
            ImGui::CloseCurrentPopup();
        } else if (change_scene(request)) {
            ImGui::CloseCurrentPopup();
        }
    }
    if (!problem_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, warning);
        ImGui::TextWrapped("%s", problem_.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::EndPopup();
}

void Workspace::scenes_panel() {
    const float height = scenes_height();
    const float y      = ImGui::GetIO().DisplaySize.y - bottom - height;
    begin("Project scenes", {0, y}, {left_, height}, panel);
    auto* draw = ImGui::GetWindowDrawList();
    draw->AddLine({0, y}, {left_, y}, ImGui::GetColorU32(line), 2);
    ImGui::SetCursorPosY(10);
    const auto p = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("##expand", {left_ - 100, 28}))
        scenes_collapsed_ = !scenes_collapsed_;
    const auto ink = ImGui::GetColorU32(ImGui::IsItemHovered() ? paper : muted);
    if (scenes_collapsed_)
        draw->AddTriangleFilled({p.x, p.y + 9}, {p.x, p.y + 19}, {p.x + 7, p.y + 14}, ink);
    else
        draw->AddTriangleFilled({p.x, p.y + 12}, {p.x + 10, p.y + 12}, {p.x + 5, p.y + 18}, ink);
    ImGui::PushFont(nullptr, 12);
    draw->AddText({p.x + 16, p.y + 8}, ink, "SCENES");
    ImGui::PopFont();
    ImGui::SameLine(left_ - 78);
    ImGui::BeginDisabled(bool(play_));
    if (button("+ New", 64)) new_scene(SceneTemplate::blank);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("New scene (Cmd+N) or save a copy (Cmd+Shift+S)");
    if (!scenes_collapsed_) {
        ImGui::BeginChild("Scene files", {-1, 88});
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 2});
        for (const auto& file : scenes_) {
            const auto full    = doc_.project().root / file;
            const bool current = doc_.path() == full;
            const bool startup = doc_.project().scene == full;
            auto display       = file;
            if (*file.begin() == "scenes") display = file.lexically_relative("scenes");
            display.replace_extension();
            ImGui::PushID(file.generic_string().c_str());
            const auto row    = ImGui::GetCursorScreenPos();
            const float width = ImGui::GetContentRegionAvail().x - 28;
            if (ImGui::Selectable("##switch", current, 0, {width, 27}) && !current)
                pending_scene_ = SceneRequest{file, {}};
            if (current && reveal_scene_) {
                ImGui::SetScrollHereY(.5f);
                reveal_scene_ = false;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", file.generic_string().c_str());
            auto* list       = ImGui::GetWindowDrawList();
            const auto color = ImGui::GetColorU32(current ? accent : paper);
            list->AddRect({row.x + 8, row.y + 8}, {row.x + 21, row.y + 19}, color, 2, 0, 1.3f);
            list->AddLine({row.x + 8, row.y + 11}, {row.x + 21, row.y + 11}, color);
            list->PushClipRect({row.x, row.y}, {row.x + width - 3, row.y + 27}, true);
            list->AddText({row.x + 29, row.y + 6}, color, display.generic_string().c_str());
            list->PopClipRect();
            ImGui::SameLine();
            if (ImGui::InvisibleButton("##startup", {28, 27}) && !startup) {
                action([&] {
                    doc_.set_start_scene(file);
                    notice_ = "Startup scene  /  " + display.string();
                });
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(
                    "%s", startup ? "Starts when the project opens" : "Set as startup scene");
            star(list, {row.x + width + 14, row.y + 13}, startup, ImGui::IsItemHovered());
            ImGui::PopID();
        }
        ImGui::PopStyleVar();
        ImGui::EndChild();
        ImGui::PushFont(nullptr, 12);
        ImGui::TextDisabled("%s", play_ ? "Stop to switch scenes" : "Star sets startup scene");
        ImGui::PopFont();
    }
    ImGui::EndDisabled();
    ImGui::End();
}
}  // namespace editor
