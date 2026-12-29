// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include <cxxime/popups/popup_window.h>

#include <array>
#include <utility>

#include <cxxime/window_module.h>

#include "../dpi_awareness.h"
#include "../high_contrast.h"

namespace cxxime {

namespace {

constexpr wchar_t kClassName[] = L"ZhiyiIMEPopupWindow";
constexpr UINT_PTR kFrameTimer = 1;
constexpr UINT_PTR kCloseTimer = 2;
constexpr UINT_PTR kFrontTimer = 3;
constexpr UINT_PTR kPressTimer = 4;
constexpr UINT kFrontWatchMs = 200;
constexpr UINT kPressWatchMs = 30;

HWND front_window() {
    const HWND front = GetForegroundWindow();
    return front ? GetAncestor(front, GA_ROOT) : nullptr;
}

}  // namespace

std::function<bool(POINT*)> mouse_presses() {
    return [down = std::array<bool, 5>()](POINT* mouse) mutable {
        constexpr int kButtons[] = {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2};
        bool pressed = false;
        for (std::size_t i = 0; i < down.size(); ++i) {
            const SHORT state = GetAsyncKeyState(kButtons[i]);
            const bool now = state < 0 || GetKeyState(kButtons[i]) < 0;  // the second: a press this thread was given
            pressed = pressed || (now && !down[i]) || (state & 1) != 0;  // bit 0: down and up again since
            down[i] = now;
        }
        return GetCursorPos(mouse) && pressed;
    };
}

// Not linked: the text service is loaded into every program and must not bring shcore.dll with it.
float monitor_scale(HMONITOR monitor) {
    using GetDpi = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    static const GetDpi get_dpi = []() -> GetDpi {
        const HMODULE shcore = LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return shcore ? reinterpret_cast<GetDpi>(GetProcAddress(shcore, "GetDpiForMonitor")) : nullptr;
    }();
    constexpr int kEffectiveDpi = 0;  // MDT_EFFECTIVE_DPI
    UINT dpi = 96, dpi_y = 96;
    if (!get_dpi || FAILED(get_dpi(monitor, kEffectiveDpi, &dpi, &dpi_y))) dpi = 96;
    return dpi_to_scale(dpi);
}

PopupWindow::PopupWindow(Options options, PopupContent& content, std::function<void(PopupHit)> clicked)
    : options_(options), content_(content), clicked_(std::move(clicked)) {}

PopupWindow::~PopupWindow() {
    hide();
    if (hwnd_) DestroyWindow(hwnd_);
}

void PopupWindow::unregister_class() { UnregisterClassW(kClassName, own_module()); }

bool PopupWindow::show(HWND owner, HWND front, bool restart_time) {
    try {
        if (!set_owner(owner) || !render()) {
            hide();
            return false;
        }
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        if (!shown_) {
            shown_ = restart_time = true;
            notify(EVENT_OBJECT_IME_SHOW);
        }
        if (restart_time) set_timer(kCloseTimer, content_.close_after_ms());
        if (options_.pressed) {
            POINT mouse = {};
            options_.pressed(&mouse);  // the press that opened it does not count
            set_timer(kPressTimer, kPressWatchMs);
        }
        if (options_.left) {
            set_timer(kFrontTimer, kFrontWatchMs);
        } else if (front != front_) {
            set_timer(kFrontTimer, front ? kFrontWatchMs : 0);
        }
        front_ = front;
        update_frames();
        return true;
    } catch (...) {  // out of memory: it must not reach the program
        hide();
        return false;
    }
}

void PopupWindow::hide() {
    if (shown_) {
        for (const UINT_PTR timer : {kFrameTimer, kCloseTimer, kFrontTimer, kPressTimer}) KillTimer(hwnd_, timer);
        ShowWindow(hwnd_, SW_HIDE);
        notify(EVENT_OBJECT_IME_HIDE);
    }
    if (hwnd_ && GetWindow(hwnd_, GW_OWNER)) SetWindowLongPtrW(hwnd_, GWLP_HWNDPARENT, 0);
    clear();
}

// It goes by itself. The popup may be gone when it returns.
void PopupWindow::close() {
    const bool was_shown = shown_;
    hide();
    if (was_shown) report({PopupTarget::kClosed});
}

bool PopupWindow::left() const { return options_.left ? options_.left() : front_window() != front_; }

// What belongs to the window and its being shown.
void PopupWindow::forget_window() {
    shown_ = false;
    front_ = nullptr;
    frame_ms_ = 0;
    hover_ = pressed_ = {};
    tracking_ = false;
}

void PopupWindow::clear() {
    forget_window();
    content_.clear();
    canvas_.clear();
}

bool PopupWindow::create(HWND owner) {
    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = window_proc;
    wc.hInstance = own_module();
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);  // fails harmlessly when it is there already
    ScopedDpiAwarenessContext dpi_context(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // WS_EX_TRANSPARENT: clicks go to what is under it.
    return CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED |
                               (options_.click_through ? WS_EX_TRANSPARENT : 0),
                           kClassName, options_.title, WS_POPUP, 0, 0, 0, 0, owner, nullptr, wc.hInstance, this) != nullptr;
}

