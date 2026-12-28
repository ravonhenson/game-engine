#include <iostream>

#include "engine/runtime.h"
#include "module.h"
#include "scene_view.h"

namespace {
using namespace engine;
using namespace engine::project;
struct Player {
    Engine& app;
    PlaySession& game;
    project_view::View view{app};
    Input keys{};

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
        return view.draw(game.scene(), project_view::scene_camera(game.scene()))
                   ? runtime::Result::next
                   : runtime::Result::failed;
    }
};
}  // namespace

int main(int argc, char** argv) try {
    if (argc != 2 && !(argc == 4 && std::string_view(argv[2]) == "--preview"))
        throw std::invalid_argument("Usage: player PROJECT [--preview FILE.png]");
    const auto p = engine::project::open(argv[1]);
    Schema schema;
    register_game(schema);
    PlaySession game(schema, decode(read_file(p.scene), schema));
    Engine app;
    if (!app.open(1280, 780, p.name.c_str(), {}, (p.root / "assets").c_str())) return 1;
    if (argc == 4) {
        if (std::filesystem::path(argv[3]).extension() != ".png" ||
            std::filesystem::exists(argv[3]))
            throw std::invalid_argument("Choose a new .png file");
        for (int i = 0; i < 60; ++i)
            game.step();
        return project_view::View(app).draw(game.scene(), project_view::scene_camera(game.scene()),
                                            argv[3])
                   ? 0
                   : 1;
    }
    auto result = runtime::run({60, 4}, [&] { return Player{app, game}; });
    return result == runtime::Result::failed ? 1 : 0;
} catch (const std::exception& e) {
    std::cerr << "player: " << e.what() << '\n';
    return 1;
}
