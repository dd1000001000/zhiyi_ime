// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The seven switch keys of the settings (中英切换, 输入方式切换, 中英文标点, 全角/半角, 语音输入, 改错, 混输)
// and how they are stored: a combination in shortcuts.*, or a modifier tapped alone in
// ascii_composer.switch_key (Shift_L / Shift_R / Control_L / Control_R). A tapped Alt is not
// offered: Windows does not hand Alt keys to input methods (TSF passes no system keys).
#ifndef CXXIME_SETTINGS_SWITCH_KEYS_H_
#define CXXIME_SETTINGS_SWITCH_KEYS_H_

#include <cstdint>
#include <string>

#include <cxxime/config.h>
#include <cxxime/keyboard_shortcut.h>

namespace cxxime {
namespace settings {

struct KeyChoice {
    enum class Kind { kNone, kTap, kCombo };
    Kind kind = Kind::kNone;
    // A modifier tapped alone: the generic VK_SHIFT / VK_CONTROL for either side, or the specific
    // VK_LSHIFT / VK_RSHIFT / VK_LCONTROL / VK_RCONTROL for one side.
    uint32_t tap_key = 0;
    KeyboardShortcut combo;   // kCombo

    static KeyChoice none() { return {}; }
    static KeyChoice tap(uint32_t key) { return {Kind::kTap, key, {}}; }
    static KeyChoice of(const KeyboardShortcut& shortcut) {
        return shortcut.enabled() ? KeyChoice{Kind::kCombo, 0, shortcut} : KeyChoice{};
    }
};

// A tapped modifier: which one (the generic VK_SHIFT / VK_CONTROL, 0 for any other key)
// and which side it stands for.
enum class TapSide { kEither, kLeft, kRight };
uint32_t tap_family(uint32_t vk);
TapSide tap_side(uint32_t vk);
// The tap key of a family on a side: (VK_CONTROL, kRight) -> VK_RCONTROL; 0 for no family.
uint32_t tap_key_on_side(uint32_t family, TapSide side);
// One modifier is for one switch, whichever side: Ctrl and right Ctrl clash, and so do left Ctrl
// and right Ctrl.
bool tap_keys_overlap(uint32_t left, uint32_t right);

constexpr int kSwitchKeyCount = 7;
// The key of a switch (box order) as the config stores it: its combination, else a tapped
// modifier (one side when only that side has the switch's action), else none. Each side is read
// on its own, so a hand-written config with the two sides on two switches shows (and keeps) both.
KeyChoice switch_key_choice(const Config& config, int slot);
// The seven boxes (box order) into the config.
void apply_switch_key_choices(Config& config, const KeyChoice (&choices)[kSwitchKeyCount]);

// A key as text: "Ctrl+Shift+P", a modifier tapped alone "Shift", "Left Shift", "Right Alt", or "none".
std::string key_choice_name(const KeyChoice& choice);
bool parse_key_choice(const std::string& name, KeyChoice* choice);  // capitals do not matter

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_SWITCH_KEYS_H_
