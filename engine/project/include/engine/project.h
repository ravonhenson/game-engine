#pragma once

#include <any>
#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

#include "engine/input.h"
#include "engine/math.h"
#include "engine/world.h"

namespace engine::project {
using Id = std::uint32_t;
struct Identity {
    Id id;
    Id parent{};
};
struct Pose {
    Vec3 position{}, rotation{}, scale{1, 1, 1};  // Euler degrees, local X then Y then Z.
};
struct Asset {
    char path[192]{};
    bool operator==(const Asset&) const = default;
};
struct MeshRenderer {
    int shape{};
    Vec3 color{.32f, .65f, .91f};
    float roughness = .45f, metallic = 0, emission = 0;
    bool visible = true;
    Asset model{}, texture{};
    // Existing scenes use inspector settings. New model selections choose glTF materials.
    int materials = 0;  // 0 inspector, 1 imported
};
struct Sun {
    Vec3 color{1, .87f, .7f};
    float intensity = 4, ambient = .8f;
    bool shadows = true;
};
struct CameraSettings {
    float exposure = 1;
};
struct Point {
    Vec3 color{1, .55f, .25f};
    float power = 8, range = 0;
};
struct Spot {
    Vec3 color{1, .9f, .75f};
    float power = 12, range = 10;
    float angle = 30, softness = .25f;  // Outer half-angle in degrees, fractional edge width.
};
struct Spin {
    float speed = 45;
};
struct Tick {
    std::uint64_t number;
    const Input& input;
    static constexpr float seconds = 1.f / 60;
};

// Authored data is copyable. Only stable names and IDs cross the file boundary.
struct Object {
    Id id{};
    std::string name;
    std::map<std::string, std::any> components;
    Id parent{};  // Zero denotes a root. Pose is relative to this entity.
    template <class T>
    T* get(const std::string& key) {
        auto it = components.find(key);
        return it == components.end() ? nullptr : std::any_cast<T>(&it->second);
    }
    template <class T>
    const T* get(const std::string& key) const {
        auto it = components.find(key);
        return it == components.end() ? nullptr : std::any_cast<T>(&it->second);
    }
    Pose& pose() { return std::any_cast<Pose&>(components.at("Transform")); }
    const Pose& pose() const { return std::any_cast<const Pose&>(components.at("Transform")); }
};
struct Scene {
    std::vector<Object> objects;
    Object* find(Id id);
    const Object* find(Id id) const;
    Object& add(std::string name);
    void reparent(Id id, Id parent, bool keep_world = true);
    // Duplicate and remove include the entire subtree.
    Object& duplicate(Id id);
    bool remove(Id id);
};

using Value = std::variant<float, int, bool, Vec3, Asset>;
struct Property {
    std::string name;
    float low, high;
    bool color;
    std::vector<std::string> choices;
    std::function<Value(const std::any&)> read;
    std::function<void(std::any&, const Value&)> write;
    void validate(const Value& value) const;
};
struct Type {
    std::any defaults;
    std::vector<Property> fields;
    void (*install)(World&, Entity, const std::any&);
    bool (*fetch)(World&, Entity, std::any&);
    bool unique = false;
    void append(Property property);
};

template <Component T>
class Registration {
public:
    explicit Registration(Type& type) : type_(type) {}
    Registration& unique() {
        type_.unique = true;
        return *this;
    }
    template <class F>
    Registration& field(std::string name, F T::* member, float low = 0, float high = 1,
                        bool color = false, std::vector<std::string> choices = {}) {
        type_.append({std::move(name), low, high, color, std::move(choices),
                      [member](const std::any& data) -> Value {
                          return std::any_cast<const T&>(data).*member;
                      },
                      [member](std::any& data, const Value& value) {
                          std::any_cast<T&>(data).*member = std::get<F>(value);
                      }});
        return *this;
    }
    Registration& color(std::string name, Vec3 T::* member) {
        return field(std::move(name), member, 0, 1, true);
    }

private:
    Type& type_;
};

class Schema {
public:
    Schema();
    template <Component T>
    Registration<T> component(std::string name) {
        Type type{T{},
                  {},
                  [](World& w, Entity e, const std::any& value) {
                      w.set(e, std::any_cast<const T&>(value));
                  },
                  [](World& w, Entity e, std::any& value) {
                      if (auto* component = w.get<T>(e)) {
                          if (auto* existing = std::any_cast<T>(&value))
                              *existing = *component;
                          else
                              value = *component;
                          return true;
                      }
                      return false;
                  }};
        return Registration<T>(insert(std::move(name), std::move(type)));
    }
    using System = std::function<void(World&, const Tick&)>;
    void system(System fn) { systems_.push_back(std::move(fn)); }
    const auto& types() const { return types_; }
    const Type& type(const std::string& name) const;
    void advance(World& world, const Tick& tick) const;

private:
    Type& insert(std::string name, Type type);
    std::map<std::string, Type> types_;
    std::vector<System> systems_;
};

// A new instance materializes authored components into an independent ECS world.
class PlaySession {
public:
    PlaySession(const Schema& schema, const Scene& scene);
    void step(const Input& input = {});
    void apply(Id id, const std::string& component);
    // Reload authored differences only. Structural changes need a new session.
    bool patch(const Scene& previous, const Scene& updated);
    World& world() { return world_; }
    Scene& scene() { return scene_; }
    std::uint64_t tick() const { return tick_; }

private:
    Schema schema_;  // Each session owns its systems, including their captured state.
    World world_;
    Scene scene_;
    std::map<Id, Entity> entities_;
    Id next_id_ = 1;
    std::uint64_t tick_{};
};

struct Project {
    std::filesystem::path root, scene;  // Canonical root and startup scene.
    std::string name;

    // Scene names exchanged with the editor are project-relative paths.
    std::vector<std::filesystem::path> scenes() const;
    std::filesystem::path resolve_scene(const std::filesystem::path& relative) const;
    void set_start_scene(const std::filesystem::path& relative, const Schema&);
};
Project create(const std::filesystem::path& folder);
Project open(const std::filesystem::path& folder);
Scene starter();
std::string encode(const Scene&, const Schema&);
Scene decode(const std::string&, const Schema&);
std::string read_file(const std::filesystem::path&);
// Creation fails if the name is taken. Saving replaces the previous file atomically.
void create_file(const std::filesystem::path&, const std::string&);
void save_file(const std::filesystem::path&, const std::string&);
}  // namespace engine::project
