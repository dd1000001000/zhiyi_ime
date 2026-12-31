// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "text_service.h"

#include <chrono>
#include <cstring>
#include <iterator>
#include <optional>
#include <utility>

#include <cxxime/context_budget.h>
#include <cxxime/diagnostics_config.h>
#include <cxxime/key_event.h>
#include <cxxime/logging.h>
#include <cxxime/model_provider.h>

#include "config_coordinator.h"
#include "engine_response.h"
#include "globals.h"
#include "text_before_caret.h"
#include "tsf_trace.h"

namespace {

bool is_shift_key(WPARAM key) {
    return key == VK_LSHIFT || key == VK_RSHIFT || key == VK_SHIFT;
}

bool is_status_key(WPARAM key) {
    return is_shift_key(key) ||
           key == VK_LCONTROL || key == VK_RCONTROL || key == VK_CONTROL ||
           key == VK_LMENU || key == VK_RMENU ||
           key == VK_LWIN || key == VK_RWIN ||
           key == VK_CAPITAL;
}

// mixed: 混输 is typed; there the digits of the number pad start a line too.
bool can_start_text_input(WPARAM key, uint32_t modifiers, bool mixed) {
    constexpr uint32_t kControlOrAlt = 0x02 | 0x04;
    if ((modifiers & kControlOrAlt) != 0) {
        return false;
    }
    if (mixed && key >= VK_NUMPAD0 && key <= VK_NUMPAD9) {
        return true;
    }
    if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) {
        return true;
    }
    switch (key) {
    case VK_SPACE:
    case VK_OEM_1:
    case VK_OEM_PLUS:
    case VK_OEM_COMMA:
    case VK_OEM_MINUS:
    case VK_OEM_PERIOD:
    case VK_OEM_2:
    case VK_OEM_3:
    case VK_OEM_4:
    case VK_OEM_5:
    case VK_OEM_6:
    case VK_OEM_7:
    case VK_OEM_8:
    case VK_OEM_102:
        return true;
    default:
        return false;
    }
}

// A main-keyboard key that types a symbol: one that may open or close a pair (issue #63). Shift+9
// and Shift+0 are ( and ); the numeric keypad types its own characters.
bool types_symbol(WPARAM key, uint32_t modifiers) {
    constexpr uint32_t kShift = 0x01;
    constexpr uint32_t kControlOrAlt = 0x02 | 0x04;
    if ((modifiers & kControlOrAlt) != 0) return false;
    if (GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0) return false;  // a Win shortcut
    if (key >= '0' && key <= '9') return (modifiers & kShift) != 0;
    switch (key) {
    case VK_OEM_1:
    case VK_OEM_PLUS:
    case VK_OEM_COMMA:
    case VK_OEM_MINUS:
    case VK_OEM_PERIOD:
    case VK_OEM_2:
    case VK_OEM_3:
    case VK_OEM_4:
    case VK_OEM_5:
    case VK_OEM_6:
    case VK_OEM_7:
    case VK_OEM_8:
    case VK_OEM_102:
        return true;
    default:
        return false;
    }
}

// The keyboard closed: the status keys (Shift switching the mode) go to the program too.
bool blocks_status_keys(const char* block_reason) {
    return block_reason && std::strcmp(block_reason, "keyboard_closed") == 0;
}

bool indicates_unavailable_input_target(const char* block_reason) {
    return block_reason && (std::strcmp(block_reason, "no_context") == 0 ||
                            std::strcmp(block_reason, "context_not_foreground") == 0);
}

// A key in a per-key table (#74); virtual-key codes, anything past the table is never marked.
bool key_marked(const std::bitset<256>& keys, WPARAM key) {
    return key < keys.size() && keys.test(key);
}

void mark_key(std::bitset<256>& keys, WPARAM key, bool on) {
    if (key < keys.size()) keys.set(key, on);
}

// TSF reports a modifier as the generic key: the switch keys may tell the two sides apart.
uint32_t modifier_vk_with_side(WPARAM vk, LPARAM lparam) {
    return cxxime::modifier_key_with_side(static_cast<uint32_t>(vk), static_cast<uint32_t>(lparam));
}

}  // namespace

// ITfKeyEventSink
STDMETHODIMP TextService::OnSetFocus(BOOL fForeground) {
    _note_focus_change();
    if (!_activated) {
        return S_OK;
    }

    if (fForeground) {
        if (_synchronize_effective_edit_target_from_thread_mgr("key_sink_focus")) {
            _focus_input_session("key_sink_focus");
        } else {
            if (_sessionId && _client.is_connected())
                _client.focus_out(_sessionId);
        }
    } else {
        // Switching away from CxxIME: hide status window immediately.
        // OnKillThreadFocus may not fire when switching IMEs within the same thread.
        _clear_effective_edit_target("ime_focus_lost");
    }
    return S_OK;
}

