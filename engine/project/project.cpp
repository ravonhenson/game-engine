#include "engine/project.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>

#include "engine/hierarchy.h"

namespace engine::project {
namespace {
bool identifier(const std::string& name) {
    return !name.empty() && name.size() <= 64 &&
           name.find_first_not_of(
               "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789") ==
               std::string::npos;
}
}  // namespace

void Property::validate(const Value& value) const {
    auto check = [&](float v) {
        if (!std::isfinite(v) || v < low || v > high)
            throw std::invalid_argument(name + " is outside the allowed range");
    };
    if (auto v = std::get_if<Vec3>(&value)) {
        check(v->x);
        check(v->y);
        check(v->z);
    } else if (auto v = std::get_if<float>(&value))
        check(*v);
    else if (auto v = std::get_if<int>(&value))
        check(float(*v));
    else if (auto v = std::get_if<Asset>(&value)) {
        auto end = std::ranges::find(v->path, '\0');
        if (end == std::end(v->path)) throw std::invalid_argument("Asset path too long");
        const std::filesystem::path path(v->path);
        if (path.is_absolute() || std::ranges::find(path, "..") != path.end() ||
            std::string_view(v->path).find_first_of("\r\n\t") != std::string_view::npos)
            throw std::invalid_argument("Expected a path below assets/");
    }
}

void Type::append(Property p) {
    const auto value = p.read(defaults);
    if (!identifier(p.name) || p.name == "entity" || p.name == "end" || !std::isfinite(p.low) ||
        !std::isfinite(p.high) ||
        (std::holds_alternative<int>(value) &&
         (p.low < float(std::numeric_limits<int>::min() / 2) ||
          p.high >= float(std::numeric_limits<int>::max() / 2) || p.low != std::trunc(p.low) ||
          p.high != std::trunc(p.high))) ||
        !(p.low < p.high) || (p.color && !std::holds_alternative<Vec3>(value)) ||
        (!p.choices.empty() && (!std::holds_alternative<int>(value) || p.low != 0 ||
                                p.high != float(p.choices.size() - 1))) ||
        std::ranges::find(fields, p.name, &Property::name) != fields.end())
        throw std::invalid_argument("Invalid or duplicate field " + p.name);
    p.validate(value);
    fields.push_back(std::move(p));
}

Type& Schema::insert(std::string name, Type type) {
    if (!identifier(name) || types_.contains(name) || type.defaults.type() == typeid(Identity))
        throw std::invalid_argument("Invalid or duplicate component " + name);
    for (const auto& entry : types_)
        if (type.defaults.type() == entry.second.defaults.type())
            throw std::invalid_argument("Component already registered as " + entry.first);
    return types_.emplace(std::move(name), std::move(type)).first->second;
}

const Type& Schema::type(const std::string& name) const {
    auto it = types_.find(name);
    if (it == types_.end()) throw std::invalid_argument("Unknown component " + name);
    return it->second;
}

Schema::Schema() {
    component<Pose>("Transform")
        .field("Position", &Pose::position, -10000, 10000)
        .field("Rotation", &Pose::rotation, -360, 360)
        .field("Scale", &Pose::scale, .01f, 1000);
    component<MeshRenderer>("Mesh")
        .field("Shape", &MeshRenderer::shape, 0, 2, false, {"Cube", "Sphere", "Cylinder"})
        .field("Model", &MeshRenderer::model)
        .field("Materials", &MeshRenderer::materials, 0, 1, false, {"Inspector", "Imported"})
        .field("Texture", &MeshRenderer::texture)
        .color("Color", &MeshRenderer::color)
        .field("Roughness", &MeshRenderer::roughness, .06f, 1)
        .field("Metallic", &MeshRenderer::metallic)
        .field("Emission", &MeshRenderer::emission, 0, 8)
        .field("Visible", &MeshRenderer::visible);
    component<Sun>("Sun")
        .unique()
        .color("Color", &Sun::color)
        .field("Intensity", &Sun::intensity, 0, 20)
        .field("Ambient", &Sun::ambient, 0, 4)
        .field("Shadows", &Sun::shadows);
    component<CameraSettings>("Camera").unique().field("Exposure", &CameraSettings::exposure, .05f,
                                                       5);
    component<Point>("PointLight")
        .color("Color", &Point::color)
        .field("Power", &Point::power, 0, 100)
        .field("Range", &Point::range, 0, 10000);
    component<Spot>("SpotLight")
        .color("Color", &Spot::color)
        .field("Power", &Spot::power, 0, 100)
        .field("Range", &Spot::range, 0, 10000)
        .field("Angle", &Spot::angle, 1, 90)
        .field("Softness", &Spot::softness, .01f, 1);
    component<Spin>("Spin").field("Speed", &Spin::speed, -360, 360);
    system([](World& world, const Tick& tick) {
        world.each<Pose, const Spin>([&](Entity, Pose& pose, const Spin& spin) {
            pose.rotation.y = std::fmod(pose.rotation.y + tick.seconds * spin.speed, 360.f);
        });
    });
}

void Schema::advance(World& world, const Tick& tick) const {
    for (const auto& system : systems_)
        system(world, tick);
}

Object* Scene::find(Id id) {
    auto it = std::ranges::find(objects, id, &Object::id);
    return it == objects.end() ? nullptr : &*it;
}
const Object* Scene::find(Id id) const {
    auto it = std::ranges::find(objects, id, &Object::id);
    return it == objects.end() ? nullptr : &*it;
}
Object& Scene::add(std::string name) {
    Id id = objects.empty() ? 1 : std::ranges::max_element(objects, {}, &Object::id)->id + 1;
    if (!id) {
        id = 1;
        while (id && find(id))
            ++id;
        if (!id) throw std::overflow_error("Scene IDs exhausted");
    }
    return objects.emplace_back(Object{id, std::move(name), {{"Transform", Pose{}}}});
}

PlaySession::PlaySession(const Schema& schema, const Scene& scene)
    : schema_(schema), scene_(scene) {
    for (const auto& object : scene_.objects) {
        const auto entity = world_.create(Identity{object.id, object.parent});
        if (object.id >= next_id_ && next_id_) next_id_ = object.id + 1;
        if (!entities_.emplace(object.id, entity).second)
            throw std::invalid_argument("Duplicate entity ID");
        for (const auto& [key, value] : object.components)
            schema_.type(key).install(world_, entity, value);
    }
}

void PlaySession::apply(Id id, const std::string& key) {
    auto* object = scene_.find(id);
    if (!object) throw std::invalid_argument("Missing entity");
    schema_.type(key).install(world_, entities_.at(id), object->components.at(key));
}

bool PlaySession::patch(const Scene& previous, const Scene& updated) {
    if (previous.objects.size() != updated.objects.size()) return false;
    std::map<Id, const Object*> prior;
    for (const auto& object : previous.objects)
        prior.emplace(object.id, &object);
    std::map<Id, const Object*> next;
    for (const auto& object : updated.objects) {
        const auto it = prior.find(object.id);
        if (it == prior.end() || it->second->parent != object.parent) return false;
        const auto& components = it->second->components;
        if (components.size() != object.components.size()) return false;
        for (const auto& [key, data] : object.components)
            if (!components.contains(key)) return false;
        next.emplace(object.id, &object);
    }
    // Systems may have moved or removed objects since Play began.
    for (auto& object : scene_.objects) {
        if (!prior.contains(object.id)) continue;
        const auto& old         = *prior.at(object.id);
        const auto& replacement = *next.at(object.id);
        object.name             = replacement.name;
        for (auto& [key, data] : object.components) {
            if (!old.components.contains(key)) continue;
            const auto& type = schema_.type(key);
            bool changed     = false;
            for (const auto& field : type.fields) {
                const auto value = field.read(replacement.components.at(key));
                if (field.read(old.components.at(key)) == value) continue;
                field.write(data, value);
                changed = true;
            }
            if (changed) type.install(world_, entities_.at(object.id), data);
        }
    }
    return true;
}

void PlaySession::step(const Input& input) {
    schema_.advance(world_, Tick{++tick_, input});
    // Resolve removals against the previous scene while every object still has its transform.
    std::set<Id> removed;
    for (const auto& object : scene_.objects)
        if (!world_.get<Pose>(entities_.at(object.id))) removed.insert(object.id);
    if (!removed.empty()) {
        const Hierarchy tree(scene_);
        for (auto id : tree.subtree(0)) {
            if (!id || !removed.contains(tree.at(id).parent)) continue;
            removed.insert(id);
            const auto entity = entities_.at(id);
            if (world_.alive(entity)) world_.destroy(entity);
        }
    }

    // A gameplay system can create a visible entity with ordinary ECS components.
    // Reserve Identity for the bridge so runtime IDs never replace authored IDs.
    world_.each<const Pose>([&](Entity entity, const Pose&) {
        if (const auto* identity = world_.get<Identity>(entity)) {
            auto it = entities_.find(identity->id);
            if (it != entities_.end() && it->second == entity) return;
        }
        if (!next_id_) next_id_ = 1;
        while (entities_.contains(next_id_))
            ++next_id_;
        const auto id = next_id_++;
        entities_.emplace(id, entity);
        world_.set(entity, Identity{id});
        scene_.objects.push_back({id, "Entity " + std::to_string(id), {}});
    });
    std::erase_if(scene_.objects, [&](Object& object) {
        const auto entity = entities_.at(object.id);
        if (removed.contains(object.id)) {
            entities_.erase(object.id);
            return true;
        }
        for (const auto& [name, type] : schema_.types()) {
            auto it = object.components.find(name);
            if (it != object.components.end()) {
                if (!type.fetch(world_, entity, it->second)) object.components.erase(it);
            } else {
                std::any value;
                if (type.fetch(world_, entity, value))
                    object.components.emplace(name, std::move(value));
            }
        }
        return false;
    });
}
}  // namespace engine::project
