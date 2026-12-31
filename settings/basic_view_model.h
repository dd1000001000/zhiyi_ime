// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The settings of the basic page group of the WebView2 window (web_api_basic.cc) without a window:
// Fuzzy pinyin (INVENTORY §3.3), Keys (§3.4), Advanced (§3.10, the punctuation table is
// punctuation_table.h), Privacy (§3.11) and the reminder switch of Update (§3.12), as JSON paths
// of default.json with their checks and gray-out rules, like general:: (settings_view_model.h);
// and the Keys page's key boxes: what a pressed key becomes (as the old Win32 key box), which
// box already has it, and the notes after a key (hotkey_check.h).
// Tested in test/settings/basic_view_model_test.cc.

#ifndef CXXIME_SETTINGS_BASIC_VIEW_MODEL_H_
#define CXXIME_SETTINGS_BASIC_VIEW_MODEL_H_

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include <json.hpp>

#include <cxxime/config.h>
#include <cxxime/keyboard_shortcut.h>

#include "hotkey_check.h"
#include "settings_view_model.h"
#include "switch_keys.h"

namespace cxxime {
namespace settings {
namespace basic {

// voice.key_mode, voice.text_in_box, shortcuts.page_up, shortcuts.page_down, shortcuts.select_second_third, advanced.u_mode, advanced.v_mode,
// privacy.experience_program, privacy.collect_input, profile.enabled, update.notify, punctuation.auto_pair, style.language_notice, plugins.in_private_boxes, engine.fuzzy_presets,
// ascii_composer.shift_action, ascii_composer.caps_action, diagnostics.trace_mode (punctuation.keys: punctuation_table.h; the five switch keys: keys:: below).
// Issue #62: fuzzy pinyin and the aux-code options are each pinyin method's own (input_view_model.h
// methods.*.*); the saved fuzzy presets stay one list for all of them.
const std::vector<std::string>& paths();

// Issue #62, the Keys page's "when a key is tapped alone": ascii_composer.shift_action is what the
// tapped language switch key (Shift by default, ascii_composer.switch_key's entries of that switch)
// does with the letters typed so far: "code" (typed as they are), "clear", "candidate" (the first
// candidate); ascii_composer.caps_action is Caps Lock's switch_key entry: "clear" (clear, then type
// capitals) or "noop" (only the letters' case). Another value in the file reads as "custom" and is
// kept; it cannot be set. shift_action is grayed out while the language switch is not a tapped key.
//
// engine.fuzzy_presets: the saved presets as [{name, groups}] (FuzzyGroup bits, spellings_index.h,
// ten pairs), set as a whole list (each entry: add_fuzzy_preset).
//
// diagnostics.trace_mode is a switch here: off is "off", on is any other mode; turned on it is "normal".
inline constexpr int kFuzzyGroupCount = 10;

nlohmann::json value(const Config& config, const std::string& path);
// ascii_composer.shift_action needs a tapped language switch key.
bool enabled(const Config& config, const std::string& path);
// Checked as the Win32 page's controls allowed. privacy.collect_input on also turns the program on,
// privacy.experience_program off also turns collect_input off (the two tiers, docs/privacy.md).
general::SetError set(Config& config, const std::string& path, const nlohmann::json& value);

}  // namespace basic

// The switch keys (switch_keys.h), as boxes 0-6.
namespace keys {

inline constexpr int kSlotCount = kSwitchKeyCount;
// shortcuts.ascii_toggle, shortcuts.english_style, shortcuts.punct_toggle, shortcuts.shape_toggle,
// shortcuts.voice_input, shortcuts.correct, shortcuts.mixed: the box's key (a tapped modifier is stored in ascii_composer.switch_key).
const std::vector<std::string>& paths();
int slot_of(const std::string& path);  // -1 for another path
// The box's label (ui.*.json; ends with a colon in the Win32 window).
const char* slot_label_key(int slot);

// {"kind": "none"} | {"kind": "tap", "key": "shift"|"ctrl"|"alt", "side": "either"|"left"|"right"}
// | {"kind": "combo", "text": "Ctrl + Shift + E"}
nlohmann::json choice_json(const KeyChoice& choice);
// The page's {"kind": "none"} or a tap: false for anything else (a combination is only ever
// pressed, never typed in as JSON).
bool choice_from_json(const nlohmann::json& value, KeyChoice* choice);
// Two boxes cannot share a key: a tapped modifier overlaps either side.
bool same_choice(const KeyChoice& left, const KeyChoice& right);

nlohmann::json value(const Config& config, const std::string& path);
KeyChoice choice_of(const Config& config, int slot);
// Puts `choice` into box `slot`, the other boxes as they are (apply_switch_key_choices).
void set_choice(Config& config, int slot, const KeyChoice& choice);
// "Restore defaults" (reset_switch_keys), for all the boxes.
void restore_defaults(Config& config);
// 2026-12-10 (dev/settings_models_pages/DESIGN.md 2.4): the Keys page restores its four boxes, the Voice page the
// voice key, each alone. A box of the other page left with a key a restored box now has is cleared (two boxes
// never share a key); the boxes cleared so, in slot order. A conflict involving 混输 blocks the restore
// instead: neither its exit key nor the key that had its default can be silently cleared.
struct KeysProblem;
std::vector<int> restore_defaults(Config& config, const std::vector<int>& slots, KeysProblem* blocked = nullptr);
// The voice key's box: on the Voice page since 2026-12-10; the other four on the Keys page.
constexpr int kVoiceSlot = 4;
// 改错's: on 高级模型's page, a combination only, and nobody else's key is refused for it while 改错 is off.
constexpr int kCorrectSlot = 5;
// 混输 needs the same combination to get in and out, so it cannot be cleared.
constexpr int kMixedSlot = 6;
// The page a box is on ("keys", "voice" or "playground"), for "taken by ... on page ...".
const char* slot_page(int slot);

// What a key does to a box while it captures (the old Win32 key box's rules).
enum class Outcome {
    kIgnore,  // a modifier: wait for the rest
    kSet,     // taken: `choice`
    kReject,  // not a switch key: `message` (ui.*.json key); the box still captures
    kCancel,  // Esc: the box keeps its key
    kTaken,   // another box has it: `other` (that box), the key stays
};
struct Capture {
    Outcome outcome = Outcome::kIgnore;
    KeyChoice choice;
    std::string message;
    int other = -1;
};
// A key pressed with `modifiers` (kKeyModifier*); vk 0 is a key Windows has no code for.
Capture press(const Config& config, int slot, std::uint32_t vk, std::uint32_t modifiers);
// A modifier pressed and let go alone (VK_SHIFT, VK_CONTROL, VK_MENU or a side of one).
Capture tap(const Config& config, int slot, std::uint32_t vk);
// A choice from the page (the side menu, clearing): checked against the other boxes.
Capture choose(const Config& config, int slot, const KeyChoice& choice);

// Several boxes set at once, so that two can change places. Each key asked for is compared with all
// boxes as they would be, then checked as a key pressed is; the config changes only without a problem.
struct KeysProblem {
    enum class Kind { kNone, kNotAKey, kCommon, kTaken };
    Kind kind = Kind::kNone;
    int slot = -1;   // the box whose key is refused
    int other = -1;  // kTaken: the box that has it; -1: it is the key that switches to Zhiyi
};
KeysProblem set_choices(Config& config, const std::map<int, KeyChoice>& asked);

// KeyboardEvent.code ("KeyA", "Digit1", "F5", "Space", "Comma", "NumpadAdd" ...) -> virtual key;
// 0 when unknown.
std::uint32_t vk_of_code(const std::string& code);
// "shift" | "ctrl" | "alt" (also KeyboardEvent.code "ShiftLeft" ...) -> VK_SHIFT ... (the side
// kept for "...Left"/"...Right"); 0 when unknown.
std::uint32_t tap_vk_of(const std::string& name);

// The note after a box's key: another program's global hotkey (a warning),
// a Windows input method hotkey taken over, a common program shortcut (information); null for none.
struct HotkeyProbe {
    std::function<bool(const KeyboardShortcut&)> taken_by_other_program;
    std::function<SystemHotkey(const KeyboardShortcut&)> system_ime_hotkey;
};
// null | {"kind": "warning"|"info", "key": <ui key>, "args": [<ui key>]}
nlohmann::json note_json(const KeyChoice& choice, const HotkeyProbe& probe);

}  // namespace keys
}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_BASIC_VIEW_MODEL_H_
