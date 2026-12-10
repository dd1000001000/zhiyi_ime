// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_TSF_INPUT_INDICATOR_CONTROLLER_H_
#define CXXIME_TSF_INPUT_INDICATOR_CONTROLLER_H_

#include <cstdint>
#include <functional>
#include <string>

#include <windows.h>
#include <msctf.h>

#include <cxxime/ime_menu.h>
#include <cxxime/ipc_protocol.h>

#include "indicator_theme.h"

class CLangBarItemButton;

namespace cxxime_tsf {

class InputIndicatorController {
public:
    using ToggleChineseCallback = std::function<void()>;
    using MenuCommandCallback = std::function<void(cxxime::ImeMenuCommand)>;
    using SchemeNameCallback = std::function<bool(std::wstring*, std::wstring*)>;

    InputIndicatorController();
    ~InputIndicatorController();

    InputIndicatorController(const InputIndicatorController&) = delete;
    InputIndicatorController& operator=(const InputIndicatorController&) = delete;

    bool initialize(ITfThreadMgr* thread_manager, TfClientId client_id,
                    const cxxime::ImeStatus& initial_status,
                    ToggleChineseCallback toggle_chinese_callback,
                    MenuCommandCallback menu_command_callback,
                    bool menu_chinese);
    void shutdown();
    void update_from_status(const cxxime::ImeStatus& status);
    void set_menu_language(bool chinese);
    // F8: how the button gets the imported shuangpin scheme's name (kept across initialize).
    void set_scheme_name_callback(SchemeNameCallback callback);
    bool reconcile_host_registration();
    // Issue #56: the taskbar theme may have changed (see CLangBarItemButton::refresh_theme).
    void refresh_theme(bool force_read);
    // How the button reads the theme and loads icons; takes effect at the next initialize.
    void set_icon_hooks(IndicatorIconHooks hooks);

private:
    enum class RegistrationState {
        kNotRegistered,
        kRegistered,
        kUnknown,
    };

    ITfThreadMgr* thread_manager_ = nullptr;
    CLangBarItemButton* button_ = nullptr;
    IndicatorIconHooks icon_hooks_;
    SchemeNameCallback scheme_name_callback_;
    RegistrationState registration_state_ = RegistrationState::kNotRegistered;
};

} // namespace cxxime_tsf

#endif // CXXIME_TSF_INPUT_INDICATOR_CONTROLLER_H_
