# Input and camera controls

`Engine::poll(input)` reads a window's physical input. It returns false when the window closes. Each application decides what a key does, including Escape. The [sandbox bindings](../../apps/sandbox/controls.h) keep WASD movement, Q/E height, Shift for speed and left drag to look. Windward and Breakers also use T and O for shading and outlines. Space pauses the Breakers animation while leaving the camera live.

## Rebinding a demo

Set bindings on its [viewer](../../apps/sandbox/viewer.h) before the interactive loop. For example, to move with arrow keys and look by dragging the right mouse button, use the following settings.

```cpp
sandbox::Viewer viewer(sandbox::courtyard);
viewer.bindings.forward = {engine::Key::Up, engine::Key::Down};
viewer.bindings.right = {engine::Key::Right, engine::Key::Left};
viewer.bindings.look = engine::MouseButton::Right;
viewer.flight.sensitivity = .003f;
```

Use `engine::Key::None` to disable a key. Changes belong to that viewer. Edit the defaults in `Bindings` to change all demos. Key names refer to physical positions on a US keyboard.

## Reading input

- [Input](include/engine/input.h) tracks `held`, `pressed` and `released`. A quick tap can set both transitions in one poll. Auto-repeat leaves a held key down without repeating its press.
- An `AxisBinding` subtracts the negative key from the positive one. Opposing keys cancel. Mouse drags accumulate per button until the next poll. Losing focus clears held keys and pending motion.
- The [fly camera](../math/include/engine/camera.h) accepts motion and seconds. Translation follows yaw and elapsed time. Look uses the accumulated drag directly. The sandbox caps movement time at 50 ms per frame and supplies scene-specific speeds and bounds.

Run `ctest --test-dir build/headless -R input_test --output-on-failure` for portable tests. On a macOS desktop, `ctest --test-dir build -R render_smoke --output-on-failure` also exercises AppKit key events, focus changes and demo shortcuts.
