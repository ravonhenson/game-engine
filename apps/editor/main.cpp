#include <chrono>
#include <iostream>

#include "module.h"
#include "platform/dialog.h"
#include "workspace.h"

namespace {
namespace fs = std::filesystem;
using namespace engine;
using namespace engine::project;

std::unique_ptr<Document> choose(const Schema& schema, bool fresh = false) {
    while (auto folder = platform::project_directory()) {
        try {
            const auto project =
                fresh || fs::is_empty(*folder) ? create(*folder) : engine::project::open(*folder);
            return std::make_unique<Document>(schema, project);
        } catch (const std::exception& e) {
            platform::project_error(e.what());
        }
    }
    return {};
}

std::unique_ptr<Document> edit(const Schema& schema, Document& document, const char* preview,
                               bool play, bool probes) {
    const auto& p = document.project();
    Engine app;
    auto title = p.name + "   /   Scene Editor";
    if (!app.open(1280, 780, title.c_str(), {}, (p.root / "assets").generic_string().c_str(),
                  nullptr, {.probe_rays = probes}))
        throw std::runtime_error("Unable to open editor");
    if (probes && !app.stats().ray_queries)
        std::cerr << "Ray queries unavailable, using standard lighting\n";
    const unsigned previewFrames = app.stats().ray_queries ? 41 : 3;
    app.minimum_size(900, 560);
    editor::Workspace workspace(app, schema, document);
    if (play) {
        workspace.play_preview(preview);
        return {};
    }
    using Clock = std::chrono::steady_clock;
    auto prev   = Clock::now();
    Input keys;
    unsigned frames = 0;
    for (;;) {
        bool close = !app.poll(keys);
        if (close) app.cancel_close();
        auto now = Clock::now();
        if (preview) {
            const auto bounds = keys.pointer();
            keys              = {};
            keys.pointer({.width = bounds.width, .height = bounds.height});
        }
        const auto* capture = preview && ++frames == previewFrames ? preview : nullptr;
        auto next           = workspace.frame(keys, now - prev, close, capture);
        prev                = now;
        if (capture || next == editor::Next::close) return {};
        if (next == editor::Next::open) {
            if (auto replacement = choose(schema)) return replacement;
            prev = Clock::now();
        }
    }
}
}  // namespace

int main(int argc, char** argv) try {
    bool probes         = false;
    bool fresh          = false;
    bool play           = false;
    const char* capture = nullptr;
    std::optional<std::string> folder;
    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i];
        if (arg == "--live-probes")
            probes = true;
        else if (arg == "--new")
            fresh = true;
        else if ((arg == "--preview" || arg == "--play-preview") && i + 1 < argc && !capture) {
            play    = arg == "--play-preview";
            capture = argv[++i];
        } else if (!folder && !arg.starts_with("--"))
            folder = argv[i];
        else
            throw std::invalid_argument(
                "Usage: editor [--new] [--live-probes] [PROJECT] [--preview FILE.png | "
                "--play-preview FILE.png]");
    }
    if (capture && (!folder || fs::path(capture).extension() != ".png" || fs::exists(capture)))
        throw std::invalid_argument("Preview needs a project and a new .png path");
    Schema schema;
    register_game(schema);
    auto document = folder ? std::make_unique<Document>(
                                 schema, fresh ? create(*folder) : engine::project::open(*folder))
                           : choose(schema, fresh);
    while (document)
        document = edit(schema, *document, capture, play, probes);
} catch (const std::exception& e) {
    std::cerr << "editor: " << e.what() << '\n';
    return 1;
}
