// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The popups beside the candidate box in a program the server's windows cannot stand over (issue #131: Windows' search
// box, Start, Store apps). The server says with every answer what is shown (popup_wire.h); it is taken directly after the
// answer, before the next request. When something changes without a request the server pushes kPopupsChanged; while a
// popup waits for something a slow timer asks as well, should the push be lost.
#include "text_service.h"

#include <cxxime/logging.h>
#include <cxxime/popup_wire.h>
#include <cxxime/popups/indicator_menu.h>
#include <cxxime/popups/popups.h>

#include "config_coordinator.h"

namespace {

// Whether a top-level window is this program's. A Store app's own window lies in a frame of another process.
bool is_of_this_program(HWND window) {
    const auto ours = [](HWND of) {
        DWORD process = 0;
        GetWindowThreadProcessId(of, &process);
        return process == GetCurrentProcessId();
    };
    if (ours(window)) return true;
    HWND inner = nullptr;
    while ((inner = FindWindowExW(window, inner, L"Windows.UI.Core.CoreWindow", nullptr)) != nullptr) {
        if (ours(inner)) return true;
    }
    return false;
}

}  // namespace

using cxxime::PopupHit;
using cxxime::PopupId;
using cxxime::PopupTarget;

// `tail`: what came behind an answer; "" (also after a failed request): nothing is shown.
void TextService::_show_popups(const std::string& tail) {
    if (!_draws_popups()) return;
    cxxime::PopupViews views;
    bool made = true;
    try {  // reached from the program's own calls: out of memory must not go back there
        cxxime::decode_popup_views(tail, &views);  // malformed: nothing is shown
        if (!_popups && !views.any()) return;
        if (!_popups) {
            _popups = std::make_unique<cxxime::Popups>([this](PopupId id, PopupHit hit) { _on_popup_clicked(id, hit); });
        }
        const HWND owner = _inputFocused ? _local_window_owner() : nullptr;
        if (views.any() && !owner) {  // no window for a moment: shown when the timer finds one
            _popups->forget();
            _set_popup_timer(views.style.refresh_ms);
            return;
        }
        made = _popups->present(views, owner, nullptr);
        _set_popup_timer(_popups->refresh_ms());
    } catch (...) {
        _hide_popups();
    }
    if (!made) _ask_popups(views.correction ? PopupId::kCorrection : PopupId::kVoice, {PopupTarget::kCannotShow});
}

// kNone: only asks what is shown.
void TextService::_ask_popups(PopupId id, PopupHit hit) {
    if (!_sessionId || !_client.is_connected()) {
        _hide_popups();
        return;
    }
    cxxime::IPCResponse response = {};
    _client.popup(_sessionId, id, hit, response);
    _show_popups(_client.take_response_view());
}

// A popup's own message brought it here.
void TextService::_on_popup_clicked(PopupId id, PopupHit hit) {
    if (hit.target != PopupTarget::kClosed) {
        _ask_popups(id, hit);
        return;
    }
    // Perhaps with its owner, which the program is destroying now: nothing is shown over that one any more.
    _set_popup_timer(_popups->refresh_ms());
    if (!_sessionId || !_client.is_connected()) return;
    cxxime::IPCResponse response = {};
    _client.popup(_sessionId, id, hit, response);
    _client.take_response_view();
}

void TextService::_hide_popups() {
    if (!_popups) return;
    _popups->hide();
    _set_popup_timer(0);
    _client.take_response_view();
}

// A new session: another server may count its views from 1.
void TextService::_forget_popups() {
    if (!_popups) return;
    _popups->forget();
    _set_popup_timer(0);
}

void TextService::_set_popup_timer(std::uint32_t ms) {
    if (!_configWindow) return;
    if (ms != 0) {
        SetTimer(_configWindow, cxxime_tsf::TIMER_CXXIME_POPUP_REFRESH, ms, nullptr);
    } else {
        KillTimer(_configWindow, cxxime_tsf::TIMER_CXXIME_POPUP_REFRESH);
    }
}

void TextService::_on_popup_timer() {
    if (_voicePolling) return;  // its answers bring the popups
    if (_activated && _inputFocused) {
        _ask_popups(PopupId::kCorrection, {});
    } else {
        _set_popup_timer(0);
    }
}

// Windows shows no menu of a program like the search box, and one of the server would lie under it. Its keys come here as
// all of them do; what else closes it, besides a press outside: _left_indicator_menu().
bool TextService::_show_indicator_menu(cxxime::IndicatorMenuView view) {
    if (!_draws_popups()) return false;
    try {
        if (!_indicatorMenu) {
            _indicatorMenu = std::make_unique<cxxime::IndicatorMenu>(
                [this](cxxime::ImeMenuCommand command) { _handle_ime_menu_command(command); },
                [this]() { return _left_indicator_menu(GetForegroundWindow()); });
        }
        _indicatorMenuFront = GetForegroundWindow();
        _indicatorMenuDocument = _focused_document();
        const bool shown = _indicatorMenu->show(_local_window_owner(), std::move(view));
        CXXIME_LOG(L"IndicatorMenu popup: shown=%d", shown ? 1 : 0);
        return shown;
    } catch (...) {  // as in _show_popups
        return false;
    }
}

// Another program is in front, or the input box lost the focus to something else in this program: a press Windows may
// not have shown us. While the taskbar is in front the box may be without the focus: that says nothing.
bool TextService::_left_indicator_menu(HWND front) const {
    if (!front) return false;  // none for a moment
    if (!is_of_this_program(front)) return front != _indicatorMenuFront;
    return _indicatorMenuDocument != 0 && _focused_document() != _indicatorMenuDocument;
}

void TextService::_hide_indicator_menu() {
    if (_indicatorMenu) _indicatorMenu->hide();
}

bool TextService::_indicator_menu_takes_key(WPARAM key) {
    if (!_indicatorMenu || !_indicatorMenu->visible()) return false;
    _indicatorMenu->hide();
    return key == VK_ESCAPE;
}
