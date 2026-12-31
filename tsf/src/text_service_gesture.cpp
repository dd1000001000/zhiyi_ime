// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The shortcuts read one way (docs/key-gestures.md, cxxime::KeyGestureTracker): every key down
// and up the text service gets goes through the tracker, from the key event sink, the preserved
// keys, a system hotkey and the translation key hook; a timer runs while a shortcut is held.
// Voice, correction and mixed typing act here. Other keys go on to the engine.
#include "text_service.h"

#include <cxxime/key_event.h>
#include <cxxime/mixed_shortcut.h>
#include <cxxime/model_provider.h>

#include "config_coordinator.h"

namespace {

// GestureBinding ids. The switch key combinations use their slot (c_guidPreservedKey* order).
constexpr int kGestureVoice = 4;          // the voice key combination (slot 4)
constexpr int kGestureVoiceModifier = 7;  // a tapped Shift / Ctrl / Alt bound to toggle_voice
constexpr int kGestureModifier = 8;       // a tapped Shift / Ctrl / Alt with another binding
constexpr int kGesturePageUp = 9;
constexpr int kGesturePageDown = 10;
constexpr int kGestureSymbol = 11;        // \ (twice: 、)
constexpr int kGestureTranslation = 12;   // Ctrl+0..9 in learning mode

constexpr UINT kKeyGestureTickMs = 30;

// The keys an ascii_composer.switch_key name stands for (Caps Lock and the Windows keys keep
// their own ways).
std::vector<uint32_t> modifier_keys(const std::string& name) {
    if (name == "Shift_L") return {VK_LSHIFT};
    if (name == "Shift_R") return {VK_RSHIFT};
    if (name == "Shift") return {VK_LSHIFT, VK_RSHIFT};
    if (name == "Control_L") return {VK_LCONTROL};
    if (name == "Control_R") return {VK_RCONTROL};
    if (name == "Control") return {VK_LCONTROL, VK_RCONTROL};
    if (name == "Alt_L") return {VK_LMENU};
    if (name == "Alt_R") return {VK_RMENU};
    if (name == "Alt") return {VK_LMENU, VK_RMENU};
    return {};
}

// What a tapped modifier does (ascii_composer.cc parse_style); "noop", "append" and unknown
// values do nothing.
bool modifier_switches(const std::string& style) {
    for (const char* known : {"inline_ascii", "code", "candidate", "clear", "set_ascii_mode",
                              "unset_ascii_mode", "toggle_style", "toggle_punct", "toggle_shape",
                              "toggle_voice"}) {
        if (style == known) return true;
    }
    return false;
}

uint32_t page_key_vk(char key) {
    switch (key) {
    case '-': return VK_OEM_MINUS;
    case ',': return VK_OEM_COMMA;
    case '[': return VK_OEM_4;
    case '=': return VK_OEM_PLUS;
    case '.': return VK_OEM_PERIOD;
    case ']': return VK_OEM_6;
    default: return 0;
    }
}

}  // namespace

