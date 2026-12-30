#include <algorithm>
#include <cmath>
#include <cstring>

#include "ui.h"
#include "workspace.h"

namespace editor {
using namespace ui;
namespace {
bool contains(const Scene& scene, const std::string& name) {
    return std::ranges::any_of(scene.objects,
                               [&](const Object& o) { return o.components.contains(name); });
}

void emblem(ImVec2 p) {
    auto* d = ImGui::GetWindowDrawList();
    const ImVec2 a{p.x, p.y - 12}, b{p.x + 12, p.y - 6}, c{p.x + 12, p.y + 6}, e{p.x, p.y + 13},
        f{p.x - 12, p.y + 6}, g{p.x - 12, p.y - 6}, h{p.x, p.y};
    d->AddQuadFilled(a, b, h, g, IM_COL32(127, 224, 255, 255));
    d->AddQuadFilled(g, h, e, f, IM_COL32(54, 164, 247, 255));
    d->AddQuadFilled(h, b, c, e, IM_COL32(45, 102, 221, 255));
}
void icon(const Object& o, ImVec2 p) {
    auto* d = ImGui::GetWindowDrawList();
    if (o.components.contains("Sun") || o.components.contains("PointLight") ||
        o.components.contains("SpotLight")) {
        const auto ink = IM_COL32(255, 194, 95, 255);
        d->AddCircle(p, 4, ink, 16, 1.8f);
        for (int i = 0; i < 8; ++i) {
            const float a = i * .785398f;
            auto q = [&](float r) { return ImVec2(p.x + std::cos(a) * r, p.y + std::sin(a) * r); };
            d->AddLine(q(6), q(8), ink, 1.4f);
        }
    } else if (o.components.contains("Camera")) {
        const auto ink = IM_COL32(146, 159, 255, 255);
        d->AddRect({p.x - 7, p.y - 4}, {p.x + 2, p.y + 4}, ink, 1, 0, 1.5f);
        d->AddTriangleFilled({p.x + 2, p.y}, {p.x + 7, p.y - 4}, {p.x + 7, p.y + 4}, ink);
    } else {
        const auto ink = IM_COL32(106, 211, 242, 255);
        if (!o.components.contains("Mesh"))
            d->AddQuad({p.x, p.y - 6}, {p.x + 6, p.y}, {p.x, p.y + 6}, {p.x - 6, p.y}, ink, 1.5f);
        else if (auto* m = o.get<MeshRenderer>("Mesh"); m && m->shape == 1)
            d->AddCircle(p, 6, ink, 20, 1.5f);
        else {
            const ImVec2 q[] = {{p.x, p.y - 7}, {p.x + 6, p.y - 4}, {p.x + 6, p.y + 4},
                                {p.x, p.y + 7}, {p.x - 6, p.y + 4}, {p.x - 6, p.y - 4}};
            d->AddPolyline(q, 6, ink, ImDrawFlags_Closed, 1.4f);
            for (int i : {1, 3, 5})
                d->AddLine(p, q[i], ink, 1.2f);
        }
    }
}
}  // namespace

void Workspace::header() {
    const float w = ImGui::GetIO().DisplaySize.x;
    begin("Top bar", {0, 0}, {w, top}, strip);
    emblem({27, 26});
    ImGui::SetCursorPos({51, 17});
    label("Scene", paper, 18);
    ImGui::SameLine(112);
    ImGui::SetCursorPosY(13);
    if (button("Project...")) next_ = Next::open;
    ImGui::SameLine();
    if (w > 1020) {
        ImGui::AlignTextToFramePadding();
        label(doc_.project().name.substr(0, 22).c_str(), muted);
    }
    ImGui::SetCursorPos({w * .5f - 123, 13});
    if (button(play_ ? (paused_ ? "Resume" : "Pause") : "Play", 82, !play_)) {
        if (!play_)
            start();
        else
            paused_ = !paused_;
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!play_);
    if (button("Step", 67)) single_ = true;
    ImGui::SameLine();
    if (button("Stop", 67)) stop();
    ImGui::EndDisabled();
    ImGui::SetCursorPos({w - 282, 13});
    ImGui::BeginDisabled(bool(play_));
    ImGui::BeginDisabled(!doc_.can_undo());
    if (button("Undo", 56)) doc_.undo();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!doc_.can_redo());
    if (button("Redo", 56)) doc_.redo();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (button("Reload", 63)) {
        if (doc_.dirty())
            reload_prompt_ = true;
        else
            reload();
    }
    ImGui::SameLine();
    if (button("Save", 68, true)) save();
    ImGui::EndDisabled();
    ImGui::End();

