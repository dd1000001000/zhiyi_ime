// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "text_service.h"

#include <cxxime/logging.h>

#include <cstdarg>
#include <cstdio>

#include "config_coordinator.h"
#include "engine_response.h"
#include "tsf_activation.h"
#include "tsf_imm_mode.h"

namespace {

class ScopedFlag {
public:
    explicit ScopedFlag(bool& flag) : flag_(flag), previous_(flag) {
        flag_ = true;
    }

    ~ScopedFlag() {
        flag_ = previous_;
    }

private:
    bool& flag_;
    bool previous_;
};

// Switch key and mode decisions for DebugView-style tools (rare events, also in release).
void debug_switch(const char* format, ...) {
    char text[256];
    va_list args;
    va_start(args, format);
    _vsnprintf_s(text, sizeof(text), _TRUNCATE, format, args);
    va_end(args);
    char line[300];
    _snprintf_s(line, sizeof(line), _TRUNCATE, "[ZhiyiIME] switch: %s\n", text);
    OutputDebugStringA(line);
}

bool keyboard_opened(ITfCompartment* compartment) {
    VARIANT value = {};
    VariantInit(&value);
    const bool open = compartment && SUCCEEDED(compartment->GetValue(&value)) &&
                      (value.vt == VT_I4 || value.vt == VT_UI4) && value.lVal != 0;
    VariantClear(&value);
    return open;
}

constexpr UINT kConversionSettleMs = 150;
constexpr ULONGLONG kFocusRestoreMs = 400;

} // namespace

void TextService::_register_conversion_compartment_sink() {
    _unregister_conversion_compartment_sink();

    ITfCompartmentMgr* compartment_manager = nullptr;
    const HRESULT manager_hr = _threadMgr
        ? _threadMgr->QueryInterface(
              IID_ITfCompartmentMgr,
              reinterpret_cast<void**>(&compartment_manager))
        : E_POINTER;

    HRESULT compartment_hr = E_UNEXPECTED;
    if (SUCCEEDED(manager_hr) && compartment_manager) {
        compartment_hr = compartment_manager->GetCompartment(
            GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION,
            &_conversionCompartment);
        compartment_manager->Release();
    }

    HRESULT source_hr = E_UNEXPECTED;
    if (SUCCEEDED(compartment_hr) && _conversionCompartment) {
        source_hr = _conversionCompartment->QueryInterface(
            IID_ITfSource,
            reinterpret_cast<void**>(&_conversionCompartmentSource));
    }

    HRESULT advise_hr = E_UNEXPECTED;
    if (SUCCEEDED(source_hr) && _conversionCompartmentSource) {
        advise_hr = _conversionCompartmentSource->AdviseSink(
            IID_ITfCompartmentEventSink,
            static_cast<ITfCompartmentEventSink*>(this),
            &_dwConversionCompartmentCookie);
    }

    cxxime_tsf::trace_conversion_sink_lifecycle(
        "advise", manager_hr, compartment_hr, source_hr, advise_hr,
        _dwConversionCompartmentCookie);
    if (FAILED(advise_hr)) {
        CXXIME_LOG(L"Conversion compartment sink registration failed: hr=0x%08x",
                   advise_hr);
        _unregister_conversion_compartment_sink();
    }
}

void TextService::_unregister_conversion_compartment_sink() {
    const DWORD cookie = _dwConversionCompartmentCookie;
    HRESULT unadvise_hr = S_FALSE;
    if (_conversionCompartmentSource && cookie != TF_INVALID_COOKIE) {
        unadvise_hr = _conversionCompartmentSource->UnadviseSink(cookie);
    }
    if (_conversionCompartmentSource ||
        _conversionCompartment ||
        cookie != TF_INVALID_COOKIE) {
        cxxime_tsf::trace_conversion_sink_lifecycle(
            "unadvise", S_OK, S_OK, S_OK, unadvise_hr, cookie);
    }

    _dwConversionCompartmentCookie = TF_INVALID_COOKIE;
    if (_conversionCompartmentSource) {
        _conversionCompartmentSource->Release();
        _conversionCompartmentSource = nullptr;
    }
    if (_conversionCompartment) {
        _conversionCompartment->Release();
        _conversionCompartment = nullptr;
    }
}