void TextService::_configure_key_gestures() {
    static_assert(kGestureVoiceModifier >= kSwitchKeySlots);
    _mixedShortcut = cxxime::active_mixed_shortcut(_config);
    std::vector<cxxime::GestureBinding> bindings;
    const bool voice_hold = _config.voice_key_mode == "hold";
    for (int slot = 0; slot < kSwitchKeySlots; ++slot) {
        const cxxime::KeyboardShortcut key = _switch_key(slot);  // none for voice input off
        if (!key.enabled()) continue;
        cxxime::GestureBinding b;
        b.id = slot;
        b.combination = key;
        b.hold = slot == kGestureVoice && voice_hold;
        bindings.push_back(b);
    }
    for (const auto& [name, style] : _config.ascii_switch_key) {
        if (!modifier_switches(style)) continue;
        const bool voice = style == "toggle_voice";
        if (voice && !_config.voice_enable) continue;  // does nothing then (issue #29)
        for (uint32_t vk : modifier_keys(name)) {
            cxxime::GestureBinding b;
            b.id = voice ? kGestureVoiceModifier : kGestureModifier;
            b.kind = cxxime::GestureKeyKind::kModifier;
            b.key = vk;
            b.hold = voice && voice_hold;
            bindings.push_back(b);
        }
    }
    for (const auto& [id, key] : {std::pair{kGesturePageUp, _config.page_up_key},
                                  std::pair{kGesturePageDown, _config.page_down_key}}) {
        if (!page_key_vk(key)) continue;
        cxxime::GestureBinding b;
        b.id = id;
        b.kind = cxxime::GestureKeyKind::kKey;
        b.key = page_key_vk(key);
        b.while_composing = true;  // otherwise the key types itself
        bindings.push_back(b);
    }
    {
        cxxime::GestureBinding b;  // the second \ while the first one is shown
        b.id = kGestureSymbol;
        b.kind = cxxime::GestureKeyKind::kKey;
        b.key = VK_OEM_5;
        b.while_composing = true;
        bindings.push_back(b);
    }
    if (!_config.chinese_gloss_target.empty() || !_config.english_gloss_target.empty()) {
        cxxime::GestureBinding b;
        b.id = kGestureTranslation;
        b.kind = cxxime::GestureKeyKind::kCtrlDigit;
        b.while_composing = true;
        bindings.push_back(b);
    }
    _keyGestures.configure(std::move(bindings), static_cast<uint32_t>(_config.shortcut_hold_ms));
    _voiceHoldArmed = false;
    _update_key_gesture_timer();
}

std::optional<bool> TextService::_feed_key_gesture(uint32_t vk, bool up, std::optional<uint32_t> binding_mods) {
    const int owner_before = _keyGestures.owner(vk);
    const uint32_t modifiers = binding_mods ? *binding_mods : _get_modifiers();
    const auto gestures = _keyGestures.key(vk, up, modifiers, _composing && !_voiceLiveShown, GetTickCount64());
    const int owner = up ? owner_before : _keyGestures.owner(vk);
    _handle_key_gestures(gestures);
    _update_key_gesture_timer();
    // #150: a normal language chord in mixed typing cancels the server's pending
    // modifier tap. Don't replay it as text or a second command on key-up.
    if (owner == 0 && _mixed_typing()) {
        if (owner_before < 0) _apply_switch_key(0);
        return true;
    }
    if (owner == kMixedKeySlot) {
        // Only the initial down toggles, even when the sink and a preserved key see one press.
        if (owner_before < 0) {
            _mixedShortcutTaken = _apply_switch_key(kMixedKeySlot);
            if (vk < _passThroughKeyUps.size()) _passThroughKeyUps.set(vk, !_mixedShortcutTaken);
        }
        return _mixedShortcutTaken;
    }
    if (owner == kGestureVoice || owner == kCorrectionKeySlot) return true;
    return std::nullopt;
}

void TextService::_end_key_gestures() {
    _handle_key_gestures(_keyGestures.focus_lost());
    _update_key_gesture_timer();
}

void TextService::_tick_key_gestures() {
    // The voice key is held through it: its release is seen after (_poll_voice ends a long gap).
    if (_activated && _voiceLiveShown && _focusGapTarget.valid()) return;
    if (!_activated || !_inputFocused) {
        _end_key_gestures();
        return;
    }
    const UINT translation_key = _translationKeyDown;  // taken by the hook: no key state
    _handle_key_gestures(_keyGestures.tick(GetTickCount64(), [translation_key](uint32_t vk) {
        return (translation_key != 0 && vk == translation_key) ||
               (GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) != 0;
    }));
    _update_key_gesture_timer();
}

