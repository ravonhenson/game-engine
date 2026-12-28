#define VK_USE_PLATFORM_WIN32_KHR
#include <windowsx.h>

#include "common.h"
#include "platform/platform.h"

namespace platform {
struct Window {
    HWND handle{};
    engine::Input input;
    bool close{};
    int minWidth{}, minHeight{};
    POINT last{};
    wchar_t high{};
};

namespace {
using engine::Key;
using engine::MouseButton;

Key physical_key(LPARAM event) {
    const auto scan = (event >> 16) & 0x1ff;
    // Set 1 scan codes keep movement bindings independent of the keyboard layout.
    constexpr char letters[] = "QWERTYUIOP....ASDFGHJKL.....ZXCVBNM";
    if (scan >= 0x10 && scan <= 0x32) {
        const char letter = letters[scan - 0x10];
        if (letter >= 'A') return Key(int(Key::A) + letter - 'A');
    }
    switch (scan) {
        case 0x01: return Key::Escape;
        case 0x0e: return Key::Backspace;
        case 0x0f: return Key::Tab;
        case 0x1c:
        case 0x11c: return Key::Enter;
        case 0x39: return Key::Space;
        case 0x148: return Key::Up;
        case 0x150: return Key::Down;
        case 0x14b: return Key::Left;
        case 0x14d: return Key::Right;
        case 0x153: return Key::Delete;
        default: return Key::None;
    }
}

float scale(HWND hwnd) {
    return GetDpiForWindow(hwnd) / 96.f;
}

constexpr DWORD style = WS_OVERLAPPEDWINDOW;
RECT bounds(int width, int height, UINT dpi) {
    RECT rect{0, 0, MulDiv(width, dpi, 96), MulDiv(height, dpi, 96)};
    AdjustWindowRectExForDpi(&rect, style, FALSE, 0, dpi);
    return rect;
}

LRESULT CALLBACK process(HWND hwnd, UINT message, WPARAM key, LPARAM param) {
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(param);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* window = reinterpret_cast<Window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!window) return DefWindowProcW(hwnd, message, key, param);
    auto& input = window->input;
    switch (message) {
        case WM_CLOSE: window->close = true; return 0;
        case WM_DPICHANGED: {
            auto& r = *reinterpret_cast<RECT*>(param);
            SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_GETMINMAXINFO: {
            auto& min = reinterpret_cast<MINMAXINFO*>(param)->ptMinTrackSize;
            auto r    = bounds(window->minWidth, window->minHeight, GetDpiForWindow(hwnd));
            if (window->minWidth) min.x = r.right - r.left;
            if (window->minHeight) min.y = r.bottom - r.top;
            return 0;
        }
        case WM_KILLFOCUS:
            input.lose_focus();
            window->high = 0;
            if (GetCapture() == hwnd) ReleaseCapture();
            return 0;
        case WM_KEYDOWN:
        case WM_KEYUP:
        case WM_SYSKEYUP: {
            const auto code  = physical_key(param);
            const bool shift = GetKeyState(VK_SHIFT) < 0;
            input.set(Key::Shift, shift);
            if (message != WM_KEYDOWN)
                input.set(code, false);
            else if (!(param & (1L << 30)) && code != Key::None) {
                if (GetKeyState(VK_CONTROL) < 0)
                    input.shortcut(code, shift);
                else
                    input.set(code, true);
            }
            if (message == WM_SYSKEYUP) break;
            return 0;
        }
        case WM_CHAR: {
            const wchar_t ch = wchar_t(key);
            if (IS_HIGH_SURROGATE(ch))
                window->high = ch;
            else {
                wchar_t chars[] = {window->high, ch, 0};
                if (ch >= 32 && ch != 127)
                    input.enter_text(utf8(chars + !(window->high && IS_LOW_SURROGATE(ch))));
                window->high = 0;
            }
            return 0;
        }
        case WM_MOUSEWHEEL:
            input.scroll(float(GET_WHEEL_DELTA_WPARAM(key)) / WHEEL_DELTA);
            return 0;
        case WM_CAPTURECHANGED:
            for (auto b : {MouseButton::Left, MouseButton::Right, MouseButton::Middle})
                input.set(b, false);
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:
        case WM_MBUTTONDOWN:
        case WM_MBUTTONUP:
        case WM_MOUSEMOVE: {
            POINT p{GET_X_LPARAM(param), GET_Y_LPARAM(param)};
            if (message == WM_MOUSEMOVE) {
                for (auto b : {MouseButton::Left, MouseButton::Right, MouseButton::Middle})
                    if (input.held(b))
                        input.add_drag(b, (p.x - window->last.x) / scale(hwnd),
                                       (p.y - window->last.y) / scale(hwnd));
            } else {
                const bool down = message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN ||
                                  message == WM_MBUTTONDOWN;
                auto button =
                    message == WM_LBUTTONDOWN || message == WM_LBUTTONUP   ? MouseButton::Left
                    : message == WM_RBUTTONDOWN || message == WM_RBUTTONUP ? MouseButton::Right
                                                                           : MouseButton::Middle;
                input.set(button, down);
                if (down)
                    SetCapture(hwnd);
                else if (!(key & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON)))
                    ReleaseCapture();
            }
            window->last = p;
            return 0;
        }
    }
    return DefWindowProcW(hwnd, message, key, param);
}
}  // namespace