void TextService::_register_open_close_compartment_sink() {
    _unregister_open_close_compartment_sink();
    ITfCompartmentMgr* compartment_manager = nullptr;
    if (!_threadMgr || FAILED(_threadMgr->QueryInterface(
                           IID_ITfCompartmentMgr,
                           reinterpret_cast<void**>(&compartment_manager)))) {
        return;
    }
    const HRESULT hr = compartment_manager->GetCompartment(
        GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, &_openCloseCompartment);
    compartment_manager->Release();
    if (FAILED(hr) || !_openCloseCompartment ||
        FAILED(_openCloseCompartment->QueryInterface(
            IID_ITfSource, reinterpret_cast<void**>(&_openCloseCompartmentSource))) ||
        FAILED(_openCloseCompartmentSource->AdviseSink(
            IID_ITfCompartmentEventSink, static_cast<ITfCompartmentEventSink*>(this),
            &_dwOpenCloseCompartmentCookie))) {
        cxxime_tsf::trace_activation_step("open_close_sink", "failed", hr, false);
        _unregister_open_close_compartment_sink();
    }
}

void TextService::_unregister_open_close_compartment_sink() {
    if (_openCloseCompartmentSource && _dwOpenCloseCompartmentCookie != TF_INVALID_COOKIE) {
        _openCloseCompartmentSource->UnadviseSink(_dwOpenCloseCompartmentCookie);
    }
    _dwOpenCloseCompartmentCookie = TF_INVALID_COOKIE;
    if (_openCloseCompartmentSource) {
        _openCloseCompartmentSource->Release();
        _openCloseCompartmentSource = nullptr;
    }
    if (_openCloseCompartment) {
        _openCloseCompartment->Release();
        _openCloseCompartment = nullptr;
    }
}

// The keyboard is open while this input method is active, Chinese or English (the mode is the
// conversion compartment), as Microsoft Pinyin keeps it. Programs read it as the IME open status
// (ImmGetOpenStatus); nothing set it before, so it read closed (0) where no other input method had
// opened it.
void TextService::_open_keyboard(const char* reason) {
    if (!_openCloseCompartment || _clientId == TF_CLIENTID_NULL) return;
    if (!keyboard_opened(_openCloseCompartment)) {
        VARIANT value = {};
        VariantInit(&value);
        value.vt = VT_I4;
        value.lVal = TRUE;
        ScopedFlag writing(_writingOpenCloseCompartment);
        const HRESULT hr = _openCloseCompartment->SetValue(_clientId, &value);
        debug_switch("keyboard opened (%s) hr=0x%08lx", reason, static_cast<unsigned long>(hr));
    }
    _set_keyboard_open(true, reason);
}

// With a switch key or the taskbar: English was shown while it was closed, so this is a switch of the
// language (issue #128) unless English is typed anyway.
void TextService::_open_keyboard_by_user(const char* reason) {
    cxxime::ImeStatus status;
    {
        std::lock_guard<std::mutex> lock(_lastImeStatusMutex);
        status = _lastImeStatus;
    }
    const cxxime::ImeStatus before = _shown_status(status);
    _open_keyboard(reason);
    if (_has_synced_ime_status()) _note_language_switch(before, _shown_status(status));
}

// Closed by a program (ImmSetOpenStatus) or a system hotkey that is no switch key (Ctrl+Space
// when it is not one): like Microsoft Pinyin, the input method is off until it is opened again,
// keys going to the program as typed. The Chinese / English mode stays as it is.
void TextService::_set_keyboard_open(bool open, const char* reason) {
    if (_keyboardOpen == open) return;
    _keyboardOpen = open;
    debug_switch("keyboard %s (%s)", open ? "open" : "closed", reason);
    if (_configWindow) {
        PostMessageW(_configWindow, cxxime_tsf::WM_CXXIME_KEYBOARD_STATE, 0, 0);
    } else {
        _apply_keyboard_state();
    }
}