void TextService::_update_key_gesture_timer() {
    if (!_configWindow) return;
    if (_keyGestures.active() && !_keyGestureTimer) {
        _keyGestureTimer = SetTimer(_configWindow, cxxime_tsf::TIMER_CXXIME_KEY_GESTURE,
                                    kKeyGestureTickMs, nullptr) != 0;
    } else if (!_keyGestures.active() && _keyGestureTimer) {
        KillTimer(_configWindow, cxxime_tsf::TIMER_CXXIME_KEY_GESTURE);
        _keyGestureTimer = false;
    }
}

// The voice key (voice.key_mode). Pressed to start and again to stop: a press of the combination
// or a tap of the Shift / Ctrl / Alt starts or stops recording, as before. Held while speaking:
// the combination starts at its press and a Shift / Ctrl / Alt once held for shortcuts.hold_ms;
// the release (or another shortcut) ends it and the speech is recognized. A press of the
// combination shorter than that, or a held Shift / Ctrl / Alt that became a combination (Ctrl+C),
// drops the recording without a word.
void TextService::_handle_key_gestures(const std::vector<cxxime::Gesture>& gestures) {
    using cxxime::GestureEnd;
    using cxxime::GestureType;
    const bool hold = _config.voice_key_mode == "hold";
    for (const cxxime::Gesture& g : gestures) {
        if (g.id == kCorrectionKeySlot && g.type == GestureType::kPress) _start_correction();
        if (g.id != kGestureVoice && g.id != kGestureVoiceModifier) {
            continue;  // the other shortcuts: their keys go on to the engine as before
        }
        const bool combination = g.id == kGestureVoice;
        // Issue #98: with candidates to pick the key is no voice key, neither tapped nor held (the engine picks).
        const bool starts = g.type == GestureType::kTap || g.type == GestureType::kHoldStart;
        if (!combination && starts && !_voicePolling && _composing && _chinese_mode && !_mixed_typing() &&
            _candidatePresentation.has_candidates() && _select_key_position(g.key) > 0) {
            continue;
        }
        if (!hold) {
            if ((combination && g.type == GestureType::kPress) ||
                (!combination && g.type == GestureType::kTap)) {
                _send_voice_key(cxxime::kVoiceKeyPress);
            }
            continue;
        }
        if ((combination && g.type == GestureType::kPress) ||
            (!combination && g.type == GestureType::kHoldStart)) {
            // Started now (a press while recording stops it instead).
            _voiceHoldArmed = _send_voice_key(cxxime::kVoiceKeyPress) == cxxime::kVoiceListening;
        } else if (g.type == GestureType::kHoldEnd) {
            if (_voiceHoldArmed && g.end != GestureEnd::kFocusLost) {
                _send_voice_key(cxxime::kVoiceKeyRelease);
            }
            _voiceHoldArmed = false;
        } else if (g.type == GestureType::kTap || g.type == GestureType::kCancel) {
            if (_voiceHoldArmed) _send_voice_key(cxxime::kVoiceKeyCancel);
            _voiceHoldArmed = false;
        }
    }
}

int TextService::_select_key_position(uint32_t vk) const {
    const std::string& keys = _config.select_second_third;
    if (keys == "shift") return vk == VK_LSHIFT ? 1 : vk == VK_RSHIFT ? 2 : 0;
    if (keys == "ctrl") return vk == VK_LCONTROL ? 1 : vk == VK_RCONTROL ? 2 : 0;
    return 0;
}

uint32_t TextService::_send_voice_key(uint32_t code) {
    if (!_ensure_typed_session_or_leave_text()) return cxxime::kVoiceIdle;
    // A press that may start a recording: a voice plugin must not hear a private box and nothing said in one
    // is counted. The server decides by the box reported last, so report the one in focus now. Not while
    // recording (the press stops it) or composing (the composition's first key reported this box, and the
    // text before the caret would hold the composition).
    if (code == cxxime::kVoiceKeyPress && !_voicePolling && !_composing) {
        _report_box_for_voice();
    }
    cxxime::IPCResponse response = {};
    if (!_client.process_key(_sessionId, code, _get_modifiers() & cxxime::kKeyModifierCapsLock,
                             response) ||
        response.status != cxxime::IPCStatus::OK) {
        return cxxime::kVoiceIdle;
    }
    ITfContext* context = _current_edit_context_for_composition();
    BOOL eaten = FALSE;
    _apply_engine_response(context, response, &eaten);  // a composition is committed as typed
    if (context) context->Release();
    return response.voice_state;
}

