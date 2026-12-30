// Interactive inspection of a source or cooked model through the production renderer.
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

#include "assets/mesh.h"
#include "engine/overlay.h"

namespace {
using namespace engine;
namespace fs            = std::filesystem;
constexpr float sidebar = 324;
constexpr auto all      = assets::Node::root;
constexpr ImVec4 accent{.38f, .87f, .81f, 1};

struct Options {
    std::string model, compare, preview;
    bool isolate  = true;
    uint32_t node = all;
    explicit Options(int argc, char** argv) {
        constexpr auto help =
            "Usage: asset_viewer FILE [--compare FILE] [--node INDEX | --focus INDEX] [--preview "
            "NEW.png]";
        if (argc < 2) throw std::invalid_argument(help);
        model = argv[1];
        for (int i = 2; i < argc; i += 2) {
            if (i + 1 == argc) throw std::invalid_argument(help);
            const std::string_view flag(argv[i]), value(argv[i + 1]);
            if (flag == "--compare")
                compare = value;
            else if (flag == "--preview") {
                preview = value;
                if (fs::path(preview).extension() != ".png" || fs::exists(preview))
                    throw std::invalid_argument("Choose a new .png file");
            } else if (flag == "--node" || flag == "--focus") {
                isolate     = flag == "--node";
                auto end    = value.data() + value.size();
                auto parsed = std::from_chars(value.data(), end, node);
                if (parsed.ec != std::errc{} || parsed.ptr != end || node == all)
                    throw std::invalid_argument("Expected a zero-based node index");
            } else
                throw std::invalid_argument(help);
        }
    }
};

struct Box {
    static constexpr float inf = std::numeric_limits<float>::infinity();
    Vec3 low{inf, inf, inf}, high{-inf, -inf, -inf};
    bool empty() const { return high.x < low.x; }
    void include(Vec3 p) {
        low  = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    }
    void merge(const Box& box) {
        if (!box.empty()) {
            include(box.low);
            include(box.high);
        }
    }
};

struct Item {
    Box bounds;
    size_t offset{}, triangles{};
    uint32_t depth{};
};

struct Version {
    std::string file;
    std::vector<Draw> draws;
    uint64_t bytes{};
    uint32_t levels{}, compressed{};
    Version(Engine& app, const std::string& path) {
        file              = fs::path(path).filename().string();
        const auto before = app.stats().textures;
        draws             = app.load_model(path.c_str());
        if (draws.empty()) throw std::runtime_error(app.asset_error());
        const auto after = app.stats().textures;
        bytes            = after.bytes - before.bytes;
        levels           = after.levels - before.levels;
        compressed       = after.compressed_images - before.compressed_images;
    }
};

struct Viewer {
    assets::Model scene;
    std::vector<Version> versions;
    std::vector<Item> items;
    Box total;
    std::vector<Draw> visible;
    Texture white;
    uint32_t selected = all;
    size_t variant{}, triangles{};
    bool neutral{}, bounds{}, isolate = true;
    float yaw = .20f, pitch = -.11f, zoom = 1;
    Vec3 pan{};
    Lighting light{{-.85f, 1, .55f}, {5.4f, 4.35f, 3.3f}, .85f, 1};

    Viewer(Engine& app, const Options& options) {
        std::string error;
        if (!assets::load_model(options.model.c_str(), scene, &error))
            throw std::runtime_error(error);
        if (options.node != all && options.node >= scene.nodes.size())
            throw std::invalid_argument("No such node. Use asset_tool inspect to list indices");
        size_t draws = 0;
        items.resize(scene.nodes.size());
        for (size_t i = 0; i < items.size(); ++i) {
            auto& item       = items[i];
            const auto& node = scene.nodes[i];
            if (node.parent != all) item.depth = items[node.parent].depth + 1;
            item.offset = draws;
            draws += node.count;
            for (uint32_t j = 0; j < node.count; ++j) {
                const auto& g = scene[node.first + j].geometry;
                item.triangles += g.indices.size() / 3;
                for (const auto& vertex : g.vertices) {
                    auto p = vertex.position;
                    item.bounds.include(affine::point(node.world, {p[0], p[1], p[2]}));
                }
            }
        }
        for (size_t i = items.size(); i-- > 0;) {
            auto parent = scene.nodes[i].parent;
            auto& box   = parent == all ? total : items[parent].bounds;
            box.merge(items[i].bounds);
        }
        // The viewer only needs the hierarchy after measuring the bounds.
        for (auto& p : scene) {
            p.geometry = {};
            p.embedded = {};
            p.prepared = {};
        }
        versions.emplace_back(app, options.model);
        if (draws != versions[0].draws.size()) throw std::runtime_error("Changed during import");
        if (!options.compare.empty()) {
            if (fs::path(options.compare).extension() != ".emodel" ||
                fs::equivalent(options.model, options.compare))
                throw std::invalid_argument("Choose a separate .emodel for comparison");
            versions.emplace_back(app, options.compare);
            const auto& comparison = versions.back().draws;
            bool matches           = comparison.size() == draws;
            for (size_t i = 0; matches && i < draws; ++i)
                matches = comparison[i].matrix() == versions[0].draws[i].matrix();
            if (!matches)
                throw std::invalid_argument("Compare requires matching draw counts and transforms");
        }
        white   = app.white_texture();
        isolate = options.isolate;
        select(options.node);
    }