// After the compartment notification: what was typed is committed when the keyboard closed,
// and the mode shown follows (English while closed).
void TextService::_apply_keyboard_state() {
    if (!_keyboardOpen && _composing) {
        finalize_exact_candidate_ui_from_tsf();
        if (_composing) abort_candidate_ui_from_tsf();
    }
    cxxime::ImeStatus status;
    {
        std::lock_guard<std::mutex> lock(_lastImeStatusMutex);
        if (!_has_synced_ime_status()) return;
        status = _lastImeStatus;
    }
    _inputIndicator.update_from_status(_shown_status(status));
    _publish_ui_presentation();
}

cxxime::ImeStatus TextService::_shown_status(const cxxime::ImeStatus& status) const {
    cxxime::ImeStatus shown = status;
    if (!_keyboardOpen) shown.set_chinese_mode(false);
    return shown;
}

cxxime::KeyboardShortcut TextService::_switch_key(int slot) const {
    switch (slot) {
    case 0: return _config.ascii_toggle_shortcut;
    case 1: return _config.english_style_shortcut;
    case 2: return _config.punct_toggle_shortcut;
    case 3: return _config.shape_toggle_shortcut;
    case 4: return _config.voice_enable ? _config.voice_input_shortcut : cxxime::KeyboardShortcut{};
    case kCorrectionKeySlot:
        return _config.uni.enable && _config.uni.correct.enable ? _config.correct_shortcut : cxxime::KeyboardShortcut{};
    case kMixedKeySlot: return _mixedShortcut;
    default: return {};
    }
}

bool TextService::_mixed_shortcut_ready() {
    if (!_keyboardOpen || !_mixedShortcut.enabled()) return false;
    std::lock_guard<std::mutex> lock(_lastImeStatusMutex);
    return _has_synced_ime_status() && _lastImeStatus.mixed_ready();
}

// The key state of the message being handled (GetKeyState), so a press is recognized while
// Windows handles its hotkey.
int TextService::_held_switch_key() {
    // Also the physical state: some programs (Chromium) see the hotkey before the thread's
    // key state is updated.
    auto down = [](int key) {
        return (GetKeyState(key) & 0x8000) != 0 || (GetAsyncKeyState(key) & 0x8000) != 0;
    };
    for (int slot = 0; slot < kSwitchKeySlots; ++slot) {
        const cxxime::KeyboardShortcut key = _switch_key(slot);
        if (!key.enabled() || !down(static_cast<int>(key.virtual_key))) continue;
        if (slot == kMixedKeySlot && !_mixed_shortcut_ready()) continue;
        if (down(VK_CONTROL) == ((key.modifiers & cxxime::kKeyModifierControl) != 0) &&
            down(VK_MENU) == ((key.modifiers & cxxime::kKeyModifierAlt) != 0) &&
            down(VK_SHIFT) == ((key.modifiers & cxxime::kKeyModifierShift) != 0)) {
            return slot;
        }
    }
    return -1;
}

bool TextService::_claim_switch_key_press(int slot) {
    constexpr ULONGLONG kSamePressMs = 300;
    if (slot < 0 || slot >= kSwitchKeySlots) return false;
    const ULONGLONG now = GetTickCount64();
    if (_switchKeyTicks[slot] != 0 && now - _switchKeyTicks[slot] < kSamePressMs) return false;
    _switchKeyTicks[slot] = now;
    return true;
}

