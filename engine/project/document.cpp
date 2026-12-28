#include "engine/document.h"

namespace engine::project {
namespace fs = std::filesystem;

Document::Document(const Schema& schema, Project project)
    : schema_(schema), project_(std::move(project)), path_(project_.scene) {
    reload();
}

void Document::open_scene(const fs::path& relative, Unsaved unsaved) {
    auto target = project_.resolve_scene(relative);
    if (path_ == target) return;
    if (dirty() && unsaved == Unsaved::protect) throw std::runtime_error("Unsaved scene changes");
    // Decode the entire destination before replacing the old scene or its history.
    apply(read_file(target));
    path_ = std::move(target);
}

void Document::create_scene(std::string name, SceneTemplate source, Unsaved unsaved) {
    if (source != SceneTemplate::copy && dirty() && unsaved == Unsaved::protect)
        throw std::runtime_error("Unsaved scene changes");
    if (name.ends_with(".scene")) name.resize(name.size() - 6);
    if (name.empty() || name.front() == '.' || name.front() == ' ' || name.back() == ' ' ||
        name.size() > 110 || name.find_first_of("/\\:\r\n\t") != std::string::npos ||
        name.find('\0') != std::string::npos)
        throw std::invalid_argument("Enter a scene name without folders or leading dots");
    const auto dir = project_.root / "scenes";
    if (fs::is_symlink(dir)) throw std::invalid_argument("Expected a project scenes folder");
    fs::create_directory(dir);
    auto target = dir / (name + ".scene");
    auto data   = source == SceneTemplate::copy
                      ? encode(scene_, schema_)
                      : encode(source == SceneTemplate::starter ? starter() : Scene{}, schema_);
    create_file(target, data);
    apply(std::move(data));
    path_ = std::move(target);
}

void Document::apply(std::string source) {
    auto candidate = decode(source, schema_);
    auto canonical = encode(candidate, schema_);
    scene_         = std::move(candidate);
    saved_ = current_ = std::move(canonical);
    source_           = std::move(source);
    before_.reset();
    undo_.clear();
    redo_.clear();
    error_.clear();
}
void Document::reload() {
    apply(read_file(path_));
}

bool Document::poll() {
    try {
        auto text = read_file(path_);
        if (text == source_) {
            error_.clear();
            return false;
        }
        if (dirty()) {
            error_ = "Scene changed on disk. Undo local edits or reload to discard them.";
            return false;
        }
        apply(std::move(text));
        return true;
    } catch (const std::exception& e) {
        error_ = e.what();
        return false;
    }
}

Scene& Document::edit() {
    if (!before_) before_ = scene_;
    return scene_;
}
void Document::cancel() {
    if (before_) scene_ = std::move(*before_);
    before_.reset();
}
bool Document::commit() {
    if (!before_) return false;
    try {
        auto next = encode(scene_, schema_);
        if (next == current_) {
            before_.reset();
            return false;
        }
        if (undo_.size() >= 64) undo_.erase(undo_.begin());
        undo_.push_back(std::move(*before_));
        before_.reset();
        current_ = std::move(next);
        redo_.clear();
        return true;
    } catch (...) {
        cancel();
        throw;
    }
}

void Document::exchange(std::vector<Scene>& from, std::vector<Scene>& to) {
    commit();
    if (from.empty()) return;
    to.push_back(std::move(scene_));
    scene_ = std::move(from.back());
    from.pop_back();
    current_ = encode(scene_, schema_);
}
void Document::undo() {
    exchange(undo_, redo_);
}
void Document::redo() {
    exchange(redo_, undo_);
}
void Document::save() {
    commit();
    if (read_file(path_) != source_)
        throw std::runtime_error("Scene changed on disk. Reload before saving.");
    if (current_ != saved_) {
        save_file(path_, current_);
        source_ = saved_ = current_;
    }
    error_.clear();
}
}  // namespace engine::project
