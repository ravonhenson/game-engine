#pragma once

#include <optional>
#include <string>
#include <vector>

#include "engine/project.h"

namespace engine::project {
enum class SceneTemplate { blank, starter, copy };
enum class Unsaved { protect, discard };

// One transaction per gesture. External edits never silently overwrite a dirty scene.
class Document {
public:
    Document(const Schema&, Project);
    const Project& project() const { return project_; }
    const std::filesystem::path& path() const { return path_; }
    void open_scene(const std::filesystem::path& relative, Unsaved = Unsaved::protect);
    void create_scene(std::string name, SceneTemplate, Unsaved = Unsaved::protect);
    void set_start_scene(const std::filesystem::path& relative) {
        project_.set_start_scene(relative, schema_);
    }
    const Scene& scene() const { return scene_; }
    Scene& edit();
    bool commit();
    void cancel();
    bool dirty() const { return before_.has_value() || current_ != saved_; }
    bool editing() const { return before_.has_value(); }
    bool can_undo() const { return !undo_.empty(); }
    bool can_redo() const { return !redo_.empty(); }
    void undo();
    void redo();
    void save();
    // Poll re-reads the small source file, including after atomic replacement.
    bool poll();
    void reload();
    const std::string& error() const { return error_; }

private:
    const Schema& schema_;
    Project project_;
    std::filesystem::path path_;
    Scene scene_;
    std::string current_, saved_, source_, error_;
    std::optional<Scene> before_;
    std::vector<Scene> undo_, redo_;
    void apply(std::string source);
    void exchange(std::vector<Scene>& from, std::vector<Scene>& to);
};
}  // namespace engine::project