// A system input method hotkey changed a compartment: when a configured switch key is held,
// that key is run (once per press) and the compartment change itself is not applied. The style
// key too: its default, Ctrl+Space, is Windows' Chinese IME open/close hotkey; and the voice key.
bool TextService::_run_held_switch_key() {
    const int slot = _held_switch_key();
    if (slot < 0) return false;
    // The key event never comes: the press goes through the gestures here (its key-up is found by
    // the gesture timer); the voice key is read there.
    const auto key = _switch_key(slot);
    if (const auto taken = _feed_key_gesture(key.virtual_key, false, key.modifiers)) return *taken;
    if (slot == kMixedKeySlot) return false;  // the server declined it
    const bool claimed = _claim_switch_key_press(slot);
    const bool applied =
        claimed && (slot == 1 ? _press_switch_key(slot) : _apply_switch_key(slot));
    if (claimed && !applied) {
        _switchKeyTicks[slot] = 0;  // not done: the key event may still do it
    }
    debug_switch("system hotkey slot=%d claimed=%d applied=%d chinese=%d", slot, claimed,
                 applied, _chinese_mode);
    return true;
}

void TextService::_settle_conversion_change() {
    const ULONGLONG changed = _conversionChangeTick;
    _conversionChangeTick = 0;
    if (!changed || !_activated) return;
    if (_focusChangeTick != 0 && _focusChangeTick + kFocusRestoreMs >= changed) {
        // Restored by the focus change (just before or after): the IME's mode stays.
        cxxime::ImeStatus status;
        bool have_status = false;
        {
            std::lock_guard<std::mutex> lock(_lastImeStatusMutex);
            have_status = _has_synced_ime_status();
            status = _lastImeStatus;
        }
        if (have_status) _sync_conversion_mode_compartment(status);
        debug_switch("conversion restored by focus: kept chinese=%d", _chinese_mode);
        return;
    }
    debug_switch("conversion set by a program: applying");
    ScopedFlag deferred(_applyingDeferredConversion);
    OnChange(GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION);
}

bool TextService::_apply_switch_key(int slot) {
    const bool language = slot == 0 || slot == kMixedKeySlot;
    if (!language && slot != 2 && slot != 3) return false;
    if (slot == kMixedKeySlot && (!_keyboardOpen || !_mixedShortcut.enabled())) return false;
    cxxime::IPCResponse response = {};
    if (!_ensure_typed_session_or_leave_text()) return false;
    const auto command = slot == kMixedKeySlot ? cxxime::LanguageCommand::kToggleMixed
                                               : cxxime::LanguageCommand::kNext;
    const bool sent = language ? _client.set_language(_sessionId, command, response, _app_language_flags())
                      : slot == 2 ? _client.toggle_punct(_sessionId, response, _app_language_flags())
                                  : _client.toggle_shape(_sessionId, response, _app_language_flags());
    if (!sent || response.status != cxxime::IPCStatus::OK) return false;
    if (language) {
        // The cached MIXED_READY can lag a model update in either direction. The server
        // checks it at the press and cancels a pending modifier tap even on rejection.
        if (slot == kMixedKeySlot && !response.key_handled) {
            _sync_ime_status(response.ime_status);
            return false;
        }
        // One language ticked (issue #62): nothing changed; not applied, so the key goes on to
        // the engine, which leaves it to the program.
        const uint32_t language_flags =
            cxxime::ime_status_flag(cxxime::ImeStatusFlag::CHINESE_MODE) |
            cxxime::ime_status_flag(cxxime::ImeStatusFlag::TRADITIONAL) |
            cxxime::ime_status_flag(cxxime::ImeStatusFlag::MIXED_TYPING);
        {
            std::lock_guard<std::mutex> lock(_lastImeStatusMutex);
            if (!response.key_handled && _has_synced_ime_status() && response.commit_text[0] == 0 &&
                (response.ime_status.flags & language_flags) ==
                    (_lastImeStatus.flags & language_flags)) {
                return false;
            }
        }
        // Like a status change from outside: an open composition is committed as typed.
        ITfContext* context = _current_edit_context_for_composition();
        BOOL eaten = FALSE;
        _apply_engine_response(context, response, &eaten);
        if (context) context->Release();
    } else {
        _sync_ime_status(response.ime_status);
    }
    cxxime_tsf::trace_activation_step("switch_key", "applied", S_OK, false);
    return true;
}

