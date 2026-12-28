#include <chrono>
#include <iostream>

#include "engine/document.h"

namespace {
using namespace engine::project;
namespace fs = std::filesystem;
void require(bool value, const char* reason) {
    if (!value) throw std::runtime_error(reason);
}
void reject(auto fn) {
    try {
        fn();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error("Unexpected success changing scenes");
}

struct Scratch {
    fs::path root =
        fs::temp_directory_path() /
        ("scenes-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Scratch() { require(fs::create_directory(root), "temp directory"); }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};
}  // namespace

int main() try {
    Scratch tmp;
    const auto p        = create(tmp.root / "Game");
    const auto manifest = p.root / "project.toml";
    const auto main     = read_file(p.scene);
    Schema schema;
    Document doc(schema, p);
    require(doc.path() == p.scene && p.scenes() == std::vector<fs::path>{"scenes/main.scene"},
            "initial scene");
    doc.edit().find(4)->name = "Edited";
    doc.commit();
    reject([&] { doc.create_scene("Other", SceneTemplate::starter); });
    require(p.scenes().size() == 1 && doc.dirty(), "new scene dropped edits");
    doc.create_scene("Other", SceneTemplate::copy);
    const auto other = p.root / "scenes/Other.scene";
    require(doc.path() == other && !doc.dirty() && !doc.can_undo() && read_file(p.scene) == main &&
                decode(read_file(other), schema).find(4)->name == "Edited",
            "save as did not isolate unsaved values");
    require(open(p.root).scene == p.scene, "opening a copy changed startup");
    for (auto name : {"main", "Other.scene", "", " ", "../bad", "../../outside", "/tmp/test", "a/b",
                      "..", "bad\\name", "bad\nname", ".scene"})
        reject([&] { doc.create_scene(name, SceneTemplate::blank); });
    require(read_file(p.scene) == main && doc.path() == other, "overwrote another scene");
    doc.create_scene("Empty arena.scene", SceneTemplate::blank);
    const auto blank = p.root / "scenes/Empty arena.scene";
    require(doc.path() == blank && doc.scene().objects.empty(), "empty scene");
    doc.edit().add("Saved in arena");
    doc.save();
    doc.edit().add("Unsaved");
    doc.commit();
    reject([&] { doc.open_scene("scenes/main.scene"); });
    save_file(p.root / "scenes/Broken.scene", "scene 1\n");
    reject([&] { doc.open_scene("scenes/Broken.scene", Unsaved::discard); });
    reject([&] { doc.open_scene("scenes/Missing.scene", Unsaved::discard); });
    require(doc.path() == blank && doc.scene().objects.size() == 2 && doc.dirty() && doc.can_undo(),
            "failed switch lost current scene");
    doc.open_scene("scenes/main.scene", Unsaved::discard);
    require(
        !doc.dirty() && !doc.can_undo() && !doc.can_redo() && encode(doc.scene(), schema) == main,
        "history leaked across scene switch");
    save_file(other, encode(Scene{}, schema));
    require(!doc.poll() && doc.scene().objects.size() == 4, "reloaded inactive scene");
    doc.open_scene("scenes/Empty arena.scene");
    require(doc.scene().objects.size() == 1 && doc.scene().objects[0].name == "Saved in arena",
            "wrong save destination");
    save_file(blank, main);
    require(doc.poll() && doc.scene().objects.size() == 4, "did not watch new scene");
    doc.edit().add("Local");
    doc.commit();
    const std::string prefix =
        "# start_scene = \"unused\"\r\nname = \"My Game\"\r\nversion = 1\r\n  start_scene = ";
    save_file(manifest, prefix + "\"scenes/main.scene\"\r\n");
    doc.set_start_scene("scenes/Other.scene");
    require(read_file(manifest) == prefix + "\"scenes/Other.scene\"\r\n" &&
                open(p.root).scene == other && doc.path() == blank && doc.dirty() && doc.can_undo(),
            "startup change disturbed edits or manifest");
    Document reopened(schema, open(p.root));
    require(reopened.path() == other && reopened.scene().objects.empty(), "reopen startup");
    doc.set_start_scene("scenes/Empty arena.scene");
    reject([&] { reopened.set_start_scene("scenes/main.scene"); });
    const auto saved = read_file(manifest);
    fs::create_directories(p.root / "scenes/maps");
    save_file(p.root / "scenes/maps/Keep.scene", main);
    save_file(tmp.root / "outside.scene", main);
    std::error_code link_error;
    fs::create_symlink(tmp.root / "outside.scene", p.root / "scenes/link.scene", link_error);
#ifdef _WIN32
    // ERROR_PRIVILEGE_NOT_HELD on systems without Developer Mode or link privileges.
    if (link_error.value() == 1314)
        std::cerr << "Skipping symbolic link cases: " << link_error.message() << '\n';
    else
#endif
    if (link_error) throw std::system_error(link_error);
    for (auto path : {"scenes/link.scene", "../outside.scene", "project.toml",
                      "scenes/Broken.scene", "/outside.scene"}) {
        reject([&] { doc.set_start_scene(path); });
        reject([&] { doc.open_scene(path, Unsaved::discard); });
    }
    require(read_file(manifest) == saved && doc.path() == blank && doc.dirty(),
            "invalid switch affected project");
    const auto all = doc.project().scenes();
    require(all.size() == 5 && all.back() == "scenes/maps/Keep.scene", "scene discovery");
    doc.create_scene("Third", SceneTemplate::starter, Unsaved::discard);
    require(encode(doc.scene(), schema) == main && open(p.root).scene == blank, "starter creation");
    doc.open_scene("scenes/maps/Keep.scene");
    require(doc.path() == p.root / "scenes/maps/Keep.scene", "nested path");
    if (!link_error) {
        fs::create_symlink("main.scene", p.root / "scenes/Intro.scene");
        save_file(manifest, prefix + "\"scenes/Intro.scene\"\r\n");
    } else {
        save_file(manifest, prefix + "\"scenes/main.scene\"\r\n");
    }
    auto alias = open(p.root);
    require(alias.scene == p.scene, "linked startup scene");
    alias.set_start_scene("scenes/Third.scene", schema);
    require(open(p.root).scene == p.root / "scenes/Third.scene", "change a linked startup scene");
    fs::rename(alias.scene, p.root / "scenes/Renamed.scene");
    alias.set_start_scene("scenes/Renamed.scene", schema);
    require(open(p.root).scene == p.root / "scenes/Renamed.scene", "recover a moved startup scene");
    if (link_error) return 0;
    const auto missing = tmp.root / "not-created.scene";
    fs::create_symlink(missing, p.root / "scenes/Taken.scene");
    reject([&] { doc.create_scene("Taken", SceneTemplate::blank); });
    require(!fs::exists(missing) && doc.path() == p.root / "scenes/maps/Keep.scene",
            "followed a dangling link");
    const auto other_project = create(tmp.root / "Other");
    Document linked(schema, other_project);
    fs::rename(other_project.root / "scenes", other_project.root / "moved");
    fs::create_directory_symlink(p.root / "scenes", other_project.root / "scenes");
    reject([&] { linked.create_scene("Unexpected", SceneTemplate::starter); });
    require(!fs::exists(p.root / "scenes/Unexpected.scene"), "created a scene outside the project");
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
