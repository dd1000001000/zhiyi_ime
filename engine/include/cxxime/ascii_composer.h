// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_ASCII_COMPOSER_H_
#define CXXIME_ASCII_COMPOSER_H_

#include <chrono>
#include <cstdint>
#include <string>
#include <unordered_map>

namespace cxxime {

class Context;
struct KeyEvent;
struct Config;

enum class AsciiModeSwitchStyle {
    NOOP,
    INLINE_ASCII,
    CODE,          // commit raw buffer + toggle
    CLEAR,
    SET_ASCII_MODE,
    UNSET_ASCII_MODE,
    CANDIDATE,     // commit highlighted/first candidate + toggle
    APPEND,        // CapsLock modifies letters in buffer, no mode switch
    // The other switch keys on a tapped Shift or Ctrl (settings "keys"): the input style,
    // Chinese/English punctuation, full/half width. No mode switch here: the engine runs them.
    TOGGLE_STYLE,
    TOGGLE_PUNCT,
    TOGGLE_SHAPE,
    TOGGLE_VOICE,  // voice input (docs/voice-input.md)
};

enum class InlineAsciiResult {
    kNotHandled,
    kAccepted,
    kResumeOrigin,
    // Space: the text as typed and a space; or, with type_capital, the Shift+letter itself
    // (Context::committed_text)
    kCommitted,
};

// How a modifier key let go now was pressed (AsciiComposer::release_of).
enum class ModifierRelease {
    kNone,   // not alone: another key was typed while it was down
    kTap,
    kOther,  // held for long, or with a shortcut that is no key of process_key
};

class AsciiComposer {
public:
    void load_config(const Config& config);

    // Process a key event for modifier tracking and mode toggle.
    // Returns true when a configured modifier binding is applied on key-up.
    // caps_lock is accepted for existing call sites; mode switching is based on key events.
    bool process_key(uint32_t key_code, bool is_key_up, Context& ctx, bool caps_lock = false);
    // Issue #98: a tapped Shift or Ctrl may pick a candidate instead of what it is bound to. Asked at its
    // key-up, before process_key; end_tap then takes the key-up from process_key. Held for hold_ms it is no tap.
    ModifierRelease release_of(uint32_t key_code, int hold_ms) const;
    void end_tap();
    // A shortcut was run while a modifier may be down, without its key in process_key.
    void note_shortcut() { shortcut_since_tap_ = true; }
    // Shift+letter with nothing typed in Chinese mode (PR #88, Config::shift_letter): starts the
    // English composition (Context::mark_shift_english), or with type_capital commits the letter.
    InlineAsciiResult process_inline_ascii_composition(const KeyEvent& event, Context& ctx,
                                                       bool chinese_mode, bool type_capital = false);

    bool is_ascii_mode() const { return ascii_mode_; }
    void set_ascii_mode(bool mode) {
        ascii_mode_ = mode;
        temporary_ascii_ = false;
        caps_lock_overlay_active_ = false;
    }
    bool is_temporary_ascii() const { return temporary_ascii_; }
    // Chinese/English switch shortcut (Config::ascii_toggle_shortcut): like tapping a switch
    // modifier with the "code" style, the letters typed so far are committed as they are.
    void toggle_by_shortcut(Context& ctx);
    void finish_temporary_ascii();
    void sync_caps_lock(bool caps_lock, Context& ctx) { apply_caps_lock_overlay(caps_lock, ctx); }

    AsciiModeSwitchStyle get_binding(uint32_t key_code) const;
    // Issue #62: whether a switch key (a tapped modifier, the switch shortcut) goes to another
    // language. Off (one language ticked): the keys do nothing at all, the letters typed stay. The
    // server sets it from the ticked languages; on until then.
    void set_language_switch(bool enabled) { language_switch_ = enabled; }
    bool language_switch() const { return language_switch_; }
    // Issue #62: the mode was flipped by a switch key (not Caps Lock, not a held Shift), once:
    // the server then goes to the next ticked language, which may be another Chinese one.
    bool take_language_step() {
        const bool step = language_step_;
        language_step_ = false;
        return step;
    }
    // A tap of a modifier bound to TOGGLE_STYLE / TOGGLE_PUNCT / TOGGLE_SHAPE / TOGGLE_VOICE, once (NOOP when
    // none since the last call).
    AsciiModeSwitchStyle take_tap_toggle() {
        const AsciiModeSwitchStyle toggle = tap_toggle_;
        tap_toggle_ = AsciiModeSwitchStyle::NOOP;
        return toggle;
    }

private:
    void toggle_mode(uint32_t key_code, Context& ctx);
    void set_ascii_mode_from_switch(bool mode);
    // A switch key's flip: Chinese <-> English here, the next language on the server.
    void step_language();
    void apply_caps_lock_overlay(bool caps_lock, Context& ctx);
    static void commit_raw_composition(Context& ctx);
    static void commit_candidate_or_raw(Context& ctx);

    std::unordered_map<uint32_t, AsciiModeSwitchStyle> bindings_;
    bool ascii_mode_ = false;
    bool temporary_ascii_ = false;
    bool caps_lock_overlay_active_ = false;
    bool ascii_mode_before_caps_lock_ = false;
    bool shift_pressed_ = false;
    bool ctrl_pressed_ = false;
    bool alt_pressed_ = false;
    bool win_pressed_ = false;
    uint32_t tap_key_ = 0;  // the modifier that set the flag above; only its key-up is a tap
    std::chrono::steady_clock::time_point tap_start_;
    bool shortcut_since_tap_ = false;
    AsciiModeSwitchStyle tap_toggle_ = AsciiModeSwitchStyle::NOOP;
    bool language_switch_ = true;
    bool language_step_ = false;

};

} // namespace cxxime

#endif // CXXIME_ASCII_COMPOSER_H_
