#include <algorithm>
#include <charconv>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <set>
#include <sstream>
#include <system_error>

#include "engine/project.h"

namespace engine::project {
namespace fs = std::filesystem;
namespace {
constexpr std::size_t max_file = 8 * 1024 * 1024;
using Error                    = std::invalid_argument;
void check(bool ok, const std::string& reason) {
    if (!ok) throw Error(reason);
}
void check_name(const std::string& name) {
    check(!name.empty() && name.size() < 128 && name.find_first_of("\r\n\t") == std::string::npos,
          "Expected a name of 1 to 127 bytes");
}
std::string quoted_text(std::istream& in) {
    std::string text;
    in >> std::ws;
    check(in.peek() == '"' && bool(in >> std::quoted(text)), "Expected a quoted string");
    check_name(text);
    return text;
}
void end_line(std::istream& row) {
    check(!row.fail(), "Missing or invalid value");
    row >> std::ws;
    check(row.eof(), "Unexpected text after value");
}
void assignment(std::istream& in) {
    char eq;
    check(bool(in >> eq) && eq == '=', "Expected '='");
}

template <class Fn>
void lines(const std::string& text, Fn parse) {
    check(text.size() <= max_file && text.find('\0') == std::string::npos, "Invalid file or size");
    std::istringstream input(text);
    unsigned number = 0;
    for (std::string line; std::getline(input, line);) {
        ++number;
        std::istringstream row(line);
        row.imbue(std::locale::classic());
        std::string key;
        if (!(row >> key) || key.starts_with('#')) continue;
        try {
            parse(key, row);
            end_line(row);
        } catch (const Error& e) {
            throw Error("Line " + std::to_string(number) + " (" + key + ") " + e.what());
        }
    }
}

void write_value(std::ostream& out, float v) {
    char text[64];
    const auto result = std::to_chars(text, text + sizeof(text), v);
    out.write(text, result.ptr - text);
}
void write_value(std::ostream& out, Vec3 v) {
    write_value(out, v.x);
    out << ' ';
    write_value(out, v.y);
    out << ' ';
    write_value(out, v.z);
}
void write_value(std::ostream& out, const Asset& v) {
    out << std::quoted(v.path);
}
void read_value(std::istream& in, Asset& v) {
    std::string path;
    in >> std::ws;
    check(in.peek() == '"' && bool(in >> std::quoted(path)) && path.size() < sizeof(v.path),
          "Expected a quoted asset path of at most 191 bytes");
    v = {};
    std::copy(path.begin(), path.end(), v.path);
}
void write_value(std::ostream& out, auto v) {
    out << v;
}
void read_value(std::istream& in, Vec3& v) {
    in >> v.x >> v.y >> v.z;
}
void read_value(std::istream& in, auto& v) {
    in >> v;
}
}  // namespace

std::string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    auto length = std::streamoff(in.tellg());
    if (length < 0 || length > std::streamoff(max_file))
        throw Error("Cannot read " + path.string() + " (8 MiB limit)");
    std::string text(std::size_t(length), '\0');
    in.seekg(0);
    if (!in.read(text.data(), length) || in.peek() != EOF)
        throw Error("File changed while reading");
    return text;
}

void save_file(const fs::path& path, const std::string& data) {
    check(data.size() <= max_file, "File exceeds 8 MiB");
    auto temp = path;
    temp +=
        "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".tmp";
    std::ofstream out(temp, std::ios::binary);
    if (!out) throw Error("Cannot create " + temp.string());
    out << data;
    out.close();
    std::error_code ec;
    if (out) {
        fs::rename(temp, path, ec);
        if (!ec) return;
    }
    fs::remove(temp, ec);
    throw Error("Save failed for " + path.string());
}

std::string encode(const Scene& scene, const Schema& schema) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<float>::max_digits10) << std::boolalpha
        << "scene 1\n";
    std::set<Id> ids;
    std::set<std::string> unique;
    for (const auto& object : scene.objects) {
        check(object.id && ids.insert(object.id).second, "Missing or duplicate entity ID");
        check_name(object.name);
        check(object.components.contains("Transform"), "Entity missing Transform");
        out << "\nentity " << object.id << ' ' << std::quoted(object.name) << '\n';
        for (const auto& [name, data] : object.components) {
            const Type& type = schema.type(name);
            check(!type.unique || unique.insert(name).second, "Only one " + name + " is allowed");
            check(data.type() == type.defaults.type(), "Incorrect component data for " + name);
            out << '[' << name << "]\n";
            for (const auto& field : type.fields) {
                auto value = field.read(data);
                field.validate(value);
                out << field.name << " = ";
                std::visit([&](auto v) { write_value(out, v); }, value);
                out << '\n';
            }
        }
    }
    out << "\nend\n";
    return out.str();
}