    const float center = (w + left_ - right_) * .5f;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2{6, 6});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 7);
    if (!game_view_) {
        begin("Transform tools", {center - 182, top + 13}, {364, 40}, strip);
        int i = 0;
        for (const auto name : {"Move", "Rotate", "Scale"}) {
            if (i) ImGui::SameLine();
            const Tool t = static_cast<Tool>(i++);
            if (button(name, 62, viewport_.tool == t)) viewport_.tool = t;
        }
        ImGui::SameLine();
        if (button("Snap", 63, viewport_.snap)) viewport_.snap = !viewport_.snap;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("N toggles snapping. Right-click for increments.");
        if (ImGui::BeginPopupContextItem("Snap settings")) {
            caption("SNAP INCREMENTS");
            ImGui::PushItemWidth(126);
            ImGui::SliderFloat("Move", &viewport_.move_step, .05f, 5, "%.2f units",
                               ImGuiSliderFlags_AlwaysClamp);
            ImGui::SliderFloat("Rotate", &viewport_.rotate_step, 1, 90, "%.0f deg",
                               ImGuiSliderFlags_AlwaysClamp);
            ImGui::SliderFloat("Scale", &viewport_.scale_step, .01f, 2, "%.2f",
                               ImGuiSliderFlags_AlwaysClamp);
            ImGui::PopItemWidth();
            if (button("Reset increments", -1)) {
                viewport_.move_step   = .5f;
                viewport_.rotate_step = 15;
                viewport_.scale_step  = .25f;
            }
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        if (button(play_ ? "Game" : "Guides", 74, !play_ && viewport_.guides)) {
            if (play_)
                game_view_ = true;
            else
                viewport_.guides = !viewport_.guides;
        }
        ImGui::End();
    } else {
        begin("Game camera", {center - 66, top + 13}, {132, 40}, strip);
        if (button("Scene view", 120)) game_view_ = false;
        ImGui::End();
    }
    ImGui::PopStyleVar(2);
}

