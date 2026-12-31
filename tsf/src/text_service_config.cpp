// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "text_service.h"

#include <cstdint>
#include <iterator>

#include <cxxime/candidate_window.h>

#include "config_coordinator.h"
#include "globals.h"

namespace {

constexpr wchar_t kConfigWindowClass[] = L"ZhiyiIME.Config.Dispatch";

// Issue #56: after a theme change the taskbar theme is read again 0.5 s, 2 s and 5 s later (each
// delay counts from the read before). The high-contrast state and its colour come from
// SystemParametersInfo / GetSysColor, which can settle after the registry value the watch saw
// (a high-contrast theme switch can take several seconds).
constexpr UINT kThemeRecheckDelaysMs[] = {500, 1500, 3000};

bool register_config_window_class(WNDPROC window_proc) {
    WNDCLASSEXW window_class = {};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = window_proc;
    window_class.hInstance = g_hInst;
    window_class.lpszClassName = kConfigWindowClass;
    if (RegisterClassExW(&window_class)) {
        return true;
    }
    return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

} // namespace

bool TextService::_start_config_updates() {
    if (_configWindow) {
        return true;
    }

    if (!register_config_window_class(_config_window_proc)) {
        _config = cxxime::Config();
        return false;
    }

    _configWindow = CreateWindowExW(0, kConfigWindowClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE,
                                    nullptr, g_hInst, this);
    if (!_configWindow) {
        _config = cxxime::Config();
        return false;
    }

    _configSubscriptionId = cxxime_tsf::allocate_config_subscription_id();
    cxxime_tsf::ConfigSnapshot snapshot =
        cxxime_tsf::subscribe_config_updates(_configWindow, _configSubscriptionId);
    if (_draws_candidate_window()) {
        cxxime_tsf::use_local_skin();
        snapshot = cxxime_tsf::current_config_snapshot();  // another thread's service may have it already
    }
    if (snapshot.config) {
        _configGeneration = snapshot.generation;
        _config = *snapshot.config;
    }
    _hantReady = snapshot.hant_ready;
    // Kept by the indicator for the button it makes when the service activates.
    _inputIndicator.set_menu_choices(
        cxxime_tsf::ime_menu_choices(_config, snapshot.hant_ready, snapshot.hant_not_installed));
    return true;
}

void TextService::_stop_config_updates() {
    if (!_configWindow) {
        _capsLockRefreshPending = false;
        cxxime_tsf::shutdown_tsf_log_writer_if_no_config_subscribers();
        return;
    }

    _config.skin_package.reset();  // its images go with the last service
    if (_localCandidateWindow) _localCandidateWindow->set_config(_config);
    _remove_translation_key_hook();
    cxxime_tsf::unsubscribe_config_updates(_configWindow, _configSubscriptionId);
    DestroyWindow(_configWindow);  // and its timers
    _configWindow = nullptr;
    _languageNotice = {};  // a posted placement message will no longer arrive
    _capsLockRefreshPending = false;
    _themeRecheckStep = 0;
    _configSubscriptionId = 0;
    _configGeneration = {};
}

void TextService::_apply_config_snapshot() {
    cxxime_tsf::ConfigSnapshot snapshot = cxxime_tsf::current_config_snapshot();
    if (!snapshot.config || snapshot.generation == _configGeneration) {
        return;
    }

    const bool memory_changed = _config.input_methods.memory_scope != snapshot.config->input_methods.memory_scope;
    const bool resources_changed = _hantReady != snapshot.hant_ready;
    _hantReady = snapshot.hant_ready;
    _configGeneration = snapshot.generation;
    _config = *snapshot.config;
    if (!_config.language_notice) _end_language_notice();
    _inputIndicator.set_menu_choices(
        cxxime_tsf::ime_menu_choices(_config, snapshot.hant_ready, snapshot.hant_not_installed));

    if (!_activated) {
        return;
    }

    _inputIndicator.set_menu_language(cxxime::ime_menu_uses_chinese(_config.ui_language));
    if ((memory_changed || resources_changed) && _inputFocused) _refresh_shared_status();
    _register_switch_keys();  // the switch keys may have changed
    _sync_host_compatibility_runtime();  // advanced.source2_ime_fix may have changed
    _reportedInputTarget.clear();  // input collection may have been turned on
    _report_input_target();
    if (_localCandidateWindow) {
        _localCandidateWindow->set_config(_config);
        // set_config does not touch the layout orientation; keep it in sync here too so a
        // settings change reaches an already-created local candidate window at once.
        _localCandidateWindow->set_layout(_config.layout);
    }

    _publish_ui_presentation();
    _update_state_poll_timer();
}

void TextService::_apply_local_skin() {
    const cxxime_tsf::ConfigSnapshot snapshot = cxxime_tsf::current_config_snapshot();
    // Of a newer configuration: its own message brings the skin along.
    if (!_activated || !snapshot.config || snapshot.generation != _configGeneration) return;
    _config.skin_package = snapshot.config->skin_package;
    if (_localCandidateWindow) {
        _localCandidateWindow->set_config(_config);
        _localCandidateWindow->set_layout(_config.layout);
    }
    _publish_ui_presentation();
}

void TextService::_on_taskbar_theme_changed() {
    // Every notification reads (two registry values and one SystemParametersInfo): one theme
    // switch posts a few. The queue is not drained here, so no other message is handled inside
    // this one.
    if (_activated) {
        _inputIndicator.refresh_theme(true);
    }
    // A new change starts the later reads again.
    _themeRecheckStep = 0;
    if (_configWindow) {
        SetTimer(_configWindow, cxxime_tsf::TIMER_CXXIME_THEME_RECHECK, kThemeRecheckDelaysMs[0],
                 nullptr);
    }
}

void TextService::_on_theme_recheck_timer() {
    if (_configWindow) {
        KillTimer(_configWindow, cxxime_tsf::TIMER_CXXIME_THEME_RECHECK);
    }
    if (_activated) {
        _inputIndicator.refresh_theme(true);
    }
    ++_themeRecheckStep;
    if (_configWindow && _themeRecheckStep < std::size(kThemeRecheckDelaysMs)) {
        SetTimer(_configWindow, cxxime_tsf::TIMER_CXXIME_THEME_RECHECK,
                 kThemeRecheckDelaysMs[_themeRecheckStep], nullptr);
    }
}

LRESULT CALLBACK TextService::_config_window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    TextService* service = reinterpret_cast<TextService*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lp);
        service = static_cast<TextService*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(service));
    }

    if (msg == cxxime_tsf::WM_CXXIME_CONFIG_CHANGED && service &&
        wp == static_cast<WPARAM>(service->_configSubscriptionId)) {
        service->_apply_config_snapshot();
        return 0;
    }
    if (msg == cxxime_tsf::WM_CXXIME_LOCAL_SKIN && service &&
        wp == static_cast<WPARAM>(service->_configSubscriptionId)) {
        service->_apply_local_skin();
        return 0;
    }
    if (msg == cxxime_tsf::WM_CXXIME_THEME_CHANGED && service &&
        wp == static_cast<WPARAM>(service->_configSubscriptionId)) {
        service->_on_taskbar_theme_changed();
        return 0;
    }
    if (msg == cxxime_tsf::WM_CXXIME_TRANSLATION_KEY && service) {
        service->_process_translation_key(static_cast<UINT>(wp), lp != 0);
        return 0;
    }
    if (msg == cxxime_tsf::WM_CXXIME_ALT_KEY && service) {
        service->_process_alt_key(static_cast<UINT>(wp), lp);
        return 0;
    }
    if (msg == cxxime_tsf::WM_CXXIME_UI_COMMAND && service) {
        service->_drain_ui_commands();
        return 0;
    }
    if (msg == cxxime_tsf::WM_CXXIME_REFRESH_CAPS_LOCK && service) {
        service->_capsLockRefreshPending = false;
        if (service->_activated && service->_inputFocused) {
            service->_refresh_caps_lock_on_focus("focus_deferred");
        }
        return 0;
    }
    if (msg == cxxime_tsf::WM_CXXIME_RESUME_COMPOSITION && service) {
        // Only while still typing in an input box: the focus on another document has ended the
        // composition, a new gap hides it again (a key since has shown them already, harmless).
        if (service->_activated && service->_inputFocused && service->_composing) {
            service->refresh_candidates_from_server();
        }
        return 0;
    }
    if (msg == cxxime_tsf::WM_CXXIME_LANGUAGE_NOTICE && service) {
        service->_place_language_notice();
        return 0;
    }
    if (msg == WM_TIMER && wp == cxxime_tsf::TIMER_CXXIME_LANGUAGE_NOTICE && service) {
        KillTimer(hwnd, cxxime_tsf::TIMER_CXXIME_LANGUAGE_NOTICE);
        const auto& notice = service->_languageNotice;
        if (notice.retries && !notice.shown && !notice.asked) service->_place_language_notice();
        return 0;
    }
    if (msg == cxxime_tsf::WM_CXXIME_KEYBOARD_STATE && service) {
        if (!service->_activated) return 0;
        if (wp != 0) service->_open_keyboard("switch_key");
        service->_apply_keyboard_state();
        return 0;
    }
    if (msg == WM_TIMER && wp == cxxime_tsf::TIMER_CXXIME_CONVERSION_SETTLE && service) {
        KillTimer(hwnd, cxxime_tsf::TIMER_CXXIME_CONVERSION_SETTLE);
        service->_settle_conversion_change();
        return 0;
    }
    if (msg == WM_TIMER && wp == cxxime_tsf::TIMER_CXXIME_THEME_RECHECK && service) {
        service->_on_theme_recheck_timer();
        return 0;
    }
    if (msg == WM_TIMER && wp == cxxime_tsf::TIMER_CXXIME_VOICE_POLL && service) {
        service->_poll_voice();
        return 0;
    }
    if (msg == WM_TIMER && wp == cxxime_tsf::TIMER_CXXIME_POPUP_REFRESH && service) {
        service->_on_popup_timer();
        return 0;
    }
    if (msg == WM_TIMER && wp == cxxime_tsf::TIMER_CXXIME_KEY_GESTURE && service) {
        service->_tick_key_gestures();
        return 0;
    }
    if (msg == WM_TIMER && wp == cxxime_tsf::TIMER_CXXIME_INPUT_INDICATOR_REFRESH && service) {
        KillTimer(hwnd, cxxime_tsf::TIMER_CXXIME_INPUT_INDICATOR_REFRESH);
        service->_inputIndicatorRefreshRetryActive = false;
        service->_refresh_input_indicator();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
