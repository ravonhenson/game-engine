#include <filesystem>
#include <iostream>

#include "engine/package.h"
#include "engine/runtime.h"
#include "module.h"
#include "scene_view.h"

namespace {
using namespace engine;
using namespace engine::project;
namespace fs = std::filesystem;

struct Player {
    Engine& app;
    PlaySession& game;
    project_view::View view{app};
    Input keys{};
    std::string lastWarning;

    runtime::Command input(runtime::Elapsed) {
        Input frame;
        if (!app.poll(frame) || frame.pressed(Key::Escape)) return runtime::Command::quit;
        if (frame.pointer().focused)
            keys.accumulate(frame);
        else
            keys.lose_focus();
        return runtime::Command::advance;
    }
    void step() {
        game.step(keys);
        keys.begin_frame();
    }
    runtime::Result present(const runtime::Frame&) {
        const bool rendered = view.play(game.scene());
        if (lastWarning != view.warning()) {
            lastWarning = view.warning();
            if (!lastWarning.empty()) std::cerr << "player: " << lastWarning << '\n';
        }
        return rendered ? runtime::Result::next : runtime::Result::failed;
    }
};
}  // namespace

int main(int argc, char** argv) try {
    const auto& folder  = package_root();
    const char* preview = nullptr;
    const char* project = nullptr;
    bool probes         = false;
    const char* usage   = "Usage: player [PROJECT] [--live-probes] [--preview FILE.png]";
    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i];
        if (arg == "--live-probes")
            probes = true;
        else if (arg == "--preview" && !preview && i + 1 < argc)
            preview = argv[++i];
        else if (!arg.starts_with("--") && !project)
            project = argv[i];
        else
            throw std::invalid_argument(usage);
    }
    if (!project && folder.empty()) throw std::invalid_argument(usage);
    const auto p = engine::project::open(project ? fs::path(project) : folder);
    Schema schema;
    register_game(schema);
    PlaySession game(schema, decode(read_file(p.scene), schema));
    Engine app;
    if (!app.open(1280, 780, p.name.c_str(), {}, (p.root / "assets").generic_string().c_str(),
                  nullptr, {.probe_rays = probes}))
        return 1;
    if (probes && !app.stats().ray_queries)
        std::cerr << "Ray queries unavailable, using standard lighting\n";
    // Use the same override path as the editor so a fragment with arbitrary
    // discard rules never inherits the built-in surface's camera prepass.
    const auto surface = folder / "shaders/project.frag.spv";
    if (!folder.empty() && fs::is_regular_file(surface) && !app.reload_surface(surface.string()))
        return 1;
    if (preview) {
        const auto output = preview;
        if (fs::path(output).extension() != ".png" || fs::exists(output))
            throw std::invalid_argument("Choose a new .png file");
        for (int i = 0; i < 60; ++i)
            game.step();
        project_view::View view(app);
        const bool rendered = view.play(game.scene(), output);
        if (!view.warning().empty()) std::cerr << "player: " << view.warning() << '\n';
        return rendered ? 0 : 1;
    }
    auto result = runtime::run({60, 4}, [&] { return Player{app, game}; });
    return result == runtime::Result::failed ? 1 : 0;
} catch (const std::exception& e) {
    std::cerr << "player: " << e.what() << '\n';
    return 1;
}
