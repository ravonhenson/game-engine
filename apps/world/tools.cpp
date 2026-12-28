#include "tools.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace island {
using namespace engine;
namespace {
constexpr ImVec4 mint{.12f, .87f, .62f, 1}, muted{.39f, .53f, .61f, 1};
constexpr ImU32 gold = IM_COL32(255, 161, 33, 255), aqua = IM_COL32(23, 233, 181, 255);
constexpr auto panel_flags    = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
                                ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize;
constexpr auto slider_flags   = ImGuiSliderFlags_NoInput | ImGuiSliderFlags_AlwaysClamp;
constexpr const char* names[] = {"Starting spot", "Timber patch", "Stone patch"};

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
void slider_label(const char* name) {
    ImGui::TextUnformatted(name);
    ImGui::SameLine(102);
    ImGui::SetNextItemWidth(-1);
}
bool slider(const char* name, float& value, float min, float max, const char* format = "%.1f m") {
    ImGui::PushID(name);
    slider_label(name);
    const bool changed = ImGui::SliderFloat("##value", &value, min, max, format, slider_flags);
    ImGui::PopID();
    return changed;
}
bool slider(const char* name, int& value, int min, int max) {
    ImGui::PushID(name);
    slider_label(name);
    const bool changed = ImGui::SliderInt("##value", &value, min, max, "%d", slider_flags);
    ImGui::PopID();
    return changed;
}
float distance(ImVec2 a, ImVec2 b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}
Vec3 pivot(const World& w, const Site& site) {
    auto p = w.center(site);
    p.y    = std::max(w.water(), p.y) + .35f;
    return p;
}
// The same selection volumes are used by picking and the bounds overlay.
struct Bounds {
    Vec3 low, high;
    Bounds(const World& w, const Site& s) {
        const auto p = w.center(s);
        low          = p + Vec3{-s.radius, -.3f, -s.radius};
        high         = p + Vec3{s.radius, s.kind == Kind::stone ? 1.15f : 2.95f, s.radius};
    }
    std::optional<float> pick(Vec3 origin, Vec3 direction, float limit) const {
        float near = 0;
        auto slab  = [&](float lo, float hi, float p, float d) {
            if (std::abs(d) < 1e-6f) return p >= lo && p <= hi;
            float a = (lo - p) / d, b = (hi - p) / d;
            near  = std::max(near, std::min(a, b));
            limit = std::min(limit, std::max(a, b));
            return near <= limit;
        };
        if (slab(low.x, high.x, origin.x, direction.x) &&
            slab(low.y, high.y, origin.y, direction.y) &&
            slab(low.z, high.z, origin.z, direction.z))
            return near;
        return {};
    }
};
void ring(const DebugView& view, const World& w, Vec3 center, float radius, ImU32 color) {
    Vec3 previous{};
    for (int i = 0; i <= 48; ++i) {
        const float a = 2 * std::numbers::pi_v<float> * i / 48;
        auto p        = w.ground(center.x + radius * std::cos(a), center.z + radius * std::sin(a));
        p.y           = std::max(p.y, w.water()) + .07f;
        if (i) view.line(previous, p, color, 2);
        previous = p;
    }
}
}  // namespace

Tools::Tools(World& w) : world_(w) {
    if (!selected()) selected_ = world_.sites().empty() ? 0 : world_.sites().front().id;
    auto& style            = ImGui::GetStyle();
    style.WindowPadding    = {18, 16};
    style.ItemSpacing      = {7, 9};
    style.FramePadding     = {8, 5};
    style.WindowRounding   = 12;
    style.FrameRounding    = 5;
    style.GrabRounding     = 4;
    style.WindowBorderSize = 1;
    auto* c                = style.Colors;
    c[ImGuiCol_WindowBg]   = {.006f, .014f, .025f, .98f};
    c[ImGuiCol_Border]     = {.065f, .11f, .14f, 1};
    c[ImGuiCol_Separator]  = c[ImGuiCol_Border];
    c[ImGuiCol_FrameBg] = c[ImGuiCol_Button] = {.029f, .058f, .083f, 1};
    c[ImGuiCol_FrameBgHovered] = c[ImGuiCol_ButtonHovered] = {.038f, .115f, .14f, 1};
    c[ImGuiCol_FrameBgActive] = c[ImGuiCol_ButtonActive] = {.025f, .19f, .18f, 1};
    c[ImGuiCol_SliderGrab] = c[ImGuiCol_CheckMark] = mint;
    c[ImGuiCol_SliderGrabActive]                   = {.58f, 1, .84f, 1};
}
const Site* Tools::selected() const {
    return world_.find(selected_);
}

