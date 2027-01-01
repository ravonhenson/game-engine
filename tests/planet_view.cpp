#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>

#include "engine/landscape.h"
#include "engine/planet_math.h"
#include "engine/probe_rays.h"
#include "engine/regions.h"
#include "platform/platform.h"

#define CHECK(...)                                                                \
    do {                                                                          \
        if (!(__VA_ARGS__)) {                                                     \
            std::cerr << "Failed at line " << __LINE__ << ": " #__VA_ARGS__ "\n"; \
            return 1;                                                             \
        }                                                                         \
    } while (false)

// The least a game does with a planet: simulate something on it and draw both together.
using namespace engine::planet;
namespace physics = engine::physics;

// The treeline spans far more than two depths in a single pixel. Track
// the displayed light over a complete jitter cycle at a fixed eye. Keep
// live probes running on capable devices, as in the interactive viewer.
int treeline(engine::Engine& app, engine::Input& input, const Landscape::Frame& view) {
    engine::ProbeSequence probes(app);
    const auto grid   = engine::ProbeGrid::around({0, 0, -6}, 1.5f, {10, 8, 10}, 4);
    auto light        = view.lighting;
    light.temporal_aa = true;
    app.reset_history();
    engine::TemporalImage image;
    engine::HdrImage previous;
    size_t samples = 0, rejected = 0;
    double square = 0;
    for (int frame = 0; frame <= 24; ++frame) {
        if (probes.enabled) probes.apply(light, grid);
        CHECK(app.poll(input));
        CHECK(app.render(view.camera, view.draws, {}, light, nullptr, {}, nullptr,
                         frame < 16 ? nullptr : &image));
        CHECK(!probes.enabled || probes.submitted());
        if (frame < 16) continue;
        const auto& result = image.result;
        CHECK(result.width && result.height >= 16);
        if (frame > 16) {
            CHECK(result.width == previous.width && result.height == previous.height);
            const size_t middle = result.height / 2;
            for (size_t y = middle - 8; y < middle + 8; ++y) {
                for (size_t x = 0; x < result.width; ++x) {
                    const size_t i  = 4 * (y * result.width + x);
                    const auto luma = [i](const auto& im) {
                        return .25f * (im.rgba[i] + 2 * im.rgba[i + 1] + im.rgba[i + 2]);
                    };
                    const auto delta = luma(result) - luma(previous);
                    square += delta * delta;
                    rejected += result.rgba[i + 3] < 0;
                    ++samples;
                }
            }
        }
        std::swap(image.result, previous);
    }
    CHECK(samples);
    const auto flicker = std::sqrt(square / samples);
    std::cout << "Stationary forest RMS change " << flicker << ", rejected " << rejected << " of "
              << samples << "\n";
    CHECK(flicker < .005 && rejected < samples / 100);
    return 0;
}

