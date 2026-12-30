#include "panel.h"

#include <algorithm>
#include <random>

#include "engine/planet_math.h"

namespace planet_view {
using namespace engine;
namespace planet_math = engine::planet;
namespace {
constexpr ImVec4 mint{.12f, .87f, .62f, 1}, muted{.45f, .59f, .67f, 1};
constexpr ImU32 gold       = IM_COL32(255, 186, 46, 255);
constexpr auto panel_flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize;

void heading(const char* text) {
    ImGui::PushFont(nullptr, 13);
    ImGui::TextColored(mint, "%s", text);
    ImGui::PopFont();
}
void title(const char* text) {
    ImGui::PushFont(nullptr, 23);
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
}
void label(const char* name) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(name);
    ImGui::SameLine(82);
    ImGui::SetNextItemWidth(-1);
}
}  // namespace

Panel::Panel() {
    auto& style            = ImGui::GetStyle();
    style.WindowPadding    = {18, 16};
    style.ItemSpacing      = {7, 9};
    style.FramePadding     = {8, 5};
    style.WindowRounding   = 12;
    style.FrameRounding    = 5;
    style.GrabRounding     = 4;
    style.WindowBorderSize = 1;
    auto* c                = style.Colors;
    c[ImGuiCol_WindowBg]   = {.006f, .014f, .025f, .96f};
    c[ImGuiCol_Border] = c[ImGuiCol_Separator] = {.065f, .11f, .14f, 1};
    c[ImGuiCol_FrameBg] = c[ImGuiCol_Button] = {.029f, .058f, .083f, 1};
    c[ImGuiCol_FrameBgHovered] = c[ImGuiCol_ButtonHovered] = {.038f, .115f, .14f, 1};
    c[ImGuiCol_FrameBgActive] = c[ImGuiCol_ButtonActive] = {.025f, .19f, .18f, 1};
    c[ImGuiCol_SliderGrab] = c[ImGuiCol_PlotHistogram] = mint;
}

void Panel::random_seed() {
    seed = int(std::random_device{}() % 1'000'000);
}