STDMETHODIMP TextService::OnTestKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) {
    wParam = static_cast<WPARAM>(modifier_vk_with_side(wParam, lParam));
    _note_sink_alt(wParam, false);
    mark_key(_testKeyUpsEaten, wParam, false);
    _deferredKeyDown = 0;  // a key claimed before whose OnKeyDown never came
    if (key_marked(_testKeyDownsEaten, wParam)) {
        *pfEaten = TRUE;  // asked again before its OnKeyDown: taken once already
        return S_OK;
    }
    if (_indicator_menu_takes_key(wParam)) {
        *pfEaten = TRUE;
        mark_key(_testKeyDownsEaten, wParam, true);
        return S_OK;
    }

    bool status_key = is_status_key(wParam);
    const char* test_block_reason = _input_context_block_reason(pic);
    _trace_input_decision(test_block_reason);
    if (test_block_reason && (!status_key || blocks_status_keys(test_block_reason))) {
        cxxime_tsf::trace_context(
            trace_input_id(), trace_composition_id(), pic, _threadMgr,
            "blocked_input_context");
        _clear_effective_edit_target(
            "test_key_context_rejected",
            indicates_unavailable_input_target(test_block_reason));
        if (wParam < _passThroughKeyUps.size()) {
            _passThroughKeyUps.set(wParam);
        }
        *pfEaten = FALSE;
        return S_OK;
    }

    if (_handle_correction_key(wParam, lParam)) {
        *pfEaten = TRUE;
        mark_key(_testKeyDownsEaten, wParam, true);
        return S_OK;
    }
    // The voice text shown: Backspace / Esc delete it, Enter keeps it, other keys keep it and
    // go on.
    if (_handle_voice_text_key(pic, wParam, lParam)) {
        *pfEaten = TRUE;
        mark_key(_testKeyDownsEaten, wParam, true);
        return S_OK;
    }
    if (const auto taken = _feed_key_gesture(static_cast<uint32_t>(wParam), false)) {
        *pfEaten = *taken;
        mark_key(_testKeyDownsEaten, wParam, *taken);
        return S_OK;
    }
    const int switch_slot = _held_switch_key();
    if (switch_slot >= 0 && wParam == _switch_key(switch_slot).virtual_key &&
        !_claim_switch_key_press(switch_slot)) {
        *pfEaten = TRUE;  // already run for this press (a system hotkey)
        mark_key(_testKeyDownsEaten, wParam, true);
        return S_OK;
    }
    // Not before: the key event of the switch key that has just run is no typing.
    if (!is_status_key(wParam)) _end_language_notice();
    if (_defers_key_down(wParam)) {
        // Claimed now, typed in OnKeyDown: when the edit target turns it down, the program
        // gets the key as before.
        if (!_synchronize_effective_edit_target(pic, nullptr, "test_key_event")) {
            if (wParam < _passThroughKeyUps.size()) {
                _passThroughKeyUps.set(wParam);
            }
            *pfEaten = FALSE;
            return S_OK;
        }
        _deferredKeyDown = wParam;
        *pfEaten = TRUE;
        return S_OK;
    }
    *pfEaten = _ProcessKeyEvent(pic, wParam, lParam, pfEaten);
    if (wParam == VK_CAPITAL) {
        *pfEaten = TRUE;
    }
    mark_key(_testKeyDownsEaten, wParam, *pfEaten != FALSE);

    OutputDebugStringA("[ZhiyiIME] OnTestKeyDown\n");
    CXXIME_LOG(L"OnTestKeyDown: vk=%u, eaten=%d, sessionId=%u", (unsigned int)wParam, *pfEaten, _sessionId);
    return S_OK;
}

STDMETHODIMP TextService::OnTestKeyUp(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) {
    wParam = static_cast<WPARAM>(modifier_vk_with_side(wParam, lParam));
    _note_sink_alt(wParam, true);
    mark_key(_testKeyDownsEaten, wParam, false);
    if (key_marked(_testKeyUpsEaten, wParam)) {
        *pfEaten = TRUE;
        return S_OK;
    }
    if (const auto taken = _feed_key_gesture(static_cast<uint32_t>(wParam), true)) {
        *pfEaten = *taken;
        mark_key(_testKeyUpsEaten, wParam, *taken);
        return S_OK;
    }
    if (_deferredKeyDown != 0 && _deferredKeyDown == wParam) {
        // Its OnKeyDown never came: the program took the key (a shortcut), the key-up is its.
        _deferredKeyDown = 0;
        *pfEaten = FALSE;
        return S_OK;
    }
    if (wParam < _passThroughKeyUps.size() && _passThroughKeyUps.test(wParam)) {
        *pfEaten = FALSE;
        return S_OK;
    }

    *pfEaten = (wParam == VK_CAPITAL) ? TRUE : FALSE;
    CXXIME_LOG(L"OnTestKeyUp: vk=%u, sessionId=%u", (unsigned int)wParam, _sessionId);
    if (wParam != VK_CAPITAL && _ProcessKeyUp(wParam, lParam)) {
        *pfEaten = TRUE;
    }
    mark_key(_testKeyUpsEaten, wParam, *pfEaten != FALSE);
    return S_OK;
}

