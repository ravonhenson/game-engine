#include <cmath>
#include <iostream>
#include <numbers>

#include "controls.h"

namespace {
using namespace engine;

bool near(float a, float b) {
    return std::abs(a - b) < .00001f;
}

bool transitions() {
    Input input;
    input.pointer({23, 45, 800, 600, true});
    input.set(MouseButton::Left, true);
    input.set(MouseButton::Left, false);
    if (!input.pressed(MouseButton::Left) || input.held(MouseButton::Left)) return false;
    input.begin_frame();
    if (input.pressed(MouseButton::Left) || input.pointer().x != 23) return false;
    input.set(MouseButton::Right, true);
    input.lose_focus();
    if (input.held(MouseButton::Right) || input.pointer().focused) return false;
    input.set(Key::None, true);
    input.set(Key::W, true);
    input.set(Key::T, true);
    input.set(Key::T, false);
    if (input.held(Key::None) || !input.held(Key::W) || !input.pressed(Key::W)) return false;
    if (input.held(Key::T) || !input.pressed(Key::T) || !input.released(Key::T)) return false;

    input.begin_frame();
    input.set(Key::W, true);
    if (!input.held(Key::W) || input.pressed(Key::W) || input.pressed(Key::T) ||
        input.released(Key::T))
        return false;
    input.set(Key::Space, true);
    input.add_drag(MouseButton::Left, 3, 4);
    input.lose_focus();
    if (!input.released(Key::W) || input.held(Key::W) || input.pressed(Key::Space) ||
        input.drag(MouseButton::Left).x)
        return false;
    input.begin_frame();
    return !input.released(Key::W) && !input.held(Key::Space);
}

bool bindings() {
    Input input;
    const sandbox::Bindings defaults;
    input.set(Key::R, true);
    input.set(Key::F, true);
    if (!defaults.read(input).restart || !defaults.read(input).step) return false;
    input.begin_frame();
    if (defaults.read(input).restart || defaults.read(input).step) return false;
    auto custom    = defaults;
    custom.forward = {Key::Up, Key::Down};
    custom.pause   = Key::W;
    custom.quit    = Key::None;
    custom.look    = MouseButton::Right;

    for (auto key : {Key::W, Key::A, Key::E, Key::Shift, Key::O, Key::Escape, Key::Down})
        input.set(key, true);
    input.add_drag(MouseButton::Left, 2, 4);
    input.add_drag(MouseButton::Left, 1, -8);
    input.add_drag(MouseButton::Right, -2, 6);
    const auto a = defaults.read(input);
    const auto b = custom.read(input);
    if (!a.quit || !a.toggle_outlines || a.toggle_pause || a.toggle_shading || !a.motion.fast ||
        a.motion.forward != 1 || a.motion.right != -1 || a.motion.up != 1 || a.motion.look_x != 3 ||
        a.motion.look_y != -4)
        return false;
    if (b.quit || !b.toggle_pause || b.motion.forward != -1 || b.motion.look_x != -2 ||
        b.motion.look_y != 6)
        return false;

    input.begin_frame();
    for (auto key : {Key::S, Key::D, Key::Q})
        input.set(key, true);
    const auto c = defaults.read(input);
    return !c.motion.forward && !c.motion.right && !c.motion.up && !c.quit && !c.toggle_outlines &&
           !c.motion.look_x && !c.motion.look_y;
}

bool flight() {
    Camera eye{};
    sandbox::courtyard.move(
        eye,
        {.forward = 1, .look_x = std::numbers::pi_v<float> / .008f, .look_y = -1000, .fast = true},
        .05f);
    if (!near(eye.position.x, .35f) || !near(eye.position.z, 0) || !near(eye.position.y, .28f) ||
        !near(eye.pitch, 1.5f))
        return false;
    sandbox::courtyard.move(eye, {.up = 1, .look_y = 1000}, 5);
    if (!near(eye.pitch, -1.5f) || eye.position.y != 12) return false;

    Camera room{{0, 1, 0}};
    sandbox::observatory.move(room, {.forward = 1, .right = 1}, .05f);
    if (!near(std::hypot(room.position.x, room.position.z), 2.8f * .05f)) return false;
    sandbox::observatory.move(room, {.forward = 1, .right = -1, .up = -1}, 10);
    if (room.position.x != -5.7f || room.position.y != .45f || room.position.z != -7.7f)
        return false;

    Camera gate{};
    sandbox::gatehouse.move(gate, {.forward = 1, .up = -1, .fast = true},
                            sandbox::movement_step(1));
    return near(gate.position.y, -.3f) && near(gate.position.z, -.3f) &&
           sandbox::movement_step(-1) == 0;
}
}  // namespace

int main() {
    if (!transitions())
        std::cerr << "Key transitions or focus reset failed\n";
    else if (!bindings())
        std::cerr << "Sandbox action bindings failed\n";
    else if (!flight())
        std::cerr << "Camera movement or bounds failed\n";
    else
        return 0;
    return 1;
}
