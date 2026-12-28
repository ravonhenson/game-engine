#pragma once

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>

namespace engine {
// Physical positions, named after the US layout. None leaves a binding unused.
enum class Key : std::uint8_t {
    None,
    A,
    B,
    C,
    D,
    E,
    F,
    G,
    H,
    I,
    J,
    K,
    L,
    M,
    N,
    O,
    P,
    Q,
    R,
    S,
    T,
    U,
    V,
    W,
    X,
    Y,
    Z,
    Up,
    Down,
    Left,
    Right,
    Space,
    Shift,
    Escape,
    Enter,
    Tab,
    Count
};

enum class MouseButton : std::uint8_t { Left, Right, Middle };
struct Drag {
    float x = 0, y = 0;
};

// Content coordinates in logical points, with the origin at the top left.
struct Pointer {
    float x{}, y{}, width{}, height{};
    bool focused{};
};

// One window's physical input. Press and release can both occur in a single poll.
class Input {
public:
    bool held(Key key) const { return held_.test(index(key)); }
    bool pressed(Key key) const { return pressed_.test(index(key)); }
    bool released(Key key) const { return released_.test(index(key)); }
    Drag drag(MouseButton button) const { return drag_.at(static_cast<std::size_t>(button)); }
    Pointer pointer() const { return pointer_; }
    void pointer(Pointer p) { pointer_ = p; }
    bool held(MouseButton button) const { return buttons_.test(static_cast<std::size_t>(button)); }
    bool pressed(MouseButton button) const {
        return clicks_.test(static_cast<std::size_t>(button));
    }
    void set(MouseButton button, bool down) {
        const auto i = static_cast<std::size_t>(button);
        if (down && !held(button)) clicks_.set(i);
        buttons_.set(i, down);
    }

    void begin_frame() {
        clicks_.reset();
        pressed_.reset();
        released_.reset();
        drag_ = {};
    }
    void set(Key key, bool down) {
        if (key == Key::None || held(key) == down) return;
        held_.set(index(key), down);
        (down ? pressed_ : released_).set(index(key));
    }
    void add_drag(MouseButton button, float x, float y) {
        auto& d = drag_.at(static_cast<std::size_t>(button));
        d.x += x;
        d.y += y;
    }
    void lose_focus() {
        pointer_.focused = false;
        buttons_.reset();
        clicks_.reset();
        released_ |= held_;
        held_.reset();
        pressed_.reset();
        drag_ = {};
    }

private:
    Pointer pointer_;
    std::bitset<3> buttons_, clicks_;
    static constexpr std::size_t index(Key key) { return static_cast<std::size_t>(key); }
    std::bitset<static_cast<std::size_t>(Key::Count)> held_, pressed_, released_;
    std::array<Drag, 3> drag_{};
};

struct AxisBinding {
    Key positive = Key::None, negative = Key::None;
    float read(const Input& input) const {
        return static_cast<float>(input.held(positive) - input.held(negative));
    }
};
}  // namespace engine