Scene decode(const std::string& text, const Schema& schema) {
    Scene scene;
    std::set<Id> ids;
    std::set<std::string> unique;
    std::set<std::string> assigned;
    const Type* type    = nullptr;
    std::any* component = nullptr;
    bool header = false, done = false;
    lines(text, [&](const std::string& key, std::istream& row) {
        check(!done, "Unexpected content after end");
        if (!header) {
            int version;
            check(key == "scene" && bool(row >> version) && version == 1, "Expected scene 1");
            header = true;
        } else if (key == "entity" || key == "end") {
            if (!scene.objects.empty())
                check(scene.objects.back().components.contains("Transform"),
                      "Entity missing Transform");
            if (key == "end") {
                done = true;
                return;
            }
            std::int64_t id;
            check(bool(row >> id) && id > 0 && id <= std::numeric_limits<Id>::max() &&
                      ids.insert(Id(id)).second,
                  "Invalid or duplicate entity ID");
            scene.objects.push_back({Id(id), quoted_text(row), {}});
            type = nullptr;
        } else if (key.starts_with('[') && key.ends_with(']')) {
            check(!scene.objects.empty(), "Component outside entity");
            const auto name = key.substr(1, key.size() - 2);
            type            = &schema.type(name);
            check(!type->unique || unique.insert(name).second, "Only one " + name + " is allowed");
            auto [it, inserted] = scene.objects.back().components.emplace(name, type->defaults);
            check(inserted, "Duplicate component");
            component = &it->second;
            assigned.clear();
        } else {
            check(type && assigned.insert(key).second, "Missing component or duplicate property");
            const auto field = std::ranges::find(type->fields, key, &Property::name);
            check(field != type->fields.end(), "Unknown property");
            assignment(row);
            auto value = field->read(*component);
            row >> std::boolalpha;
            std::visit([&](auto& v) { read_value(row, v); }, value);
            check(!row.fail(), "Invalid property value");
            field->validate(value);
            field->write(*component, value);
        }
    });
    check(done, "Incomplete scene. Expected end on its own line.");
    return scene;
}

Project open(const fs::path& path) {
    const auto folder = fs::canonical(path);
    Project p;
    p.root = folder.filename() == "project.toml" && fs::is_regular_file(folder)
                 ? folder.parent_path()
                 : folder;
    std::set<std::string> seen;
    lines(read_file(p.root / "project.toml"), [&](const std::string& key, std::istream& row) {
        check(seen.insert(key).second, "Duplicate project key");
        assignment(row);
        if (key == "version") {
            int version;
            check(bool(row >> version) && version == 1, "Unsupported project version");
        } else if (key == "name")
            p.name = quoted_text(row);
        else if (key == "start_scene")
            p.scene = quoted_text(row);
        else
            throw Error("Unknown project key");
    });
    check(seen.size() == 3 && p.scene.is_relative() && p.scene.extension() == ".scene",
          "Expected version, name and a relative start_scene ending in .scene");
    const auto resolved = fs::canonical(p.root / p.scene);
    const auto relative = resolved.lexically_relative(p.root);
    check(!relative.empty() && *relative.begin() != ".." && fs::is_regular_file(resolved),
          "Scene must be a file inside the project");
    p.scene = resolved;
    check(fs::is_directory(p.root / "assets"), "Missing assets folder");
    return p;
}

Scene starter() {
    Scene s;
    auto& camera                = s.add("Main Camera");
    camera.pose()               = {{5, 3.5f, 8}, {-16, -32, 0}};
    camera.components["Camera"] = CameraSettings{};
    auto& sun                   = s.add("Sun");
    sun.pose()                  = {{-3, 4, 0}, {-48, 38, 0}};
    sun.components["Sun"]       = Sun{};
    auto& floor                 = s.add("Ground");
    floor.pose()                = {{0, -.15f, 0}, {}, {9, .3f, 8}};
    floor.components["Mesh"]    = MeshRenderer{0, {.28f, .34f, .42f}, .83f};
    auto& box                   = s.add("Cube");
    box.pose().position         = {0, .75f, 0};
    box.pose().scale            = {1.5f, 1.5f, 1.5f};
    box.components["Mesh"]      = MeshRenderer{0, {.98f, .27f, .08f}, .32f, .16f};
    box.components["Spin"]      = Spin{};
    return s;
}

Project create(const fs::path& folder) {
    check(!folder.empty() &&
              (!fs::exists(folder) || (fs::is_directory(folder) && fs::is_empty(folder))),
          "Choose a new or empty project folder");
    const auto root = fs::absolute(folder).lexically_normal();
    auto name       = (root.filename().empty() ? root.parent_path() : root).filename().string();
    check_name(name);
    for (auto dir : {"assets", "scenes", "src"})
        fs::create_directories(root / dir);
    save_file(root / "assets/.gitkeep", "");
    save_file(root / "src/game.cpp", R"(#include "engine/project.h"

// Build with -DENGINE_GAME_PROJECT pointing at this project, then add Mover to an entity.
struct Mover {
    float speed = 3;
};

void register_game(engine::project::Schema& schema) {
    using namespace engine;
    using namespace engine::project;
    schema.component<Mover>("Mover").field("Speed", &Mover::speed, 0, 12);
    schema.system([](World& world, const Tick& tick) {
        const float axis = AxisBinding{Key::Right, Key::Left}.read(tick.input);
        world.each<Pose, const Mover>([&](Entity, Pose& pose, const Mover& mover) {
            pose.position.x += axis * mover.speed * tick.seconds;
        });
    });
}
)");
    save_file(root / "scenes/main.scene", encode(starter(), Schema{}));
    std::ostringstream manifest;
    manifest << "version = 1\nname = " << std::quoted(name)
             << "\nstart_scene = \"scenes/main.scene\"\n";
    save_file(root / "project.toml", manifest.str());
    return open(root);
}
}  // namespace engine::project