bool TextService::_press_switch_key(int slot) {
    const cxxime::KeyboardShortcut key = _switch_key(slot);
    if (!key.enabled() || !_ensure_typed_session_or_leave_text()) return false;
    const uint32_t modifiers = (key.modifiers & cxxime::kShortcutModifierMask) |
                               (_get_modifiers() & cxxime::kKeyModifierCapsLock);
    cxxime::IPCResponse response = {};
    if (!_client.process_key(_sessionId, key.virtual_key, modifiers, response, false,
                             {}, {}, false, _app_language_flags()) ||
        response.status != cxxime::IPCStatus::OK) {
        return false;
    }
    // The key-up too: the server waits for it before the key switches again, and Windows may
    // keep the real one for its hotkey.
    cxxime::IPCResponse released = {};
    _client.process_key(_sessionId, key.virtual_key, modifiers, released, true);
    ITfContext* context = _current_edit_context_for_composition();
    BOOL eaten = FALSE;
    _apply_engine_response(context, response, &eaten);
    if (context) context->Release();
    cxxime_tsf::trace_activation_step("switch_key", "style_pressed", S_OK, false);
    return true;
}

HRESULT TextService::_read_conversion_mode_compartment(
    DWORD* conversion_mode,
    VARTYPE* value_type) const {
    if (!conversion_mode || !value_type) {
        return E_INVALIDARG;
    }
    *conversion_mode = 0;
    *value_type = VT_EMPTY;
    if (!_conversionCompartment) {
        return E_POINTER;
    }

    VARIANT value = {};
    VariantInit(&value);
    const HRESULT value_hr = _conversionCompartment->GetValue(&value);
    *value_type = value.vt;
    HRESULT result = value_hr;
    if (SUCCEEDED(value_hr)) {
        if (value.vt == VT_I4 || value.vt == VT_INT) {
            *conversion_mode = static_cast<DWORD>(value.lVal);
        } else if (value.vt == VT_UI4 || value.vt == VT_UINT) {
            *conversion_mode = value.ulVal;
        } else {
            result = DISP_E_TYPEMISMATCH;
        }
    }
    VariantClear(&value);
    return result;
}

