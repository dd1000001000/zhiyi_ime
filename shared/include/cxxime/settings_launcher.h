// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_SETTINGS_LAUNCHER_H_
#define CXXIME_SETTINGS_LAUNCHER_H_

#include <cxxime/settings_route.h>

namespace cxxime {

bool open_settings(SettingsPanel panel = SettingsPanel::kInput);

// Issue #62: whether a settings window is open (any install's), and telling each one the
// language or method switched (kSettingsInputStateMessage).
bool settings_window_open();
void notify_settings_input_state();
void notify_settings_resources_changed();

} // namespace cxxime

#endif // CXXIME_SETTINGS_LAUNCHER_H_
