// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "correction_panel.h"

#include <windows.h>
#include <shellscalingapi.h>

#include <cmath>
#include <cstring>
#include <future>
#include <mutex>
#include <thread>
#include <utility>

#include <cxxime/ui_language.h>
#include <cxxime/window_position.h>

#include "correction_layout.h"
#include "correction_painter.h"

namespace {

using Notice = CorrectionView::Notice;

constexpr UINT kUpdateMessage = WM_APP + 1;
constexpr UINT_PTR kWatchTimer = 1;    // is the program still in front?
constexpr UINT_PTR kMessageTimer = 2;  // a message goes away by itself
constexpr UINT kWatchMs = 200;
constexpr float kGap = 6.0f;           // DIPs between the text and the window
constexpr float kScrollStep = 48.0f;
constexpr wchar_t kClassName[] = L"ZhiyiIMECorrectionWindow";

HWND front_window() {
    const HWND front = GetForegroundWindow();
    return front ? GetAncestor(front, GA_ROOT) : nullptr;
}

// The text's rectangle in pixels of the screen. The program gives it in its own coordinates: converted by its view, else
// by the view's root (UWP input sites refuse the first), else by the window in front. Unknown: the middle of the
// monitor of the window in front.
RECT text_on_screen(const cxxime::CorrectionStart& place, HWND front) {
    const RECT given = {place.left, place.top, place.right, place.bottom};
    if (given.left || given.top || given.right || given.bottom) {
        const HWND view = reinterpret_cast<HWND>(static_cast<UINT_PTR>(place.window));
        RECT converted = {};
        for (const HWND window : {view, view ? GetAncestor(view, GA_ROOT) : nullptr, front}) {
            if (window && cxxime::logical_screen_rect_to_physical(window, given, &converted)) return converted;
        }
        return given;
    }
    MONITORINFO info = {sizeof(info)};
    GetMonitorInfoW(MonitorFromWindow(front, MONITOR_DEFAULTTOPRIMARY), &info);
    const LONG x = (info.rcWork.left + info.rcWork.right) / 2, y = (info.rcWork.top + info.rcWork.bottom) / 2;
    return {x, y, x, y};
}

void copy_text(HWND owner, const std::wstring& text) {
    if (!OpenClipboard(owner)) return;
    const std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    if (const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        std::memcpy(GlobalLock(memory), text.c_str(), bytes);
        GlobalUnlock(memory);
        EmptyClipboard();
        if (!SetClipboardData(CF_UNICODETEXT, memory)) GlobalFree(memory);
    }
    CloseClipboard();
}

}  // namespace

struct CorrectionPanel::Impl {
    std::thread thread;
    HWND hwnd = nullptr;  // set before start() returns, not changed until stop()
    Events events;

    std::mutex mutex;     // the callers' part
    CorrectionView view;
    bool visible = false;
    bool opened = false;  // a new text: placed again, from the top
    bool reveal = false;  // view.reveal of a show() not drawn yet
    RECT text = {};
    HWND front = nullptr;
    CorrectionStyle style;
    UINT message_ms = 2000;

    // The window's thread only.
    std::unique_ptr<CorrectionPainter> painter;
    CorrectionPainter::Hit hover, pressed;
    float scroll = 0.0f;
    bool tracking = false;

    void run(std::promise<bool> started);
    static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp);
    void update();
    void render(bool reveal_current = false);
    void clicked(const CorrectionPainter::Hit& hit);
    void post() const {
        if (hwnd) PostMessageW(hwnd, kUpdateMessage, 0, 0);
    }
};

CorrectionPanel::CorrectionPanel() : impl_(std::make_unique<Impl>()) {}
CorrectionPanel::~CorrectionPanel() { stop(); }

bool CorrectionPanel::start(Events events) {
    if (impl_->thread.joinable()) return true;
    impl_->events = std::move(events);
    std::promise<bool> started;
    std::future<bool> result = started.get_future();
    impl_->thread = std::thread(&Impl::run, impl_.get(), std::move(started));
    return result.get();
}

void CorrectionPanel::stop() {
    if (!impl_->thread.joinable()) return;
    if (impl_->hwnd) PostMessageW(impl_->hwnd, WM_CLOSE, 0, 0);
    impl_->thread.join();
    impl_->hwnd = nullptr;
}

void CorrectionPanel::update_config(const std::shared_ptr<const cxxime::Config>& config) {
    if (!config) return;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        // A skin styles the candidate window only.
        impl_->style.theme = cxxime::build_theme_from_config(config->unskinned_config ? *config->unskinned_config : *config);
        impl_->style.table = cxxime::ime_ui_table(config->ui_language);
        impl_->message_ms = static_cast<UINT>(config->uni.correct.message_ms);
    }
    impl_->post();
}

void CorrectionPanel::open(const cxxime::CorrectionStart& place) {
    const HWND front = front_window();
    const RECT text = text_on_screen(place, front);
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->front = front;
    impl_->text = text;
    impl_->opened = true;
}

void CorrectionPanel::show(const CorrectionView& view) {
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->view = view;
        impl_->reveal = impl_->reveal || view.reveal;
        impl_->visible = true;
    }
    impl_->post();
}