bool PopupWindow::set_owner(HWND owner) {
    if (owner && !IsWindow(owner)) return false;
    if (!hwnd_) return create(owner);
    // For a child window Windows may take the window it is in.
    const auto owned = [&]() {
        const HWND now = GetWindow(hwnd_, GW_OWNER);
        return now == owner || (owner && now == GetAncestor(owner, GA_ROOT));
    };
    if (owned()) return true;
    SetWindowLongPtrW(hwnd_, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(owner));
    if (owned()) return true;
    // Refused: a new window can have it, as in CandidateWindow. The old one's end is no news to anyone.
    if (shown_) notify(EVENT_OBJECT_IME_HIDE);
    SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
    DestroyWindow(hwnd_);
    hwnd_ = nullptr;
    forget_window();
    return create(owner);
}

bool PopupWindow::render() {
    ScopedDpiAwarenessContext dpi_context(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const RECT anchor = content_.anchor();
    const HMONITOR monitor = MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {sizeof(info)};
    if (!GetMonitorInfoW(monitor, &info)) return false;
    const PopupPlace place = {info.rcWork, monitor_scale(monitor), high_contrast_on()};
    const bool pressed = pressed_.target != PopupTarget::kNone && pressed_ == hover_;
    if (!content_.draw(canvas_, place, hover_, pressed)) return false;

    SIZE size = canvas_.size();
    POINT position = content_.position(size, place);
    POINT source = {0, 0};
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    if (!UpdateLayeredWindow(hwnd_, nullptr, &position, &size, canvas_.dc(), &source, 0, &blend, ULW_ALPHA)) return false;
    const RECT rect = {position.x, position.y, position.x + size.cx, position.y + size.cy};
    const bool moved = !EqualRect(&rect, &rect_);
    rect_ = rect;
    if (shown_ && moved) notify(EVENT_OBJECT_IME_CHANGE);
    return true;
}

// One that fails leaves the last picture.
void PopupWindow::redraw() {
    if (shown_) render();
}

void PopupWindow::set_timer(UINT_PTR id, UINT ms) {
    if (ms != 0) {
        SetTimer(hwnd_, id, ms, nullptr);
    } else {
        KillTimer(hwnd_, id);
    }
}

// Only a change sets the timer: show() may come more often than a frame.
void PopupWindow::update_frames() {
    const std::uint32_t ms = content_.frame_ms();
    if (ms != frame_ms_) set_timer(kFrameTimer, ms);
    frame_ms_ = ms;
}

// The popup may be gone when it returns.
void PopupWindow::report(PopupHit hit) {
    try {
        const auto clicked = clicked_;
        if (clicked) clicked(hit);
    } catch (...) {  // as in show(); here, because window_proc() must not touch a popup that is gone
    }
}

// Only of a popup in the program itself: the server's windows never told.
void PopupWindow::notify(DWORD event) const {
    if (GetWindow(hwnd_, GW_OWNER)) NotifyWinEvent(event, hwnd_, OBJID_WINDOW, CHILDID_SELF);
}

LRESULT CALLBACK PopupWindow::window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* created = static_cast<PopupWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        created->hwnd_ = hwnd;  // the messages of the window's creation need it
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(created));
    }
    auto* self = reinterpret_cast<PopupWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self) return DefWindowProcW(hwnd, msg, wp, lp);
    try {
        return self->handle(msg, wp, lp);
    } catch (...) {  // as in show()
        self->close();
        return 0;
    }
}

LRESULT PopupWindow::handle(UINT msg, WPARAM wp, LPARAM lp) {
    const POINT mouse = {static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
    switch (msg) {
    case WM_TIMER:
        if (!shown_) return 0;  // one that was already on its way
        if (wp == kFrameTimer) {
            content_.frame();
            redraw();
            update_frames();
        } else if (wp == kCloseTimer || (wp == kFrontTimer && left())) {
            close();
        } else if (wp == kPressTimer) {
            POINT at = {};
            if (options_.pressed(&at) && !PtInRect(&rect_, at)) close();
        }
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_POINTERACTIVATE:
        return PA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        if (!tracking_) {
            TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, hwnd_, 0};
            tracking_ = TrackMouseEvent(&track) != FALSE;
        }
        const PopupHit now = content_.hit(mouse);
        if (!(now == hover_)) {
            hover_ = now;
            redraw();
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        tracking_ = false;
        hover_ = pressed_ = {};
        redraw();
        return 0;
    case WM_LBUTTONDOWN:
        hover_ = pressed_ = content_.hit(mouse);
        redraw();
        return 0;
    case WM_LBUTTONUP: {
        const PopupHit released = content_.hit(mouse);
        const bool click = released.target != PopupTarget::kNone && released == pressed_;
        pressed_ = {};
        redraw();
        if (click) report(released);
        return 0;
    }
    case WM_MOUSEWHEEL:
        if (content_.scroll(static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp)) / WHEEL_DELTA)) redraw();
        return 0;
    case WM_SETCURSOR:
        if (hover_.target != PopupTarget::kNone && !options_.pressed) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        break;
    case WM_DPICHANGED:
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE:  // high contrast
        redraw();
        return 0;
    case WM_NCDESTROY: {  // also when the program destroyed its owner: the next show() makes another
        const HWND hwnd = hwnd_;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        const bool was_shown = shown_;
        hwnd_ = nullptr;
        clear();
        const LRESULT result = DefWindowProcW(hwnd, msg, wp, lp);
        if (was_shown) report({PopupTarget::kClosed});
        return result;
    }
    default:
        break;
    }
    return DefWindowProcW(hwnd_, msg, wp, lp);
}

}  // namespace cxxime