void Workspace::hierarchy() {
    const float h = ImGui::GetIO().DisplaySize.y - top - bottom - scenes_height();
    begin("Hierarchy", {0, top}, {left_, h}, panel, true);
    caption("HIERARCHY");
    ImGui::SameLine(left_ - 43);
    ImGui::TextDisabled("%zu", scene().objects.size());
    ImGui::Spacing();
    const Hierarchy tree(scene());
    std::optional<std::pair<Id, Id>> drop;
    auto target = [&](Id parent) {
        if (play_ || !ImGui::BeginDragDropTarget()) return;
        if (const auto* payload = ImGui::AcceptDragDropPayload("SCENE_ENTITY"))
            drop = {{*static_cast<const Id*>(payload->Data), parent}};
        ImGui::EndDragDropTarget();
    };
    const auto root = ImGui::GetCursorScreenPos();
    ImGui::Selectable("##root", false, 0, {0, 16});
    target(0);
    ImGui::PushFont(nullptr, 16);
    ImGui::GetWindowDrawList()->AddText(root, ImGui::GetColorU32(paper),
                                        doc_.path().filename().string().c_str());
    ImGui::PopFont();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Drop here to move an entity to the scene root");
    ImGui::Separator();
    const float room = std::max(80.f, h - 188);
    ImGui::BeginChild("Rows", {-1, room});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 3});
    std::vector<std::pair<Id, int>> rows;
    auto append = [&](Id parent, int depth) {
        const auto& ids = tree.at(parent).children;
        for (auto it = ids.rbegin(); it != ids.rend(); ++it)
            rows.emplace_back(*it, depth);
    };
    append(0, 0);
    while (!rows.empty()) {
        const auto [id, depth] = rows.back();
        rows.pop_back();
        const auto& node   = tree.at(id);
        const auto& object = scene().objects[node.index];
        ImGui::PushID(int(id));
        const auto p       = ImGui::GetCursorScreenPos();
        const bool is      = id == selection();
        const float indent = std::min(depth * 16.f, left_ - 120);
        const bool group   = !node.children.empty();
        const float x      = p.x + indent;
        if (ImGui::Selectable("##object", is, 0, {0, 29})) {
            if (group && ImGui::GetMousePos().x < x + 18) {
                if (!collapsed_.erase(id)) collapsed_.insert(id);
            } else
                select(id);
        }
        if (!play_ && ImGui::BeginDragDropSource()) {
            ImGui::SetDragDropPayload("SCENE_ENTITY", &id, sizeof(id));
            ImGui::TextUnformatted(object.name.c_str());
            ImGui::TextDisabled(keep_world_ ? "Keep world transform" : "Keep local transform");
            ImGui::EndDragDropSource();
        }
        target(id);
        auto* draw = ImGui::GetWindowDrawList();
        if (group) {
            const auto ink = ImGui::GetColorU32(muted);
            if (collapsed_.contains(id))
                draw->AddTriangleFilled({x + 6, p.y + 9}, {x + 6, p.y + 19}, {x + 12, p.y + 14},
                                        ink);
            else {
                draw->AddTriangleFilled({x + 4, p.y + 12}, {x + 14, p.y + 12}, {x + 9, p.y + 18},
                                        ink);
                append(id, depth + 1);
            }
        }
        if (depth) draw->AddLine({x - 8, p.y}, {x - 8, p.y + 29}, ImGui::GetColorU32(line), 1);
        const float base = x + (group ? 16 : 0);
        icon(object, {base + 15, p.y + 14});
        draw->AddText({base + 31, p.y + 7}, ImGui::GetColorU32(is ? accent : paper),
                      object.name.c_str());
        ImGui::PopID();
    }
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::BeginDisabled(bool(play_));
    ImGui::Separator();
    if (button("+   Add entity", -1, true)) ImGui::OpenPopup("Add entity");
    if (ImGui::BeginPopup("Add entity")) {
        for (auto name :
             {"Empty", "Cube", "Sphere", "Cylinder", "Sun", "PointLight", "SpotLight", "Camera"}) {
            const bool single = schema_.types().contains(name) && schema_.type(name).unique;
            if (ImGui::MenuItem(name, nullptr, false, !single || !contains(scene(), name)))
                add(name, std::string_view(name) == "Sphere"     ? 1
                          : std::string_view(name) == "Cylinder" ? 2
                                                                 : 0);
        }
        ImGui::EndPopup();
    }
    ImGui::BeginDisabled(!can_duplicate(tree));
    if (button("Duplicate", (left_ - 35) * .55f)) duplicate();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!scene().find(selection()));
    if (button("Delete", -1)) erase();
    if (ImGui::IsItemHovered() && selection() && tree.contains(selection()) &&
        !tree.at(selection()).children.empty())
        ImGui::SetTooltip("Delete this entity and its children");
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::End();
    if (drop) reparent(drop->first, drop->second);
}

