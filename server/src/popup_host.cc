// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "popup_host.h"

#include <cstring>
#include <utility>

#include <cxxime/popup_wire.h>
#include <cxxime/render_context.h>
#include <cxxime/ui_language.h>

namespace {

using cxxime::PopupHit;
using cxxime::PopupId;
using cxxime::PopupTarget;

constexpr wchar_t kClassName[] = L"ZhiyiIMEPopupHost";
constexpr UINT kUpdateMessage = WM_APP + 1;
// A message in a program that draws it is over there first; this ends one whose program did not say so.
constexpr UINT kMessageOverMs = 1000;

std::size_t index_of(PopupId id) { return static_cast<std::size_t>(id) - 1; }

cxxime::PopupStyle style_of(const cxxime::Config& config) {
    // A skin styles the candidate window only.
    const cxxime::Theme theme = cxxime::build_theme_from_config(config.unskinned_config ? *config.unskinned_config : config);
    const auto color = [](const cxxime::Color& c) { return RGB(c.r, c.g, c.b); };
    cxxime::PopupStyle style;
    style.background = color(theme.background);
    style.text = color(theme.text);
    style.hint = color(theme.comment_text);
    style.border = color(theme.border);
    style.accent = color(theme.hilited_back);
    style.on_accent = color(theme.hilited_text);
    style.font = theme.font_name;
    style.font_size = static_cast<std::uint32_t>(theme.font_size);
    style.table = cxxime::ime_ui_table(config.ui_language);
    style.frame_ms = static_cast<std::uint32_t>(config.popup_frame_ms);
    style.refresh_ms = static_cast<std::uint32_t>(config.popup_refresh_ms);
    return style;
}

void put_on_clipboard(HWND owner, const std::wstring& text) {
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

bool PopupHost::start(std::function<void(std::uint32_t)> notify) {
    if (thread_.joinable()) return true;
    notify_ = std::move(notify);
    std::promise<bool> started;
    std::future<bool> result = started.get_future();
    thread_ = std::thread(&PopupHost::run, this, std::move(started));
    return result.get();
}

void PopupHost::stop() {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        for (Popup& popup : popups_) popup.session = 0;
        views_.correction.reset();
        views_.voice.reset();
        drawing_sessions_.clear();
        to_notify_.clear();
        if (hwnd_) PostMessageW(hwnd_, WM_CLOSE, 0, 0);
        hwnd_ = nullptr;
    }
    if (thread_.joinable()) thread_.join();
}

void PopupHost::session_started(std::uint32_t session) {
    const std::lock_guard<std::mutex> lock(mutex_);
    drawing_sessions_.insert(session);
}

void PopupHost::session_ended(std::uint32_t session) {
    const std::lock_guard<std::mutex> lock(mutex_);
    drawing_sessions_.erase(session);
    to_notify_.erase(session);
    for (std::size_t i = 0; i < kPopupCount; ++i) {
        if (session != 0 && popups_[i].session == session) drop(static_cast<PopupId>(i + 1));
    }
}

void PopupHost::update_config(const cxxime::Config& config) {
    cxxime::PopupStyle style = style_of(config);
    const std::lock_guard<std::mutex> lock(mutex_);
    views_.style = std::move(style);
    const auto draw_again = [this](PopupId id, auto& view) {
        if (!view) return;
        Popup& popup = *find(id);
        popup.revision = view->revision = ++revision_;
        changed(popup.session);
    };
    draw_again(PopupId::kCorrection, views_.correction);
    draw_again(PopupId::kVoice, views_.voice);
}

void PopupHost::show(std::uint32_t session, cxxime::CorrectionView view, HWND front) {
    const std::lock_guard<std::mutex> lock(mutex_);
    // One that takes the place of a view the thread has not seen yet still scrolls to its change.
    const bool unseen = presented_[index_of(PopupId::kCorrection)].revision != find(PopupId::kCorrection)->revision;
    if (unseen && views_.correction && views_.correction->number == view.number) view.reveal |= views_.correction->reveal;
    view.revision = take(PopupId::kCorrection, session, view.close_after_ms, front);
    views_.correction = std::move(view);
    choose_drawer(PopupId::kCorrection);
    changed(session);
}

void PopupHost::show(std::uint32_t session, cxxime::VoiceView view) {
    const std::lock_guard<std::mutex> lock(mutex_);
    view.revision = take(PopupId::kVoice, session, view.close_after_ms, nullptr);
    // Until then the program asks all the time (VOICE_STATUS), and a level comes every 32 ms.
    const bool ended = view.mode == cxxime::VoiceView::Mode::kMessage;
    views_.voice = std::move(view);
    choose_drawer(PopupId::kVoice);
    if (ended) {
        changed(session);
    } else {
        wake();
    }
}

void PopupHost::hide(std::uint32_t session, PopupId id) {
    const std::lock_guard<std::mutex> lock(mutex_);
    const Popup* const popup = find(id);
    if (popup && popup->session == session) drop(id);
}

void PopupHost::on_click(PopupId id, ClickHandler handler) {
    std::unique_lock<std::mutex> lock(mutex_);
    Popup& popup = *find(id);
    popup.handler = std::move(handler);
    call_ended_.wait(lock, [&popup] { return popup.calls == 0; });
}

void PopupHost::clicked(std::uint32_t session, PopupId id, PopupHit hit) { click(session, id, hit, 0); }

cxxime::PopupViews PopupHost::views_for(std::uint32_t session) {
    const std::lock_guard<std::mutex> lock(mutex_);
    return session != 0 ? drawn_in(session) : cxxime::PopupViews{};
}

void PopupHost::copy_text(std::wstring text) {
    const std::lock_guard<std::mutex> lock(mutex_);
    to_copy_ = std::move(text);
    wake();
}

PopupHost::Popup* PopupHost::find(PopupId id) {
    const std::size_t index = index_of(id);
    return index < kPopupCount ? &popups_[index] : nullptr;
}

void PopupHost::drop(PopupId id) {
    Popup& popup = *find(id);
    changed(popup.session);
    popup.session = 0;
    popup.revision = 0;
    if (id == PopupId::kCorrection) views_.correction.reset();
    if (id == PopupId::kVoice) views_.voice.reset();
}

std::uint64_t PopupHost::take(PopupId id, std::uint32_t session, std::uint32_t close_after_ms, HWND front) {
    Popup& popup = *find(id);
    if (popup.session != session) changed(popup.session);
    popup.session = session;
    popup.front = front;
    popup.close_after_ms = close_after_ms;
    return popup.revision = ++revision_;
}

void PopupHost::choose_drawer(PopupId id) {
    Popup& popup = *find(id);
    popup.in_program = drawing_sessions_.count(popup.session) != 0;
    // One too large for an answer (the user's own model can write any length) is drawn here all the same.
    if (popup.in_program) popup.in_program = !cxxime::encode_popup_views(drawn_in(popup.session)).empty();
}

// `session` 0: here.
cxxime::PopupViews PopupHost::drawn_in(std::uint32_t session) const {
    const auto there = [&](PopupId id) {
        const Popup& popup = popups_[index_of(id)];
        return popup.session != 0 && (session != 0 ? popup.in_program && popup.session == session : !popup.in_program);
    };
    cxxime::PopupViews views;
    views.style = views_.style;
    if (there(PopupId::kCorrection)) views.correction = views_.correction;
    if (there(PopupId::kVoice)) views.voice = views_.voice;
    return views;
}

void PopupHost::changed(std::uint32_t session) {
    if (drawing_sessions_.count(session) != 0) to_notify_.insert(session);
    wake();
}

void PopupHost::wake() {
    if (hwnd_ && !update_posted_) update_posted_ = PostMessageW(hwnd_, kUpdateMessage, 0, 0) != FALSE;
}

// `revision`: of the view it was about, 0: the newest.
void PopupHost::click(std::uint32_t session, PopupId id, PopupHit hit, std::uint64_t revision) {
    std::unique_lock<std::mutex> lock(mutex_);
    Popup* const popup = find(id);
    if (!popup || session == 0 || popup->session != session || hit.target == PopupTarget::kNone) return;
    if (hit.target == PopupTarget::kCannotShow) {  // this and whatever comes later in its session is drawn here
        drawing_sessions_.erase(session);
        for (Popup& each : popups_) {
            if (each.session == session) each.in_program = false;
        }
        wake();
        return;
    }
    if (hit.target == PopupTarget::kClosed) {
        if (revision != 0 && revision != popup->revision) return;  // a newer view is on its way to the window
        drop(id);
    }
    const ClickHandler handler = popup->handler;
    if (!handler) return;
    struct Call {  // counted down when the handler throws, too: on_click() waits for it
        PopupHost& host;
        Popup& popup;
        ~Call() {
            const std::lock_guard<std::mutex> lock(host.mutex_);
            --popup.calls;
            host.call_ended_.notify_all();
        }
    };
    ++popup->calls;
    lock.unlock();
    const Call call = {*this, *popup};
    handler(session, hit);
}

void PopupHost::run(std::promise<bool> started) {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    windows_ = std::make_unique<cxxime::Popups>([this](PopupId id, PopupHit hit) { click_presented(id, hit); });
    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = window_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);
    const HWND hwnd = CreateWindowExW(0, kClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, this);
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        hwnd_ = hwnd;
    }
    started.set_value(hwnd != nullptr);
    MSG msg;
    while (hwnd && GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
    windows_.reset();
}