bool Tools::panels(const DebugView& view, SaveStatus status) {
    ImGui::SetNextWindowPos({18, 18});
    ImGui::SetNextWindowSize({282, 0});
    ImGui::SetNextWindowSizeConstraints({282, 0}, {282, std::max(120.f, view.size.y - 36)});
    ImGui::Begin("Terrain", nullptr, panel_flags & ~ImGuiWindowFlags_NoScrollbar);
    heading("WORLD   /   LIVE");
    title("Island terrain");
    ImGui::Separator();
    auto s = world_.terrain().settings();
    using terrain::max_settings;
    using terrain::min_settings;
    bool regenerate = slider("Seed", s.seed, min_settings.seed, max_settings.seed);
    regenerate |= slider("Relief", s.relief, min_settings.relief, max_settings.relief);
    regenerate |=
        slider("Frequency", s.frequency, min_settings.frequency, max_settings.frequency, "%.3f");
    regenerate |= slider("Erosion", s.erosion, min_settings.erosion, max_settings.erosion);
    float water = world_.water();
    if (slider("Sea level", water, World::min_water, World::max_water)) world_.set_water(water);
    if (regenerate) world_.generate(s);
    auto tool = [&](const char* label, Mode m) {
        const bool active = mode_ == m;
        if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{.013f, .22f, .17f, 1});
        if (ImGui::Button(label, {77, 29})) {
            mode_ = m;
            drag_ = Drag::none;
        }
        if (active) ImGui::PopStyleColor();
    };
    ImGui::Separator();
    heading("GROUND");
    tool("Select", Mode::select);
    ImGui::SameLine();
    tool("Raise", Mode::raise);
    ImGui::SameLine();
    tool("Lower", Mode::lower);
    if (mode_ == Mode::raise || mode_ == Mode::lower) slider("Brush", brush_, .6f, 5);
    heading("PLACE");
    tool("Start", Mode::start);
    ImGui::SameLine();
    tool("Timber", Mode::timber);
    ImGui::SameLine();
    tool("Stone", Mode::stone);
    ImGui::Separator();
    heading("DEBUG");
    ImGui::Checkbox("Bounds", &boxes_);
    ImGui::SameLine(128);
    ImGui::Checkbox("Bot path", &paths_);
    if (paths_ && world_.route().empty()) ImGui::TextColored(muted, "No walkable route");
    ImGui::Separator();
    if (status == SaveStatus::failed)
        ImGui::TextColored({1, .24f, .1f, 1}, "Save failed");
    else
        ImGui::TextColored(muted, "%s",
                           status == SaveStatus::editing ? "Editing"
                           : status == SaveStatus::saved ? "World saved"
                                                         : "Autosave on");
    ImGui::SameLine(185);
    const bool save = ImGui::SmallButton("Save");
    ImGui::End();

    const auto* current = selected();
    if (!current || mode_ != Mode::select) return save;
    auto site = *current;
    ImGui::SetNextWindowPos({view.size.x - 18, 18}, ImGuiCond_Always, {1, 0});
    ImGui::SetNextWindowSize({250, 0});
    ImGui::Begin("Selection", nullptr, panel_flags);
    heading("LIVE INSPECTOR");
    title(names[int(site.kind)]);
    ImGui::TextColored(muted, "Site %03u    /    %.2f m above sea", site.id,
                       world_.center(site).y - world_.water());
    ImGui::Separator();
    bool changed = slider("X", site.x, -terrain::extent, terrain::extent);
    changed |= slider("Z", site.z, -terrain::extent, terrain::extent);
    changed |= slider("Radius", site.radius, Site::min_radius, Site::max_radius);
    if (site.kind != Kind::spawn)
        changed |= slider(site.kind == Kind::timber ? "Trees" : "Boulders", site.amount,
                          Site::min_amount, Site::max_amount);
    if (ImGui::Button("Remove site", {-1, 28})) {
        world_.remove(selected_);
        selected_ = 0;
        drag_     = Drag::none;
    } else if (changed)
        world_.update(site);
    ImGui::End();
    return save;
}