STDMETHODIMP TextService::OnChange(REFGUID rguid) {
    if (IsEqualGUID(rguid, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE)) {
        if (_writingOpenCloseCompartment || !_activated) return S_OK;
        const bool open = keyboard_opened(_openCloseCompartment);
        if (!_keyboardOpen) {
            // Closed: opened again by the program or the hotkey. A switch key held for it only
            // opens the keyboard (its key event finds the press claimed).
            if (open) {
                const int slot = _held_switch_key();
                if (slot >= 0) {
                    _claim_switch_key_press(slot);
                    _open_keyboard_by_user("opened");
                } else {
                    _set_keyboard_open(true, "opened");
                }
            }
            return S_OK;
        }
        // A configured switch key's system hotkey (e.g. Ctrl+Space) runs that key; the keyboard
        // stays open. Any other close is the program's or the user's: the keyboard closes.
        if (_run_held_switch_key()) {
            if (!open && _configWindow) {
                PostMessageW(_configWindow, cxxime_tsf::WM_CXXIME_KEYBOARD_STATE, 1, 0);
            }
            return S_OK;
        }
        if (!open) _set_keyboard_open(false, "closed");
        return S_OK;
    }
    if (!IsEqualGUID(
            rguid, GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION)) {
        return S_OK;
    }
    if (_activated && !_writingConversionCompartment && _run_held_switch_key()) {
        return S_OK;  // e.g. Shift+Space or Ctrl+. changed the conversion mode
    }

    DWORD conversion_mode = 0;
    VARTYPE value_type = VT_EMPTY;
    const HRESULT value_hr = _read_conversion_mode_compartment(
        &conversion_mode, &value_type);
    const bool before_chinese = _chinese_mode;
    const bool requested_chinese =
        (conversion_mode & TF_CONVERSIONMODE_NATIVE) != 0;
    const bool self_write = _writingConversionCompartment;
    const bool was_composing = _composing;
    ScopedFlag handling_change(_handlingConversionCompartmentChange);

    cxxime_tsf::TraceConversionSinkChange trace_event;
    trace_event.value_hr = value_hr;
    trace_event.value_type = static_cast<uint16_t>(value_type);
    trace_event.conversion_mode = conversion_mode;
    trace_event.self_write = self_write;
    trace_event.composing = was_composing;
    trace_event.before_chinese = before_chinese;
    trace_event.requested_chinese = requested_chinese;

    auto trace_change = [&](bool set_attempted,
                             bool set_succeeded,
                             bool commit_requested,
                             uint32_t commit_text_length,
                             const char* result) {
        trace_event.set_attempted = set_attempted;
        trace_event.set_succeeded = set_succeeded;
        trace_event.commit_requested = commit_requested;
        trace_event.commit_text_length = commit_text_length;
        trace_event.after_chinese = _chinese_mode;
        trace_event.result = result;
        cxxime_tsf::trace_conversion_sink_change(trace_event);
    };

    if (FAILED(value_hr)) {
        trace_change(false, false, false, 0, "read_failed");
        return S_OK;
    }
    if (self_write) {
        trace_change(false, false, false, 0, "self_write");
        return S_OK;
    }
    if (!_activated) {
        trace_change(false, false, false, 0, "inactive");
        return S_OK;
    }
    if (before_chinese == requested_chinese) {
        trace_change(false, false, false, 0, "already_aligned");
        return S_OK;
    }
    if (!_applyingDeferredConversion && _configWindow &&
        SetTimer(_configWindow, cxxime_tsf::TIMER_CXXIME_CONVERSION_SETTLE, kConversionSettleMs,
                 nullptr)) {
        _conversionChangeTick = GetTickCount64();  // judged in _settle_conversion_change
        trace_change(false, false, false, 0, "deferred");
        return S_OK;
    }

    {
        std::lock_guard<std::mutex> lock(_lastImeStatusMutex);
        if (_has_synced_ime_status()) {
            trace_event.status_details = true;
            trace_event.before_full_shape = _lastImeStatus.full_shape();
            trace_event.before_chinese_punct = _lastImeStatus.chinese_punct();
            trace_event.before_input_mode =
                static_cast<uint32_t>(_lastImeStatus.input_mode);
        }
    }

    cxxime::IPCResponse response = {};
    const bool set_succeeded =
        _ensure_typed_session_or_leave_text() &&
        _client.set_chinese_mode(_sessionId, requested_chinese, response) &&
        response.status == cxxime::IPCStatus::OK;
    trace_event.ipc_us = _client.last_ipc_us();
    if (!set_succeeded) {
        trace_change(true, false, false, 0, "set_failed");
        return S_OK;
    }

    trace_event.after_full_shape = response.ime_status.full_shape();
    trace_event.after_chinese_punct = response.ime_status.chinese_punct();
    trace_event.after_input_mode =
        static_cast<uint32_t>(response.ime_status.input_mode);

    std::wstring commit_text;
    const bool commit_requested = response.commit_text[0] != '\0' &&
        cxxime_tsf::decode_engine_commit_text(
            response, &commit_text) &&
        !commit_text.empty();
    const uint32_t commit_text_length = static_cast<uint32_t>(commit_text.length());
    ITfContext* context = _current_edit_context_for_composition();
    BOOL eaten = FALSE;
    const bool applied = _apply_engine_response(context, response, &eaten);
    if (context) {
        context->Release();
    }
    if (!applied) {
        trace_change(true, false, commit_requested, commit_text_length, "response_failed");
        return S_OK;
    }
    if ((was_composing || commit_requested) && !response.composing) {
        _reset_trace_composition("conversion_change_commit");
    }

    trace_change(true, true, commit_requested, commit_text_length,
                 _chinese_mode == requested_chinese ? "applied" : "caps_lock");
    return S_OK;
}