STDMETHODIMP TextService::OnKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) {
    wParam = static_cast<WPARAM>(modifier_vk_with_side(wParam, lParam));
    _note_sink_alt(wParam, false);
    if (_deferredKeyDown != 0 && _deferredKeyDown == wParam) {
        _deferredKeyDown = 0;
        *pfEaten = _ProcessKeyEvent(pic, wParam, lParam, pfEaten);
        return S_OK;
    }
    mark_key(_testKeyUpsEaten, wParam, false);
    if (key_marked(_testKeyDownsEaten, wParam)) {
        mark_key(_testKeyDownsEaten, wParam, false);
        *pfEaten = TRUE;
        return S_OK;
    }
    // Some apps call OnKeyDown without OnTestKeyDown (e.g. QQ2012)
    if (_indicator_menu_takes_key(wParam)) {
        *pfEaten = TRUE;
        return S_OK;
    }
    if (_handle_correction_key(wParam, lParam)) {
        *pfEaten = TRUE;
        return S_OK;
    }
    if (_handle_voice_text_key(pic, wParam, lParam)) {
        *pfEaten = TRUE;
        return S_OK;
    }
    if (const auto taken = _feed_key_gesture(static_cast<uint32_t>(wParam), false)) {
        *pfEaten = *taken;
        return S_OK;
    }
    const int switch_slot = _held_switch_key();
    if (switch_slot >= 0 && wParam == _switch_key(switch_slot).virtual_key &&
        !_claim_switch_key_press(switch_slot)) {
        *pfEaten = TRUE;  // already run for this press (a system hotkey)
        return S_OK;
    }
    if (!is_status_key(wParam)) _end_language_notice();
    *pfEaten = _ProcessKeyEvent(pic, wParam, lParam, pfEaten);
        if (wParam == VK_CAPITAL) {
        *pfEaten = TRUE;
    }
    return S_OK;
}

STDMETHODIMP TextService::OnKeyUp(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) {
    wParam = static_cast<WPARAM>(modifier_vk_with_side(wParam, lParam));
    _note_sink_alt(wParam, true);
    mark_key(_testKeyDownsEaten, wParam, false);
    if (key_marked(_testKeyUpsEaten, wParam)) {
        mark_key(_testKeyUpsEaten, wParam, false);
        *pfEaten = TRUE;
        return S_OK;
    }
    if (const auto taken = _feed_key_gesture(static_cast<uint32_t>(wParam), true)) {
        *pfEaten = *taken;
        return S_OK;
    }
    if (_deferredKeyDown != 0 && _deferredKeyDown == wParam) {
        _deferredKeyDown = 0;  // as in OnTestKeyUp
        *pfEaten = FALSE;
        return S_OK;
    }
    if (wParam < _passThroughKeyUps.size() && _passThroughKeyUps.test(wParam)) {
        _passThroughKeyUps.reset(wParam);
        *pfEaten = FALSE;
        return S_OK;
    }
    if (wParam == VK_CAPITAL) {
        *pfEaten = TRUE;
        return S_OK;
    }
    // Some apps call OnKeyUp without OnTestKeyUp
    *pfEaten = _ProcessKeyUp(wParam, lParam) ? TRUE : FALSE;
    return S_OK;
}

