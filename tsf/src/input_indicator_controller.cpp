// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "input_indicator_controller.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include <cxxime/input_methods.h>
#include <cxxime/logging.h>

#include "language_bar.h"

namespace cxxime_tsf {
namespace {

std::vector<cxxime::ImeMenuCommand> method_commands(const std::vector<std::string>& ids) {
    std::vector<cxxime::ImeMenuCommand> commands;
    for (const std::string& id : ids) {
        if (id == "full") commands.push_back(cxxime::ImeMenuCommand::kPinyin);
        else if (id == "wubi") commands.push_back(cxxime::ImeMenuCommand::kWubi);
        else if (id == "shuangpin") commands.push_back(cxxime::ImeMenuCommand::kShuangpin);
        else if (id == "zhuyin") commands.push_back(cxxime::ImeMenuCommand::kZhuyin);
        else if (id == "jyutping") commands.push_back(cxxime::ImeMenuCommand::kJyutping);
        else if (id == "table:cangjie5") commands.push_back(cxxime::ImeMenuCommand::kCangjie5);
        else if (id == "table:cangjie3") commands.push_back(cxxime::ImeMenuCommand::kCangjie3);
        else if (id == "table:quick3") commands.push_back(cxxime::ImeMenuCommand::kQuick3);
        else if (id == "table:array30") commands.push_back(cxxime::ImeMenuCommand::kArray30);
        else if (id == "words") commands.push_back(cxxime::ImeMenuCommand::kEnglishWords);
        else if (id == "letters") commands.push_back(cxxime::ImeMenuCommand::kEnglishLetters);
    }
    return commands;
}

cxxime::ImeMenuCommand language_command(cxxime::Language language) {
    switch (language) {
    case cxxime::Language::kEnglish: return cxxime::ImeMenuCommand::kEnglish;
    case cxxime::Language::kHant: return cxxime::ImeMenuCommand::kTraditional;
    case cxxime::Language::kMixed: return cxxime::ImeMenuCommand::kMixedTyping;
    case cxxime::Language::kHans:
    default: return cxxime::ImeMenuCommand::kChinese;
    }
}

}  // namespace

cxxime::ImeMenuChoices ime_menu_choices(const cxxime::Config& config, bool hant_ready,
                                        const std::vector<std::string>& hant_not_installed) {
    cxxime::ImeMenuChoices choices;
    choices.languages.clear();
    for (cxxime::Language language : cxxime::usable_cycle(config, hant_ready)) {
        choices.languages.push_back(language_command(language));
    }
    const cxxime::InputMethodsConfig& methods = config.input_methods;
    // #150: separate from the ordered language cycle. ime_menu_items checks MIXED_READY.
    if (cxxime::mixed_wanted(config)) {
        choices.languages.push_back(cxxime::ImeMenuCommand::kMixedTyping);
    }
    choices.hans_methods = method_commands(methods.hans.methods);
    std::vector<std::string> hant;  // Traditional's ticked methods whose files are installed
    for (const std::string& id : methods.hant.methods) {
        if (std::find(hant_not_installed.begin(), hant_not_installed.end(), id) == hant_not_installed.end()) {
            hant.push_back(id);
        }
    }
    choices.hant_methods = method_commands(hant);
    // None of them installed: the server types full pinyin (usable_methods), so the menu shows it.
    if (choices.hant_methods.empty()) choices.hant_methods = {cxxime::ImeMenuCommand::kPinyin};
    choices.english_methods = method_commands(methods.en.methods);
    return choices;
}

InputIndicatorController::InputIndicatorController() = default;

InputIndicatorController::~InputIndicatorController() { shutdown(); }

bool InputIndicatorController::initialize(ITfThreadMgr* thread_manager, TfClientId client_id,
                                          const cxxime::ImeStatus& initial_status,
                                          ToggleChineseCallback toggle_chinese_callback,
                                          MenuCommandCallback menu_command_callback,
                                          bool menu_chinese) {
    shutdown();
    if (!thread_manager || client_id == TF_CLIENTID_NULL) {
        return false;
    }

    thread_manager_ = thread_manager;
    thread_manager_->AddRef();
    button_ = new CLangBarItemButton(client_id, GUID_LBI_INPUTMODE, icon_hooks_);
    button_->update_from_status(initial_status);
    button_->set_toggle_chinese_callback(std::move(toggle_chinese_callback));
    button_->set_menu_command_callback(std::move(menu_command_callback));
    button_->set_show_menu_callback(show_menu_callback_);
    button_->set_scheme_name_callback(scheme_name_callback_);
    button_->set_menu_language(menu_chinese);
    button_->set_menu_choices(menu_choices_);

    ITfLangBarItemMgr* manager = nullptr;
    const HRESULT query_hr =
        thread_manager_->QueryInterface(IID_ITfLangBarItemMgr, (void**)&manager);
    if (FAILED(query_hr)) {
        CXXIME_LOG(L"input_indicator event=query_manager result=0 hr=0x%08x", query_hr);
        return false;
    }
    const HRESULT add_hr = manager->AddItem(button_);
    manager->Release();
    registration_state_ =
        SUCCEEDED(add_hr) ? RegistrationState::kRegistered : RegistrationState::kNotRegistered;
    CXXIME_LOG(L"input_indicator event=register result=%d hr=0x%08x",
               registration_state_ == RegistrationState::kRegistered ? 1 : 0, add_hr);
    return registration_state_ == RegistrationState::kRegistered;
}

void InputIndicatorController::shutdown() {
    if (button_) {
        // The language bar manager may retain the item when RemoveItem fails.
        // Detach callbacks before releasing TextService-owned state.
        button_->set_toggle_chinese_callback({});
        button_->set_menu_command_callback({});
        button_->set_show_menu_callback({});
        button_->set_scheme_name_callback({});
    }
    if (thread_manager_ && button_) {
        ITfLangBarItemMgr* manager = nullptr;
        if (SUCCEEDED(thread_manager_->QueryInterface(IID_ITfLangBarItemMgr, (void**)&manager))) {
            const HRESULT remove_hr = manager->RemoveItem(button_);
            if (FAILED(remove_hr)) {
                CXXIME_LOG(L"input_indicator event=shutdown_remove result=0 hr=0x%08x",
                            remove_hr);
            }
            manager->Release();
        }
    }
    registration_state_ = RegistrationState::kNotRegistered;
    if (button_) {
        button_->Release();
        button_ = nullptr;
    }
    if (thread_manager_) {
        thread_manager_->Release();
        thread_manager_ = nullptr;
    }
}

void InputIndicatorController::update_from_status(const cxxime::ImeStatus& status) {
    if (button_) {
        button_->update_from_status(status);
    }
}

void InputIndicatorController::set_show_menu_callback(ShowMenuCallback callback) {
    show_menu_callback_ = std::move(callback);
    if (button_) button_->set_show_menu_callback(show_menu_callback_);
}

void InputIndicatorController::set_scheme_name_callback(SchemeNameCallback callback) {
    scheme_name_callback_ = std::move(callback);
    if (button_) button_->set_scheme_name_callback(scheme_name_callback_);
}

void InputIndicatorController::set_menu_language(bool chinese) {
    if (button_) {
        button_->set_menu_language(chinese);
    }
}

void InputIndicatorController::set_menu_choices(const cxxime::ImeMenuChoices& choices) {
    menu_choices_ = choices;
    if (button_) button_->set_menu_choices(menu_choices_);
}

void InputIndicatorController::refresh_theme(bool force_read) {
    if (button_) {
        button_->refresh_theme(force_read);
    }
}

void InputIndicatorController::set_icon_hooks(IndicatorIconHooks hooks) {
    icon_hooks_ = std::move(hooks);
}

bool InputIndicatorController::reconcile_host_registration() {
    if (!thread_manager_ || !button_) {
        return false;
    }

    ITfLangBarItemMgr* manager = nullptr;
    const HRESULT query_hr =
        thread_manager_->QueryInterface(IID_ITfLangBarItemMgr, (void**)&manager);
    if (FAILED(query_hr)) {
        CXXIME_LOG(L"input_indicator event=reconcile_query result=0 hr=0x%08x", query_hr);
        return false;
    }

    bool remove_succeeded = true;
    if (registration_state_ != RegistrationState::kNotRegistered) {
        const HRESULT remove_hr = manager->RemoveItem(button_);
        if (FAILED(remove_hr)) {
            registration_state_ = RegistrationState::kUnknown;
            remove_succeeded = false;
            CXXIME_LOG(L"input_indicator event=reconcile_remove result=0 hr=0x%08x", remove_hr);
        } else {
            registration_state_ = RegistrationState::kNotRegistered;
        }
    }
    const HRESULT add_hr = manager->AddItem(button_);
    manager->Release();
    if (FAILED(add_hr)) {
        registration_state_ =
            remove_succeeded ? RegistrationState::kNotRegistered : RegistrationState::kUnknown;
        button_->notify_full_update();
        CXXIME_LOG(L"input_indicator event=reconcile result=0 hr=0x%08x", add_hr);
        return false;
    }

    registration_state_ = RegistrationState::kRegistered;
    button_->notify_full_update();
    CXXIME_LOG(L"%s", L"input_indicator event=reconcile result=1");
    return true;
}

} // namespace cxxime_tsf
