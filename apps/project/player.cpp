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
    const bool preview = argc >= 3 && std::string_view(argv[argc - 2]) == "--preview";
    const int args     = argc - (preview ? 2 : 0);
    const auto& folder = package_root();
    if (args != 2 && !(args == 1 && !folder.empty()))
        throw std::invalid_argument("Usage: player [PROJECT] [--preview FILE.png]");
    const auto p = engine::project::open(args == 2 ? fs::path(argv[1]) : folder);
    Schema schema;
    register_game(schema);
    PlaySession game(schema, decode(read_file(p.scene), schema));
    Engine app;
    if (!app.open(1280, 780, p.name.c_str(), {}, (p.root / "assets").generic_string().c_str()))
        return 1;
    // Use the same override path as the editor so a fragment with arbitrary
    // discard rules never inherits the built-in surface's camera prepass.
    const auto surface = folder / "shaders/project.frag.spv";
    if (!folder.empty() && fs::is_regular_file(surface) && !app.reload_surface(surface.string()))
        return 1;
    if (preview) {
        const auto output = argv[argc - 1];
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
