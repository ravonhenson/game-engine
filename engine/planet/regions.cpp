#include "engine/regions.h"

#include <algorithm>
#include <utility>
#include <vector>

#include "engine/planet_math.h"

namespace engine::planet {
namespace {
// Ground reaches much farther than this around each mover, so it need not follow every step.
constexpr double patience = 4;
}  // namespace

Regions::Regions(const Surface& surface, unsigned tick_rate)
    : surface_(surface), tick_rate_(tick_rate), hexes_(surface.radius()) {}

Mover Regions::add_character(Point feet, Direction velocity, physics::CharacterSettings settings) {
    return add({.kind = settings}, {.position = feet, .velocity = velocity});
}
Mover Regions::add_body(std::variant<physics::Box, physics::Sphere> shape,
                        const MoverState& state) {
    return std::visit([&](auto kind) { return add({.kind = kind}, state); }, shape);
}
Mover Regions::add(Item item, const MoverState& state) {
    const auto id        = ++last_;
    const auto [it, own] = items_.emplace(id, item);
    try {
        enter(it->second, hexes_.at(state.position), state);
    } catch (...) {
        const auto hex = it->second.hex;
        items_.erase(it);
        if (hex >= 0) support(hex);
        throw;
    }
    return Mover(id);
}
bool Regions::remove(Mover mover) {
    const auto it = items_.find(mover.id_);
    if (it == items_.end()) return false;
    leave(it->second);
    items_.erase(it);
    return true;
}
bool Regions::set_desired_velocity(Mover mover, Direction velocity) {
    const auto it = items_.find(mover.id_);
    if (it == items_.end()) return false;
    auto& item   = it->second;
    auto& region = *regions_.at(item.hex);
    if (!region.world().set_desired_velocity(item.character, region.patch().turn_local(velocity)))
        return false;
    item.desired = velocity;
    return true;
}
bool Regions::set_vertical_motion(Mover mover, physics::VerticalMotion motion) {
    auto it = items_.find(mover.id_);
    if (it == items_.end()) return false;
    auto& item           = it->second;
    const auto* settings = std::get_if<physics::CharacterSettings>(&item.kind);
    if (!settings) return false;
    auto& world = regions_.at(item.hex)->world();
    if (motion.buoyancy != 0 || motion.drag != 0) {
        const double depth  = surface_.submersion(read(item).position, item.cell);
        const auto fraction = float(std::min(1., depth / settings->height));
        motion.buoyancy *= fraction;
        motion.drag *= fraction;
    }
    if (!world.set_vertical_motion(item.character, motion)) return false;
    item.pending = motion;
    return true;
}
std::optional<MoverState> Regions::state(Mover mover) const {
    const auto it = items_.find(mover.id_);
    if (it == items_.end()) return std::nullopt;
    return read(it->second);
}
Region* Regions::region(std::int32_t hex) {
    const auto it = regions_.find(hex);
    return it == regions_.end() ? nullptr : it->second.get();
}

MoverState Regions::read(const Item& item) const {
    auto& region      = *regions_.at(item.hex);
    const auto& patch = region.patch();
    if (const auto s = region.world().character_state(item.character))
        return {.position = patch.planet(s->position),
                .velocity = patch.turn_planet(s->velocity),
                .grounded = s->grounded,
                .hex      = item.hex};
    const auto pose   = *region.world().pose(item.body);
    const auto motion = *region.world().velocity(item.body);
    return {.position = patch.planet(pose.position),
            .velocity = patch.turn_planet(motion.linear),
            .spin     = patch.turn_planet(motion.angular),
            .rotation = patch.rotation() * pose.rotation,
            .hex      = item.hex};
}

void Regions::enter(Item& item, std::int32_t hex, const MoverState& state) {
    item.hex = hex;
    item.at  = state.position;
    support(hex);  // The ground must be there first
    spawn(item, state);
}

void Regions::spawn(Item& item, const MoverState& state) {
    auto& region        = *regions_.at(item.hex);
    const auto& patch   = region.patch();
    const auto position = patch.local(state.position), velocity = patch.turn_local(state.velocity);
    if (auto* character = std::get_if<physics::CharacterSettings>(&item.kind)) {
        character->position = position;
        character->velocity = velocity;
        item.character      = region.world().create_character(*character);
        region.world().set_desired_velocity(item.character, patch.turn_local(item.desired));
        region.world().set_vertical_motion(item.character, item.pending);
        return;
    }
    // Rounding grows with every crossing, and physics insists on unit length.
    auto turn = conjugate(patch.rotation()) * state.rotation;
    const float scale =
        1 / std::sqrt(turn.x * turn.x + turn.y * turn.y + turn.z * turn.z + turn.w * turn.w);
    turn = {turn.x * scale, turn.y * scale, turn.z * scale, turn.w * scale};
    const physics::BodySettings settings{.pose             = {position, turn},
                                         .linear_velocity  = velocity,
                                         .angular_velocity = patch.turn_local(state.spin)};
    if (const auto* box = std::get_if<physics::Box>(&item.kind))
        item.body = region.world().create(*box, settings);
    else
        item.body = region.world().create(std::get<physics::Sphere>(item.kind), settings);
}
void Regions::leave(Item& item) {
    auto& world = regions_.at(item.hex)->world();
    world.remove_character(item.character);
    world.remove(item.body);
    support(std::exchange(item.hex, -1));
}

// Loads and drops ground for whoever is in a hex, or the whole hex once it is empty.
void Regions::support(std::int32_t hex) {
    const auto patch = hexes_.patch(hex);
    std::vector<Vec3> points;
    for (auto& [id, item] : items_)
        if (item.hex == hex) {
            item.supported = item.at;
            points.push_back(patch.local(item.at));
        }
    if (points.empty()) {
        regions_.erase(hex);
        return;
    }
    auto& region = regions_[hex];
    if (!region) region = std::make_unique<Region>(surface_, patch, tick_rate_);
    region->support(points);
}

void Regions::step() {
    // Find possible contacts in planet coordinates. Ownership can lag a crossing by
    // ten meters, so distance to the geometric border alone would miss some pairs.
    struct Bound {
        std::uint64_t id;
        const Item* item;
        MoverState state;
        double reach;
        double left() const { return state.position.x - reach; }
    };
    std::vector<Bound> bounds;
    bounds.reserve(items_.size());
    std::set<std::int32_t> stale;
    for (auto& [id, item] : items_) {
        const auto now = read(item);
        item.at        = now.position;
        if (const auto next = hexes_.follow(item.at, item.hex); next != item.hex) {
            leave(item);
            enter(item, next, now);
        } else if (length(item.at - item.supported) > patience ||
                   regions_.at(item.hex)->needs_update()) {
            stale.insert(item.hex);
        }
        // Include one tick of travel and room for predictive contacts.
        double reach = length(now.velocity) / tick_rate_ + .1;
        if (const auto* c = std::get_if<physics::CharacterSettings>(&item.kind))
            reach += c->height + c->half_width + c->step_height +
                     (length(item.desired) + std::abs(item.pending.delta_speed)) / tick_rate_;
        else if (const auto* box = std::get_if<physics::Box>(&item.kind))
            reach += std::sqrt(dot(box->half_extents, box->half_extents));
        else
            reach += std::get<physics::Sphere>(item.kind).radius;
        bounds.push_back({id, &item, now, reach});
    }
    for (auto hex : stale)
        if (regions_.contains(hex)) support(hex);
    // Simulate both sides from the same snapshot. A copy can push a local body,
    // but only the original's world keeps the result. Never load a hex for a copy.
    std::map<std::int32_t, std::map<std::uint64_t, const Bound*>> copies;
    if (regions_.size() > 1) {
        std::sort(bounds.begin(), bounds.end(),
                  [](const Bound& a, const Bound& b) { return a.left() < b.left(); });
        for (auto i = bounds.begin(); i != bounds.end(); ++i) {
            for (auto j = i + 1; j != bounds.end() && j->left() <= i->state.position.x + i->reach;
                 ++j) {
                if (i->item->hex == j->item->hex ||
                    length(i->state.position - j->state.position) > i->reach + j->reach)
                    continue;
                copies[i->item->hex][j->id] = &*j;
                copies[j->item->hex][i->id] = &*i;
            }
        }
    }
    for (auto& [hex, region] : regions_) {
        struct Visitors {
            physics::World& world;
            std::vector<Item> items;
            ~Visitors() {
                for (const auto& item : items) {
                    world.remove_character(item.character);
                    world.remove(item.body);
                }
            }
        } visitors{region->world(), {}};
        if (auto it = copies.find(hex); it != copies.end()) {
            visitors.items.reserve(it->second.size());
            for (const auto& [id, source] : it->second) {
                auto& copy = visitors.items.emplace_back(Item{.kind    = source->item->kind,
                                                              .desired = source->item->desired,
                                                              .pending = source->item->pending,
                                                              .hex     = hex});
                spawn(copy, source->state);
            }
        }
        region->world().step();
    }
    for (auto& [id, item] : items_)
        item.pending = {};
}
}  // namespace engine::planet
