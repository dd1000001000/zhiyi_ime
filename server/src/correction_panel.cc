// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "correction_panel.h"

#include <utility>

#include <cxxime/ui_language.h>
#include <cxxime/window_position.h>

#include "correction_panel_text.h"

namespace {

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

}  // namespace

void CorrectionPanel::start(Clicked clicked) { host_.on_click(cxxime::PopupId::kCorrection, std::move(clicked)); }

void CorrectionPanel::stop() { host_.on_click(cxxime::PopupId::kCorrection, {}); }

void CorrectionPanel::open(std::uint32_t session, const cxxime::CorrectionStart& place) {
    session_ = session;
    ++number_;
    front_ = front_window();
    text_ = text_on_screen(place, front_);
}

void CorrectionPanel::show(const CorrectionState& state) {
    const CorrectionPanelText& text = correction_panel_text(cxxime::ime_ui_table(config_->ui_language));
    cxxime::CorrectionView view;
    view.number = number_;
    view.text = state.text;
    view.changes = state.changes;
    view.done = state.done;
    view.can_apply = state.can_apply;
    view.can_copy = state.can_copy;
    view.current = state.current;
    view.reveal = state.reveal;
    view.message = correction_notice(text, state);
    view.waiting = state.notice == CorrectionState::Notice::kWorking || state.notice == CorrectionState::Notice::kLoading;
    view.words = text.words;
    view.text_on_screen = text_;
    if (state.text.empty()) view.close_after_ms = static_cast<std::uint32_t>(config_->uni.correct.message_ms);
    host_.show(session_, std::move(view), front_);
}

void CorrectionPanel::hide() { host_.hide(session_, cxxime::PopupId::kCorrection); }