bool TextService::_alt_tap_switches(uint32_t vk) const {
    for (const char* name : {vk == VK_LMENU ? "Alt_L" : "Alt_R", "Alt"}) {
        const auto found = _config.ascii_switch_key.find(name);
        if (found == _config.ascii_switch_key.end() || !modifier_switches(found->second)) continue;
        if (found->second == "toggle_voice" && !_config.voice_enable) continue;  // issue #29
        return true;
    }
    return false;
}

void TextService::_update_key_hook() {
    // Set up while activating (before _activated); the keys are read only once activated.
    const bool wanted = _alt_tap_switches(VK_LMENU) || _alt_tap_switches(VK_RMENU);
    if (wanted == _keyHook) return;
    _altTap.reset();
    if (!wanted) {
        cxxime::remove_thread_key_hook();
        _keyHook = false;
        return;
    }
    _keyHook = cxxime::install_thread_key_hook(
        [this](const cxxime::HookedKey& key) { return _take_hooked_key(key); });
}

// On the program's thread as it takes the key from its queue: what changes the text is posted
// to the config window, which gets it before the next key.
bool TextService::_take_hooked_key(const cxxime::HookedKey& key) {
    const uint32_t tapped = _altTap.key(key);
    if (!key.system || !_activated || !_configWindow) return false;
    if (cxxime::is_alt_key(key.vk)) {
        if (!key.repeat) {
            PostMessageW(_configWindow, cxxime_tsf::WM_CXXIME_ALT_KEY, key.vk,
                         key.up ? kAltKeyUp : kAltKeyDown);
        }
        // A whole tap the key event sink handled already (down and up): not twice.
        const bool sink_tapped = tapped && _sinkAltDown == tapped && _sinkAltUp == tapped;
        if (key.up) _sinkAltDown = _sinkAltUp = 0;  // the press is over
        if (!tapped || !_keyboardOpen || !_alt_tap_switches(tapped)) return false;
        if (!sink_tapped) {
            PostMessageW(_configWindow, cxxime_tsf::WM_CXXIME_ALT_KEY, tapped, kAltKeyTap);
        }
        return true;  // the program never sees this key-up: no menu bar
    }
    // A key typed with Alt held: a combination with it (a started long press is cancelled). The
    // switch key combinations come as preserved keys.
    if (!key.up && !key.repeat && _held_switch_key() < 0) {
        PostMessageW(_configWindow, cxxime_tsf::WM_CXXIME_ALT_KEY, key.vk, kAltKeyOther);
    }
    return false;
}

void TextService::_note_sink_alt(WPARAM vk, bool up) {
    if (!cxxime::is_alt_key(static_cast<uint32_t>(vk))) return;
    (up ? _sinkAltUp : _sinkAltDown) = static_cast<uint32_t>(vk);
}

void TextService::_process_alt_key(UINT vk, LPARAM event) {
    if (!_activated) return;
    if (event != kAltKeyTap) {
        _feed_key_gesture(vk, event == kAltKeyUp);  // the voice key's long press
        return;
    }
    // A whole tap, as the key event sink hands the engine a tapped Shift / Ctrl: down, then up.
    const uint32_t caps = _is_caps_lock_on() ? cxxime::kKeyModifierCapsLock : 0;
    ITfContext* context = _current_edit_context_for_composition();
    _modifierOverride = cxxime::kKeyModifierAlt | caps;
    BOOL eaten = FALSE;
    _ProcessKeyEvent(context, vk, 0, &eaten);
    _modifierOverride = caps;
    _ProcessKeyUp(vk, 0);
    _modifierOverride.reset();
    if (context) context->Release();
}