bool Workspace::widget(const std::string& key, const Property& field, Value& value) {
    const auto& name = field.name;
    ImGui::PushID(name.c_str());
    const float label_width = std::min(right_ * .33f, 104.f);
    const float width       = ImGui::GetContentRegionAvail().x;
    bool changed            = false;
    if (auto v = std::get_if<Vec3>(&value); v && !field.color) {
        label(name.c_str(), muted, 13);
        const float w = (width - 14) / 3;
        for (int i = 0; i < 3; ++i) {
            if (i) ImGui::SameLine();
            ImGui::PushID(i);
            ImGui::SetNextItemWidth(w);
            const ImVec4 axis[] = {{1, .36f, .31f, 1}, {.36f, .89f, .54f, 1}, {.38f, .66f, 1, 1}};
            ImGui::PushStyleColor(ImGuiCol_Text, axis[i]);
            changed |= ImGui::DragFloat("##axis",
                                        i == 0   ? &v->x
                                        : i == 1 ? &v->y
                                                 : &v->z,
                                        name == "Rotation" ? .5f : .025f, field.low, field.high,
                                        i == 0   ? "X %.2f"
                                        : i == 1 ? "Y %.2f"
                                                 : "Z %.2f",
                                        ImGuiSliderFlags_AlwaysClamp);
            ImGui::PopStyleColor();
            ImGui::PopID();
        }
    } else {
        ImGui::AlignTextToFramePadding();
        label(name.c_str());
        ImGui::SameLine(label_width);
        ImGui::SetNextItemWidth(-1);
        constexpr auto flags = ImGuiSliderFlags_AlwaysClamp;
        if (auto f = std::get_if<float>(&value))
            changed = ImGui::SliderFloat("##field", f, field.low, field.high, "%.2f", flags);
        else if (auto n = std::get_if<int>(&value)) {
            if (field.choices.empty())
                changed =
                    ImGui::SliderInt("##field", n, int(field.low), int(field.high), "%d", flags);
            else if (ImGui::BeginCombo("##field", field.choices.at(*n).c_str())) {
                for (size_t i = 0; i < field.choices.size(); ++i)
                    if (ImGui::Selectable(field.choices[i].c_str(), int(i) == *n)) {
                        *n      = int(i);
                        changed = true;
                    }
                ImGui::EndCombo();
            }
        } else if (auto f = std::get_if<bool>(&value))
            changed = ImGui::Checkbox("##field", f);
        else if (auto v = std::get_if<Vec3>(&value)) {
            float rgb[]{v->x, v->y, v->z};
            changed = ImGui::ColorEdit3("##color", rgb,
                                        ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_Float);
            if (changed) *v = {rgb[0], rgb[1], rgb[2]};
            ImGui::SameLine();
            ImGui::TextDisabled("%.2f  %.2f  %.2f", v->x, v->y, v->z);
        } else if (auto asset = std::get_if<Asset>(&value)) {
            if (ImGui::BeginCombo("##asset", *asset->path ? asset->path : "None")) {
                if (ImGui::Selectable("None", !*asset->path)) {
                    *asset  = {};
                    changed = true;
                }
                for (const auto& [path, stamp] : assets_) {
                    const bool model = path.ends_with(".gltf") || path.ends_with(".glb") ||
                                       path.ends_with(".emodel");
                    if (path.ends_with(".bin") || model != (name == "Model") ||
                        path.size() >= sizeof(asset->path))
                        continue;
                    if (ImGui::Selectable(path.c_str(), path == asset->path)) {
                        *asset = {};
                        std::copy(path.begin(), path.end(), asset->path);
                        changed = true;
                    }
                }
                ImGui::EndCombo();
            }
        }
    }
    ImGui::PopID();
    if (changed) action([&] { change(key, field, value); });
    return changed;
}

