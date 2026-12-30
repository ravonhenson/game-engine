#include "walk.h"

#include "engine/forest.h"
#include "engine/planet_math.h"

namespace planet_view {
namespace planet = engine::planet;
using planet::Biome;
using planet::Surface;
namespace {
constexpr float walk_speed = 4.5f, fast_speed = 30;

Direction unit(Direction v) {
    return planet::normalize(v);
}
bool wet(const Planet& p, std::int32_t cell) {
    return p.sea(cell) || p.biome[cell] == Biome::lake;
}
bool clear_to_stand(const Surface& surface, Direction place) {
    if (!surface.blocks().empty()) {
        const auto center = surface.ground(place) + place * .92;
        for (auto i : surface.nearby(center, 1.2).blocks) {
            const auto& block = surface.blocks()[i];
            const auto d      = center - block.center;
            if (planet::length(d) > block.bound + 1.2) continue;
            const engine::Quaternion offset{float(d.x), float(d.y), float(d.z), 0};
            const auto local = engine::conjugate(block.rotation) * offset * block.rotation;
            const auto half  = block.size * .5f;
            if (std::abs(local.x) < half.x + .35f && std::abs(local.y) < half.y + .92f &&
                std::abs(local.z) < half.z + .35f)
                return false;
        }
    }
    for (auto tile : planet::tiles_near(place, 2., surface.radius(), planet::tree_level(surface)))
        for (const auto& tree : planet::trees(surface, tile))
            if (planet::length(unit(tree.foot) - place) * surface.radius() < tree.radius + 1.)
                return false;
    return true;
}
// The closest dry ground, found by circling outward.
Direction find_dry(const Surface& surface, Direction start, std::int32_t cell) {
    const auto side  = unit(planet::cross(
                   std::abs(start.y) < .9 ? Direction{0, 1, 0} : Direction{1, 0, 0}, start)),
               ahead = planet::cross(start, side);
    for (int i = 0; i < 1500; ++i) {
        const double turn = i * 2.4, away = 6 * std::sqrt(i) / surface.radius();
        const auto spot =
            unit(start + side * (away * std::cos(turn)) + ahead * (away * std::sin(turn)));
        if (surface.depth(spot, cell) < -.5 && clear_to_stand(surface, spot)) return spot;
    }
    return start;
}

}  // namespace

Direction Walk::dry_spot(const World& world, std::int32_t cell) {
    return find_dry(world.surface, world.surface.from_grid(world.grid.cells[cell]), cell);
}
Direction Walk::dry_spot(const World& world, Direction place) {
    return find_dry(world.surface, place, world.grid.nearest(world.surface.to_grid(place)));
}
bool Walk::allowed(const Planet& planet, std::int32_t cell) {
    return cell >= 0 && !wet(planet, cell);
}

bool Walk::can_land(const World& world, Direction place) {
    std::int32_t cell = 0;
    return world.surface.depth(place, cell) < .3 && clear_to_stand(world.surface, place);
}

Walk::Walk(const World& world, Direction start, Direction forward, float pitch)
    : world_(world),
      regions_(world.surface),
      hero_(regions_.add_character(world.surface.ground(start) + start * .02)),
      forward_(unit(planet::level(forward, start))),
      pitch_(pitch),
      cell_(world.grid.nearest(world.surface.to_grid(start))) {
    before_ = now_ = regions_.state(hero_)->position;
}

Direction Walk::direction() const {
    return unit(now_);
}
double Walk::height() const {
    return planet::length(now_) - world_.surface.radius();
}
double Walk::underwater() const {
    std::int32_t cell = cell_;
    return world_.surface.submersion(now_, cell);
}
float Walk::speed() const {
    return float(planet::length(now_ - before_) * 60);
}

void Walk::look(float dx, float dy) {
    constexpr float turn = .0035f;
    const double angle   = dx * turn;
    const auto right     = planet::cross(forward_, unit(now_));
    forward_             = unit(forward_ * std::cos(angle) + right * std::sin(angle));
    pitch_               = std::clamp(pitch_ - dy * turn, -1.5f, 1.5f);
}
void Walk::steer(const engine::Input& input) {
    using engine::Key;
    auto held = [&](Key a, Key b) { return float(input.held(a) || input.held(b)); };
    ahead_    = held(Key::W, Key::Up) - held(Key::S, Key::Down);
    right_    = held(Key::D, Key::Right) - held(Key::A, Key::Left);
    fast_     = input.held(Key::Shift);
    impulse_ |= input.pressed(Key::Space);
}

void Walk::step() {
    const auto& surface = world_.surface;
    const auto up       = unit(now_);
    forward_            = unit(planet::level(forward_, up));
    auto move           = forward_ * ahead_ + planet::cross(forward_, up) * right_;
    if (const double size = planet::length(move); size > 0) {
        const double pace = fast_ ? fast_speed : walk_speed;
        move              = move * (pace / size);
    }
    regions_.set_desired_velocity(hero_, move);
    // Viewer inputs for exercising the controller on land and in water.
    const bool launch = impulse_ && regions_.state(hero_)->grounded;
    impulse_          = false;
    regions_.set_vertical_motion(
        hero_, {.delta_speed = launch ? 5.f : 0.f, .buoyancy = 1.5f, .drag = 6.f});
    regions_.step();
    before_ = now_;
    now_    = regions_.state(hero_)->position;
    cell_   = world_.grid.nearest(surface.to_grid(unit(now_)), cell_);
}

Viewer Walk::viewer(double alpha) const {
    const auto foot = before_ + (now_ - before_) * alpha;
    return {foot + unit(foot) * eye_height, forward_, pitch_,
            std::max(.1, eye_height - underwater())};
}
}  // namespace planet_view
