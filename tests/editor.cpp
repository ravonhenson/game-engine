#include <chrono>
#include <iostream>

#include "workspace.h"

namespace {
using namespace engine;
using namespace engine::project;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

struct Scratch {
    fs::path root = fs::temp_directory_path() /
                    ("workspace-" +
                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Scratch() { require(fs::create_directory(root), "scratch project"); }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};
}  // namespace

int main() try {
    Scratch scratch;
    const auto project = create(scratch.root);
    Schema schema;
    Document doc(schema, project);
    Engine app;
    require(app.open(1280, 780, "Scene editor test", {}, (project.root / "assets").c_str()),
            "open editor");
    editor::Workspace editor(app, schema, doc);
    Input input;
    auto frame = [&](float x, float y, bool left = false) {
        input.pointer({x, y, 1280, 780, true});
        input.set(MouseButton::Left, left);
        require(editor.frame(input, 17ms) == editor::Next::frame, "render frame");
        input.begin_frame();
    };
    auto click = [&](float x, float y) {
        frame(x, y);
        frame(x, y, true);
        frame(x, y);
    };
    auto poll_files = [&] {
        for (int i = 0; i < 16; ++i)
            frame(600, 400);
    };
    auto shortcut = [&](Key key, bool shift = false) {
        input.shortcut(key, shift);
        frame(630, 440);
    };
    auto roughness = [&] { return editor.scene().find(4)->get<MeshRenderer>("Mesh")->roughness; };
    for (int i = 0; i < 3; ++i)
        frame(630, 440);
    click(90, 142);
    require(editor.selection() == 1, "select camera in hierarchy");
    click(640, 380);
    require(editor.selection() == 4, "pick cube in viewport");
    frame(709, 405, true);
    frame(750, 412, true);
    frame(780, 417, true);
    frame(780, 417);
    require(doc.dirty() && doc.scene().find(4)->pose().position.x > .5f, "move X handle");
    shortcut(Key::Z);
    require(!doc.dirty(), "undo one whole drag");
    frame(1125, 500, true);
    frame(1220, 500, true);
    frame(1220, 500);
    require(doc.dirty() && roughness() > .65f, "drag inspector roughness");
    shortcut(Key::Z);
    require(!doc.dirty() && roughness() == .32f, "undo one whole slider gesture");
    shortcut(Key::Z, true);
    require(doc.dirty() && roughness() > .65f, "redo slider");
    shortcut(Key::D);
    require(doc.scene().objects.size() == 5 && editor.selection() == 5, "duplicate object");
    click(160, 702);
    require(doc.scene().objects.size() == 4, "delete duplicate");
    click(85, 240);
    require(editor.selection() == 4, "select in hierarchy");
    click(1090, 101);
    shortcut(Key::A);
    frame(600, 410);
    input.enter_text("Crate");
    frame(600, 410);
    click(640, 380);
    require(doc.scene().find(4)->name == "Crate", "rename in inspector");
    shortcut(Key::S);
    const auto saved = read_file(project.scene);
    require(!doc.dirty() && encode(doc.scene(), schema) == saved, "save scene");
    const auto original = roughness();
    click(558, 27);
    require(editor.playing() && editor.scene().find(4)->pose().rotation.y > 0, "play");
    click(558, 27);
    require(editor.paused(), "pause");
    const auto angle = editor.scene().find(4)->pose().rotation.y;
    click(640, 27);
    require(editor.paused() &&
                std::abs(editor.scene().find(4)->pose().rotation.y - angle - .75f) < .001f,
            "single step");
    click(1090, 500);
    require(roughness() < .35f, "live inspector");
    auto changed            = doc.scene();
    const auto paused_angle = editor.scene().find(4)->pose().rotation.y;
    changed.find(4)->get<MeshRenderer>("Mesh")->metallic = .91f;
    save_file(project.scene, encode(changed, schema));
    poll_files();
    require(editor.scene().find(4)->get<MeshRenderer>("Mesh")->metallic == .91f &&
                editor.scene().find(4)->pose().rotation.y == paused_angle && roughness() < .35f,
            "live reload overwrote transient values");
    click(712, 27);
    require(!editor.playing() && roughness() == original &&
                editor.scene().find(4)->pose().rotation.y == 0 && !doc.dirty() &&
                read_file(project.scene) == encode(changed, schema),
            "stop restores authored state");
    input.set(Key::W, true);
    frame(600, 400);
    input.set(Key::W, false);
    const auto moved = editor.camera().position;
    require(moved != project_view::home.position, "fly camera");
    save_file(project.scene, "scene 1\nentity 1");
    poll_files();
    require(!doc.error().empty() && editor.scene().find(4)->name == "Crate", "invalid reload");
    changed.find(4)->name                               = "Changed externally";
    changed.find(4)->get<MeshRenderer>("Mesh")->texture = Asset{"tile.png"};
    save_file(project.scene, encode(changed, schema));
    poll_files();
    require(editor.scene().find(4)->name == "Changed externally" && !doc.dirty() &&
                doc.error().empty() && editor.camera().position == moved,
            "scene hot reload");
    const auto images = app.stats().assets.images;
    fs::copy_file(ASSET_DIR "tile.png", project.root / "assets/tile.png");
    poll_files();
    require(app.stats().assets.images == images + 1, "texture hot reload");
    Document reopened(schema, engine::project::open(project.root));
    require(encode(reopened.scene(), schema) == encode(changed, schema), "reopen scene");
    shortcut(Key::D);
    require(doc.dirty() && editor.frame(input, 17ms, true) == editor::Next::frame,
            "close did not wait for unsaved changes");
    frame(640, 420);
    frame(640, 420, true);
    input.set(MouseButton::Left, false);
    require(editor.frame(input, 17ms) == editor::Next::close &&
                read_file(project.scene) == encode(changed, schema),
            "discard on close");
} catch (const std::exception& e) {
    std::cerr << "Editor interaction failed: " << e.what() << '\n';
    return 1;
}