void Workspace::inspect() {
    const auto size = ImGui::GetIO().DisplaySize;
    begin("Inspector", {size.x - right_, top}, {right_, size.y - top - bottom}, panel, true);
    caption("INSPECTOR");
    const Object* entity = scene().find(selection());
    if (!entity) {
        ImGui::Spacing();
        ImGui::TextWrapped("Select an entity in the hierarchy or click it in the scene.");
        ImGui::End();
        return;
    }
    ImGui::SameLine(right_ - 84);
    ImGui::TextDisabled("ID   %03u", entity->id);
    ImGui::PushID(int(entity->id));
    char text[128]{};
    std::snprintf(text, sizeof(text), "%s", entity->name.c_str());
    ImGui::SetNextItemWidth(-1);
    ImGui::BeginDisabled(bool(play_));
    if (ImGui::InputText("##name", text, sizeof(text)) && *text) edit_object()->name = text;
    ImGui::EndDisabled();
    std::string remove;
    std::optional<Id> new_parent;
    auto component = [&](const std::string& key, const std::any& data) {
        ImGui::PushID(key.c_str());
        ImGui::Separator();
        ImGui::AlignTextToFramePadding();
        label(key.c_str(), paper, 16);
        if (key == "Transform") {
            ImGui::SameLine(110);
            ImGui::SetNextItemWidth(-1);
            const auto* parent = scene().find(entity->parent);
            const auto preview = std::string("Parent   ") + (parent ? parent->name : "Root");
            ImGui::BeginDisabled(bool(play_));
            if (ImGui::BeginCombo("##parent", preview.c_str())) {
                const Hierarchy tree(scene());
                ImGui::Checkbox("Keep world", &keep_world_);
                ImGui::Separator();
                if (ImGui::Selectable("Scene root", !parent)) new_parent = 0;
                for (const auto& candidate : scene().objects) {
                    if (!tree.can_parent(entity->id, candidate.id)) continue;
                    ImGui::PushID(int(candidate.id));
                    const auto label = candidate.name + "   #" + std::to_string(candidate.id);
                    if (ImGui::Selectable(label.c_str(), entity->parent == candidate.id))
                        new_parent = candidate.id;
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
        } else if (!play_) {
            ImGui::SameLine(right_ - 76);
            ImGui::PushFont(nullptr, 12);
            if (ImGui::SmallButton("Remove")) remove = key;
            ImGui::PopFont();
        }
        for (const auto& prop : schema_.type(key).fields) {
            if (key == "Mesh") {
                const auto& mesh = std::any_cast<const MeshRenderer&>(data);
                if (prop.name == "Materials" && !*mesh.model.path) continue;
                if (mesh.materials && *mesh.model.path && prop.name != "Model" &&
                    prop.name != "Materials" && prop.name != "Visible")
                    continue;
            }
            auto value = prop.read(data);
            widget(key, prop, value);
        }
        if (key == "Camera" && !game_view_ && button("Align to current view", -1)) {
            const auto local = project_view::camera_pose(
                viewport_.eye, Hierarchy(scene()).at(entity->parent).inverse);
            auto& p    = edit_object()->pose();
            p.position = local.position;
            p.rotation = local.rotation;
            write("Transform");
        }
        ImGui::PopID();
    };
    component("Transform", entity->components.at("Transform"));
    for (const auto& [key, data] : entity->components)
        if (key != "Transform") component(key, data);
    if (!remove.empty()) edit_object()->components.erase(remove);
    ImGui::Separator();
    if (play_)
        label("Changes last until Stop", warning);
    else {
        if (button("+   Add component", -1)) ImGui::OpenPopup("Components");
        if (ImGui::BeginPopup("Components")) {
            for (const auto& [key, type] : schema_.types()) {
                if (!entity->components.contains(key) &&
                    ImGui::MenuItem(key.c_str(), nullptr, false,
                                    !type.unique || !contains(scene(), key)))
                    edit_object()->components.emplace(key, type.defaults);
            }
            ImGui::EndPopup();
        }
    }
    ImGui::PopID();
    ImGui::End();
    if (new_parent) reparent(selection(), *new_parent);
}

void Workspace::footer() {
    const auto size = ImGui::GetIO().DisplaySize;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2{15, 8});
    begin("Status", {0, size.y - bottom}, {size.x, bottom}, strip);
    const auto& message = !doc_.error().empty() ? doc_.error()
                          : !problem_.empty()   ? problem_
                                                : view_.warning();
    if (!shader_error().empty()) {
        const auto first = shader_error().substr(0, shader_error().find('\n'));
        ImGui::TextColored(warning, "Shader   /   %s", first.c_str());
        if (ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(720);
            ImGui::TextUnformatted(shader_error().c_str());
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    } else if (!message.empty()) {
        label(message.c_str(), warning);
        if (ImGui::IsItemHovered()) {
            ImGui::BeginTooltip();
            ImGui::PushTextWrapPos(720);
            ImGui::TextUnformatted(message.c_str());
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    } else {
        if (play_)
            ImGui::TextColored(green, "%s   /   %llu", paused_ ? "Paused" : "Playing",
                               static_cast<unsigned long long>(play_->tick()));
        else
            label(doc_.dirty() ? "Unsaved changes" : "Saved", doc_.dirty() ? warning : green);
        ImGui::SameLine(left_ + 12);
        if (game_view_)
            label("Game camera     /     Esc stop     Tab hide panels", muted, 13);
        else
            label(
                "WASD fly     Right drag look     F focus     G / R / T tools     N snap     Tab "
                "hide",
                muted, 13);
        if (size.x > 1050) {
            ImGui::SameLine(size.x - right_ + 12);
            label(notice_.c_str(), muted, 13);
        }
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

bool Workspace::confirm() {
    if (((next_ != Next::frame || pending_scene_) && doc_.dirty()) || reload_prompt_) {
        if (!ImGui::IsPopupOpen("Unsaved scene")) ImGui::OpenPopup("Unsaved scene");
    } else
        return false;
    bool waiting = true;
    if (ImGui::BeginPopupModal("Unsaved scene", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(reload_prompt_ ? "Discard local edits and reload from disk?"
                                              : "Save the current scene before continuing?");
        if (!reload_prompt_) {
            if (button("Save", 90, true)) {
                save();
                if (!doc_.dirty()) {
                    waiting = false;
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::SameLine();
        }
        if (button("Discard", 90)) {
            if (reload_prompt_) reload();
            reload_prompt_ = false;
            waiting        = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (button("Cancel", 90)) {
            next_ = Next::frame;
            pending_scene_.reset();
            reload_prompt_ = false;
            ImGui::CloseCurrentPopup();
        }
        if (!problem_.empty()) ImGui::TextColored(warning, "%s", problem_.c_str());
        ImGui::EndPopup();
    }
    return waiting;
}
}  // namespace editor