bool TextService::_ProcessKeyEvent(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten) {
    *pfEaten = FALSE;
    const AutoPairMark pair_typed = std::exchange(_autoPair, {});  // only the next key may use it
    _hostTraceSession.begin_input(static_cast<uint32_t>(wParam), lParam);
    if (wParam < _passThroughKeyUps.size()) {
        _passThroughKeyUps.reset(wParam);
    }

    bool status_key = is_status_key(wParam);
    uint32_t modifiers = _get_modifiers();
    const char* block_reason = _input_context_block_reason(pic);
    const bool mixed = _mixed_typing();
    const bool starts_new_composition =
        !_composing && !status_key && _chinese_mode && can_start_text_input(wParam, modifiers, mixed);
    const bool should_validate_edit_target =
        !_inputFocused || !_effectiveEditTarget.valid() || starts_new_composition ||
        !_context_matches_effective_edit_target(pic);
    bool input_allowed = block_reason == nullptr;
    _trace_input_decision(block_reason);
    if (!input_allowed && (!status_key || blocks_status_keys(block_reason))) {
        cxxime_tsf::trace_context(
            trace_input_id(), trace_composition_id(), pic, _threadMgr,
            "blocked_input_context");
        cxxime_tsf::trace_key_route(
            trace_input_id(), trace_composition_id(), static_cast<uint32_t>(wParam), 0, 0,
            "blocked", block_reason ? block_reason : "input_context");
        _clear_effective_edit_target(
            "key_context_rejected",
            indicates_unavailable_input_target(block_reason));
        if (wParam < _passThroughKeyUps.size()) {
            _passThroughKeyUps.set(wParam);
        }
        return false;
    }

    if (input_allowed && should_validate_edit_target) {
        input_allowed = _synchronize_effective_edit_target(
            pic, nullptr, "key_event");
        if (!input_allowed && !status_key) {
            if (wParam < _passThroughKeyUps.size()) {
                _passThroughKeyUps.set(wParam);
            }
            return false;
        }
    }

    _ask_box_for_log(pic);
    const bool input_was_focused = _inputFocused;
    _inputFocused = input_allowed;
    if (_inputFocused) {
        _update_state_poll_timer();
        if (!input_was_focused) {
            _refresh_ui_presentation("show:key_edit_target");
        }
    } else {
        _update_state_poll_timer();
        _refresh_ui_presentation("hide:key_context_status_only");
        _hide_candidate_window("hide:key_context_status_only");
        _end_reading_ui_element("hide:key_context_status_only_reading");
        _AbortComposition();
    }
    if (wParam == VK_CAPITAL) {
        // Windows reports VK_CAPITAL after the lock bit has toggled. CxxIME's
        // engine expects the final CapsLock state, so do not infer it from the
        // cached IME state, which may lag when focus moved through non-input UI.
        bool target_caps_lock = _is_caps_lock_on();
        if (target_caps_lock)
            modifiers |= 0x08;
        else
            modifiers &= ~0x08;
    }
    bool physical_caps_lock = (modifiers & 0x08) != 0;
    if (wParam != VK_CAPITAL && physical_caps_lock != _caps_lock)
        _sync_caps_lock_state(physical_caps_lock, "key_event");

    // Record key event start time
    _key_event_start = std::chrono::steady_clock::now();

    CXXIME_LOG(L"_ProcessKeyEvent: vk=%u, mods=%u, composing=%d", (unsigned int)wParam, modifiers, _composing);
    if (!_composing && _pendingCompositionEdits == 0) {
        _typedKeys.clear();  // the last word ended without an answer saying so
    }
    // Letters the server has not answered: the last one goes, without asking it.
    if (wParam == VK_BACK && (modifiers & (0x02 | 0x04)) == 0 && _typedKeys.take_back_held()) {
        _show_held_letters(pic);
        *pfEaten = TRUE;
        return true;
    }
    if (starts_new_composition) {
        _report_input_target();  // the window title may have changed (another document)
    }
    // Whatever is switched on, the box is asked at the start of every word whether it is private: the server
    // must know (it keeps nothing of such a box). Its text is read only for the models (context_budget.h).
    const bool may_start_word = !status_key && can_start_text_input(wParam, modifiers, mixed);
    TextBeforeCaret context_read = TextBeforeCaret::kUnavailable;  // what that read found, and its text
    std::wstring context_text;
    auto send_text_before_caret = [&]() {
        if (_composing || !may_start_word) return;
        bool english_words = false;
        {
            std::lock_guard<std::mutex> lock(_lastImeStatusMutex);
            english_words = _lastImeStatus.english_words();
        }
        // Only where the model recommends: pinyin, or English word completion.
        // Not while recording: the keys do not reach the input box then.
        const bool recommends = _chinese_mode || english_words;
        if (_voicePolling || !_ensure_ipc_session()) return;
        if (recommends) {
            context_read = _send_text_before_caret(pic, nullptr, &context_text);
        } else {
            _report_private_box(pic);
        }
    };
    send_text_before_caret();

    // Issue #63: Backspace right after a pair was typed deletes both halves (the server is not asked).
    if (wParam == VK_BACK && pair_typed.close != 0 && !_composing && !_voicePolling &&
        (modifiers & (0x02 | 0x04)) == 0 && pair_typed.context == _effectiveEditTarget.context_identity &&
        _delete_auto_pair(pic, pair_typed.open, pair_typed.close)) {
        *pfEaten = TRUE;
        return true;
    }
    // Issue #63: the characters around the caret, for the server to pair a symbol; only symbol keys,
    // only with the switch on. Not read (no pairing) in IMM documents and password boxes.
    cxxime::CaretText caret =
        _config.punctuation_auto_pair && !status_key && !_voicePolling && types_symbol(wParam, modifiers)
            ? read_caret_neighbors(pic, _clientId, _composing ? _composition : nullptr)
            : cxxime::CaretText{};
    // engine.auto_space (word_gap.h): the letter that starts a composition in Chinese input (only letters start
    // one an English word can be in) tells the server the character before the caret, for a space before an
    // English word (or after one). From the text just read for the model when it was (no second read), else
    // read alone; nothing from a password box or an IMM document (no space then). A line of 混输, which has a
    // setting of its own, starts with digits and the symbol keys of 注音 too.
    const bool starts_word = mixed || (wParam >= 'A' && wParam <= 'Z');
    const bool spaced = mixed ? _config.input_methods.mixed_settings.space : _config.mixed_spaced();
    if (!caret.readable && starts_new_composition && starts_word && !_voicePolling && spaced) {
        caret = caret_before_for_spacing(pic, _clientId, context_read, context_text);
    }

    const cxxime_tsf::TypedKey typed_key = {static_cast<uint32_t>(wParam), modifiers, caret};
    std::optional<cxxime_tsf::TypedKey> recorded_key = typed_key;  // what it is typed again as
    cxxime::IPCResponse response = {};
    uint32_t engine_calls = 0;
    bool session_has_word = false;  // the word's keys before this one reached the session it was sent to
    auto send_key = [&]() {
        const bool word_open = !_typedKeys.empty();
        cxxime::IPCResponse replayed = {};
        const bool page_known = !_typedKeys.was_moved_by_mouse();
        session_has_word = _ensure_typed_session(&replayed);
        if (!session_has_word) return false;
        if (word_open && _typedKeys.empty()) send_text_before_caret();  // a held letter ended the word
        if (replayed.composing && !status_key) {
            const cxxime_tsf::NextKeyPlan plan = _plan_next_key(
                typed_key,
                page_known ? _candidatePresentation.page() : cxxime::CandidatePresentationPage{},
                replayed);
            switch (plan.action) {
            case cxxime_tsf::NextKey::kSend:
                break;
            case cxxime_tsf::NextKey::kPick: {
                ++engine_calls;
                const cxxime::CandidateSelectionCallResult picked =
                    _client.select_candidate_with_revision(_sessionId, static_cast<int>(plan.index),
                                                           replayed.candidate_revision);
                response = picked.response;
                recorded_key = picked.status == cxxime::IPCStatus::OK
                                   ? cxxime_tsf::pick_key(plan.index)
                                   : std::nullopt;
                return picked.transport_success &&
                       picked.status != cxxime::IPCStatus::ERR_INVALID_SESSION;
            }
            case cxxime_tsf::NextKey::kShowPage:
                response = replayed;
                recorded_key.reset();
                return true;
            case cxxime_tsf::NextKey::kLeaveText:
                session_has_word = false;
                return false;
            }
        }
        ++engine_calls;
        response = {};
        // Shortcuts act on key down. A tapped modifier acts on release below.
        const cxxime::KeyEvent event{typed_key.code, modifiers};
        const bool changes_input = _switch_key(0).matches(event) || _switch_key(1).matches(event) ||
                                   _switch_key(2).matches(event) || _switch_key(3).matches(event);
        const uint64_t language_flags = changes_input ? _app_language_flags() : 0;
        return _client.process_key(_sessionId, typed_key.code, modifiers, response, false,
                                   _candidate_ui_context(), caret, _typedMayBeLogged, language_flags) &&
               response.status != cxxime::IPCStatus::ERR_INVALID_SESSION;
    };
    // One new session for a key at most, and everything it needs within one reply timeout: the
    // program waits with it.
    std::optional<cxxime::IpcClient::DeadlineScope> deadline;
    const auto limit_waiting = [&]() {
        deadline.emplace(_client,
                         std::chrono::milliseconds(_config.advanced.server_reply_timeout_ms));
    };
    const auto ipc_start = std::chrono::steady_clock::now();
    const bool word_lost_before = !_typedKeys.empty() && !_session_has_typed_keys();
    if (word_lost_before) limit_waiting();
    bool ok = send_key();
    if (!ok && !word_lost_before) {
        // The connection is kept when there is one (a restarted server, reached with this key):
        // connecting again could find the server between two pipe instances.
        limit_waiting();
        _ipcHealthy = false;
        session_has_word = false;
        if (_recreate_ipc_session_preserving_status()) {
            CXXIME_LOG(L"Reconnected, new sessionId=%u", _sessionId);
            send_text_before_caret();  // the new session has not heard of the input box
            ok = send_key();
        }
    }
    deadline.reset();
    const auto ipc_end = std::chrono::steady_clock::now();
    _last_ipc_us = std::chrono::duration_cast<std::chrono::microseconds>(ipc_end - ipc_start).count();
    _ipcHealthy = ok;
    cxxime_tsf::trace_key_route(
        trace_input_id(), trace_composition_id(), static_cast<uint32_t>(wParam), modifiers,
        engine_calls, ok ? "processed" : "ipc_failed");

    // Build trace (populated at all exit paths)
    TsfTrace trace;
    trace.private_box = !_typedMayBeLogged;
    trace.vk = (uint32_t)wParam;
    trace.modifiers = modifiers;
    trace.ipc_us = _last_ipc_us;

    if (!ok) {
        CXXIME_LOG(L"_ProcessKeyEvent: IPC FAILED for vk=%u, sessionId=%u", (unsigned int)wParam, _sessionId);
        trace.result = TsfResult::IPC_FAILED;
        auto total_end = std::chrono::steady_clock::now();
        trace.total_us = std::chrono::duration_cast<std::chrono::microseconds>(total_end - _key_event_start).count();
        {
            cxxime::DiagnosticsConfig diag = cxxime::diagnostics_config();
            trace.slow = (trace.ipc_us >= diag.slow_ipc_us) ||
                         (trace.total_us >= diag.slow_total_us);
        }
        _enqueue_trace(trace);
        if (wParam < _passThroughKeyUps.size()) {
            _passThroughKeyUps.set(wParam);  // the key-up would only wait again
        }
        *pfEaten = _handle_unanswered_key(pic, typed_key, status_key, session_has_word);
        return *pfEaten != FALSE;
    }

    CXXIME_LOG(L"_ProcessKeyEvent: ok, vk=%u, ascii=%u, commit_len=%u, "
               L"preedit_len=%u, composing=%u",
               (unsigned int)wParam, response.ascii_mode,
               static_cast<unsigned int>(strnlen_s(response.commit_text,
                                                   sizeof(response.commit_text))),
               static_cast<unsigned int>(strnlen_s(response.preedit, sizeof(response.preedit))),
               response.composing);

    if (!status_key && recorded_key) {
        _typedKeys.add(*recorded_key, cxxime_tsf::composition_answer(response));
    }
    const bool response_applied = _apply_engine_response(pic, response, pfEaten, &trace);
    if (!response_applied && !*pfEaten && wParam < _passThroughKeyUps.size()) {
        _passThroughKeyUps.set(wParam);
    }

    // Finalize and enqueue trace (async, non-blocking)
    auto total_end = std::chrono::steady_clock::now();
    trace.total_us = std::chrono::duration_cast<std::chrono::microseconds>(total_end - _key_event_start).count();
    {
        cxxime::DiagnosticsConfig diag = cxxime::diagnostics_config();
        trace.slow = (trace.ipc_us >= diag.slow_ipc_us) ||
                     (trace.window_us >= diag.slow_window_us) ||
                     (trace.total_us >= diag.slow_total_us);
    }
    _enqueue_trace(trace);

    cxxime_tsf::trace_key_result(
        trace_input_id(), trace_composition_id(), static_cast<uint32_t>(wParam), *pfEaten != FALSE,
        strnlen_s(response.preedit, sizeof(response.preedit)), response.preedit_cursor,
        response.candidate_count,
        strnlen_s(response.commit_text, sizeof(response.commit_text)), trace.result_string());

    if (trace.result == TsfResult::COMMITTED || trace.result == TsfResult::CLEARED) {
        _reset_trace_composition(trace.result == TsfResult::COMMITTED ? "commit" : "clear");
    }

    return *pfEaten != FALSE;
}

