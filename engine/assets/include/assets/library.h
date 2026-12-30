#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "assets/mesh.h"

namespace assets {
// Store id in game data. Only the importer needs the machine-specific filename.
struct Source {
    std::string id, filename;
};

class Catalog {
public:
    // An unrooted catalog accepts native paths for existing renderer clients.
    Catalog() = default;
    explicit Catalog(const std::filesystem::path& root);
    [[nodiscard]] std::optional<Source> resolve(std::string_view name) const;
    // glTF image URIs have already been joined to the source model's directory.
    [[nodiscard]] std::optional<Source> identify(const std::filesystem::path& file) const;

private:
    std::filesystem::path root_;
};

// Optional CPU ownership for tools, animation and simulations. A client can
// retain a read-only import after the library drops its copy or is destroyed.
class Library {
public:
    using Model = assets::Model;
    explicit Library(const std::filesystem::path& root) : catalog_(root) {}
    [[nodiscard]] std::shared_ptr<const Geometry> mesh(std::string_view id);
    [[nodiscard]] std::shared_ptr<const Model> model(std::string_view id);
    void clear();
    const std::string& last_error() const { return error_; }

private:
    Catalog catalog_;
    std::string error_;
    std::map<std::string, std::shared_ptr<const Geometry>> meshes_;
    std::map<std::string, std::shared_ptr<const Model>> models_;
};
}  // namespace assets