    const Box& box() const { return selected == all ? total : items[selected].bounds; }
    void reset() {
        const bool context = !isolate && selected != all;
        yaw                = context ? 0.f : .20f;
        pitch              = context ? -.025f : -.11f;
        zoom               = context ? 1.93f : 1.f;
        pan                = {};
    }
    void select(uint32_t index) {
        if (selected != index) {
            selected = index;
            reset();
        }
        if (box().empty()) throw std::invalid_argument("The selected node contains no geometry");
        std::vector<bool> show(items.size());
        visible.clear();
        triangles = 0;
        for (size_t i = 0; i < items.size(); ++i) {
            const auto& n = scene.nodes[i];
            show[i]       = selected == all || i == selected || (n.parent != all && show[n.parent]);
            if (isolate && !show[i]) continue;
            triangles += items[i].triangles;
            for (uint32_t j = 0; j < n.count; ++j) {
                auto& draw = visible.emplace_back(versions[variant].draws[items[i].offset + j]);
                if (neutral) draw.material = Material{white, {.52f, .56f, .61f}};
            }
        }
    }

    Camera camera(const Input& input, bool orbit) {
        const auto size = ImGui::GetIO().DisplaySize;
        if (orbit) {
            const auto drag = input.drag(MouseButton::Left);
            yaw -= drag.x * .008f;
            pitch = std::clamp(pitch + drag.y * .008f, -1.54f, 1.54f);
            zoom  = std::clamp(zoom * std::exp(-.12f * input.scroll()), .05f, 12.f);
        }
        const auto [right, up, forward] = camera_basis(yaw, pitch);
        const auto& b                   = box();
        const auto half                 = (b.high + b.low * -1) * .5f;
        const float aspect              = std::max(.25f, (size.x - sidebar) / size.y);
        const float radius              = std::max(.001f, std::sqrt(dot(half, half)));
        const float distance =
            zoom * (std::max(half.y, half.x / aspect) * view_focal_length * 1.23f + half.z +
                    .06f * radius);
        const float pixel = (2 * distance) / (size.y * view_focal_length);
        if (orbit) {
            const auto drag = input.drag(MouseButton::Right);
            pan             = pan + (right * -drag.x + up * drag.y) * pixel;
        }
        const auto center   = (b.low + b.high) * .5f + pan;
        light.shadow_extent = std::max(1.f, radius * 1.5f + std::sqrt(dot(center, center)));
        auto eye            = center + forward * -distance + right * (-sidebar * pixel * .5f);
        if (bounds) DebugView{{eye, yaw, pitch}}.box(b.low, b.high, IM_COL32(88, 226, 196, 230));
        const auto extents = total.high + total.low * -1;
        const auto farZ = distance + (isolate ? radius * 4 : std::sqrt(dot(extents, extents)) * 2);
        return {eye, yaw, pitch, radius * .001f, std::max(farZ, distance + .001f)};
    }

