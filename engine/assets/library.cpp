#include "assets/library.h"

#include <stdexcept>

namespace assets {
namespace fs = std::filesystem;

Catalog::Catalog(const fs::path& root) {
    std::error_code ec;
    root_ = fs::canonical(root, ec);
    if (ec || !fs::is_directory(root_, ec)) throw std::invalid_argument("Invalid asset root");
}

std::optional<Source> Catalog::resolve(std::string_view name) const {
    if (name.empty() || name.find('\0') != std::string_view::npos) return {};
    const fs::path path{name};
    if (!root_.empty() && path.is_absolute()) return {};
    return identify(root_ / path);
}

std::optional<Source> Catalog::identify(const fs::path& file) const {
    std::error_code ec;
    auto path = fs::canonical(file, ec);
    if (ec || !fs::is_regular_file(path, ec)) return {};
    if (root_.empty()) return Source{path.generic_string(), path.string()};
    const auto relative = path.lexically_relative(root_);
    if (relative.empty() || *relative.begin() == "..") return {};
    return Source{relative.generic_string(), path.string()};
}

std::shared_ptr<const Geometry> Library::mesh(std::string_view id) {
    error_.clear();
    const auto file = catalog_.resolve(id);
    if (!file) {
        error_ = std::string(id) + ": file missing or outside the asset root";
        return {};
    }
    if (auto it = meshes_.find(file->id); it != meshes_.end()) return it->second;
    auto data = std::make_shared<Geometry>();
    if (!load_mesh(file->filename.c_str(), *data, &error_, &catalog_)) return {};
    meshes_.emplace(file->id, data);
    return data;
}

std::shared_ptr<const Library::Model> Library::model(std::string_view id) {
    error_.clear();
    const auto file = catalog_.resolve(id);
    if (!file) {
        error_ = std::string(id) + ": file missing or outside the asset root";
        return {};
    }
    if (auto it = models_.find(file->id); it != models_.end()) return it->second;
    auto data = std::make_shared<Model>();
    if (!load_model(file->filename.c_str(), *data, &error_, &catalog_)) return {};
    for (size_t i = 0; i < data->size(); ++i) {
        auto& part = data->primitives[i];
        for (size_t slot = 0; slot < part.maps.size(); ++slot) {
            auto& map = part.maps[slot];
            if (map.empty()) continue;
            const auto image = catalog_.identify(map);
            if (!image) {
                error_ = file->id + ", primitive " + std::to_string(i) + ", " + map_names[slot] +
                         ": missing image or path outside the asset root: " + map;
                return {};
            }
            map = image->id;
        }
    }
    models_.emplace(file->id, data);
    return data;
}

void Library::clear() {
    error_.clear();
    meshes_.clear();
    models_.clear();
}
}  // namespace assets
