// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Issue #128 (style.language_notice): show the current language after a user switch.
// The text service says when and where; the server draws it, or this program itself
// where the server cannot (TextService::_draws_popups; cxxime/popups/language_notice.h).

#include "text_service.h"

#include <new>

#include <cxxime/ime_menu.h>

#include "config_coordinator.h"
#include "edit_session.h"
#include "edit_target.h"
#include "text_before_caret.h"

void TextService::_note_language_switch(const cxxime::ImeStatus& before, const cxxime::ImeStatus& after) {
    // Caps Lock shows as English. A program that sets the conversion mode is not the user.
    if (!_config.language_notice || before.caps_lock() || after.caps_lock() || _handlingConversionCompartmentChange ||
        cxxime::ime_status_language(before) == cxxime::ime_status_language(after)) {
        return;
    }
    if (!_configWindow) return;
    // Rapid switches share one queued message. Only the latest language is shown.
    const bool asked = _languageNotice.asked;
    _languageNotice = {};
    _languageNotice.asked = asked;
    _languageNotice.since = GetTickCount64();
    _place_language_notice_later();
}

// Not within a key event or a notification: a commit may still have to be written, the document may be locked.
void TextService::_place_language_notice_later() {
    if (!_configWindow || _languageNotice.asked || !_languageNotice.since ||
        GetTickCount64() - _languageNotice.since >= static_cast<ULONGLONG>(_config.language_notice_ms)) return;
    _languageNotice.asked = PostMessageW(_configWindow, cxxime_tsf::WM_CXXIME_LANGUAGE_NOTICE, 0, 0) != FALSE;
}

bool TextService::_language_notice_wanted() const {
    // Before it is shown the focus may still be on its way back from the taskbar's menu.
    const bool same_box = !_languageNotice.shown || _languageNotice.target == _uiTargetGeneration;
    return _config.language_notice && _languageNotice.since != 0 && same_box &&
           GetTickCount64() - _languageNotice.since < static_cast<ULONGLONG>(_config.language_notice_ms) &&
           _activated && _inputFocused && _keyboardOpen && !_caps_lock && !_composing && !_composition && !_predicting &&
           !_hostDrawsCandidates && (_activateFlags & TF_TMF_UIELEMENTENABLEDONLY) == 0;
}

void TextService::_place_language_notice() {
    _languageNotice.asked = false;
    if (_configWindow) KillTimer(_configWindow, cxxime_tsf::TIMER_CXXIME_LANGUAGE_NOTICE);
    if (!_language_notice_wanted()) return;
    const auto target = _uiTargetGeneration;
    RECT caret = {};
    ITfContext* context = _current_edit_context_for_composition();
    const bool found = context && _context_matches_effective_edit_target(context) && _known_caret_rect(context, &caret);
    if (context) context->Release();
    // A synchronous read can call back into this service.
    if (target != _uiTargetGeneration || _languageNotice.asked || !_language_notice_wanted()) return;
    if (!found && !_languageNotice.shown) {
        // Qt can create its system caret just after focus without any OnLayoutChange.
        // Capture the pointer once, in the same screen coordinates as a native caret.
        // It is never a measurement for candidates, composition, or another input box.
        const bool first = !_languageNotice.retries;
        if (first) {
            _enqueue_event_trace("language_notice", "action=wait reason=no_caret");
            POINT point = {};
            if (GetCursorPos(&point)) {
                _languageNotice.pointer = {point.x, point.y, point.x + 1, point.y + 16};
            }
        }
        // Leave enough time for even the shortest configured duration. If the timer
        // cannot be set, use the fallback now.
        const ULONGLONG elapsed = GetTickCount64() - _languageNotice.since;
        if (_languageNotice.retries < 4 && elapsed + 90 < static_cast<ULONGLONG>(_config.language_notice_ms) &&
            _configWindow && SetTimer(_configWindow, cxxime_tsf::TIMER_CXXIME_LANGUAGE_NOTICE, 45, nullptr)) {
            ++_languageNotice.retries;
            if (first) _publish_ui_presentation();  // clear the previous language
            return;
        }
        caret = _languageNotice.pointer;
        if (IsRectEmpty(&caret)) {
            if (first) _publish_ui_presentation();
            return;
        }
    } else if (!found) {
        // A pointer notice stays put. A real measurement may still replace it.
        if (!EqualRect(&_languageNotice.caret, &_languageNotice.pointer)) {
            _languageNotice.caret = {};
            _publish_ui_presentation();
        }
        return;
    }
    if (!_languageNotice.shown) {
        _enqueue_event_trace("language_notice", !found ? "action=place source=pointer" :
                             _languageNotice.retries ? "action=place after=retry" : "action=place");
        _languageNotice.shown = true;
        _languageNotice.target = _uiTargetGeneration;
        _languageNotice.since = GetTickCount64();
    }
    _languageNotice.caret = caret;
    _publish_ui_presentation();
}

void TextService::_end_language_notice() {
    if (_languageNotice.since == 0) return;
    if (_configWindow) KillTimer(_configWindow, cxxime_tsf::TIMER_CXXIME_LANGUAGE_NOTICE);
    const bool shown = !IsRectEmpty(&_languageNotice.caret);
    const bool asked = _languageNotice.asked;
    _languageNotice = {};
    _languageNotice.asked = asked;  // its message still comes
    if (shown) _publish_ui_presentation();
}

// Where the program says the caret is, as for the candidate window; false rather than a place that may be another.
bool TextService::_known_caret_rect(ITfContext* context, RECT* caret) {
    // Without a composition Windows answers for a classic program with the place of the last one.
    if (context_is_imm_document(context)) {
        HWND focus = GetFocus();
        if (cxxime_tsf::imm_program_caret_rect(focus, caret)) return true;
        if (reinterpret_cast<std::uintptr_t>(focus) != _effectiveEditTarget.view_window) return false;
        // The chat and search boxes can share both an HWND and a context. Only use the
        // measured position from this focus, and only briefly after typing in it.
        constexpr ULONGLONG kRecentCompositionMs = 2000;
        const bool recent = _compositionCaretTick && GetTickCount64() - _compositionCaretTick <= kRecentCompositionMs &&
                            _caretRectTargetGeneration == _uiTargetGeneration && !_caretMovedAway && !_caret_is_guess();
        // Copy before calling the host. It can synchronously report a new selection.
        const RECT measured = _caretRect;
        return cxxime_tsf::qt_input_caret_rect(focus, recent ? &measured : nullptr, caret);
    }
    RECT rect = {};
    bool found = false;
    if (EditSession* session = new (std::nothrow) EditSession(this, context)) {
        session->set_action(EditSession::Action::QUERY_CARET);
        HRESULT edit_result = E_FAIL;
        const HRESULT request_result =
            context->RequestEditSession(_clientId, session, TF_ES_READ | TF_ES_SYNC, &edit_result);
        // With no height it is a corner of the window (issue #24).
        found = SUCCEEDED(request_result) && SUCCEEDED(edit_result) && session->get_caret_rect(rect) &&
                !cxxime_tsf::caret_source_is_guess(session->caret_source()) &&
                session->caret_source() != cxxime_tsf::CaretSource::kTextExtNoHeight;
        session->Release();
    }
    RECT native = {};
    if (_resolve_context_native_caret_rect(context, &native)) {  // fresher, as in update_candidate_position
        rect = native;
        found = true;
    }
    if (!found || !cxxime_tsf::is_valid_caret_rect(rect) || rect.bottom <= rect.top) return false;
    if (rect.right == rect.left) ++rect.right;
    *caret = rect;
    return true;
}