    void panel(const Input& input) {
        namespace ui    = ImGui;
        const auto size = ui::GetIO().DisplaySize;
        ui::SetNextWindowPos({0, 0});
        ui::SetNextWindowSize({sidebar, size.y});
        ui::Begin("Asset viewer", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
        ui::TextColored(accent, "ASSET INSPECTOR");
        ui::TextWrapped("%s", versions[variant].file.c_str());
        if (versions.size() == 2) {
            if (input.pressed(Key::Tab)) {
                variant = 1 - variant;
                select(selected);
            }
            for (size_t i = 0; i < versions.size(); ++i) {
                if (i) ui::SameLine();
                ui::PushStyleColor(ImGuiCol_Button, i == variant ? ImVec4{.022f, .18f, .18f, 1}
                                                                 : ImVec4{.035f, .052f, .078f, 1});
                if (ui::Button(i ? "B   Cooked" : "A   Original", {142, 28})) {
                    variant = i;
                    select(selected);
                }
                ui::PopStyleColor();
                if (ui::IsItemHovered()) ui::SetTooltip("%s", versions[i].file.c_str());
            }
        }
        const auto& version = versions[variant];
        ui::Text("Model textures      %.1f KiB", double(version.bytes) / 1024);
        ui::TextDisabled("%u mip levels    %u BC images", version.levels, version.compressed);
        if (versions.size() == 2 && versions[0].bytes)
            ui::TextColored(accent, "B vs A    %+.1f%% GPU memory for textures",
                            100. * (double(versions[1].bytes) / versions[0].bytes - 1));
        ui::Separator();
        ui::Text("%zu nodes    %zu unique primitives", items.size(), scene.size());
        if (ui::Checkbox("Isolate selected node", &isolate)) {
            reset();
            select(selected);
        }
        if (ui::Button("Show all", {142, 26})) select(all);
        ui::SameLine();
        if (ui::Button("Reset view", {142, 26})) reset();
        ui::BeginChild("Hierarchy", {0, std::max(96.f, ui::GetContentRegionAvail().y - 190)});
        ImGuiListClipper clipper;
        clipper.Begin(int(items.size()), 23);
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const auto& node = scene.nodes[i];
                ui::PushID(i);
                ui::SetCursorPosX(4 + std::min(items[i].depth, 7u) * 13.f);
                ui::BeginDisabled(items[i].bounds.empty());
                if (ui::Selectable("##select", selected == uint32_t(i), 0, {0, 19})) select(i);
                if (ui::IsItemHovered())
                    ui::SetTooltip("%s  %s", node.name.c_str(), node.mesh_name.c_str());
                ui::SameLine(4 + std::min(items[i].depth, 7u) * 13.f);
                ui::TextDisabled("%02d", i);
                ui::SameLine();
                ui::TextUnformatted(node.name.c_str());
                ui::EndDisabled();
                ui::PopID();
            }
        }
        ui::EndChild();
        ui::Separator();
        ui::TextColored(accent, "%zu DRAWS    %zu TRIANGLES", visible.size(), triangles);
        ui::BeginDisabled(!white.id);
        if (ui::Checkbox("Neutral material", &neutral)) select(selected);
        ui::EndDisabled();
        ui::SameLine();
        ui::Checkbox("Bounds", &bounds);
        ui::Checkbox("Shadows", &light.shadows);
        ui::SameLine();
        ui::Checkbox("Anti-aliasing", &light.antialiasing);
        ui::SetNextItemWidth(198);
        ui::SliderFloat("Exposure", &light.exposure, .2f, 2.5f, "%.2f");
        ui::Spacing();
        ui::TextDisabled("Drag to orbit    /    Right drag to pan");
        ui::TextDisabled("Scroll to zoom    /    F to reset");
        if (versions.size() == 2) ui::TextDisabled("Tab to switch A / B");
        ui::End();
    }
};
}  // namespace

int main(int argc, char** argv) try {
    const Options options(argc, argv);
    Engine app;
    if (!app.open(1280, 800, "Asset Inspector")) return 1;
    app.minimum_size(840, 650);
    Overlay overlay(app);
    Viewer viewer(app, options);
    auto& style                         = ImGui::GetStyle();
    style.WindowPadding                 = {16, 18};
    style.FrameRounding                 = 5;
    style.FramePadding                  = {7, 5};
    style.ItemSpacing                   = {8, 4};
    style.Colors[ImGuiCol_WindowBg]     = {.012f, .018f, .028f, 1};
    style.Colors[ImGuiCol_Button]       = {.035f, .052f, .078f, 1};
    style.Colors[ImGuiCol_Header]       = {.022f, .09f, .105f, 1};
    style.Colors[ImGuiCol_CheckMark]    = accent;
    style.Colors[ImGuiCol_FrameBg]      = {.036f, .067f, .099f, 1};
    style.Colors[ImGuiCol_TextDisabled] = {.32f, .39f, .47f, 1};
    Input input;
    using Clock     = std::chrono::steady_clock;
    auto last       = Clock::now();
    unsigned frames = 0;
    while (app.poll(input) && !input.pressed(Key::Escape)) {
        const auto now = Clock::now();
        overlay.begin(input, std::chrono::duration<float>(now - last).count());
        last = now;
        if (input.pressed(Key::F)) viewer.reset();
        viewer.panel(input);
        const auto camera = viewer.camera(input, !overlay.wants_mouse());
        overlay.end();
        const char* shot =
            !options.preview.empty() && ++frames == 3 ? options.preview.c_str() : nullptr;
        if (!app.render(camera, viewer.visible, {}, viewer.light, shot)) return 1;
        if (shot) {
            const auto transfers = app.stats().uploads;
            std::cout << viewer.visible.size() << " draws, " << viewer.triangles << " triangles, "
                      << transfers.meshes << " meshes and " << transfers.images << " images in "
                      << transfers.batches << " transfer batch(es)\n";
            return 0;
        }
    }
    return options.preview.empty() ? 0 : 1;
} catch (const std::exception& e) {
    std::cerr << "asset_viewer: " << e.what() << '\n';
    return 1;
}