// A letter that starts a new composition is only claimed in OnTestKeyDown and typed in OnKeyDown,
// as TSF intends: a program that takes the key in between gets it with no composition started.
// wxWidgets programs run their shortcuts from a keyboard hook between the two and skip them once
// a composition has started (WM_IME_STARTCOMPOSITION), so typing in OnTestKeyDown ate the
// shortcuts of Aegisub's audio display (#37), and Shift+letter ones (Shift+X starts temporary
// English, #39). Only keys the engine always takes: Shift or no modifier, no Ctrl / Alt and no
// Caps Lock, where it may type a letter as it is. A digit starts a line of 混输 the same way; not with the next
// words shown, where it picks one.
bool TextService::_defers_key_down(WPARAM key) {
    if (_composing || !_chinese_mode || _voicePolling) return false;
    const uint32_t modifiers = _get_modifiers();
    if ((modifiers & (0x02 | 0x04 | 0x08)) != 0) return false;
    if (key >= 'A' && key <= 'Z') return true;
    const bool digit = (key >= '0' && key <= '9') || (key >= VK_NUMPAD0 && key <= VK_NUMPAD9);
    return digit && (modifiers & 0x01) == 0 && !_predicting && _mixed_typing();
}

bool TextService::_ProcessKeyUp(WPARAM wParam, LPARAM lParam) {
    if (wParam == VK_CAPITAL) {
        return false;
    }

    _hostTraceSession.begin_input(static_cast<uint32_t>(wParam), lParam);

    uint32_t modifiers = _get_modifiers();
    CXXIME_LOG(L"_ProcessKeyUp: vk=%u, mods=%u, sessionId=%u", (unsigned int)wParam, modifiers,
               _sessionId);

    cxxime::IPCResponse response = {};
    uint32_t engine_calls = 0;
    auto process_key_up = [&]() {
        ++engine_calls;
        response = {};
        const uint64_t language_flags = is_status_key(wParam) ? _app_language_flags() : 0;
        return _client.process_key(_sessionId, static_cast<uint32_t>(wParam), modifiers, response,
                                   true, _candidate_ui_context(), {}, _typedMayBeLogged, language_flags) &&
               response.status != cxxime::IPCStatus::ERR_INVALID_SESSION;
    };
    // A key-up types nothing: with a word open it never waits for a new session, the next key does.
    const bool word_open = !_typedKeys.empty();
    if (word_open && !_session_has_typed_keys()) {
        return false;
    }
    bool ok = _ensure_ipc_session() && process_key_up();
    if (!ok) {
        _ipcHealthy = false;
        if (!word_open && _recreate_ipc_session_preserving_status()) {
            CXXIME_LOG(L"_ProcessKeyUp: Reconnected, new sessionId=%u", _sessionId);
            ok = process_key_up();
        }
    }
    _ipcHealthy = ok;
    cxxime_tsf::trace_key_route(
        trace_input_id(), trace_composition_id(), static_cast<uint32_t>(wParam), modifiers,
        engine_calls, ok ? "processed_key_up" : "ipc_failed_key_up");

    CXXIME_LOG(L"_ProcessKeyUp: ok=%d, ascii_mode=%u, commit_len=%u, composing=%u",
               ok, response.ascii_mode,
               static_cast<unsigned int>(strnlen_s(response.commit_text,
                                         sizeof(response.commit_text))),
               response.composing);

    BOOL eaten = FALSE;
    if (ok) {
        const int tapped = _select_key_position(static_cast<uint32_t>(wParam));
        if (tapped > 0 && word_open && _candidatePresentation.has_candidates()) {
            _typedKeys.add_tapped_pick(static_cast<uint32_t>(tapped), cxxime_tsf::composition_answer(response));
        }
        ITfContext* context = _current_edit_context_for_composition();
        _apply_engine_response(context, response, &eaten);
        if (context) {
            context->Release();
        }
    }

    const bool handled = ok && response.status == cxxime::IPCStatus::OK &&
                         (response.key_handled || eaten != FALSE);
    cxxime_tsf::trace_key_result(
        trace_input_id(), trace_composition_id(), static_cast<uint32_t>(wParam), handled,
        strnlen_s(response.preedit, sizeof(response.preedit)), response.preedit_cursor,
        response.candidate_count,
        strnlen_s(response.commit_text, sizeof(response.commit_text)),
        ok ? "key_up" : "key_up_failed");
    return handled;
}

