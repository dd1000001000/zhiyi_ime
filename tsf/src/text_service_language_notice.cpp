// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Issue #128 (style.language_notice): after the user switches the language in this program, it is shown for a moment
// by the text caret. The text service says when and where; the server draws it, or this program itself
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
    _languageNotice = {};
    _languageNotice.since = GetTickCount64();
    _place_language_notice_later();
}

// Not within a key event or a notification: a commit may still have to be written, the document may be locked.
void TextService::_place_language_notice_later() {
    if (_languageNotice.since == 0 || _languageNotice.asked || !_configWindow) return;
    _languageNotice.asked = PostMessageW(_configWindow, cxxime_tsf::WM_CXXIME_LANGUAGE_NOTICE, 0, 0) != FALSE;
}

bool TextService::_language_notice_wanted() const {
    // Before it is shown the focus may still be on its way back from the taskbar's menu.
    const bool same_box = !_languageNotice.shown || _languageNotice.target == _uiTargetGeneration;
    return _languageNotice.since != 0 && same_box &&
           GetTickCount64() - _languageNotice.since < static_cast<ULONGLONG>(_config.language_notice_ms) &&
           _activated && _inputFocused && _keyboardOpen && !_caps_lock && !_composing && !_composition && !_predicting &&
           !_hostDrawsCandidates && (_activateFlags & TF_TMF_UIELEMENTENABLEDONLY) == 0;
}

void TextService::_place_language_notice() {
    _languageNotice.asked = false;
    if (!_language_notice_wanted()) return;
    RECT caret = {};
    ITfContext* context = _current_edit_context_for_composition();
    const bool found = context && _known_caret_rect(context, &caret);
    if (context) context->Release();
    // Not known: none is shown. Some programs know it only after their next layout (OnLayoutChange).
    if (!found && IsRectEmpty(&_languageNotice.caret)) return;
    if (found && !_languageNotice.shown) {
        _languageNotice.shown = true;
        _languageNotice.target = _uiTargetGeneration;
        _languageNotice.since = GetTickCount64();
    }
    _languageNotice.caret = caret;
    _publish_ui_presentation();
}

void TextService::_end_language_notice() {
    if (_languageNotice.since == 0) return;
    const bool shown = !IsRectEmpty(&_languageNotice.caret);
    const bool asked = _languageNotice.asked;
    _languageNotice = {};
    _languageNotice.asked = asked;  // its message still comes
    if (shown) _publish_ui_presentation();
}

// Where the program says the caret is, as for the candidate window; false rather than a place that may be another.
bool TextService::_known_caret_rect(ITfContext* context, RECT* caret) {
    // Without a composition Windows answers for a classic program with the place of the last one.
    if (context_is_imm_document(context)) return cxxime_tsf::imm_program_caret_rect(GetFocus(), caret);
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