Panel::Request Panel::update(const DebugView& view, const Input& input, const Viewer& eye,
                             const World* world, const Generator& generator, bool preparing) {
    Request request;
    const auto* planet = world ? &world->planet : nullptr;
    const bool typing  = ImGui::GetIO().WantTextInput;
    if (!typing && input.pressed(Key::Tab)) visible_ = !visible_;
    if (!typing && input.pressed(Key::N)) {
        random_seed();
        request.generate = true;
    }
    if (planet) {
        select(view, input, eye, *world);
        outline(view, eye, *world);
    }
    const bool can_walk =
        planet && Walk::allowed(*planet, cell_) && !generator.busy() && !preparing;
    request.walk = can_walk && !typing && input.pressed(Key::Enter);
    if (!visible_) return request;

    ImGui::SetNextWindowPos({18, 18});
    ImGui::SetNextWindowSize({282, 0});
    ImGui::Begin("Planet", nullptr, panel_flags);
    heading("WORLD EDITOR");
    title("Planet");
    ImGui::Separator();
    // Changes apply when a control is released, so dragging never queues work.
    label("Seed");
    ImGui::InputInt("##seed", &seed, 1, 100);
    request.generate |= ImGui::IsItemDeactivatedAfterEdit();
    seed = std::max(0, seed);
    label("Land");
    ImGui::SliderFloat("##land", &land, 10, 80, "%.0f%%", ImGuiSliderFlags_AlwaysClamp);
    request.generate |= ImGui::IsItemDeactivatedAfterEdit();
    label("Plates");
    ImGui::SliderInt("##plates", &plates, 4, 40, "%d", ImGuiSliderFlags_AlwaysClamp);
    request.generate |= ImGui::IsItemDeactivatedAfterEdit();
    if (ImGui::Button("New planet  (N)", {-1, 31})) {
        random_seed();
        request.generate = true;
    }
    ImGui::Separator();
    heading("SHOW");
    constexpr const char* names[] = {"World", "Height", "Rain", "Rivers", "Plates"};
    for (int i = 0; i < int(std::size(names)); ++i) {
        if (i % 3) ImGui::SameLine();
        const bool active = int(layer) == i;
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{.013f, .22f, .17f, 1});
        if (ImGui::Button(names[i], {77, 29}) && !active) {
            layer           = Layer(i);
            request.repaint = true;
        }
        if (active) ImGui::PopStyleColor();
    }
    ImGui::BeginDisabled(layer != Layer::world);
    ImGui::Checkbox("Clouds", &clouds);
    ImGui::BeginDisabled(!clouds);
    label("Wind");
    ImGui::SliderFloat("##wind", &wind, 0, 20, "%.1fx", ImGuiSliderFlags_AlwaysClamp);
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    ImGui::Separator();
    if (generator.busy())
        ImGui::ProgressBar(generator.progress(), {-1, 22}, "Building planet...");
    else
        ImGui::TextColored(muted, "Click the ground to inspect it");
    ImGui::End();

    if (planet) {
        ImGui::SetNextWindowPos({312, 18}, ImGuiCond_Once);
        ImGui::SetNextWindowSize({232, 0});
        ImGui::Begin("World edits", nullptr,
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse |
                         ImGuiWindowFlags_AlwaysAutoResize);
        const auto* target = pad(*planet);
        const bool built =
            target && std::any_of(planet->blocks.begin(), planet->blocks.end(),
                                  [&](const auto& b) { return b.foundation == target->id; });
        ImGui::Text("Pads   %zu", planet->foundations.size());
        ImGui::BeginDisabled(preparing || generator.busy() || request.generate);
        if (hit_ && hit_->kind == planet_math::Target::tree)
            ImGui::TextColored(mint, "Tree selected");
        if (cell_ >= 0 && !selected_) {
            if (blocked_.empty())
                ImGui::TextColored(mint, "Placement clear");
            else
                ImGui::TextWrapped("%s", blocked_.c_str());
        }
        ImGui::BeginDisabled(cell_ < 0 || selected_ || !blocked_.empty());
        if (ImGui::Button("Place pad (12 m radius)", {-1, 0})) request.edit = Edit::level;
        ImGui::EndDisabled();
        if (target)
            ImGui::Text("%s pad #%llu", selected_ ? "Selected" : "Last",
                        static_cast<unsigned long long>(target->id));
        ImGui::BeginDisabled(!target);
        if (ImGui::Button(built ? "Remove shelter" : "Build shelter", {-1, 0}))
            request.edit = Edit::shelter;
        if (ImGui::Button("Visit pad", {81, 0})) request.edit = Edit::visit;
        ImGui::SameLine();
        ImGui::BeginDisabled(built);
        if (ImGui::Button("Remove pad", {-1, 0})) request.edit = Edit::remove;
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        ImGui::Separator();
        ImGui::Text("Caves   %zu", planet->caves.size());
        ImGui::BeginDisabled(cell_ < 0);
        if (ImGui::Button("Dig cave here", {-1, 0})) request.edit = Edit::dig;
        ImGui::EndDisabled();
        ImGui::BeginDisabled(planet->caves.empty());
        if (ImGui::Button("Visit cave", {83, 0})) request.edit = Edit::explore;
        ImGui::SameLine();
        if (ImGui::Button("Fill last", {-1, 0})) request.edit = Edit::fill;
        ImGui::BeginDisabled(planet->caves.empty() ||
                             planet->caves.back().length >= planet_math::cave_limit);
        if (ImGui::Button("Extend last by 5 m", {-1, 0})) request.edit = Edit::extend;
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        ImGui::Separator();
        if (ImGui::Button("Save", {83, 0})) ImGui::OpenPopup("Save world");
        ImGui::SameLine();
        if (ImGui::Button("Load", {-1, 0})) ImGui::OpenPopup("Load world");
        if (ImGui::BeginPopup("Save world")) {
            ImGui::TextUnformatted("Replace globe.world with this planet?");
            if (ImGui::Button("Save world")) {
                request.edit = Edit::save;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        if (ImGui::BeginPopup("Load world")) {
            ImGui::TextUnformatted("Discard unsaved changes and open globe.world?");
            if (ImGui::Button("Load world")) {
                request.edit = Edit::load;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
        ImGui::EndDisabled();
        ImGui::TextWrapped("%s", preparing || generator.busy() ? "Preparing terrain..."
                                 : status.empty()              ? "Click dry land to preview."
                                                               : status.c_str());
        ImGui::End();
    }
    if (planet && cell_ >= 0) {
        inspector(view, *planet, generator.grid());
        ImGui::Begin("Place", nullptr, panel_flags);
        ImGui::Separator();
        if (can_walk)
            request.walk |= ImGui::Button("Walk here  (Enter)", {-1, 31});
        else
            ImGui::TextColored(
                muted, generator.busy() ? "Building planet..." : "Pick dry land to walk on");
        ImGui::End();
    }
    ImGui::SetNextWindowPos({view.size.x * .5f, view.size.y - 16}, ImGuiCond_Always, {.5f, 1});
    ImGui::Begin("Controls", nullptr, panel_flags | ImGuiWindowFlags_NoInputs);
    ImGui::TextUnformatted("Scroll to fly down");
    ImGui::SameLine();
    ImGui::TextColored(
        muted, "  /  Drag to move    Right drag to turn    N new planet    Tab hide    Esc exit");
    ImGui::End();
    return request;
}

void Panel::walking(const DebugView& view, const Planet& planet, const Walk& walk) const {
    ImGui::SetNextWindowPos({18, 18});
    ImGui::Begin("Walk", nullptr, panel_flags | ImGuiWindowFlags_NoInputs);
    heading("CHARACTER");
    title(biome_names[std::size_t(planet.biome[walk.cell()])]);
    ImGui::TextColored(muted, "Height %.0f m    Speed %.0f m / s", walk.height(), walk.speed());
    ImGui::TextColored(muted, "Feet submerged %.2f m", walk.underwater());
    ImGui::End();
    ImGui::SetNextWindowPos({view.size.x * .5f, view.size.y - 16}, ImGuiCond_Always, {.5f, 1});
    ImGui::Begin("Controls", nullptr, panel_flags | ImGuiWindowFlags_NoInputs);
    ImGui::TextUnformatted("WASD move    Space impulse");
    ImGui::SameLine();
    ImGui::TextColored(muted, "  /  Shift fast    Drag to look    Scroll out or Esc to fly up");
    ImGui::End();
}

void Panel::select(const DebugView& view, const Input& input, const Viewer& eye,
                   const World& world) {
    if (ImGui::IsMouseClicked(0)) {
        pressed_ = !ImGui::GetIO().WantCaptureMouse;
        moved_   = 0;
    }
    const auto drag = input.drag(MouseButton::Left);
    moved_ += std::abs(drag.x) + std::abs(drag.y);
    if (!pressed_ || !ImGui::IsMouseReleased(0)) return;
    pressed_ = false;
    if (moved_ > 5) return;  // That was a drag, not a click.

    forget();
    status.clear();
    const auto& surface = world.surface;
    const auto ray  = planet_math::normalize(eye.turn_planet(view.direction(ImGui::GetMousePos())));
    const auto from = eye.position;
    // Step along the ray by its height over the ground, which never skips a hill by much.
    std::int32_t cell = 0;
    double along = 0, above = 0;
    const double b = planet_math::dot(from, ray), space = surface.radius() + 5000;
    if (const double c = planet_math::dot(from, from) - space * space; c > 0) {
        const double d = b * b - c;
        cell_          = -1;
        if (d < 0 || b > 0) return;
        along = -b - std::sqrt(d);
    }
    for (int step = 0; step < 400; ++step) {
        const auto at = from + ray * along;
        const auto d  = planet_math::normalize(at);
        above         = planet_math::length(at) - surface.radius() - surface.exterior(d, cell) -
                std::max(0., surface.depth(d, cell));
        if (above < .02 + 1e-4 * along || above > 20'000) break;
        along += .5 * above;
    }
    const bool ground = above <= 10 + 1e-3 * along;
    if (layer == Layer::world && eye.clearance < 128) {
        // Clip the local pick at the nearest visible ground, even when aiming through a wall.
        hit_ = planet_math::raycast(surface, from, ray, ground ? std::min(128., along) : 128.);
    }
    if (!ground && !hit_) return;
    place_ = planet_math::normalize(hit_ ? hit_->point : from + ray * along);
    if (hit_ && hit_->kind == planet_math::Target::tree) {
        const auto stand = planet_math::trees(surface, hit_->site);
        if (!stand.empty()) place_ = planet_math::normalize(stand.front().foot);
    }
    cell_ = world.grid.nearest(surface.to_grid(place_), cell);
    refresh(world);
    if (!hexes_) hexes_ = std::make_unique<Grid>(planet_math::hex_level);
    hex_ = hexes_->nearest(place_);
}

const planet_math::Foundation* Panel::pad(const Planet& planet) const {
    if (!selected_) return planet.foundations.empty() ? nullptr : &planet.foundations.back();
    for (const auto& f : planet.foundations)
        if (f.id == selected_) return &f;
    return nullptr;
}

void Panel::refresh(const World& world) {
    if (cell_ < 0) return;
    std::int32_t hint = 0;
    selected_         = world.surface.sample(place_, hint).foundation;
    if (hit_ && hit_->kind == planet_math::Target::building) {
        const auto id = hit_->id;
        if (std::any_of(world.planet.blocks.begin(), world.planet.blocks.end(),
                        [&](const auto& b) { return b.foundation == id; }))
            selected_ = id;
        else
            hit_.reset();
    }
    if (hit_ && hit_->kind == planet_math::Target::tree &&
        planet_math::trees(world.surface, hit_->site).empty())
        hit_.reset();
    blocked_.clear();
    if (!selected_) try {
            (void)planet_math::plan(world.surface, planet_math::PlacePad{place_, 12});
        } catch (const std::exception& e) {
            blocked_ = e.what();
        }
}

void Panel::outline(const DebugView& view, const Viewer& eye, const World& world) const {
    if (cell_ < 0 || !hexes_) return;
    std::int32_t cell = cell_;
    auto top          = [&](Direction d) {
        const auto& s = world.surface;
        return d * (s.radius() + s.exterior(d, cell) + std::max(0., s.depth(d, cell)));
    };
    const auto spot = top(place_);
    if (planet_math::dot(eye.position - spot, spot) <= 0) return;  // Beyond the horizon
    if (visible_ && layer == Layer::world && eye.clearance < 3000) {
        const auto* f     = selected_ ? pad(world.planet) : nullptr;
        const auto center = f ? f->center : place_;
        const auto x      = planet_math::normalize(planet_math::cross(
            center, std::abs(center.y) < .9 ? Direction{0, 1, 0} : Direction{1, 0, 0}));
        const auto y      = planet_math::cross(center, x);
        const auto color  = f                  ? gold
                            : blocked_.empty() ? IM_COL32(56, 238, 155, 240)
                                               : IM_COL32(255, 87, 69, 240);
        Vec3 last{};
        for (int i = 0; i <= 48; ++i) {
            const double angle = i * std::numbers::pi / 24;
            const auto edge    = planet_math::normalize(
                center + (x * std::cos(angle) + y * std::sin(angle)) *
                             ((f ? f->radius : 12) / world.surface.radius()));
            const auto next = eye.to_view(top(edge) + edge * .1);
            if (i) view.line(last, next, color, 2);
            last = next;
        }
        if (hit_)
            view.label(eye.to_view(hit_->point),
                       hit_->kind == planet_math::Target::tree ? "Tree" : "Building", gold);
    }
    if (const auto dot = view.project(eye.to_view(spot)))
        ImGui::GetBackgroundDrawList()->AddCircleFilled(*dot, 3.5f, gold);
    if (eye.clearance < 3000) return;  // The hex no longer fits on screen
    // Corners sit between each pair of adjacent neighbors.
    const auto center = hexes_->cells[hex_];
    const auto& near  = hexes_->neighbors[hex_];
    auto corner       = [&](std::int32_t a, std::int32_t b) {
        return eye.to_view(
            top(planet_math::normalize(hexes_->cells[a] + hexes_->cells[b] + center)));
    };
    for (auto a : near) {
        if (a < 0) continue;
        // Each side of the hex faces neighbor a, between the two cells beside it.
        std::array<Vec3, 2> ends{};
        int found = 0;
        for (auto b : near) {
            if (b < 0 || b == a || found == 2) continue;
            const auto& around = hexes_->neighbors[a];
            if (std::find(around.begin(), around.end(), b) != around.end())
                ends[found++] = corner(a, b);
        }
        if (found == 2) {
            view.line(ends[0], ends[1], IM_COL32(3, 8, 14, 230), 5);
            view.line(ends[0], ends[1], gold, 2.5f);
        }
    }
}

void Panel::inspector(const DebugView& view, const Planet& planet, const Grid& grid) const {
    ImGui::SetNextWindowPos({view.size.x - 18, 18}, ImGuiCond_Always, {1, 0});
    ImGui::SetNextWindowSize({250, 0});
    ImGui::Begin("Place", nullptr, panel_flags);
    heading("SELECTED PLACE");
    title(biome_names[std::size_t(planet.biome[cell_])]);
    const auto p        = place_;
    constexpr double to = 180 / std::numbers::pi;
    const double lat = std::asin(std::clamp(p.y, -1., 1.)) * to, lon = std::atan2(p.x, p.z) * to;
    ImGui::TextColored(muted, "Hex %d    /    %.1f%s  %.1f%s", hex_, std::abs(lat),
                       lat < 0 ? "S" : "N", std::abs(lon), lon < 0 ? "W" : "E");
    ImGui::Separator();
    auto row = [](const char* name, const char* format, double value) {
        ImGui::TextColored(muted, "%s", name);
        ImGui::SameLine(112);
        ImGui::Text(format, value);
    };
    const double height = planet.height[cell_], depth = planet.water[cell_] - height;
    if (planet.sea(cell_))
        row("Depth", "%.0f m", -height);
    else
        row("Height", "%.0f m", planet.water[cell_]);
    if (!planet.sea(cell_) && depth > 1) row("Lake depth", "%.0f m", depth);
    row("Temperature", "%.0f C", planet.temperature[cell_]);
    row("Rain", "%.0f mm / year", planet.rain[cell_]);
    if (!planet.sea(cell_)) {
        // Millions of cubic meters a year, as an average flow.
        row("River flow", "%.1f m3 / s", planet.flow[cell_] * 1e6 / 31'557'600);
        const auto g = Paint{planet, grid}.gradient(cell_);
        row("Slope", "%.0f degrees", std::atan(planet_math::length(g)) * to);
    }
    ImGui::End();
}
}  // namespace planet_view