// A configured switch key: handled like any key down (the engine matches the shortcut); not
// eaten when the engine does not use it (e.g. the style key in Wubi mode).
STDMETHODIMP TextService::OnPreservedKey(ITfContext* pic, REFGUID rguid, BOOL* pfEaten) {
    if (!pfEaten) {
        return E_INVALIDARG;
    }
    *pfEaten = FALSE;
    _hide_indicator_menu();
    const GUID* keys[] = {&c_guidPreservedKeyAsciiToggle, &c_guidPreservedKeyStyle,
                          &c_guidPreservedKeyPunct, &c_guidPreservedKeyShape,
                          &c_guidPreservedKeyVoice, &c_guidPreservedKeyCorrect,
                          &c_guidPreservedKeyMixed};
    static_assert(std::size(keys) == kSwitchKeySlots);
    for (size_t i = 0; i < std::size(keys); ++i) {
        if (IsEqualGUID(rguid, *keys[i]) && _preservedSwitchKeys[i].enabled()) {
            const int slot = static_cast<int>(i);
            if (!_keyboardOpen) {
                if (slot == kCorrectionKeySlot || slot == kMixedKeySlot) break;
                // Closed by a program or a hotkey: a switch key opens the keyboard, nothing more.
                if (_claim_switch_key_press(slot)) _open_keyboard_by_user("switch_key_closed");
                *pfEaten = TRUE;
                break;
            }
            const auto key = _preservedSwitchKeys[i];
            if (const auto taken = _feed_key_gesture(key.virtual_key, false, key.modifiers)) {
                *pfEaten = *taken;
                break;
            }
            if (slot == kMixedKeySlot) break;  // unavailable: no retry or ordinary key press
            if (!_claim_switch_key_press(slot)) {
                *pfEaten = TRUE;  // already run for this press (a system hotkey)
                break;
            }
            if (_apply_switch_key(slot)) {
                OutputDebugStringA("[ZhiyiIME] switch: preserved key applied\n");
                *pfEaten = TRUE;
                break;
            }
            OutputDebugStringA("[ZhiyiIME] switch: preserved key not applied\n");
            _switchKeyTicks[slot] = 0;
            // A binding that kept priority over mixed typing must reach the engine
            // as the original chord, even before GetKeyboardState reports Ctrl/Alt.
            const auto previous = _modifierOverride;
            _modifierOverride = key.modifiers | (_get_modifiers() & cxxime::kKeyModifierCapsLock);
            BOOL eaten = FALSE;
            *pfEaten = _ProcessKeyEvent(pic, key.virtual_key, 0, &eaten) ? TRUE : FALSE;
            _modifierOverride = previous;
            break;
        }
    }
    return S_OK;
}

