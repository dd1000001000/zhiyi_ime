// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "key_text.h"

#include <windows.h>

#include <cxxime/keyboard_shortcut.h>

#include "i18n.h"

namespace cxxime {
namespace settings {

namespace {

// "Ctrl", "Right Ctrl" / "右 Ctrl" for a tapped modifier key.
std::wstring tapped_modifier_text(uint32_t vk) {
    const wchar_t* mod = nullptr;
    switch (tap_family(vk)) {
    case VK_SHIFT: mod = tr("keys.mod_shift"); break;
    case VK_CONTROL: mod = tr("keys.mod_ctrl"); break;
    case VK_MENU: mod = tr("keys.mod_alt"); break;
    default: return {};
    }
    std::wstring text;
    switch (tap_side(vk)) {
    case TapSide::kLeft: text = std::wstring(tr("keys.side_left")) + L' '; break;
    case TapSide::kRight: text = std::wstring(tr("keys.side_right")) + L' '; break;
    case TapSide::kEither: break;
    }
    return text + mod;
}

}  // namespace

std::wstring key_choice_text(const KeyChoice& choice, const wchar_t* none) {
    switch (choice.kind) {
    case KeyChoice::Kind::kTap:
        return tapped_modifier_text(choice.tap_key);
    case KeyChoice::Kind::kCombo: {
        const std::string text = keyboard_shortcut_string(choice.combo);
        std::wstring out;
        for (size_t i = 0; i < text.size(); ++i) {
            // "Ctrl+Shift+E" -> "Ctrl + Shift + E" (a trailing "+" is the key itself)
            if (text[i] == '+' && i + 1 < text.size()) {
                out += L" + ";
            } else {
                out += static_cast<wchar_t>(static_cast<unsigned char>(text[i]));
            }
        }
        return out;
    }
    case KeyChoice::Kind::kNone:
    default:
        return none;
    }
}

}  // namespace settings
}  // namespace cxxime