void Tools::interact(const DebugView& view, float dt) {
    const auto mouse = ImGui::GetMousePos();
    const bool click = ImGui::IsMouseClicked(0), down = ImGui::IsMouseDown(0);
    if (!down) drag_ = Drag::none;
    if (ImGui::GetIO().WantCaptureMouse || !ImGui::IsMousePosValid()) return;
    const auto direction = view.direction(mouse);
    const auto hit       = world_.terrain().intersect(view.camera.position, direction);
    if (mode_ == Mode::raise || mode_ == Mode::lower) {
        if (!hit) return;
        if (down) world_.sculpt(hit->x, hit->z, brush_, (mode_ == Mode::raise ? 1 : -1) * dt * 4);
        ring(view, world_, *hit, brush_, mode_ == Mode::raise ? aqua : gold);
        return;
    }
    if (mode_ != Mode::select) {
        if (!hit) return;
        ring(view, world_, *hit, Site::placement_radius, aqua);
        if (click) {
            const auto kind = mode_ == Mode::start    ? Kind::spawn
                              : mode_ == Mode::timber ? Kind::timber
                                                      : Kind::stone;
            if (auto id = world_.place(kind, hit->x, hit->z)) {
                selected_ = *id;
                mode_     = Mode::select;
            }
        }
        return;
    }
    if (click) {
        if (auto* site = selected()) {
            const auto p = pivot(world_, *site);
            auto near    = [&](Vec3 delta) {
                const auto q = view.project(p + delta);
                return q && distance(*q, mouse) < 14;
            };
            if (near({3, 0, 0}))
                drag_ = Drag::x;
            else if (near({0, 0, 3}))
                drag_ = Drag::z;
            else if (near({}))
                drag_ = Drag::plane;
        }
        if (drag_ == Drag::none) {
            selected_ = 0;
            float best =
                hit ? dot(*hit + view.camera.position * (-1), direction) / dot(direction, direction)
                    : view_far;
            for (const auto& site : world_.sites()) {
                const auto p = view.project(pivot(world_, site));
                if (!p) continue;
                if (distance(*p, mouse) < 10) {
                    selected_ = site.id;
                    break;
                }
                if (auto score = Bounds(world_, site).pick(view.camera.position, direction, best)) {
                    best      = *score;
                    selected_ = site.id;
                }
            }
            if (selected_) drag_ = Drag::plane;
        }
        if (auto* site = selected(); site && hit)
            offset_ = world_.center(*site) + *hit * (-1);
        else
            drag_ = Drag::none;
    }
    if (down && !click && hit && drag_ != Drag::none) {
        if (auto* site = selected()) {
            auto edited  = *site;
            const auto p = *hit + offset_;
            if (drag_ != Drag::z) edited.x = std::clamp(p.x, -terrain::extent, terrain::extent);
            if (drag_ != Drag::x) edited.z = std::clamp(p.z, -terrain::extent, terrain::extent);
            world_.update(edited);
        }
    }
}

void Tools::draw(const DebugView& view) {
    auto* list      = ImGui::GetBackgroundDrawList();
    const auto path = world_.route();
    if (paths_)
        for (size_t i = 1; i < path.size(); ++i) {
            const Vec3 lift{0, .22f, 0};
            view.line(path[i - 1] + lift, path[i] + lift, IM_COL32(8, 18, 26, 230), 5);
            view.line(path[i - 1] + lift, path[i] + lift, gold, 2.5f);
        }
    for (const auto& site : world_.sites()) {
        const auto p = pivot(world_, site);
        if (boxes_) {
            const Bounds bounds(world_, site);
            view.box(bounds.low, bounds.high, aqua);
        }
        const auto center = view.project(p);
        if (!center) continue;
        if (site.id != selected_ || mode_ != Mode::select) {
            list->AddCircleFilled(*center, 6, IM_COL32(2, 5, 9, 230));
            list->AddCircleFilled(*center, 3, site.kind == Kind::spawn ? gold : aqua);
            continue;
        }
        ring(view, world_, p, site.radius, gold);
        auto axis = [&](Vec3 delta, ImU32 color, const char* name) {
            if (auto q = view.project(p + delta)) {
                view.line(p, p + delta, IM_COL32(2, 6, 8, 220), 5);
                view.line(p, p + delta, color, 3);
                list->AddCircleFilled(*q, 11, color);
                list->AddText({q->x - 5, q->y - 8}, IM_COL32(1, 4, 8, 255), name);
            }
        };
        axis({3, 0, 0}, IM_COL32(255, 71, 35, 255), "X");
        axis({0, 0, 3}, IM_COL32(29, 166, 255, 255), "Z");
        list->AddCircleFilled(*center, 7, gold);
    }
    const char* text = mode_ == Mode::select ? "Click a site or drag its handles"
                       : mode_ == Mode::raise || mode_ == Mode::lower ? "Hold left mouse to sculpt"
                                                                      : "Click terrain to place";
    ImGui::SetNextWindowPos({view.size.x * .5f, view.size.y - 16}, ImGuiCond_Always, {.5f, 1});
    ImGui::Begin("Controls", nullptr, panel_flags | ImGuiWindowFlags_NoInputs);
    ImGui::TextUnformatted(text);
    ImGui::SameLine();
    ImGui::TextColored(muted, "  /  Right drag to look    WASD fly    Tab hide");
    ImGui::End();
}

bool Tools::update(const DebugView& view, const Input& input, float dt, SaveStatus status) {
    if (input.pressed(Key::Tab)) {
        visible_ = !visible_;
        drag_    = Drag::none;
    }
    if (!visible_) return false;
    if (input.pressed(Key::B)) boxes_ = !boxes_;
    if (input.pressed(Key::P)) paths_ = !paths_;
    const bool requested = panels(view, status);
    interact(view, dt);
    draw(view);
    return requested;
}
}  // namespace island
