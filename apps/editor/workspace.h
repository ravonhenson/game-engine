#pragma once
#include <chrono>
#include <memory>
#include <set>

#include "engine/document.h"
#include "engine/runtime.h"
#include "scene_view.h"
#include "surface.h"
#include "viewport.h"

namespace editor {
using namespace engine;
using namespace engine::project;
enum class Next { frame, open, close };

class Workspace {
public:
    Workspace(Engine&, const Schema&, Document&);
    Next frame(const Input&, runtime::Elapsed, bool close_requested = false,
               const char* capture = nullptr);
    const Scene& scene() const { return play_ ? play_->scene() : doc_.scene(); }
    bool playing() const { return bool(play_); }
    bool paused() const { return paused_; }
    Id selection() const { return viewport_.selected; }
    Camera camera() const { return viewport_.eye; }
    const std::string& shader_error() const { return surface_.error(); }
    void play_preview(const char* capture);

private:
    const Schema& schema_;
    Document& doc_;
    Surface surface_;
    project_view::View view_;
    Overlay overlay_;
    Viewport viewport_;
    std::set<Id> collapsed_;
    bool keep_world_ = true;
    std::unique_ptr<PlaySession> play_;
    Scene play_source_;
    runtime::FixedStep clock_{{60, 4}};
    Input game_input_;
    bool paused_{}, single_{}, game_view_{}, hidden_{}, reload_prompt_{};
    float left_{}, right_{};
    Next next_ = Next::frame;
    std::string notice_, problem_;
    float check_files_{};
    std::map<std::string, std::filesystem::file_time_type> assets_;
    bool scanned_{};
    struct SceneRequest {
        std::filesystem::path path;
        std::optional<SceneTemplate> create;
    };
    struct SceneView {
        Camera eye;
        Id selected;
        std::set<Id> collapsed;
    };
    std::map<std::filesystem::path, SceneView> views_;
    std::vector<std::filesystem::path> scenes_;
    std::optional<SceneRequest> pending_scene_;
    bool scenes_collapsed_{}, new_scene_popup_{}, reveal_scene_{true};
    SceneTemplate template_ = SceneTemplate::blank;
    char scene_name_[117]{};

    Object* edit_object();
    void write(const std::string& name);
    void action(auto fn) {
        try {
            problem_.clear();
            fn();
        } catch (const std::exception& error) {
            problem_ = error.what();
        }
    }
    void inspect();
    void hierarchy();
    float scenes_height() const { return scenes_collapsed_ ? 50.f : 166.f; }
    void scenes_panel();
    void new_scene(SceneTemplate type);
    void scene_dialog();
    bool change_scene(const SceneRequest&, Unsaved = Unsaved::protect);
    void header();
    void footer();
    bool confirm();
    void scan();
    void save();
    void reload();
    void start();
    void stop();
    void add(const std::string& kind, int shape = 0);
    void reparent(Id child, Id parent);
    bool can_duplicate(const Hierarchy&) const;
    void duplicate();
    void erase();
    void shortcut(const Input& input);
    void select(Id id);
    void change(const std::string& key, const Property&, const Value&);
    bool widget(const std::string& key, const Property&, Value&);
};
}  // namespace editor
