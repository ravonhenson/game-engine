#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <string>

#include "engine/engine.h"

namespace editor {
class Surface {
public:
    Surface(engine::Engine&, const std::filesystem::path& project);
    ~Surface();
    // Returns true only when the renderer changed.
    bool poll();
    const std::string& error() const { return error_; }

private:
    struct Output;
    engine::Engine& app_;
    std::filesystem::path source_;
    std::map<std::filesystem::path, std::string> files_;
    std::unique_ptr<Output> active_;
    std::string error_;
};
}  // namespace editor
