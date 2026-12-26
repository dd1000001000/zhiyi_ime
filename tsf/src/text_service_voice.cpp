// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Voice input in the text service (docs/voice-input.md). The server records and recognizes; the
// voice key's answer says recording started (IPCResponse::voice_state), and from then on the
// text service asks every 100 ms where it is (VOICE_STATUS) until the text comes, which it shows
// underlined in the input box as a composition of its own: Backspace or Esc delete it, Enter
// keeps it, any other key keeps it and then does what it does. (Classic Win32 programs get the
// text at once.) The input box losing the focus drops the recording.
// With voice.text_in_box (issue #117) the text so far is shown the same way while the user speaks.
// It is not final: no key keeps it, and whatever ends the recording without a text removes it.
#include "text_service.h"

#include <cstring>

#include "config_coordinator.h"
#include "text_before_caret.h"

namespace {

constexpr UINT kVoicePollMs = 100;
constexpr int kMaxFocusGapPolls = 10;  // about 1 s; Excel opening a cell takes a few ms (#45)

std::string voice_text_of(const cxxime::IPCResponse& response) {
    return std::string(response.voice_text, strnlen_s(response.voice_text, sizeof(response.voice_text)));
}

}  // namespace

void TextService::_start_voice_poll() {
    if (!_configWindow) return;
    _voiceTargetGeneration = _uiTargetGeneration;
    _keptVoiceText.clear();
    if (!_voicePolling) {  // (every key pressed while recording comes here too)
        _voiceLive = _config.voice_text_in_box && !_contextReportedPrivate;
        _voicePolling = SetTimer(_configWindow, cxxime_tsf::TIMER_CXXIME_VOICE_POLL, kVoicePollMs,
                                 nullptr) != 0;
    }
}

void TextService::_stop_voice_poll(bool cancel, bool keep_live) {
    if (!keep_live) _drop_live_text();
    _voiceLive = false;
    if (!_voicePolling) return;
    _voicePolling = false;
    if (_configWindow) KillTimer(_configWindow, cxxime_tsf::TIMER_CXXIME_VOICE_POLL);
    if (cancel && _sessionId && _client.is_connected()) _client.voice_cancel(_sessionId);
}

void TextService::_poll_voice() {
    if (!_voicePolling) return;
    if (_voiceLiveShown && _focusGapTarget.valid()) {
        // The focus is nowhere for a moment; the same box again goes on, as with a typed word.
        if (++_voiceGapPolls > kMaxFocusGapPolls) _clear_effective_edit_target("voice_focus_gap");
        return;
    }
    // Another input box (or none): the recording is dropped.
    if (!_activated || !_sessionId || !_inputFocused || _uiTargetGeneration != _voiceTargetGeneration) {
        _stop_voice_poll(true);
        return;
    }
    cxxime::IPCResponse response = {};
    if (!_client.voice_status(_sessionId, response, _voiceLive)) {
        _stop_voice_poll(false);
        return;
    }
    if (response.voice_state == cxxime::kVoiceListening ||
        response.voice_state == cxxime::kVoiceRecognizing) {
        if (_voiceLive) _show_live_text(utf8_to_wstring(voice_text_of(response).c_str()));
        return;
    }
    std::wstring text;
    if (response.voice_state == cxxime::kVoiceDone ||
        response.voice_state == cxxime::kVoiceDoneCommit) {
        text = utf8_to_wstring(voice_text_of(response).c_str());
    }
    _stop_voice_poll(false, !text.empty());  // the final text replaces the live text in place
    if (!text.empty()) _show_voice_text(text, response.voice_state == cxxime::kVoiceDoneCommit);
}

void TextService::_show_live_text(const std::wstring& text) {
    if (text == _voiceText) return;
    if (_pendingCompositionEdits != 0) return;  // the program is slow: the next poll has newer text
    if (text.empty()) {
        _drop_live_text();
        return;
    }
    ITfContext* context = _current_edit_context_for_composition();
    if (!context) return;
    if (!_voiceLiveShown) {
        // Selected text stays until the final text replaces it: Esc could not bring it back. (Programs
        // behind the IMM layer, WeChat 4 for one, do not say whether text is selected.)
        if (_composing || _composition ||
            !_context_matches_effective_edit_target(context) ||
            !caret_takes_live_text(context, _clientId)) {
            _voiceLive = false;  // on the voice bar, for the rest of this recording
            context->Release();
            return;
        }
        _ask_box_for_log(context);
        _hide_candidate_window("hide:voice_text");
    }
    _voiceLiveShown = true;
    _voiceText = text;
    // Ended by the program itself, the live text is replaced by nothing (OnCompositionTerminated).
    const HRESULT result = update_composition(context, text, text.size(), true, TF_ES_SYNC, 0, 0, 0,
                                              false, std::wstring());
    if (FAILED(result)) {
        _enqueue_event_trace("voice_text", "live_failed", true);
        _drop_live_text();
        _voiceLive = false;
    }
    context->Release();
}