Window* create_window(int width, int height, const char* title) {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW wc{};
    wc.lpfnWndProc   = process;
    wc.hInstance     = GetModuleHandleW(nullptr);
    wc.hCursor       = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.lpszClassName = L"EngineWindow";
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return nullptr;
    auto* window   = new Window{};
    auto r         = bounds(width, height, GetDpiForSystem());
    window->handle = CreateWindowExW(0, wc.lpszClassName, wide(title).c_str(), style, CW_USEDEFAULT,
                                     CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr,
                                     nullptr, wc.hInstance, window);
    if (!window->handle) {
        delete window;
        return nullptr;
    }
    ShowWindow(window->handle, SW_SHOW);
    return window;
}

void destroy_window(Window* window) {
    DestroyWindow(window->handle);
    delete window;
}

void poll_events(Window* window, engine::Input* input) {
    auto& devices = window->input;
    devices.begin_frame();
    MSG msg;
    while (PeekMessageW(&msg, window->handle, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) window->close = true;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    HWND hwnd          = window->handle;
    const bool focused = GetFocus() == hwnd;
    if (!focused)
        devices.lose_focus();
    else
        devices.set(Key::Shift, GetKeyState(VK_SHIFT) < 0);
    POINT point{};
    GetCursorPos(&point);
    ScreenToClient(hwnd, &point);
    RECT rect{};
    GetClientRect(hwnd, &rect);
    float dpi = scale(hwnd);
    devices.pointer({point.x / dpi, point.y / dpi, rect.right / dpi, rect.bottom / dpi, focused});
    if (input) *input = devices;
}

bool should_close(const Window* window) {
    return window->close;
}
void cancel_close(Window* window) {
    window->close = false;
}
void minimum_size(Window* window, int width, int height) {
    window->minWidth  = width;
    window->minHeight = height;
}

void framebuffer_size(const Window* window, int& width, int& height) {
    RECT rect{};
    if (!IsIconic(window->handle)) GetClientRect(window->handle, &rect);
    width  = rect.right;
    height = rect.bottom;
}

std::span<const char* const> required_instance_extensions() {
    static constexpr const char* names[] = {VK_KHR_SURFACE_EXTENSION_NAME,
                                            VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
    return names;
}

VkSurfaceKHR create_surface(Window* window, VkInstance instance) {
    VkWin32SurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
    info.hinstance = GetModuleHandleW(nullptr);
    info.hwnd      = window->handle;
    VkSurfaceKHR surface{};
    if (vkCreateWin32SurfaceKHR(instance, &info, nullptr, &surface) != VK_SUCCESS) return {};
    return surface;
}
}  // namespace platform
