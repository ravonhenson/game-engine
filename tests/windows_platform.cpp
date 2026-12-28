#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <filesystem>
#include <iostream>
#include <memory>

#include "platform/platform.h"

namespace {
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
}  // namespace

int main() try {
    using namespace platform;
    using engine::Key;
    const auto path = "windows-platform-" + std::to_string(GetCurrentProcessId()) + ".png";
    uint8_t bgra[]  = {9, 32, 255, 0, 18, 26, 37, 255};
    require(save_bgra(path.c_str(), 1, 2, bgra), "save PNG");
    Pixels pixels;
    bool loaded = load_image(path.c_str(), pixels);
    std::filesystem::remove(path);
    require(loaded && pixels.width == 1 && pixels.height == 2 &&
                pixels.rgba == std::vector<uint8_t>{255, 32, 9, 255, 37, 26, 18, 255},
            "PNG format and row order");

    std::unique_ptr<Window, decltype(&destroy_window)> window(
        create_window(480, 300, "Windows platform test"), destroy_window);
    require(bool(window), "window creation");
    HWND hwnd = GetActiveWindow();
    require(hwnd != nullptr, "window activation");
    int width, height;
    framebuffer_size(window.get(), width, height);
    require(width > 0 && height > 0, "framebuffer");
    minimum_size(window.get(), 320, 200);
    MINMAXINFO bounds{};
    SendMessageW(hwnd, WM_GETMINMAXINFO, 0, reinterpret_cast<LPARAM>(&bounds));
    require(bounds.ptMinTrackSize.x >= 320 && bounds.ptMinTrackSize.y >= 200, "minimum size");
    engine::Input input;
    poll_events(window.get(), &input);
    PostMessageW(hwnd, WM_KEYDOWN, 'Z', 0x2c0001);
    PostMessageW(hwnd, WM_KEYUP, 'Z', 0xc02c0001);
    PostMessageW(hwnd, WM_CHAR, 0xd83d, 0);
    PostMessageW(hwnd, WM_CHAR, 0xde00, 0);
    PostMessageW(hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
    poll_events(window.get(), &input);
    require(input.pressed(Key::Z) && input.released(Key::Z) && !input.held(Key::Z), "key edges");
    require(input.text().find("\xf0\x9f\x98\x80") != std::string::npos, "UTF-16 input");
    require(input.scroll() == 1, "wheel input");
    PostMessageW(hwnd, WM_CLOSE, 0, 0);
    poll_events(window.get(), &input);
    require(input.text().empty() && !input.pressed(Key::Z) && !input.scroll(), "frame reset");
    require(should_close(window.get()), "close request");
    cancel_close(window.get());
    require(!should_close(window.get()) && IsWindow(hwnd), "close cancellation");
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