void TextService::_drop_live_text() {
    if (!_voiceLiveShown) return;
    _voiceLiveShown = false;
    _voiceText.clear();
    invalidate_composition_edit_requests();  // an update still waiting does nothing
    if (_composition) {
        ITfContext* context = _current_edit_context_for_composition();
        _end_composition(context, true);  // with its text
        if (context) context->Release();
    }
    _composing = false;
    clear_applied_inline_composition_text();
}

void TextService::_show_voice_text(const std::wstring& text, bool commit) {
    ITfContext* context = _current_edit_context_for_composition();
    if (!context) {
        _drop_live_text();
        return;
    }
    const bool replaces_live = _voiceLiveShown;  // in the same composition
    _voiceLiveShown = false;
    _voiceText.clear();
    _ask_box_for_log(context);  // the voice key types nothing: no key has asked
    _hide_candidate_window("hide:voice_text");
    // Classic Win32 programs (Sublime Text) reach TSF through the IMM layer, and cancel a
    // composition, text and all, on a click or when they lose the focus; even text committed
    // just before the click is gone (issue #14). There the text goes in at once, and so it does
    // when recording ended by itself after a pause (voice.auto_stop_ms).
    if (commit || context_is_imm_document(context)) {
        _enqueue_event_trace("voice_text", commit ? "commit" : "imm_insert");
        if (replaces_live) {
            // The edit has the text and the composition: if the program runs it only after the box
            // was left, the text still takes the live text's place.
            invalidate_composition_edit_requests();  // a live update still waiting does nothing
            if (_composition) _end_composition(context, true, &text);
            else _commit_text(context, text, true);
            _composing = false;
            clear_applied_inline_composition_text();
        } else {
            if (_composition) _end_composition(context);
            insert_text(text, true);
        }
        _keptVoiceText = text;
        context->Release();
        return;
    }
    // (A program that defers the edit still shows the text: the composition comes a moment later.)
    const HRESULT result = update_composition(context, text, text.size(), true, TF_ES_SYNC);
    if (SUCCEEDED(result)) {
        _voiceText = text;
        _voiceComposition = true;
    } else {
        // No composition in this program: the text goes in as it is.
        _enqueue_event_trace("voice_text", "composition_failed", true);
        if (_composition) _end_composition(context);
        insert_text(text, true);
        _keptVoiceText = text;
    }
    context->Release();
}

void TextService::_commit_voice_text(ITfContext* context) {
    if (!_voiceComposition) return;
    _voiceComposition = false;
    const std::wstring text = std::move(_voiceText);
    _voiceText.clear();
    ITfContext* own = context ? nullptr : _current_edit_context_for_composition();
    ITfContext* target = context ? context : own;
    if (target && _composition) _commit_text(target, text, true);
    _keptVoiceText = text;
    _composing = false;
    clear_applied_inline_composition_text();
    if (own) own->Release();
}

// The box is left, or the IME switched away (the edits still waiting do nothing any more): the final
// text stays in that box, also when the program has not run the edit that shows it.
void TextService::_leave_voice_text() {
    if (!_voiceComposition) return;
    _voiceComposition = false;
    const std::wstring text = std::move(_voiceText);
    _voiceText.clear();
    if (_composition) {
        ITfContext* context = _current_edit_context_for_composition();
        _end_composition(context, true, &text);
        if (context) context->Release();
    } else if (_pendingCompositionEdits != 0 && _effectiveContext) {
        _commit_text(_effectiveContext, text, true);
    }
}

void TextService::_delete_voice_text(ITfContext* context) {
    if (!_voiceComposition) return;
    _voiceComposition = false;
    _voiceText.clear();
    ITfContext* own = context ? nullptr : _current_edit_context_for_composition();
    ITfContext* target = context ? context : own;
    if (target && _composition) {
        update_composition(target, L"", 0);
        _end_composition(target);
    }
    _composing = false;
    clear_applied_inline_composition_text();
    if (own) own->Release();
}

bool TextService::_handle_voice_text_key(ITfContext* context, WPARAM key, LPARAM lParam) {
    // Backspace / Esc held after it deleted the voice text: its auto-repeat (bit 30 of lParam,
    // the key was down already) is swallowed, so it does not go on to delete the text before
    // (issue #64). A new press, or any other key, works as usual.
    if (_voiceUndoKey != 0) {
        const bool repeat = key == _voiceUndoKey && (lParam & (1 << 30)) != 0;
        if (repeat) return true;
        _voiceUndoKey = 0;
    }
    if (!_voiceComposition) return false;
    const uint32_t modifiers = _get_modifiers() & (0x01 | 0x02 | 0x04);
    if (modifiers == 0 && (key == VK_BACK || key == VK_ESCAPE)) {
        _delete_voice_text(context);
        _voiceUndoKey = key;
        return true;
    }
    if (modifiers == 0 && key == VK_RETURN) {
        _commit_voice_text(context);  // kept, without a new line (or a message being sent)
        return true;
    }
    _commit_voice_text(context);  // kept; the key then does what it does
    return false;
}
