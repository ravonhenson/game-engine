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
                    ("workspace test's-" +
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
    auto stage         = doc.scene();
    auto verify_camera = [&](const char* check) {
        const auto aligned = project_view::scene_camera(stage, Hierarchy(stage));
        const auto error   = aligned.position + project_view::home.position * (-1);
        require(dot(error, error) < 1e-8f &&
                    std::abs(aligned.yaw - project_view::home.yaw) < 1e-5f &&
                    std::abs(aligned.pitch - project_view::home.pitch) < 1e-5f,
                check);
    };
    verify_camera("flat camera orientation");
    auto& rig         = stage.add("Camera rig");
    rig.pose()        = {{3, 2, 1}, {21, -47, 12}, {2, 2, 2}};
    const auto rig_id = rig.id;
    stage.reparent(1, rig_id);
    verify_camera("keep camera world pose");
    rig.pose().scale = {2, 3, 1};
    stage.find(1)->pose() =
        project_view::camera_pose(project_view::home, Hierarchy(stage).at(rig_id).inverse);
    verify_camera("align parented camera");
    Engine app;
    require(app.open(1280, 780, "Scene editor test", {},
                     (project.root / "assets").generic_string().c_str()),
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
    auto drag = [&](float x, float y, float to_x, float to_y) {
        frame(x, y);
        frame(x, y, true);
        frame((x + to_x) * .5f, (y + to_y) * .5f, true);
        frame(to_x, to_y, true);
        frame(to_x, to_y, true);
        frame(to_x, to_y);
    };
    const auto cube = Hierarchy(doc.scene()).at(4).world;
    drag(90, 240, 90, 208);
    require(doc.dirty() && doc.scene().find(4)->parent == 3 && editor.selection() == 4,
            "drop onto ground in hierarchy");
    const auto attached = Hierarchy(doc.scene()).at(4).world;
    for (unsigned i = 0; i < 16; ++i)
        require(std::abs(cube[i] - attached[i]) < 1e-5f, "drop moved cube");
    auto press = [&](Key key) {
        input.set(key, true);
        frame(600, 410);
        input.set(key, false);
        frame(600, 410);
    };
    press(Key::N);
    drag(709, 405, 774, 416);
    const auto shifted = affine::origin(Hierarchy(doc.scene()).at(4).world);
    require(shifted.x > .25f && std::abs(shifted.x * 2 - std::round(shifted.x * 2)) < 1e-5f &&
                std::abs(shifted.y - .75f) < 1e-5f,
            "move snapped in world space under scaled parent");
    shortcut(Key::Z);
    require(doc.scene().find(4)->parent == 3, "undo snapped drag");
    drag(92, 240, 60, 105);
    require(doc.scene().find(4)->parent == 0, "drop onto scene root");
    shortcut(Key::Z);
    require(doc.scene().find(4)->parent == 3, "undo detach");
    shortcut(Key::Z);
    require(!doc.dirty() && doc.scene().find(4)->parent == 0, "undo parent");
    press(Key::R);
    drag(709, 405, 763, 414);
    const float rotation = doc.scene().find(4)->pose().rotation.x;
    require(rotation > 0 && std::fmod(rotation, 15) == 0, "angular snapping");
    shortcut(Key::Z);
    press(Key::T);
    drag(709, 405, 765, 414);
    const float scale = doc.scene().find(4)->pose().scale.x;
    require(scale > 1.5f && std::fmod(scale, .25f) == 0, "scale snapping");
    shortcut(Key::Z);
    press(Key::G);
    press(Key::N);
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
    click(160, 536);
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
    const auto arena = project.root / "scenes/Arena.scene";
    auto name_scene  = [&](const char* name) {
        frame(620, 380);
        frame(620, 380);
        input.enter_text(name);
        frame(620, 380);
        press(Key::Enter);
        frame(620, 380);
    };
    click(187, 607);
    name_scene("Arena");
    require(doc.path() == arena && doc.scene().objects.empty() && !editor.selection() &&
                app.stats().assets.images == images,
            "new blank scene in editor");
    click(84, 670);
    require(doc.path() == project.scene && editor.selection() == 4 &&
                editor.camera().position == moved && app.stats().assets.images == images + 1,
            "return to scene camera and selection");

    // Change the project surface during Play with unsaved authored edits.
    doc.edit().find(4)->name = "Local edit";
    doc.commit();
    click(558, 27);
    const auto shader = project.root / "shaders/scene.frag";
    const auto tint   = shader.parent_path() / "styles/my tint.glsl";
    fs::create_directories(tint.parent_path());
    save_file(shader, R"(#version 450
#extension GL_GOOGLE_include_directive : require
#include "surface.glsl"
#include "styles/style.glsl"
void main() { pixel = vec4(tint, 1.); }
)");
    save_file(tint.parent_path() / "style.glsl", "#include \"my tint.glsl\"\n");
    save_file(tint, "const vec3 tint = vec3(1, 0, 0);\n");
    const auto count   = app.stats().pipelines_created;
    const auto initial = editor.scene().find(4)->pose().rotation.y;
    poll_files();
    require(editor.playing() && editor.scene().find(4)->pose().rotation.y > initial &&
                editor.shader_error().empty() && app.stats().pipelines_created == count + 2,
            "load shader without restarting Play");
    click(558, 27);
    const auto frozen = editor.scene().find(4)->pose().rotation.y;
    press(Key::Tab);
    // Freeze time and hide the overlay so only the shader can change the PNG.
    auto capture = [&] {
        auto path = project.root / "frame.png";
        require(
            editor.frame(input, 17ms, false, path.generic_string().c_str()) == editor::Next::frame,
            "capture game camera");
        input.begin_frame();
        return read_file(path);
    };
    const auto red = capture();
    save_file(tint, "const vec3 tint = vec3(0, 1, 0);\n");
    poll_files();
    const auto green = capture();
    require(green != red && editor.shader_error().empty(), "include edit changed image");
    press(Key::Tab);
    const auto good_source = read_file(shader);
    save_file(shader, good_source + "invalid syntax\n");
    poll_files();
    require(editor.shader_error().find("scene.frag:6:") != std::string::npos,
            "source diagnostic while panels visible");
    press(Key::Tab);
    require(capture() == green, "invalid source changed image");
    save_file(shader, good_source);
    save_file(tint, "const vec3 tint = broken;\n");
    poll_files();
    require(editor.shader_error().find("my tint.glsl:1:") != std::string::npos &&
                editor.shader_error().find("broken") != std::string::npos && capture() == green,
            "broken shader diagnostic and last good frame");
    fs::remove(tint);
    poll_files();
    require(!editor.shader_error().empty() && capture() == green, "missing include");
    save_file(tint, "const vec3 tint = vec3(1, 0, 0);\n");
    poll_files();
    require(editor.shader_error().empty() && capture() == red, "recover shader on include fix");
    fs::remove(shader);
    poll_files();
    require(editor.shader_error().empty() && capture() != red &&
                app.stats().pipelines_created == count + 8,
            "removal restores built-in shader");
    require(editor.playing() && editor.paused() && editor.camera().position == moved &&
                editor.scene().find(4)->pose().rotation.y == frozen && doc.dirty() &&
                doc.scene().find(4)->name == "Local edit" &&
                read_file(project.scene) == encode(changed, schema),
            "shader reload changed scene or Play state");
    press(Key::Tab);
    click(712, 27);
    shortcut(Key::Z);
    require(!doc.dirty(), "shader reload changed history");

    click(201, 642);
    require(engine::project::open(project.root).scene == arena && doc.path() == project.scene,
            "set startup independently");
    shortcut(Key::D);
    click(84, 642);
    click(737, 420);
    require(doc.dirty() && doc.path() == project.scene && doc.scene().objects.size() == 5,
            "cancel scene change");
    click(84, 642);
    click(640, 420);
    require(!doc.dirty() && doc.path() == arena && !doc.can_undo() &&
                read_file(project.scene) == encode(changed, schema),
            "discard scene changes");
    doc.edit().add("Saved in arena");
    doc.commit();
    click(84, 670);
    click(543, 420);
    require(doc.path() == project.scene && decode(read_file(arena), schema).objects.size() == 1,
            "save before scene switch");
    click(558, 27);
    click(84, 642);
    require(editor.playing() && doc.path() == project.scene && editor.scene().objects.size() == 4,
            "scene changed during Play");
    click(712, 27);
    click(86, 240);
    shortcut(Key::D);
    require(doc.dirty() && doc.scene().objects.size() == 5, "edit before save as");
    shortcut(Key::S, true);
    name_scene("Copy");
    require(doc.path() == project.root / "scenes/Copy.scene" && !doc.dirty() &&
                doc.scene().objects.size() == 5 &&
                read_file(project.scene) == encode(changed, schema),
            "save current edits as copy");
    click(84, 700);
    require(doc.path() == project.scene, "switch back after save as");
    click(86, 240);
    shortcut(Key::D);
    shortcut(Key::N);
    name_scene("Cancelled");
    click(737, 420);
    require(doc.path() == project.scene && doc.dirty() &&
                !fs::exists(project.root / "scenes/Cancelled.scene"),
            "cancel new scene wrote a file");
    shortcut(Key::N);
    name_scene("New arena");
    click(640, 420);
    require(doc.path() == project.root / "scenes/New arena.scene" && doc.scene().objects.empty() &&
                !doc.dirty() && read_file(project.scene) == encode(changed, schema),
            "create after discard");
    doc.edit().add("Unsaved edit");
    doc.commit();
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