LRESULT CALLBACK PopupHost::window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
    }
    auto* self = reinterpret_cast<PopupHost*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case kUpdateMessage:
        self->update();
        return 0;
    case WM_TIMER:  // its id: a PopupId whose message is over
        KillTimer(hwnd, wp);
        self->click_presented(static_cast<PopupId>(wp), {PopupTarget::kClosed});
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void PopupHost::update() {
    cxxime::PopupViews here;
    HWND hwnd = nullptr, front = nullptr;
    std::set<std::uint32_t> to_notify;
    std::wstring copy;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        update_posted_ = false;
        if (!hwnd_) return;  // stopping
        hwnd = hwnd_;
        for (std::size_t i = 0; i < kPopupCount; ++i) {
            const Popup& popup = popups_[i];
            if (presented_[i].revision == popup.revision) continue;
            presented_[i] = {popup.session, popup.revision};
            const bool ends = popup.session != 0 && popup.in_program && popup.close_after_ms != 0;
            if (ends) {
                SetTimer(hwnd, i + 1, popup.close_after_ms + kMessageOverMs, nullptr);
            } else {
                KillTimer(hwnd, i + 1);
            }
        }
        here = drawn_in(0);
        front = find(PopupId::kCorrection)->front;
        to_notify.swap(to_notify_);
        copy.swap(to_copy_);
    }
    windows_->present(here, nullptr, front);
    if (!copy.empty()) put_on_clipboard(hwnd, copy);
    for (const std::uint32_t session : to_notify) notify_(session);
}

// In a window of the thread, or by its timer.
void PopupHost::click_presented(PopupId id, PopupHit hit) {
    const Presented& about = presented_[index_of(id)];
    click(about.session, id, hit, about.revision);
}
