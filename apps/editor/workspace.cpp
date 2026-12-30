#include "workspace.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <utility>

#include "ui.h"

namespace editor {
namespace fs = std::filesystem;
using namespace ui;

Workspace::Workspace(Engine& app, const Schema& schema, Document& doc)
    : schema_(schema),
      doc_(doc),
      surface_(app, doc.project().root),
      view_(app),
      overlay_(app),
      viewport_(doc.project().root / "assets") {
    theme();
    viewport_.eye = project_view::scene_camera(scene(), Hierarchy(scene()));
    if (!scene().objects.empty()) viewport_.selected = scene().objects.back().id;
    notice_ = "Watching scene, assets and shader";
}

void Workspace::select(Id id) {
    if (!play_) doc_.commit();
    viewport_.selected = id;
    viewport_.cancel();
}
Object* Workspace::edit_object() {
    return (play_ ? play_->scene() : doc_.edit()).find(selection());
}
void Workspace::write(const std::string& name) {
    if (play_) play_->apply(selection(), name);
}
void Workspace::change(const std::string& key, const Property& prop, const Value& value) {
    prop.validate(value);
    if (auto o = edit_object()) {
        prop.write(o->components.at(key), value);
        if (key == "Mesh" && prop.name == "Model") {
            auto& mesh     = *o->get<MeshRenderer>("Mesh");
            mesh.materials = *mesh.model.path ? 1 : 0;
        }
        write(key);
    }
}

void Workspace::add(const std::string& kind, int shape) {
    if (play_) return;
    doc_.commit();
    auto& object = doc_.edit().add(kind);
    if (kind == "Cube" || kind == "Sphere" || kind == "Cylinder") {
        object.components["Mesh"] = MeshRenderer{shape};
        object.pose().position    = {0, .5f, 0};
        for (const auto& prior : scene().objects) {
            if (prior.id == object.id) break;
            if (prior.parent) continue;
            if (std::abs(prior.pose().position.x - object.pose().position.x) < .9f &&
                std::abs(prior.pose().position.z) < .9f && prior.components.contains("Mesh"))
                object.pose().position.x += 1.6f;
        }
    } else if (kind != "Empty") {
        object.components[kind] = schema_.type(kind).defaults;
        object.pose().position  = {0, 3, 1};
        if (kind == "Sun") object.pose().rotation = {-48, 38, 0};
        if (kind == "SpotLight") object.pose().rotation.x = -65;
        if (kind == "Camera")
            object.pose() = project_view::camera_pose(viewport_.eye, affine::identity);
    }
    select(object.id);
}
void Workspace::reparent(Id child, Id parent) {
    if (play_) return;
    action([&] {
        doc_.commit();
        try {
            doc_.edit().reparent(child, parent, keep_world_);
            doc_.commit();
        } catch (...) {
            doc_.cancel();
            throw;
        }
        collapsed_.erase(parent);
        select(child);
        notice_ = parent ? "Parent changed" : "Moved to scene root";
    });
}
bool Workspace::can_duplicate(const Hierarchy& tree) const {
    if (play_ || !selection() || !tree.contains(selection())) return false;
    for (Id id : tree.subtree(selection()))
        for (const auto& [name, data] : scene().objects[tree.at(id).index].components)
            if (schema_.type(name).unique) return false;
    return true;
}
void Workspace::duplicate() {
    if (can_duplicate(Hierarchy(scene()))) {
        doc_.commit();
        select(doc_.edit().duplicate(selection()).id);
    }
}
void Workspace::erase() {
    if (!play_ && scene().find(selection())) {
        doc_.commit();
        doc_.edit().remove(selection());
        select(0);
    }
}

void Workspace::start() {
    doc_.commit();
    play_        = std::make_unique<PlaySession>(schema_, doc_.scene());
    play_source_ = doc_.scene();
    clock_       = runtime::FixedStep({60, 4});
    game_input_  = {};
    game_view_   = true;
    paused_ = single_ = false;
    viewport_.cancel();
}

void Workspace::play_preview(const char* capture) {
    start();
    surface_.poll();
    if (!shader_error().empty()) throw std::runtime_error("Cannot preview an invalid shader");
    for (int i = 0; i < 60; ++i)
        play_->step();
    if (!view_.play(scene(), capture)) throw std::runtime_error("Cannot render Play preview");
}

void Workspace::stop() {
    play_.reset();
    play_source_ = {};
    game_view_ = paused_ = single_ = false;
    viewport_.cancel();
    notice_ = "Stopped. Runtime changes discarded.";
}
void Workspace::save() {
    action([&] {
        doc_.save();
        notice_ = "Saved " + doc_.path().filename().string();
    });
}
void Workspace::reload() {
    action([&] {
        doc_.reload();
        viewport_.cancel();
        notice_ = "Reloaded scene";
    });
}

void Workspace::scan() {
    scenes_ = doc_.project().scenes();
    if (doc_.poll()) {
        notice_ = "Scene reloaded from disk";
        if (play_) {
            if (play_->patch(play_source_, doc_.scene()))
                play_source_ = doc_.scene();
            else
                notice_ = "Structure changed. Stop to reload.";
        }
        viewport_.cancel();
        problem_.clear();
    }
    const auto root = doc_.project().root / "assets";
    decltype(assets_) files;
    for (const auto& entry :
         fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied)) {
        if (!entry.is_regular_file()) continue;
        const auto ext = entry.path().extension();
        if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".gltf" || ext == ".glb" ||
            ext == ".bin" || ext == ".emodel" || ext == ".etex")
            files.emplace(entry.path().lexically_relative(root).generic_string(),
                          entry.last_write_time());
    }
    if (scanned_ && files != assets_) {
        view_.refresh();
        viewport_.refresh();
        notice_ = "Refreshed project assets";
    }
    scanned_ = true;
    assets_  = std::move(files);
}

