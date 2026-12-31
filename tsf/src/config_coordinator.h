// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_TSF_CONFIG_COORDINATOR_H_
#define CXXIME_TSF_CONFIG_COORDINATOR_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <windows.h>

#include <cxxime/config.h>
#include <cxxime/control_protocol.h>

namespace cxxime_tsf {

constexpr UINT WM_CXXIME_CONFIG_CHANGED = WM_APP + 0x314;
constexpr UINT WM_CXXIME_UI_COMMAND = WM_APP + 0x315;
constexpr UINT WM_CXXIME_REFRESH_CAPS_LOCK = WM_APP + 0x316;
// A Ctrl+0..9 taken by the translation key hook: wParam the key, lParam 1 for its key-up.
constexpr UINT WM_CXXIME_TRANSLATION_KEY = WM_APP + 0x317;
// The keyboard open/close compartment changed (TextService::_set_keyboard_open): wParam 1 to
// open it again (after a switch key's system hotkey closed it), 0 to apply its new state. A
// compartment cannot be set from its own change notification.
constexpr UINT WM_CXXIME_KEYBOARD_STATE = WM_APP + 0x318;
// A key Windows keeps from input methods, from the thread key hook (TextService::
// _take_hooked_key): wParam the key, lParam a TextService::AltKeyEvent.
constexpr UINT WM_CXXIME_ALT_KEY = WM_APP + 0x319;
// The document focus came back to the composition after a gap (TextService::
// _resume_composition_after_focus_gap). The candidates are shown again outside the focus
// notification, where the document may be locked.
constexpr UINT WM_CXXIME_RESUME_COMPOSITION = WM_APP + 0x31A;
// Issue #56: the taskbar theme may have changed (TaskbarThemeWatcher, on a pool thread); wParam
// the subscription. The thread reads the theme again and redraws the taskbar icon if it changed.
constexpr UINT WM_CXXIME_THEME_CHANGED = WM_APP + 0x31B;
// Issue #128: look up the caret after a user language switch.
constexpr UINT WM_CXXIME_LANGUAGE_NOTICE = WM_APP + 0x31C;
// The skin's files are here (use_local_skin): the snapshot, of the same generation, has the package now; wParam the
// subscription.
constexpr UINT WM_CXXIME_LOCAL_SKIN = WM_APP + 0x31D;
constexpr UINT_PTR TIMER_CXXIME_INPUT_INDICATOR_REFRESH = 0xC317;
// A conversion mode change from outside is judged a moment later (TextService::
// _settle_conversion_change): restored by a focus change, or set by a program.
constexpr UINT_PTR TIMER_CXXIME_CONVERSION_SETTLE = 0xC318;
// Voice input: where the server's recording is (TextService::_poll_voice).
constexpr UINT_PTR TIMER_CXXIME_VOICE_POLL = 0xC319;
// A shortcut is held: long presses begin, missing key-ups are found
// (TextService::_tick_key_gestures).
constexpr UINT_PTR TIMER_CXXIME_KEY_GESTURE = 0xC31A;
// Issue #56: the taskbar theme is read again a moment after WM_CXXIME_THEME_CHANGED
// (TextService::_on_theme_recheck_timer).
constexpr UINT_PTR TIMER_CXXIME_THEME_RECHECK = 0xC31B;
// A popup drawn here waits for something, or for a window to stand over (TextService::_on_popup_timer).
constexpr UINT_PTR TIMER_CXXIME_POPUP_REFRESH = 0xC31C;
constexpr UINT_PTR TIMER_CXXIME_LANGUAGE_NOTICE = 0xC31D;

class ThemeChangeSource;

struct ConfigSnapshot {
    cxxime::ConfigGeneration generation;
    std::shared_ptr<const cxxime::Config> config;
    // Issue #62: Traditional Chinese's data is installed (cxxime::hant_ready), read with each
    // config: until then the menu does not offer Traditional.
    bool hant_ready = false;
    // Issue #76 S11: Traditional's built-in methods whose files are not installed
    // (cxxime::hant_methods_not_installed): the menu leaves them out.
    std::vector<std::string> hant_not_installed;
};

std::uint32_t allocate_config_subscription_id();
ConfigSnapshot subscribe_config_updates(HWND window, std::uint32_t subscription_id);
void unsubscribe_config_updates(HWND window, std::uint32_t subscription_id);
void shutdown_tsf_log_writer_if_no_config_subscribers();
ConfigSnapshot current_config_snapshot();
// This program's candidate window is drawn here, after subscribing: from now on the skin's files are asked for and the
// snapshots carry the package once they are here (local_skin.h).
void use_local_skin();

// Tests only: a control pipe other than the real one, and a theme change source other than the
// registry. Takes effect when the next first subscriber creates the coordinator; {} restores.
struct ConfigCoordinatorTestHooks {
    std::wstring control_pipe_name;
    std::function<std::unique_ptr<ThemeChangeSource>()> theme_change_source;
};
void set_config_coordinator_test_hooks(ConfigCoordinatorTestHooks hooks);

} // namespace cxxime_tsf

#endif // CXXIME_TSF_CONFIG_COORDINATOR_H_
