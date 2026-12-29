// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_TSF_INPUT_INDICATOR_CONTROLLER_H_
#define CXXIME_TSF_INPUT_INDICATOR_CONTROLLER_H_

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <windows.h>
#include <msctf.h>

#include <cxxime/config.h>
#include <cxxime/ime_menu.h>
#include <cxxime/popups/indicator_menu.h>
#include <cxxime/ipc_protocol.h>

#include "indicator_theme.h"

class CLangBarItemButton;

namespace cxxime_tsf {

// Issue #62: the menu's languages (the ones the switch keys cycle through, Traditional only once
// its data is installed) and each language's ticked methods, from the settings.
cxxime::ImeMenuChoices ime_menu_choices(const cxxime::Config& config, bool hant_ready,
                                        const std::vector<std::string>& hant_not_installed = {});

class InputIndicatorController {
public:
    using ToggleChineseCallback = std::function<void()>;
    using MenuCommandCallback = std::function<void(cxxime::ImeMenuCommand)>;
    using ShowMenuCallback = std::function<bool(cxxime::IndicatorMenuView)>;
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
    // Issue #62: the languages and methods the menu lists (kept across initialize).
    void set_menu_choices(const cxxime::ImeMenuChoices& choices);
    // F8: how the button gets the imported shuangpin scheme's name (kept across initialize).
    void set_scheme_name_callback(SchemeNameCallback callback);
    // Who shows the button's menu instead of Windows (kept across initialize); false: Windows is to.
    void set_show_menu_callback(ShowMenuCallback callback);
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
    ShowMenuCallback show_menu_callback_;
    SchemeNameCallback scheme_name_callback_;
    cxxime::ImeMenuChoices menu_choices_;
    RegistrationState registration_state_ = RegistrationState::kNotRegistered;
};

} // namespace cxxime_tsf

#endif // CXXIME_TSF_INPUT_INDICATOR_CONTROLLER_H_
