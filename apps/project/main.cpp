#include <charconv>
#include <iostream>

#include "module.h"

int main(int argc, char** argv) try {
    using namespace engine::project;
    const std::string_view command = argc >= 2 ? argv[1] : "";
    if (!((command == "create" || command == "check") && argc == 3) &&
        !(command == "run" && argc == 4))
        throw std::invalid_argument("Usage: game_project create DIR | check DIR | run DIR TICKS");
    Schema schema;
    register_game(schema);
    auto p     = command == "create" ? create(argv[2]) : open(std::filesystem::path(argv[2]));
    auto scene = decode(read_file(p.scene), schema);
    PlaySession game(schema, scene);
    if (command == "run") {
        unsigned count{};
        const std::string_view s = argv[3];
        const auto [end, error]  = std::from_chars(s.data(), s.data() + s.size(), count);
        if (error != std::errc{} || end != s.data() + s.size())
            throw std::invalid_argument("Expected an unsigned tick count");
        for (unsigned i = 0; i < count; ++i)
            game.step();
    }
    std::cout << p.name << "  scene=" << p.scene << "  entities=" << game.world().size()
              << "  ticks=" << game.tick() << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << "game_project: " << e.what() << '\n';
    return 1;
}
