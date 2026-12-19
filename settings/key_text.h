// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// A switch key (switch_keys.h KeyChoice) as the settings window writes it: "Shift", "右 Ctrl",
// "Ctrl + Space". The Voice page names the voice key this way (models_services.cc).
#ifndef CXXIME_SETTINGS_KEY_TEXT_H_
#define CXXIME_SETTINGS_KEY_TEXT_H_

#include <string>

#include "switch_keys.h"

namespace cxxime {
namespace settings {

// `none` for no key.
std::wstring key_choice_text(const KeyChoice& choice, const wchar_t* none);

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_KEY_TEXT_H_