void Workspace::shortcut(const Input& input) {
    if (input.pressed(Key::Tab)) {
        hidden_ = !hidden_;
        viewport_.cancel();
    }
    if (input.pressed(Key::Escape)) {
        if (viewport_.dragging()) {
            viewport_.cancel();
            if (!play_) doc_.cancel();
        } else if (play_)
            stop();
        else if (hidden_)
            hidden_ = false;
        else
            select(0);
    }
    if (!game_view_ && input.pressed(Key::N)) viewport_.snap = !viewport_.snap;
    if (play_) return;
    if (input.shortcut(Key::N)) new_scene(SceneTemplate::blank);
    if (input.shifted_shortcut(Key::S)) new_scene(SceneTemplate::copy);
    if (input.shortcut(Key::Z)) doc_.undo();
    if (input.shifted_shortcut(Key::Z)) doc_.redo();
    if (input.shortcut(Key::D)) duplicate();
    if (input.pressed(Key::Backspace) || input.pressed(Key::Delete)) erase();
    if (input.pressed(Key::G)) viewport_.tool = Tool::move;
    if (input.pressed(Key::R)) viewport_.tool = Tool::rotate;
    if (input.pressed(Key::T)) viewport_.tool = Tool::scale;
}

Next Workspace::frame(const Input& input, runtime::Elapsed elapsed, bool close_requested,
                      const char* capture) {
    float dt = std::clamp(std::chrono::duration<float>(elapsed).count(), .0001f, .05f);
    overlay_.begin(input, dt);
    ImGui::PushFont(nullptr, 14);
    const float width = ImGui::GetIO().DisplaySize.x;
    left_             = std::clamp(width * .18f, 175.f, 246.f);
    right_            = std::clamp(width * .245f, 265.f, 336.f);
    const bool popup  = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    if (!overlay_.wants_keyboard() && !popup) shortcut(input);
    if (!play_ && !popup && input.shortcut(Key::S)) save();
    if (close_requested) {
        pending_scene_.reset();
        new_scene_popup_ = false;
        next_            = Next::close;
    }
    if ((check_files_ -= dt) <= 0) {
        check_files_ = .25f;
        if (surface_.poll()) notice_ = "Updated scene shader";
        try {
            scan();
        } catch (const std::exception& e) {
            problem_ = e.what();
        }
    }
    if (!hidden_) {
        header();
        hierarchy();
        scenes_panel();
        inspect();
    }
    scene_dialog();
    const bool blocked =
        overlay_.wants_mouse() || popup || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    if (!game_view_ && !popup && !overlay_.wants_keyboard() && !viewport_.dragging()) {
        auto navigation = input;
        if (blocked) navigation.clear_mouse();
        viewport_.navigate(navigation, dt, scene());
    }
    if (!game_view_ && !hidden_) {
        if (auto pose = viewport_.interact(scene(), blocked))
            if (auto* object = edit_object()) {
                object->pose() = *pose;
                write("Transform");
            }
    }
    if (!play_ && doc_.editing() && !ImGui::IsAnyItemActive() && !ImGui::IsMouseDown(0))
        action([&] { doc_.commit(); });
    const bool waiting = confirm();
    if (!waiting && pending_scene_) {
        change_scene(*pending_scene_, Unsaved::discard);
        pending_scene_.reset();
    }
    if (play_) {
        const auto command = single_ ? runtime::Command::single_step
                                     : (clock_.paused() != paused_ ? runtime::Command::toggle_pause
                                                                   : runtime::Command::advance);
        auto batch         = clock_.advance(elapsed, command);
        paused_            = batch.paused;
        single_            = false;
        if (!game_view_ || paused_ || !input.pointer().focused || overlay_.wants_keyboard())
            game_input_ = {};
        else {
            game_input_.accumulate(input);
            if (blocked) game_input_.clear_mouse();
        }
        for (unsigned i = 0; i < batch.steps; ++i) {
            play_->step(game_input_);
            game_input_.begin_frame();
        }
    }
    const Hierarchy tree(scene());
    if (!hidden_) {
        if (!game_view_) viewport_.draw(scene(), tree);
        footer();
    }
    ImGui::PopFont();
    overlay_.end();
    const auto eye = game_view_ ? project_view::scene_camera(scene(), tree) : viewport_.eye;
    if (!view_.draw(scene(), tree, eye, capture, !game_view_ && !hidden_ && viewport_.guides))
        throw std::runtime_error("Cannot render scene");
    if (waiting) return Next::frame;
    return std::exchange(next_, Next::frame);
}
}  // namespace editor
