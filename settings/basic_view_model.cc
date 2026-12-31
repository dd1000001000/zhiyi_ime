// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "basic_view_model.h"

#include <algorithm>
#include <cstring>

#include <windows.h>

#include <cxxime/input_methods.h>

namespace cxxime {
namespace settings {
namespace basic {
namespace {

// The page keys in the Win32 combo's order; "" is none (editor_general_panel.cc kPageUpKeys).
constexpr const char* kPageUpValues[] = {"", "-", ",", "["};
constexpr const char* kPageDownValues[] = {"", "=", ".", "]"};
constexpr const char* kSelectKeys[] = {"", "semicolon_quote", "shift", "ctrl"};
constexpr std::uint16_t kFuzzyMask = (1u << kFuzzyGroupCount) - 1;

template <std::size_t N>
bool one_of(const char* const (&values)[N], const std::string& value) {
    for (const char* v : values) {
        if (value == v) return true;
    }
    return false;
}

std::string page_key_value(char key, const char* const (&values)[4]) {
    const std::string text = key ? std::string(1, key) : std::string();
    return one_of(values, text) ? text : std::string();  // anything else shows (and is) none
}

// The bool settings by path (const for a const config).
template <typename ConfigT>
auto bool_member(ConfigT& config, const std::string& path) -> decltype(&config.advanced.u_mode) {
    if (path == "advanced.u_mode") return &config.advanced.u_mode;
    if (path == "advanced.v_mode") return &config.advanced.v_mode;
    if (path == "punctuation.auto_pair") return &config.punctuation_auto_pair;
    if (path == "privacy.experience_program") return &config.experience_program;
    if (path == "profile.enabled") return &config.profile.enabled;
    if (path == "update.notify") return &config.update_notify;
    if (path == "voice.text_in_box") return &config.voice_text_in_box;
    if (path == "voice.own_voice") return &config.voice_own_voice;
    if (path == "style.language_notice") return &config.language_notice;
    if (path == "plugins.in_private_boxes") return &config.plugins.in_private_boxes;
    return nullptr;
}

// The tapped modifiers' entries of ascii_composer.switch_key (switch_keys.cc kTapKeys).
constexpr const char* kTapKeyNames[] = {"Shift_L", "Shift_R", "Control_L", "Control_R", "Alt_L", "Alt_R"};
// What the language switch key does with the letters typed so far, as the Keys page offers it.
constexpr const char* kTapActions[] = {"code", "clear", "candidate"};
// Caps Lock: clear what is typed and type capitals, or only switch the letters' case.
constexpr const char* kCapsActions[] = {"clear", "noop"};

// An action of the language switch: any but noop and the other switches' toggle_* (switch_keys.cc).
bool switches_language(const std::string& action) {
    return action != "noop" && action.rfind("toggle_", 0) != 0;
}

// The tapped keys that switch the language (Shift by default), by their switch_key names.
std::vector<std::string> language_tap_keys(const Config& config) {
    std::vector<std::string> keys;
    for (const char* key : kTapKeyNames) {
        const auto found = config.ascii_switch_key.find(key);
        if (found != config.ascii_switch_key.end() && switches_language(found->second)) keys.push_back(key);
    }
    return keys;
}

// ascii_composer.shift_action: the action of the language switch's tapped keys when it is one the
// page offers (both sides the same), else "custom" (written in the file, e.g. set_ascii_mode).
std::string tap_action(const Config& config) {
    const std::vector<std::string> keys = language_tap_keys(config);
    if (keys.empty()) return kTapActions[0];
    const std::string action = config.ascii_switch_key.at(keys.front());
    for (const std::string& key : keys) {
        if (config.ascii_switch_key.at(key) != action) return "custom";
    }
    return one_of(kTapActions, action) ? action : "custom";
}

std::string caps_action(const Config& config) {
    const auto found = config.ascii_switch_key.find("Caps_Lock");
    if (found == config.ascii_switch_key.end()) return "noop";  // not bound: the engine does nothing
    return one_of(kCapsActions, found->second) ? found->second : "custom";
}

// The whole list [{name, groups}]: every entry must be valid (config.h add_fuzzy_preset).
general::SetError set_fuzzy_presets(Config& config, const nlohmann::json& value) {
    if (!value.is_array()) return general::SetError::kWrongType;
    std::vector<FuzzyPreset> presets;
    for (const auto& item : value) {
        if (!item.is_object() || !item.contains("name") || !item["name"].is_string() ||
            !item.contains("groups") || !item["groups"].is_number_integer()) {
            return general::SetError::kWrongType;
        }
        const auto mask = item["groups"].get<long long>();
        // An empty preset (no pair chosen) is no preset.
        if (mask <= 0 || mask > kFuzzyMask) return general::SetError::kBadValue;
        const auto groups = static_cast<std::uint16_t>(mask);
        if (!add_fuzzy_preset(presets, item["name"].get<std::string>(), groups)) {
            return general::SetError::kBadValue;
        }
    }
    config.fuzzy_presets = std::move(presets);
    return general::SetError::kNone;
}

}  // namespace

const std::vector<std::string>& paths() {
    static const std::vector<std::string> list = {
        "voice.key_mode",          "shortcuts.page_up",          "shortcuts.page_down",
        "advanced.u_mode",         "advanced.v_mode",            "privacy.experience_program",
        "privacy.collect_input",   "update.notify",              "punctuation.auto_pair", "style.language_notice",
        "engine.fuzzy_presets",    "ascii_composer.shift_action", "ascii_composer.caps_action",
        "profile.enabled",         "diagnostics.trace_mode",     "shortcuts.select_second_third",
        "voice.text_in_box",       "voice.own_voice",            "plugins.in_private_boxes",
    };
    return list;
}

nlohmann::json value(const Config& config, const std::string& path) {
    if (const bool* member = bool_member(config, path)) return *member;
    if (path == "engine.fuzzy_presets") {
        nlohmann::json list = nlohmann::json::array();
        for (const FuzzyPreset& preset : config.fuzzy_presets) {
            list.push_back({{"name", preset.name}, {"groups", preset.groups & kFuzzyMask}});
        }
        return list;
    }
    if (path == "voice.key_mode") return config.voice_key_mode == "hold" ? "hold" : "tap";
    if (path == "shortcuts.page_up") return page_key_value(config.page_up_key, kPageUpValues);
    if (path == "shortcuts.page_down") return page_key_value(config.page_down_key, kPageDownValues);
    if (path == "shortcuts.select_second_third") return config.select_second_third;
    if (path == "ascii_composer.shift_action") return tap_action(config);
    if (path == "ascii_composer.caps_action") return caps_action(config);
    // Shown off while the program is off (the Win32 page: experience_program && collect_input).
    if (path == "privacy.collect_input") return config.experience_program && config.collect_input;
    if (path == "diagnostics.trace_mode") return config.diagnostics.trace_mode != DiagnosticTraceMode::kOff;
    return nullptr;
}

bool enabled(const Config& config, const std::string& path) {
    // Issue #62: only while a tapped key switches the language (not a combination or none).
    if (path == "ascii_composer.shift_action") return !language_tap_keys(config).empty();
    return std::find(paths().begin(), paths().end(), path) != paths().end();
}

general::SetError set(Config& config, const std::string& path, const nlohmann::json& value) {
    if (std::find(paths().begin(), paths().end(), path) == paths().end()) return general::SetError::kUnknownPath;
    if (!enabled(config, path)) return general::SetError::kDisabled;
    if (bool* member = bool_member(config, path)) {
        if (!value.is_boolean()) return general::SetError::kWrongType;
        *member = value.get<bool>();
        if (path == "privacy.experience_program" && !*member) config.collect_input = false;
        return general::SetError::kNone;
    }
    if (path == "privacy.collect_input") {
        if (!value.is_boolean()) return general::SetError::kWrongType;
        config.collect_input = value.get<bool>();
        if (config.collect_input) config.experience_program = true;  // needs the program
        return general::SetError::kNone;
    }
    if (path == "diagnostics.trace_mode") {
        if (!value.is_boolean()) return general::SetError::kWrongType;
        // Turned on it is "normal"; a mode written in the file ("error", "verbose") stays while it is on.
        DiagnosticTraceMode& mode = config.diagnostics.trace_mode;
        if (!value.get<bool>()) {
            mode = DiagnosticTraceMode::kOff;
        } else if (mode == DiagnosticTraceMode::kOff) {
            mode = DiagnosticTraceMode::kNormal;
        }
        return general::SetError::kNone;
    }
    if (path == "engine.fuzzy_presets") return set_fuzzy_presets(config, value);
    if (!value.is_string()) return general::SetError::kWrongType;
    const std::string text = value.get<std::string>();
    if (path == "voice.key_mode") {
        if (text != "tap" && text != "hold") return general::SetError::kBadValue;
        config.voice_key_mode = text;
    } else if (path == "shortcuts.page_up" || path == "shortcuts.page_down") {
        const bool up = path == "shortcuts.page_up";
        if (!(up ? one_of(kPageUpValues, text) : one_of(kPageDownValues, text))) return general::SetError::kBadValue;
        (up ? config.page_up_key : config.page_down_key) = text.empty() ? 0 : text[0];
    } else if (path == "shortcuts.select_second_third") {
        if (!one_of(kSelectKeys, text)) return general::SetError::kBadValue;
        config.select_second_third = text;
    } else if (path == "ascii_composer.shift_action") {
        // "custom" is not chosen here: the page shows it, the file keeps it.
        if (!one_of(kTapActions, text)) return general::SetError::kBadValue;
        for (const std::string& key : language_tap_keys(config)) config.ascii_switch_key[key] = text;
    } else if (path == "ascii_composer.caps_action") {
        if (!one_of(kCapsActions, text)) return general::SetError::kBadValue;
        config.ascii_switch_key["Caps_Lock"] = text;
    } else {
        return general::SetError::kUnknownPath;
    }
    return general::SetError::kNone;
}

}  // namespace basic

namespace keys {
namespace {

constexpr const char* kSlotPaths[kSlotCount] = {"shortcuts.ascii_toggle", "shortcuts.english_style",
                                                 "shortcuts.punct_toggle", "shortcuts.shape_toggle",
                                                 "shortcuts.voice_input", "shortcuts.correct", "shortcuts.mixed"};
constexpr const char* kSlotLabels[kSlotCount] = {"keys.switch", "keys.style", "keys.punct", "keys.shape",
                                                  "keys.voice", "keys.correct", "playground.uni.mixed_key"};

const char* family_name(std::uint32_t vk) {
    switch (tap_family(vk)) {
    case VK_SHIFT: return "shift";
    case VK_CONTROL: return "ctrl";
    case VK_MENU: return "alt";
    default: return nullptr;
    }
}

// Dormant shortcuts do not reserve keys. Enabling a function gives priority to existing bindings.
bool resting(const Config& config, int slot) {
    if (slot == kCorrectSlot) return !(config.uni.enable && config.uni.correct.enable);
    if (slot == kMixedSlot) return !(config.uni.enable && mixed_wanted(config));
    return false;
}

// Runtime reserves an existing correction key even if correction is off. Mixed must never
// appear to accept a key that would leave the user without a way back.
bool reserves_key(const Config& config, int slot, int other) {
    return other != slot && (slot == kMixedSlot || !resting(config, other));
}

bool requires_combo(int slot, const KeyChoice& choice) {
    return (slot == kMixedSlot && choice.kind != KeyChoice::Kind::kCombo) ||
           (slot == kCorrectSlot && choice.kind == KeyChoice::Kind::kTap);
}

// The rule of Capture: another box with the same key keeps it from this one.
Capture checked(const Config& config, int slot, const KeyChoice& choice) {
    Capture result;
    if (requires_combo(slot, choice)) {
        result.outcome = Outcome::kReject;
        result.message = choice.kind == KeyChoice::Kind::kNone ? "keys.mixed_required" : "keys.need_combo";
        return result;
    }
    if (slot == kMixedSlot && is_reserved_mixed_shortcut(choice.combo)) {
        result.outcome = Outcome::kReject;
        result.message = "keys.mixed_reserved";
        return result;
    }
    if (choice.kind == KeyChoice::Kind::kCombo && choice.combo == config.activate_ime_shortcut) {
        result.outcome = Outcome::kReject;
        result.message = "keys.conflict";
        return result;
    }
    if (choice.kind != KeyChoice::Kind::kNone) {
        for (int other = 0; other < kSlotCount; ++other) {
            if (reserves_key(config, slot, other) && same_choice(choice, choice_of(config, other))) {
                result.outcome = Outcome::kTaken;
                result.other = other;
                return result;
            }
        }
    }
    result.outcome = Outcome::kSet;
    result.choice = choice;
    return result;
}

Capture rejected(const char* message) {
    Capture result;
    result.outcome = Outcome::kReject;
    result.message = message;
    return result;
}

bool is_modifier_vk(std::uint32_t vk) {
    switch (vk) {
    case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT:
    case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL:
    case VK_MENU: case VK_LMENU: case VK_RMENU:
        return true;
    default:
        return false;
    }
}

}  // namespace

const std::vector<std::string>& paths() {
    static const std::vector<std::string> list(std::begin(kSlotPaths), std::end(kSlotPaths));
    return list;
}

int slot_of(const std::string& path) {
    for (int slot = 0; slot < kSlotCount; ++slot) {
        if (path == kSlotPaths[slot]) return slot;
    }
    return -1;
}

const char* slot_label_key(int slot) { return slot >= 0 && slot < kSlotCount ? kSlotLabels[slot] : ""; }

nlohmann::json choice_json(const KeyChoice& choice) {
    switch (choice.kind) {
    case KeyChoice::Kind::kTap: {
        const char* name = family_name(choice.tap_key);
        if (!name) return {{"kind", "none"}};
        const TapSide side = tap_side(choice.tap_key);
        return {{"kind", "tap"},
                {"key", name},
                {"side", side == TapSide::kLeft ? "left" : side == TapSide::kRight ? "right" : "either"}};
    }
    case KeyChoice::Kind::kCombo: {
        // "Ctrl+Shift+E" -> "Ctrl + Shift + E" (a trailing "+" is the key itself), as the Win32 box.
        const std::string text = keyboard_shortcut_string(choice.combo);
        std::string out;
        for (std::size_t i = 0; i < text.size(); ++i) {
            if (text[i] == '+' && i + 1 < text.size()) {
                out += " + ";
            } else {
                out += text[i];
            }
        }
        return {{"kind", "combo"}, {"text", out}};
    }
    case KeyChoice::Kind::kNone:
    default:
        return {{"kind", "none"}};
    }
}

bool choice_from_json(const nlohmann::json& value, KeyChoice* choice) {
    if (!value.is_object() || !value.contains("kind") || !value["kind"].is_string()) return false;
    const std::string kind = value["kind"].get<std::string>();
    if (kind == "none") {
        *choice = KeyChoice::none();
        return true;
    }
    if (kind != "tap" || !value.contains("key") || !value["key"].is_string()) return false;
    const std::uint32_t family = tap_vk_of(value["key"].get<std::string>());
    if (family == 0) return false;
    TapSide side = TapSide::kEither;
    if (value.contains("side")) {
        if (!value["side"].is_string()) return false;
        const std::string text = value["side"].get<std::string>();
        if (text == "left") {
            side = TapSide::kLeft;
        } else if (text == "right") {
            side = TapSide::kRight;
        } else if (text != "either") {
            return false;
        }
    }
    *choice = KeyChoice::tap(tap_key_on_side(tap_family(family), side));
    return true;
}

bool same_choice(const KeyChoice& left, const KeyChoice& right) {
    if (left.kind != right.kind) return false;
    switch (left.kind) {
    case KeyChoice::Kind::kTap:
        return tap_keys_overlap(left.tap_key, right.tap_key);
    case KeyChoice::Kind::kCombo:
        return left.combo == right.combo;
    case KeyChoice::Kind::kNone:
    default:
        return true;
    }
}

KeyChoice choice_of(const Config& config, int slot) {
    return slot >= 0 && slot < kSlotCount ? switch_key_choice(config, slot) : KeyChoice::none();
}

nlohmann::json value(const Config& config, const std::string& path) {
    const int slot = slot_of(path);
    return slot < 0 ? nlohmann::json() : choice_json(choice_of(config, slot));
}

void set_choice(Config& config, int slot, const KeyChoice& choice) {
    if (slot < 0 || slot >= kSlotCount) return;
    // Only the dedicated combination changes. Do not round-trip unrelated hand-edited taps
    // through boxes (e.g. a tapped Shift and a combination may both switch languages).
    if (slot == kMixedSlot) {
        config.mixed_shortcut = choice.kind == KeyChoice::Kind::kCombo ? choice.combo : KeyboardShortcut{};
        return;
    }
    KeyChoice choices[kSwitchKeyCount];
    for (int i = 0; i < kSwitchKeyCount; ++i) choices[i] = i == slot ? choice : switch_key_choice(config, i);
    apply_switch_key_choices(config, choices);
}

void restore_defaults(Config& config) {
    Config defaults = config;
    reset_switch_keys(defaults);
    KeyChoice choices[kSwitchKeyCount];
    for (int i = 0; i < kSwitchKeyCount; ++i) choices[i] = switch_key_choice(defaults, i);
    apply_switch_key_choices(config, choices);
}

std::vector<int> restore_defaults(Config& config, const std::vector<int>& slots, KeysProblem* blocked) {
    if (blocked) *blocked = {};
    Config defaults = config;
    reset_switch_keys(defaults);
    const auto restored = [&](int slot) { return std::find(slots.begin(), slots.end(), slot) != slots.end(); };
    KeyChoice choices[kSwitchKeyCount];
    for (int i = 0; i < kSwitchKeyCount; ++i) choices[i] = switch_key_choice(restored(i) ? defaults : config, i);
    if (restored(kMixedSlot) && choices[kMixedSlot].combo == config.activate_ime_shortcut) {
        if (blocked) *blocked = {KeysProblem::Kind::kTaken, kMixedSlot};
        return {};
    }
    std::vector<int> cleared;
    for (int other = 0; other < kSwitchKeyCount; ++other) {
        if (restored(other) || choices[other].kind == KeyChoice::Kind::kNone) continue;
        for (int slot = 0; slot < kSwitchKeyCount; ++slot) {
            if (restored(slot) && reserves_key(config, slot, other) && same_choice(choices[other], choices[slot])) {
                if (slot == kMixedSlot || other == kMixedSlot) {
                    if (blocked) *blocked = {KeysProblem::Kind::kTaken, slot, other};
                    return {};  // atomic, including any other conflicts found so far
                }
                choices[other] = KeyChoice::none();
                cleared.push_back(other);
                break;
            }
        }
    }
    if (slots.size() == 1 && slots.front() == kMixedSlot) {
        set_choice(config, kMixedSlot, choices[kMixedSlot]);
    } else {
        apply_switch_key_choices(config, choices);
    }
    return cleared;
}

const char* slot_page(int slot) {
    if (slot == kVoiceSlot) return "voice";
    return slot == kCorrectSlot || slot == kMixedSlot ? "playground" : "keys";
}

Capture press(const Config& config, int slot, std::uint32_t vk, std::uint32_t modifiers) {
    if (is_modifier_vk(vk)) return {};
    if (vk == 0 || vk == VK_LWIN || vk == VK_RWIN || vk == VK_CAPITAL || vk == VK_NUMLOCK || vk == VK_SCROLL) {
        return rejected("keys.unsupported");
    }
    const KeyboardShortcut shortcut = {modifiers & kShortcutModifierMask, vk};
    if (vk == VK_ESCAPE && shortcut.modifiers == 0) {
        Capture result;
        result.outcome = Outcome::kCancel;
        return result;
    }
    if (is_common_app_shortcut(shortcut)) return rejected("keys.common");
    if (!is_valid_input_mode_shortcut(shortcut)) {
        return rejected(is_valid_keyboard_shortcut(shortcut) ? "keys.need_combo" : "keys.unsupported");
    }
    return checked(config, slot, KeyChoice::of(shortcut));
}

Capture tap(const Config& config, int slot, std::uint32_t vk) {
    // Taken as either side, whichever was pressed (the side menu picks one), as the Win32 box.
    const std::uint32_t family = tap_family(vk);
    if (family == 0) return rejected("keys.unsupported");
    return checked(config, slot, KeyChoice::tap(family));
}

Capture choose(const Config& config, int slot, const KeyChoice& choice) { return checked(config, slot, choice); }

KeysProblem set_choices(Config& config, const std::map<int, KeyChoice>& asked) {
    using Kind = KeysProblem::Kind;
    if (asked.empty()) return {};
    KeyChoice choices[kSwitchKeyCount];
    for (int slot = 0; slot < kSwitchKeyCount; ++slot) {
        const auto found = asked.find(slot);
        choices[slot] = found != asked.end() ? found->second : switch_key_choice(config, slot);
    }
    for (const auto& [slot, choice] : asked) {
        if (requires_combo(slot, choice) || (slot == kMixedSlot && is_reserved_mixed_shortcut(choice.combo))) {
            return {Kind::kNotAKey, slot};
        }
        for (int other = 0; other < kSwitchKeyCount; ++other) {
            if (reserves_key(config, slot, other) && choice.kind != KeyChoice::Kind::kNone && same_choice(choice, choices[other])) {
                return {Kind::kTaken, slot, other};
            }
        }
    }
    for (const auto& [slot, choice] : asked) {
        if (choice.kind != KeyChoice::Kind::kCombo) continue;
        if (is_common_app_shortcut(choice.combo)) return {Kind::kCommon, slot};
        if (!is_valid_input_mode_shortcut(choice.combo)) return {Kind::kNotAKey, slot};
        if (choice.combo == config.activate_ime_shortcut) return {Kind::kTaken, slot};
    }
    if (asked.size() == 1 && asked.count(kMixedSlot)) {
        set_choice(config, kMixedSlot, choices[kMixedSlot]);
    } else {
        apply_switch_key_choices(config, choices);
    }
    return {};
}

std::uint32_t vk_of_code(const std::string& code) {
    if (code.size() == 4 && code.compare(0, 3, "Key") == 0 && code[3] >= 'A' && code[3] <= 'Z') {
        return static_cast<std::uint32_t>(code[3]);
    }
    if (code.size() == 6 && code.compare(0, 5, "Digit") == 0 && code[5] >= '0' && code[5] <= '9') {
        return static_cast<std::uint32_t>(code[5]);
    }
    if (code.size() == 7 && code.compare(0, 6, "Numpad") == 0 && code[6] >= '0' && code[6] <= '9') {
        return static_cast<std::uint32_t>(VK_NUMPAD0 + (code[6] - '0'));
    }
    if (code.size() >= 2 && code.size() <= 3 && code[0] == 'F' && code[1] >= '1' && code[1] <= '9') {
        const int n = std::atoi(code.c_str() + 1);
        if (n >= 1 && n <= 24 && std::to_string(n) == code.substr(1)) return static_cast<std::uint32_t>(VK_F1 + n - 1);
        return 0;
    }
    static const struct {
        const char* code;
        std::uint32_t vk;
    } kCodes[] = {
        {"Space", VK_SPACE},          {"Enter", VK_RETURN},          {"NumpadEnter", VK_RETURN},
        {"Tab", VK_TAB},              {"Escape", VK_ESCAPE},         {"Backspace", VK_BACK},
        {"Delete", VK_DELETE},        {"Insert", VK_INSERT},         {"Home", VK_HOME},
        {"End", VK_END},              {"PageUp", VK_PRIOR},          {"PageDown", VK_NEXT},
        {"ArrowLeft", VK_LEFT},       {"ArrowRight", VK_RIGHT},      {"ArrowUp", VK_UP},
        {"ArrowDown", VK_DOWN},       {"Backquote", VK_OEM_3},       {"Minus", VK_OEM_MINUS},
        {"Equal", VK_OEM_PLUS},       {"BracketLeft", VK_OEM_4},     {"BracketRight", VK_OEM_6},
        {"Backslash", VK_OEM_5},      {"IntlBackslash", VK_OEM_102}, {"Semicolon", VK_OEM_1},
        {"Quote", VK_OEM_7},          {"Comma", VK_OEM_COMMA},       {"Period", VK_OEM_PERIOD},
        {"Slash", VK_OEM_2},          {"NumpadAdd", VK_ADD},         {"NumpadSubtract", VK_SUBTRACT},
        {"NumpadMultiply", VK_MULTIPLY}, {"NumpadDivide", VK_DIVIDE}, {"NumpadDecimal", VK_DECIMAL},
        {"CapsLock", VK_CAPITAL},     {"NumLock", VK_NUMLOCK},       {"ScrollLock", VK_SCROLL},
        {"MetaLeft", VK_LWIN},        {"MetaRight", VK_RWIN},        {"OSLeft", VK_LWIN},
        {"OSRight", VK_RWIN},         {"ContextMenu", VK_APPS},      {"Pause", VK_PAUSE},
        {"PrintScreen", VK_SNAPSHOT}, {"ShiftLeft", VK_LSHIFT},      {"ShiftRight", VK_RSHIFT},
        {"ControlLeft", VK_LCONTROL}, {"ControlRight", VK_RCONTROL}, {"AltLeft", VK_LMENU},
        {"AltRight", VK_RMENU},
    };
    for (const auto& item : kCodes) {
        if (code == item.code) return item.vk;
    }
    return 0;
}

std::uint32_t tap_vk_of(const std::string& name) {
    if (name == "shift") return VK_SHIFT;
    if (name == "ctrl") return VK_CONTROL;
    if (name == "alt") return VK_MENU;
    if (name == "ShiftLeft") return VK_LSHIFT;
    if (name == "ShiftRight") return VK_RSHIFT;
    if (name == "ControlLeft") return VK_LCONTROL;
    if (name == "ControlRight") return VK_RCONTROL;
    if (name == "AltLeft") return VK_LMENU;
    if (name == "AltRight") return VK_RMENU;
    return 0;
}

nlohmann::json note_json(const KeyChoice& choice, const HotkeyProbe& probe) {
    if (choice.kind != KeyChoice::Kind::kCombo) return nullptr;
    if (probe.taken_by_other_program && probe.taken_by_other_program(choice.combo)) {
        return {{"kind", "warning"}, {"key", "keys.note_taken"}, {"args", nlohmann::json::array()}};
    }
    const char* system_name = nullptr;
    switch (probe.system_ime_hotkey ? probe.system_ime_hotkey(choice.combo) : SystemHotkey::kNone) {
    case SystemHotkey::kImeToggle: system_name = "keys.sys_ime_toggle"; break;
    case SystemHotkey::kShape: system_name = "keys.sys_shape"; break;
    case SystemHotkey::kSymbol: system_name = "keys.sys_symbol"; break;
    case SystemHotkey::kLayout: system_name = "keys.sys_layout"; break;
    case SystemHotkey::kOtherIme: system_name = "keys.sys_other_ime"; break;
    case SystemHotkey::kNone: break;
    }
    if (system_name) {
        // The argument is a text too ({key, args}: the page translates nested ones).
        nlohmann::json name = nlohmann::json::object();
        name["key"] = system_name;
        name["args"] = nlohmann::json::array();
        nlohmann::json note = {{"kind", "info"}, {"key", "keys.note_system"}, {"args", nlohmann::json::array()}};
        note["args"].push_back(std::move(name));
        return note;
    }
    if (is_common_program_shortcut(choice.combo)) {
        return {{"kind", "info"}, {"key", "keys.note_program"}, {"args", nlohmann::json::array()}};
    }
    return nullptr;
}

}  // namespace keys
}  // namespace settings
}  // namespace cxxime