int main(int argc, char** argv) {
    CHECK(argc == 2);
    const char* picture = argv[1];
    const Settings settings{.seed = 37, .level = 6};
    const Grid grid(settings.level);
    Planet planet = generate(settings, grid);
    Surface surface(planet, grid);

    engine::Engine app;
    const auto styles = Landscape::styles();
    CHECK(app.open(640, 400, "Planet view test", styles, nullptr, nullptr, {.probe_rays = true}));
    engine::Input input;
    CHECK(app.poll(input));

    // Meshes can be freed one at a time, and their places are used again.
    const engine::SurfaceVertex corners[] = {
        {{-1, -1, 0}, {0, 0, 1}}, {{1, -1, 0}, {0, 0, 1}}, {{0, 1, 0}, {0, 0, 1}}};
    const std::uint32_t both[] = {0, 1, 2, 0, 2, 1};
    engine::Mesh first, second;
    CHECK(app.set_mesh(first, corners, both) && app.set_mesh(second, corners, both));
    const auto old = first;
    CHECK(app.release_mesh(first) && first == engine::Mesh{} && !app.release_mesh(first));
    CHECK(app.stats().assets.meshes == 1);
    const engine::Draw gone{old, {app.white_texture()}, {0, 0, -3}};
    CHECK(!app.render({}, {&gone, 1}));
    CHECK(app.set_mesh(first, corners, both) && first.id == old.id);
    CHECK(first.geometry_id != old.geometry_id && !app.render({}, {&gone, 1}));
    CHECK(app.stats().assets.meshes == 2);

    // An emissive triangle against black has just two colors before the
    // edge pass. Only the contour should gain intermediate coverage.
    {
        engine::Draw triangle{first, gone.material, gone.position};
        triangle.material.emission = 1;
        engine::Lighting light{.sun_radiance = {}, .environment = 0, .shadows = false};
        platform::Pixels raw, smooth;
        light.antialiasing = false;
        CHECK(app.render({}, {&triangle, 1}, {}, light, picture));
        CHECK(platform::load_image(picture, raw));
        CHECK(app.set_mesh(first, corners, both) && first == triangle.mesh);
        light.antialiasing = true;
        CHECK(app.render({}, {&triangle, 1}, {}, light, picture));
        CHECK(platform::load_image(picture, smooth));
        CHECK(smooth.width == raw.width && smooth.height == raw.height);
        const int w = raw.width, h = raw.height;
        const int white = raw.rgba[4 * ((h / 2) * w + w / 2)];
        CHECK(white > 180 && raw.rgba[0] < 3);
        int blended = 0;
        for (int y = 1; y < h - 1; ++y)
            for (int x = 1; x < w - 1; ++x) {
                const int i     = 4 * (y * w + x);
                const int value = smooth.rgba[i];
                if (value < 5 || value > white - 5) continue;
                ++blended;
                CHECK(raw.rgba[i - 4] != raw.rgba[i + 4] ||
                      raw.rgba[i - 4 * w] != raw.rgba[i + 4 * w]);
            }
        CHECK(blended > h / 2);
    }

    // A flat piece of dry land.
    std::int32_t cell = -1;
    for (std::int32_t i = 0; i < grid.size() && cell < 0; ++i) {
        std::int32_t near = i;
        const auto spot   = surface.from_grid(grid.cells[i]);
        if (!planet.sea(i) && planet.height[i] > 20 && planet.height[i] < 300 &&
            planet.temperature[i] > 10 && surface.depth(spot, near) < -5 &&
            std::ranges::all_of(grid.neighbors[i], [&](auto j) {
                return j < 0 || std::abs(planet.height[j] - planet.height[i]) < 20;
            }))
            cell = i;
    }
    CHECK(cell >= 0);
    const auto up    = surface.from_grid(grid.cells[cell]);
    const auto north = normalize(level({0, 1, 0}, up));

    Regions regions(surface);
    const auto ball = regions.add_body(
        physics::Sphere{1},
        {.position = surface.ground(up) + north * 8 + up * 3, .rotation = standing(up, north)});
    for (int i = 0; i < 30; ++i)
        regions.step();

    const Direction sun = normalize(up + north * -.4);
    {
        Landscape landscape(app, surface, {1});
        CHECK(!landscape.ready());
        const Viewer space{up * (surface.radius() * 2.4), north, -1.5707963,
                           surface.radius() * 1.4};
        const Viewer feet{surface.ground(up) + up * 1.7, north, -.1, 1.7};
        landscape.settle(space);
        CHECK(landscape.ready());
        auto frame = landscape.frame(space, sun);
        CHECK(!frame.draws.empty());
        CHECK(app.render(frame.camera, frame.draws, {}, frame.lighting));
        const auto far_detail = landscape.detail();

        // Pull straight back with the same meshes loaded. The visible cap grows,
        // so the horizon must never cull patches that were already in view.
        auto visible = frame.draws.size();
        for (double height : {1.69, 2.4, 3.4, 6.0}) {
            const double above = height * surface.radius();
            const Viewer farther{up * (surface.radius() + above), north, space.pitch, above};
            const auto count = landscape.frame(farther, sun).draws.size();
            CHECK(count >= visible);
            visible = count;
        }

        // Give identical opaque objects the same screen size at different distances.
        // Haze adds green to magenta near the ground, but leaves space clear.
        auto haze = [&](double height, float distance) {
            const Viewer eye{up * (surface.radius() + height), north, 0, 1.7};
            auto view = landscape.frame(eye, up);
            engine::Draw marker{first, {app.white_texture()}};
            marker.material.tint     = {1, 0, 1};
            marker.material.emission = 1;
            eye.put(marker, eye.position + north * distance, conjugate(eye.rotation()));
            marker.scale = {distance * .25f, distance * .25f, distance * .25f};
            platform::Pixels image;
            if (!app.render(view.camera, {&marker, 1}, {}, view.lighting, picture) ||
                !platform::load_image(picture, image))
                return -1;
            const auto i = 4 * ((image.height / 2) * image.width + image.width / 2);
            if (distance >= 12000 && height < 1000) {
                // At the horizon the reference haze fully hides even a saturated marker.
                // Compare with clear sky on the same scanline outside the triangle.
                const auto sky = i + 4 * (image.width / 3);
                for (int channel = 0; channel < 3; ++channel)
                    if (std::abs(int(image.rgba[i + channel]) - image.rgba[sky + channel]) > 8)
                        return -1;
            } else if (image.rgba[i] < image.rgba[i + 1] + 30)
                return -1;
            return int(image.rgba[i + 1]);
        };
        const int nearGreen = haze(200, 5), middleGreen = haze(200, 2000),
                  farGreen   = haze(200, 12000);
        const int spaceGreen = haze(80000, 12000);
        std::cout << "Haze green channel " << nearGreen << " " << middleGreen << " " << farGreen
                  << " space " << spaceGreen << "\n";
        CHECK(nearGreen >= 0 && middleGreen > nearGreen + 20 && farGreen > middleGreen + 20);
        CHECK(spaceGreen >= 0 && std::abs(spaceGreen - nearGreen) < 5);

        // Compare the same view with and without clouds. Leave clear patches over
        // the surface, and never change the stars outside the atmospheric rim.
        for (double distance : {2.4, 4.4}) {
            const Viewer orbit{up * (distance * surface.radius()), north, space.pitch,
                               (distance - 1) * surface.radius()};
            platform::Pixels clear, cloudy;
            auto capture = [&](bool enabled, platform::Pixels& image) {
                const auto view = landscape.frame(orbit, sun, enabled);
                return app.render(view.camera, view.draws, {}, view.lighting, picture) &&
                       platform::load_image(picture, image);
            };
            CHECK(capture(false, clear) && capture(true, cloudy));
            CHECK(clear.width == cloudy.width && clear.height == cloudy.height);
            const double radius =
                .5 * clear.height * engine::view_focal_length / std::sqrt(distance * distance - 1);
            int changed = 0, inside = 0;
            for (unsigned y = 0; y < clear.height; ++y)
                for (unsigned x = 0; x < clear.width; ++x) {
                    const double dx = x + .5 - .5 * clear.width, dy = y + .5 - .5 * clear.height;
                    const double r  = std::sqrt(dx * dx + dy * dy) / radius;
                    const auto i    = 4 * (std::size_t(y) * clear.width + x);
                    const int delta = std::abs(int(clear.rgba[i]) - cloudy.rgba[i]);
                    if (r > 1.1) CHECK(delta <= 1);
                    if (r < .95) {
                        ++inside;
                        changed += delta > 10;
                    }
                }
            CHECK(changed > inside / 12 && changed < inside * 4 / 5);
        }
        // With the sun behind the viewer, clouds and their shadows line up.
        // Use the built-in resolve to see just the shadowed ground underneath.
        auto weather = [&](double seconds, bool showClouds, platform::Pixels& image) {
            auto view = landscape.frame(space, up, true, seconds);
            if (!showClouds) view.lighting.effect = {};
            return app.render(view.camera, view.draws, {}, view.lighting, picture) &&
                   platform::load_image(picture, image);
        };
        platform::Pixels early, late, shadeEarly, shadeLate, replay;
        CHECK(weather(0, true, early) && weather(300, true, late));
        CHECK(weather(0, false, shadeEarly) && weather(300, false, shadeLate));
        CHECK(weather(0, true, replay) && replay.rgba == early.rgba);
        CHECK(early.rgba.size() == late.rgba.size() &&
              early.rgba.size() == shadeEarly.rgba.size() &&
              early.rgba.size() == shadeLate.rgba.size());
        int moving = 0, matched = 0;
        for (unsigned y = 0; y < early.height; ++y)
            for (unsigned x = 0; x < early.width; ++x) {
                const double dx = x + .5 - .5 * early.width, dy = y + .5 - .5 * early.height;
                if (dx * dx + dy * dy > .05 * early.height * early.height) continue;
                const auto i    = 4 * (std::size_t(y) * early.width + x);
                const int shade = int(shadeLate.rgba[i + 1]) - shadeEarly.rgba[i + 1];
                if (std::abs(shade) < 12) continue;
                ++moving;
                const int cloud = int(late.rgba[i + 1]) - early.rgba[i + 1];
                matched += shade * cloud < 0;
            }
        std::cout << "Moving shadows " << moving << ", following clouds " << matched << "\n";
        CHECK(moving > int(early.height * early.height) / 200 && matched > moving * 2 / 3);

        // Look through a front on seed 37 from above, within and below. A nearby
        // triangle below the base should stay clear even against an overcast sky.
        const auto front   = normalize(Direction{-.298, .536, .790});
        const auto heading = normalize(level({0, 1, 0}, front));
        for (int height : {4800, 2800, 1000}) {
            const double pitch = height == 4800 ? -.55 : height == 2800 ? 0. : .55;
            const Viewer eye{front * (surface.radius() + height), heading, pitch, 100};
            auto capture = [&](bool enabled, platform::Pixels& image) {
                auto view = landscape.frame(eye, front, enabled);
                engine::Draw marker{first,
                                    {app.white_texture()},
                                    {0, float(60 * std::tan(pitch)), -60},
                                    {12, 12, 12}};
                marker.material.tint     = {1, 0, 1};
                marker.material.emission = 1;
                view.draws.push_back(marker);
                return app.render(view.camera, view.draws, {}, view.lighting, picture) &&
                       platform::load_image(picture, image);
            };
            platform::Pixels clear, cloudy;
            CHECK(capture(false, clear) && capture(true, cloudy));
            CHECK(clear.width == cloudy.width && clear.height == cloudy.height);
            const auto center = 4 * ((clear.height / 2) * clear.width + clear.width / 2);
            CHECK(clear.rgba[center] > clear.rgba[center + 1] + 60);
            if (height != 2800) {
                for (int channel = 0; channel < 3; ++channel)
                    CHECK(clear.rgba[center + channel] == cloudy.rgba[center + channel]);
            } else {
                // Inside the cloud, even this short path has visible scattering.
                CHECK(cloudy.rgba[center + 1] > clear.rgba[center + 1] + 10);
            }
            int changed = 0;
            for (std::size_t i = 0; i < clear.rgba.size(); i += 4)
                changed += std::abs(int(clear.rgba[i]) - cloudy.rgba[i]) > 10;
            CHECK(changed > int(clear.width * clear.height) / 30);
        }

        // Water moves independently of cloud wind and replays at fixed simulation time.
        std::int32_t sea = -1;
        for (int i = 0; i < grid.size(); ++i) {
            if (!planet.sea(i) || planet.temperature[i] < 8) continue;
            auto guess = i;
            if (surface.depth(surface.from_grid(grid.cells[i]), guess) > 25) {
                sea = i;
                break;
            }
        }
        CHECK(sea >= 0);
        const auto ocean = surface.from_grid(grid.cells[sea]);
        const Viewer shore{ocean * (surface.radius() + 24), normalize(level({0, 1, 0}, ocean)),
                           -1.5707963, 24};
        landscape.settle(shore);
        auto ripples = [&](double time, platform::Pixels& image) {
            const auto water =
                landscape.frame(shore, normalize(ocean + shore.right * .7), false, 0, time);
            return app.render(water.camera, water.draws, {}, water.lighting, picture) &&
                   platform::load_image(picture, image);
        };
        CHECK(ripples(0, early) && ripples(1, late) && ripples(0, replay));
        CHECK(early.rgba == replay.rgba && early.rgba.size() == late.rgba.size());
        CHECK(ripples(64, replay) && early.rgba == replay.rgba);
        int changedWater = 0;
        for (std::size_t i = 0; i < early.rgba.size(); i += 4)
            changedWater += std::abs(int(early.rgba[i + 1]) - late.rgba[i + 1]) > 4;
        CHECK(changedWater > int(early.width * early.height / 20));
        // Follow a wide channel as it drops below the visible scale.
        const Stream* river = nullptr;
        constexpr int mid   = Stream::pieces / 2;
        for (const auto& stream : surface.streams()) {
            if (!surface.wet(stream.cell) && (!river || stream.widths[mid] > river->widths[mid]))
                river = &stream;
        }
        CHECK(river);
        const auto bank  = surface.from_grid(river->points[mid]);
        const auto along = normalize(level({0, 1, 0}, bank));
        for (int height : {400, 15000}) {
            const Viewer eye{bank * (surface.radius() + river->levels[mid] + height), along,
                             -1.5707963, double(height)};
            landscape.settle(eye);
            const auto view = landscape.frame(eye, bank);
            CHECK(app.render(view.camera, view.draws, {}, view.lighting, picture));
            platform::Pixels image;
            CHECK(platform::load_image(picture, image));
            const auto center = 4 * ((image.height / 2) * image.width + image.width / 2);
            // Blue-green channel water up close and the surrounding grass from high above.
            const int blue = int(image.rgba[center + 2]) - image.rgba[center];
            CHECK(height == 400 ? blue > 30 : blue < 0);
            if (height == 400) {
                const auto flowing = landscape.frame(eye, bank, false, 0, 1.);
                CHECK(app.render(flowing.camera, flowing.draws, {}, flowing.lighting, picture));
                platform::Pixels later;
                CHECK(platform::load_image(picture, later));
                int changed = 0;
                for (int y = -8; y <= 8; ++y)
                    for (int x = -8; x <= 8; ++x) {
                        const auto i = center + 4 * (y * int(image.width) + x);
                        changed += std::abs(int(image.rgba[i + 1]) - later.rgba[i + 1]) > 1;
                    }
                CHECK(changed > 10);
            }
        }
        landscape.settle(space);
        // In a forest, tree patches cast shadows near the walker. Leaving the
        // planet's surface releases the tree meshes along with the terrain.
        std::int32_t grove = 0;
        while (grove < grid.size() && planet.biome[grove] != Biome::forest)
            ++grove;
        CHECK(grove < grid.size());
        const auto place = surface.from_grid(grid.cells[grove]);
        const Viewer woods{surface.ground(place) + place * 2., normalize(level({0, 1, 0}, place)),
                           0, 2};
        landscape.settle(woods);
        const auto forest = landscape.frame(woods, place);
        CHECK(
            std::ranges::any_of(forest.draws, [](const auto& draw) { return draw.cast_shadows; }));
        CHECK(app.render(forest.camera, forest.draws, {}, forest.lighting));
        CHECK(!treeline(app, input, forest));
        landscape.settle(space);
        CHECK(std::ranges::none_of(landscape.frame(space, sun).draws,
                                   [](const auto& draw) { return draw.cast_shadows; }));

        // Following fills in the ground without ever waiting for it.
        int frames = 0;
        for (; landscape.detail() > 2 && frames < 2000; ++frames) {
            CHECK(app.poll(input));
            landscape.follow(feet);
            frame = landscape.frame(feet, sun);
            CHECK(app.render(frame.camera, frame.draws, {}, frame.lighting));
        }
        CHECK(landscape.detail() < 2 && landscape.detail() < far_detail);

        // A viewer can step sideways and turn while the terrain, light and
        // world-space probe lattice stay in the same coordinate system.
        const auto anchored = landscape.frame(feet, sun, true, 0, 0, &feet);
        const Viewer turn{feet.position + feet.right * 2., feet.right, -.23, feet.clearance};
        const auto turned = landscape.frame(turn, sun, true, 0, 0, &feet);
        CHECK(turned.lighting.sun_direction == anchored.lighting.sun_direction);
        CHECK(std::abs(turned.camera.position.x - 2.f) < 1e-4f);
        CHECK(turned.lighting.shadow_center.x == turned.camera.position.x);
        const auto forward = engine::camera_basis(turned.camera.yaw, turned.camera.pitch).forward;
        const auto expected =
            feet.turn_view(turn.turn_planet(engine::camera_basis(0, turn.pitch).forward));
        CHECK(engine::dot(forward, expected) > .99999f);
        std::size_t shared = 0;
        for (const auto& draw : turned.draws) {
            if (!draw.ray_face_normal) continue;
            const auto oldDraw =
                std::ranges::find(anchored.draws, draw.object_id, &engine::Draw::object_id);
            if (oldDraw == anchored.draws.end()) continue;
            CHECK(oldDraw->matrix() == draw.matrix());
            ++shared;
        }
        CHECK(shared > 0);
        CHECK(app.render(turned.camera, turned.draws, {}, turned.lighting));
        engine::ProbeSequence probes(app);
        if (probes.enabled) {
            // Compare the same view before and after enabling probes. Then
            // turn and verify the previous light is still available.
            engine::HdrImage before, after;
            auto light = anchored.lighting;
            CHECK(app.render(anchored.camera, anchored.draws, {}, light, nullptr, {}, &before));
            const auto grid = engine::ProbeGrid::around({0, 0, -6}, 1.5f, {10, 8, 10}, 4);
            probes.apply(light, grid);
            CHECK(app.render(anchored.camera, anchored.draws, {}, light, nullptr, {}, &after));
            CHECK(probes.submitted() && after.rgba.size() == before.rgba.size() &&
                  after.rgba != before.rgba);
            CHECK(std::ranges::all_of(after.rgba, [](float x) { return std::isfinite(x); }));
            const auto previous = app.stats().submitted;
            light               = turned.lighting;
            probes.apply(light, grid);
            CHECK(app.render(turned.camera, turned.draws, {}, light));
            CHECK(probes.submitted() && app.stats().probe_rays.history_submission == previous &&
                  !app.stats().probe_rays.global_change);
        }

        // The game's own object, lit by the engine's surface and placed by physics.
        const auto state = *regions.state(ball);
        engine::Draw mine{first, {app.white_texture()}, {}};
        mine.material.tint     = {1, 0, 1};
        mine.material.emission = 1;
        feet.put(mine, state.position, state.rotation);
        const auto at = feet.to_view(state.position);
        CHECK(std::abs(mine.position.x - at.x) < 1e-3f && at.z < -7 && at.z > -9);
        frame.draws.push_back(mine);
        CHECK(app.render(frame.camera, frame.draws, {}, frame.lighting, picture));
    }
    // Apply edits to one resident landscape, then stream away and return.
    {
        Landscape live(app, surface, {1});
        const Viewer feet{surface.ground(up) + up * 1.7, north, -.1, 1.7};
        live.settle(feet);
        const auto start = std::chrono::steady_clock::now();
        live.apply(surface, planet, surface.level_pad(up, 12), feet);
        const auto elapsed =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start);
        const auto stats = live.edit_stats();
        std::cout << "Local pad rebuilt " << stats.terrain_rebuilt << " of "
                  << stats.terrain_resident << " terrain patches in " << elapsed.count() << " ms\n";
        CHECK(stats.terrain_rebuilt > 0 && stats.terrain_rebuilt < stats.terrain_resident);
        Edits shelter = planet;
        shelter.blocks.push_back({1, 0, 1.5, -3, 8, 3, .25, .75, .58, .37});
        live.apply(surface, planet, shelter, feet);
        CHECK(live.edit_stats().terrain_rebuilt == 0);
        const auto built = live.frame(feet, up);
        CHECK(app.render(built.camera, built.draws, {}, built.lighting));
        live.apply(surface, planet, {}, feet);
        CHECK(surface.blocks().empty());
        live.apply(surface, planet, surface.dig(up, north), feet);
        CHECK(live.edit_stats().roofs_resident == 1);
        const Viewer far{up * (surface.radius() + 4000), north, -1.57, 4000};
        live.settle(far);
        CHECK(live.edit_stats().roofs_resident == 0);
        live.settle(feet);
        CHECK(live.edit_stats().roofs_resident == 1);
        live.apply(surface, planet, {}, feet);
        CHECK(live.edit_stats().roofs_resident == 0);
    }
    // The planet took all of its meshes with it, and left the game's alone.
    CHECK(app.stats().assets.meshes == 2);

    platform::Pixels pixels;
    CHECK(platform::load_image(picture, pixels) && pixels.width >= 640);
    int magenta = 0, sky = 0, ground = 0;
    for (std::uint32_t y = 0; y < pixels.height; ++y)
        for (std::uint32_t x = 0; x < pixels.width; ++x) {
            const auto* p  = &pixels.rgba[4 * (std::size_t(y) * pixels.width + x)];
            const bool own = p[0] > p[1] + 60 && p[2] > p[1] + 60;
            magenta += own;
            sky += !own && y < pixels.height / 10 && p[2] > p[0];
            ground += !own && y > pixels.height * 9 / 10 && p[1] > p[2];
        }
    const int row = int(pixels.width) * int(pixels.height) / 10;
    std::cout << "own object " << magenta << " pixels, sky " << sky << " and ground " << ground
              << " of " << row << "\n";
    CHECK(magenta > row / 50 && sky > row * 9 / 10 && ground > row * 9 / 10);
}