namespace {

thread_local TextService* t_translation_key_owner = nullptr;

// The focus is in this thread: keys typed now are for this text service.
bool focus_in_this_thread() {
    GUITHREADINFO info = {sizeof(info)};
    HWND window = GetGUIThreadInfo(0, &info) && info.hwndFocus ? info.hwndFocus
                                                               : GetForegroundWindow();
    return window && GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId();
}

bool key_held(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

}  // namespace

bool TextService::_wants_translation_keys() const {
    return (_composing || _predicting) && _configWindow &&
           (!_config.chinese_gloss_target.empty() || !_config.english_gloss_target.empty());
}

void TextService::_install_translation_key_hook() {
    if (_translationKeyHook || !_wants_translation_keys() ||
        (t_translation_key_owner && t_translation_key_owner != this)) {
        return;
    }
    // Only while typing: every key of every program passes through the hook's thread.
    _translationKeyHook = SetWindowsHookExW(WH_KEYBOARD_LL, _translation_key_hook_proc, g_hInst, 0);
    if (_translationKeyHook) t_translation_key_owner = this;
}

void TextService::_remove_translation_key_hook() {
    if (_translationKeyHook) UnhookWindowsHookEx(_translationKeyHook);
    _translationKeyHook = nullptr;
    _translationKeyDown = 0;
    if (t_translation_key_owner == this) t_translation_key_owner = nullptr;
}

LRESULT CALLBACK TextService::_translation_key_hook_proc(int code, WPARAM wp, LPARAM lp) {
    TextService* service = t_translation_key_owner;
    if (code == HC_ACTION && service &&
        service->_take_translation_key(static_cast<UINT>(wp),
                                       *reinterpret_cast<const KBDLLHOOKSTRUCT*>(lp))) {
        return 1;  // no program gets the key
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

bool TextService::_take_translation_key(UINT message, const KBDLLHOOKSTRUCT& key) {
    const bool down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
    const bool up = message == WM_KEYUP || message == WM_SYSKEYUP;
    if (_translationKeyDown != 0 && key.vkCode == _translationKeyDown) {
        if (up) {
            _translationKeyDown = 0;
            PostMessageW(_configWindow, cxxime_tsf::WM_CXXIME_TRANSLATION_KEY, key.vkCode, 1);
        }
        return down || up;  // auto-repeat and the key-up of a taken key
    }
    if (!_wants_translation_keys()) {
        if (_translationKeyDown == 0) _remove_translation_key_hook();  // typing has ended
        return false;
    }
    if (!down || key.vkCode < '0' || key.vkCode > '9' || !key_held(VK_CONTROL) ||
        key_held(VK_MENU) || key_held(VK_SHIFT) || key_held(VK_LWIN) || key_held(VK_RWIN) ||
        !focus_in_this_thread()) {
        return false;
    }
    _translationKeyDown = key.vkCode;
    PostMessageW(_configWindow, cxxime_tsf::WM_CXXIME_TRANSLATION_KEY, key.vkCode, 0);
    return true;
}

void TextService::_process_translation_key(UINT vk, bool key_up) {
    _modifierOverride = 0x02 | (_is_caps_lock_on() ? 0x08u : 0u);  // Ctrl
    _feed_key_gesture(vk, key_up);
    if (key_up) {
        _ProcessKeyUp(vk, 0);
    } else if (ITfContext* context = _current_edit_context_for_composition()) {
        BOOL eaten = FALSE;
        _ProcessKeyEvent(context, vk, 0, &eaten);
        context->Release();
    }
    _modifierOverride.reset();
    if (!_wants_translation_keys() && _translationKeyDown == 0) _remove_translation_key_hook();
}

uint32_t TextService::_get_modifiers() const {
    if (_modifierOverride) return *_modifierOverride;
    BYTE kb[256] = {};
    uint32_t mods = 0;
    if (GetKeyboardState(kb)) {
        if (kb[VK_SHIFT] & 0x80)
            mods |= 0x01;
        if (kb[VK_CONTROL] & 0x80)
            mods |= 0x02;
        if (kb[VK_MENU] & 0x80)
            mods |= 0x04;
        if (kb[VK_CAPITAL] & 0x1)
            mods |= 0x08;
    }
    return mods;
}