void CorrectionPanel::hide() {
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (!impl_->visible) return;
        impl_->visible = false;
        impl_->view = {};
    }
    impl_->post();
}

void CorrectionPanel::Impl::run(std::promise<bool> started) {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    painter = std::make_unique<CorrectionPainter>();
    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = window_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);
    hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED, kClassName, L"Zhiyi IME Correction", WS_POPUP,
                           0, 0, 0, 0, nullptr, nullptr, wc.hInstance, this);
    const bool created = hwnd != nullptr;
    started.set_value(created);
    MSG msg;
    while (created && GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
    painter.reset();
}

LRESULT CALLBACK CorrectionPanel::Impl::window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* impl = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        impl->hwnd = hwnd;  // the messages of the window's creation need it
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(impl));
    }
    auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return self ? self->handle(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT CorrectionPanel::Impl::handle(UINT msg, WPARAM wp, LPARAM lp) {
    const POINT mouse = {static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
    switch (msg) {
    case kUpdateMessage:
        update();
        return 0;
    case WM_TIMER: {
        bool close = wp == kMessageTimer;
        if (wp == kWatchTimer) {
            std::lock_guard<std::mutex> lock(mutex);
            close = visible && front_window() != front;
        }
        if (close) {
            KillTimer(hwnd, wp);
            if (events.closed) events.closed();
        }
        return 0;
    }
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        const CorrectionPainter::Hit now = painter->hit(mouse);
        if (!(now == hover)) {
            hover = now;
            render();
        }
        if (!tracking) {
            TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, hwnd, 0};
            tracking = TrackMouseEvent(&track) != FALSE;
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        tracking = false;
        hover = pressed = {};
        render();
        return 0;
    case WM_LBUTTONDOWN:
        pressed = painter->hit(mouse);
        return 0;
    case WM_LBUTTONUP: {
        const CorrectionPainter::Hit released = painter->hit(mouse);
        const bool click = released.target != CorrectionPainter::Target::kNone && released == pressed;
        pressed = {};
        if (click) clicked(released);
        return 0;
    }
    case WM_MOUSEWHEEL:
        scroll -= static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp)) / WHEEL_DELTA * kScrollStep;
        render();
        return 0;
    case WM_SETCURSOR:
        if (hover.target != CorrectionPainter::Target::kNone) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        break;
    case WM_DPICHANGED:
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE:  // high contrast
        render();
        return 0;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void CorrectionPanel::Impl::clicked(const CorrectionPainter::Hit& hit) {
    using Target = CorrectionPainter::Target;
    if (hit.target == Target::kChange && events.toggled) events.toggled(hit.change);
    if (hit.target == Target::kApply && events.apply) events.apply();
    if (hit.target == Target::kCopy) {
        std::wstring corrected;
        {
            std::lock_guard<std::mutex> lock(mutex);
            corrected = corrected_text(view);
        }
        copy_text(hwnd, corrected);
    }
    if ((hit.target == Target::kCopy || hit.target == Target::kCancel) && events.closed) events.closed();
}

void CorrectionPanel::Impl::update() {
    bool shown, message, reveal_current;
    UINT ms;
    {
        std::lock_guard<std::mutex> lock(mutex);
        shown = visible;
        message = visible && view.text.empty();
        ms = message_ms;
        if (opened) scroll = 0.0f;
        opened = false;
        reveal_current = std::exchange(reveal, false);
    }
    if (!shown) {
        KillTimer(hwnd, kWatchTimer);
        KillTimer(hwnd, kMessageTimer);
        ShowWindow(hwnd, SW_HIDE);
        hover = pressed = {};
        return;
    }
    if (message) {
        SetTimer(hwnd, kMessageTimer, ms, nullptr);
    } else {
        KillTimer(hwnd, kMessageTimer);
    }
    SetTimer(hwnd, kWatchTimer, kWatchMs, nullptr);
    render(reveal_current);
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void CorrectionPanel::Impl::render(bool reveal_current) {
    CorrectionView now;
    CorrectionStyle look;
    RECT at;
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (!visible) return;
        now = view;
        look = style;
        at = text;
    }
    const HMONITOR monitor = MonitorFromRect(&at, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {sizeof(info)};
    GetMonitorInfoW(monitor, &info);
    UINT dpi = 96, dpi_y = 96;
    if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi, &dpi_y))) dpi = 96;
    HIGHCONTRASTW contrast = {sizeof(contrast)};
    look.high_contrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) && (contrast.dwFlags & HCF_HIGHCONTRASTON);
    look.scale = dpi / 96.0f;
    look.most = {info.rcWork.right - info.rcWork.left, (info.rcWork.bottom - info.rcWork.top) * 6 / 10};
    if (!painter->draw(now, look, hover, &scroll, reveal_current)) return;

    const int shadow = painter->shadow();
    SIZE size = painter->size();
    POINT position = place_correction(at, {size.cx - 2 * shadow, size.cy - 2 * shadow}, info.rcWork, static_cast<int>(std::lround(kGap * look.scale)));
    position.x -= shadow;
    position.y -= shadow;
    POINT source = {0, 0};
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(hwnd, nullptr, &position, &size, painter->dc(), &source, 0, &blend, ULW_ALPHA);
}
