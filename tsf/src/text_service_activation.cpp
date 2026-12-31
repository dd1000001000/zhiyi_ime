// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "text_service.h"
#include "text_before_caret.h"

#include <algorithm>
#include <chrono>
#include <iterator>
#include <new>

#include <cxxime/context_budget.h>
#include <cxxime/logging.h>
#include <cxxime/model_provider.h>
#include <cxxime/settings_launcher.h>
#include <cxxime/tsf_factory.h>

#include "about_dialog.h"
#include "config_coordinator.h"
#include "display_attribute.h"
#include "globals.h"
#include "host_compatibility/host_classification_compatibility.h"
#include "tsf_activation.h"
#include "tsf_imm_mode.h"
#include "tsf_ui_element_observer.h"

void TextService::_apply_method_answer(const cxxime::IPCResponse& response) {
    if (response.commit_text[0] == '\0') {
        _sync_ime_status(response.ime_status);
        return;
    }
    ITfContext* context = _current_edit_context_for_composition();
    BOOL eaten = FALSE;
    _apply_engine_response(context, response, &eaten);
    if (context) context->Release();
}

// The taskbar indicator's menu (cxxime::ime_menu_items).
void TextService::_handle_ime_menu_command(cxxime::ImeMenuCommand command) {
    cxxime::ImeStatus status;
    {
        std::lock_guard<std::mutex> lock(_lastImeStatusMutex);
        status = _lastImeStatus;
    }
    cxxime::IPCResponse response = {};
    auto apply_status = [&](bool sent) {
        if (sent && response.status == cxxime::IPCStatus::OK) _apply_method_answer(response);
    };
    // The state is shared by every program and may have changed in another one: the server's
    // current state decides what a choice changes.
    const bool state_command = command != cxxime::ImeMenuCommand::kDictionary &&
                               command != cxxime::ImeMenuCommand::kSettings &&
                               command != cxxime::ImeMenuCommand::kAbout &&
                               command != cxxime::ImeMenuCommand::kExit;
    if (state_command && _ensure_ipc_session() && _client.get_status(_sessionId, response) &&
        response.status == cxxime::IPCStatus::OK) {
        status = response.ime_status;
        _sync_ime_status(status);
    }
    response = {};
    auto switch_mode = [&](cxxime::InputMode mode) {
        if (status.input_mode == mode &&
            (mode != cxxime::InputMode::WUBI || _config.input_methods.memory_scope != "app")) return true;
        response = {};
        const bool sent = _ensure_ipc_session() &&
                          _client.switch_input_mode(_sessionId, mode, response, _app_language_flags());
        apply_status(sent);
        return sent && response.status == cxxime::IPCStatus::OK;
    };
    auto set_style = [&](bool english_style, bool value) {
        response = {};
        apply_status(_ensure_ipc_session() &&
                     _client.set_input_style(_sessionId, english_style, value, response, _app_language_flags()));
    };
    auto set_pinyin_style = [&](cxxime::PinyinStyle style) {
        response = {};
        apply_status(_ensure_ipc_session() &&
                     _client.set_pinyin_style(_sessionId, style, response, _app_language_flags()));
    };

    switch (command) {
    case cxxime::ImeMenuCommand::kChinese:
    case cxxime::ImeMenuCommand::kEnglish:
    case cxxime::ImeMenuCommand::kTraditional:
    case cxxime::ImeMenuCommand::kMixedTyping: {
        // Closed by a program or a hotkey, shown as English: a choice opens it again.
        if (!_keyboardOpen) _open_keyboard_by_user("menu");
        // In app mode a missing dictionary may be hiding an earlier selection.
        // Only the server can distinguish that case from reselecting the same item.
        if (cxxime::ime_status_language(status) == command && _config.input_methods.memory_scope != "app") break;
        cxxime::LanguageCommand language = cxxime::LanguageCommand::kSimplified;
        if (command == cxxime::ImeMenuCommand::kEnglish) {
            language = cxxime::LanguageCommand::kEnglish;
        } else if (command == cxxime::ImeMenuCommand::kTraditional) {
            language = cxxime::LanguageCommand::kTraditional;
        } else if (command == cxxime::ImeMenuCommand::kMixedTyping) {
            language = cxxime::LanguageCommand::kMixedTyping;
        }
        // Like a switch key: an open composition is committed as typed.
        if (_ensure_ipc_session() && _client.set_language(_sessionId, language, response, _app_language_flags()) &&
            response.status == cxxime::IPCStatus::OK) {
            ITfContext* context = _current_edit_context_for_composition();
            BOOL eaten = FALSE;
            _apply_engine_response(context, response, &eaten);
            if (context) context->Release();
        }
        break;
    }
    case cxxime::ImeMenuCommand::kPinyin:
    case cxxime::ImeMenuCommand::kShuangpin:
        if (switch_mode(cxxime::InputMode::PINYIN)) {
            set_pinyin_style(command == cxxime::ImeMenuCommand::kPinyin
                                 ? cxxime::PinyinStyle::kFull
                                 : cxxime::PinyinStyle::kShuangpin);
        }
        break;
    case cxxime::ImeMenuCommand::kWubi:
    case cxxime::ImeMenuCommand::kCangjie5:
    case cxxime::ImeMenuCommand::kCangjie3:
    case cxxime::ImeMenuCommand::kQuick3:
    case cxxime::ImeMenuCommand::kArray30:
        // Simplified's Wubi is its mode; Traditional's tables are its methods (issue #76 S11).
        if (command == cxxime::ImeMenuCommand::kWubi && !status.traditional()) {
            switch_mode(cxxime::InputMode::WUBI);
            break;
        }
        response = {};
        apply_status(_ensure_ipc_session() &&
                     _client.set_traditional_table(_sessionId, cxxime::ime_menu_table_number(command),
                                                   response, _app_language_flags()));
        break;
    case cxxime::ImeMenuCommand::kZhuyin:
    case cxxime::ImeMenuCommand::kJyutping:
        // Traditional's methods (issue #62 Z7 / J4): the server sets the mode with the method.
        response = {};
        apply_status(_ensure_ipc_session() &&
                     _client.set_traditional_method(_sessionId, command == cxxime::ImeMenuCommand::kZhuyin,
                                                    response, _app_language_flags()));
        break;
    case cxxime::ImeMenuCommand::kMixed:
        switch_mode(cxxime::InputMode::MIXED);
        break;
    case cxxime::ImeMenuCommand::kEnglishWords:
    case cxxime::ImeMenuCommand::kEnglishLetters: {
        // A choice of one, as the punctuation below.
        const bool words = command == cxxime::ImeMenuCommand::kEnglishWords;
        if (words != status.english_words() || _config.input_methods.memory_scope == "app") set_style(true, words);
        break;
    }
    case cxxime::ImeMenuCommand::kChinesePunct:
    case cxxime::ImeMenuCommand::kEnglishPunct:
        // A choice of one: the chosen item only switches when it is not already set.
        if ((command == cxxime::ImeMenuCommand::kChinesePunct) != status.chinese_punct()) {
            apply_status(_ensure_ipc_session() && _client.toggle_punct(_sessionId, response, _app_language_flags()));
        }
        break;
    case cxxime::ImeMenuCommand::kHalfShape:
    case cxxime::ImeMenuCommand::kFullShape:
        if ((command == cxxime::ImeMenuCommand::kFullShape) != status.full_shape()) {
            apply_status(_ensure_ipc_session() && _client.toggle_shape(_sessionId, response, _app_language_flags()));
        }
        break;
    case cxxime::ImeMenuCommand::kAbout:
        if (!is_immersive_mode()) {
            show_about_dialog();
            break;
        }
        // Not a dialog inside the search box, whose thread would wait for it: the About page of Settings.
        [[fallthrough]];
    case cxxime::ImeMenuCommand::kDictionary:
    case cxxime::ImeMenuCommand::kSettings: {
        const cxxime::SettingsPanel panel =
            command == cxxime::ImeMenuCommand::kDictionary ? cxxime::SettingsPanel::kDictionary
            : command == cxxime::ImeMenuCommand::kAbout    ? cxxime::SettingsPanel::kAbout
                                                           : cxxime::SettingsPanel::kInput;
        // The server opens settings (outside this program's sandbox); without a server (after
        // Exit, or startup.autostart off) this program does, and settings starts the server.
        // The menu click made this app the foreground one; the server and the settings program
        // are background processes, so pass the right to bring a window forward on to them
        // (otherwise the settings window opens behind this app).
        AllowSetForegroundWindow(ASFW_ANY);
        if ((!_ensure_ipc_session() || !_client.open_settings(_sessionId, panel)) &&
            !cxxime::open_settings(panel)) {
            CXXIME_LOG(L"%s", L"settings_request source=tsf result=0");
        }
        break;
    }
    case cxxime::ImeMenuCommand::kExit:
        if (_ensure_ipc_session() && _client.exit_server(_sessionId)) {
            _client.disconnect();
            _sessionId = 0;
        } else {
            CXXIME_LOG(L"%s", L"exit_request source=tsf result=0");
        }
        break;
    }
}

void TextService::_sync_host_compatibility_runtime() {
    if ((_activateFlags & TF_TMF_UIELEMENTENABLEDONLY) != 0 &&
        _config.advanced.source2_ime_fix) {
        _start_host_compatibility_runtime();
    } else {
        _stop_host_compatibility_runtime();  // puts the game's own code back
    }
}

void TextService::_start_host_compatibility_runtime() {
    if (_hostCompatibilityRuntimeActive) {
        return;
    }

    cxxime_tsf::activate_host_classification_compatibility();
    cxxime_tsf::start_host_trace_runtime(
        cxxime_tsf::host_classification_compatibility_snapshot());
    _hostCompatibilityRuntimeActive = true;
}

void TextService::_stop_host_compatibility_runtime() {
    if (!_hostCompatibilityRuntimeActive) {
        return;
    }

    const cxxime_tsf::HostClassificationCompatibilitySnapshot snapshot =
        cxxime_tsf::deactivate_host_classification_compatibility();
    cxxime_tsf::stop_host_trace_runtime(snapshot);
    _hostCompatibilityRuntimeActive = false;
}

void TextService::_sync_conversion_mode_compartment(
    const cxxime::ImeStatus& status) {
    if (!_threadMgr || _clientId == TF_CLIENTID_NULL) {
        return;
    }

    ITfCompartmentMgr* compartment_mgr = nullptr;
    HRESULT hr = _threadMgr->QueryInterface(
        IID_ITfCompartmentMgr, reinterpret_cast<void**>(&compartment_mgr));
    if (FAILED(hr) || !compartment_mgr) {
        return;
    }

    ITfCompartment* compartment = nullptr;
    hr = compartment_mgr->GetCompartment(
        GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION, &compartment);
    compartment_mgr->Release();
    if (FAILED(hr) || !compartment) {
        return;
    }

    DWORD conversion_mode = 0;
    VARIANT current = {};
    VariantInit(&current);
    const HRESULT get_value_hr = compartment->GetValue(&current);
    if (SUCCEEDED(get_value_hr)) {
        if (current.vt == VT_I4 || current.vt == VT_INT) {
            conversion_mode = static_cast<DWORD>(current.lVal);
        } else if (current.vt == VT_UI4 || current.vt == VT_UINT) {
            conversion_mode = current.ulVal;
        }
    }
    VariantClear(&current);

    constexpr DWORD kChineseMode =
        TF_CONVERSIONMODE_NATIVE | TF_CONVERSIONMODE_SYMBOL;
    DWORD requested_mode = conversion_mode;
    if (status.chinese_mode()) {
        requested_mode |= kChineseMode;
    } else {
        requested_mode &= ~kChineseMode;
    }

    const bool set_attempted = requested_mode != conversion_mode;
    HRESULT set_value_hr = S_FALSE;
    if (set_attempted) {
        VARIANT next = {};
        VariantInit(&next);
        next.vt = VT_I4;
        next.lVal = static_cast<LONG>(requested_mode);
        _writingConversionCompartment = true;
        set_value_hr = compartment->SetValue(_clientId, &next);
        _writingConversionCompartment = false;
        CXXIME_LOG(L"sync_conversion_mode: chinese=%d, mode=0x%08x->0x%08x, hr=0x%08x",
                   status.chinese_mode() ? 1 : 0, conversion_mode,
                   requested_mode, set_value_hr);
        VariantClear(&next);
    }
    cxxime_tsf::trace_conversion_compartment(
        status.chinese_mode(), get_value_hr, conversion_mode, requested_mode,
        set_attempted, set_value_hr);
    compartment->Release();
}

HRESULT TextService::_initialize_required_activation_sinks() {
    cxxime_tsf::trace_activation_step("activate", "begin", S_OK, true);

    const auto fail_activation = [this](HRESULT result, bool key_sink_registered) {
        if (key_sink_registered) {
            _unregister_key_event_sink();
        }
        _unregister_thread_sinks();
        _threadMgr->Release();
        _threadMgr = nullptr;
        _clientId = TF_CLIENTID_NULL;
        cxxime_tsf::trace_activation_step("activate", "failed", result, true);
        return result;
    };

    cxxime_tsf::trace_activation_step("thread_mgr_event_sink", "attempt", S_OK, true);
    const HRESULT thread_mgr_hr = _register_thread_mgr_event_sink();
    cxxime_tsf::trace_activation_step("thread_mgr_event_sink", "complete", thread_mgr_hr,
                                            true);
    if (FAILED(thread_mgr_hr)) {
        return fail_activation(thread_mgr_hr, false);
    }

    cxxime_tsf::trace_activation_step("key_event_sink", "attempt", S_OK, true);
    const HRESULT key_event_sink_hr = _register_key_event_sink();
    cxxime_tsf::trace_activation_step("key_event_sink", "complete", key_event_sink_hr, true);
    if (FAILED(key_event_sink_hr)) {
        return fail_activation(key_event_sink_hr, false);
    }

    cxxime_tsf::trace_activation_step("thread_focus_sink", "attempt", S_OK, true);
    const HRESULT thread_focus_hr = _register_thread_focus_sink();
    cxxime_tsf::trace_activation_step("thread_focus_sink", "complete", thread_focus_hr, true);
    cxxime_tsf::trace_thread_sinks("advise", S_OK, true, thread_focus_hr,
                                         _dwThreadFocusCookie, true, thread_mgr_hr,
                                         _dwThreadMgrEventCookie);
    if (FAILED(thread_focus_hr)) {
        return fail_activation(thread_focus_hr, true);
    }

    return S_OK;
}

void TextService::_initialize_optional_activation_services() {
    cxxime_tsf::trace_activation_step("ui_element_observer", "attempt", S_OK, false);
    cxxime_tsf::start_ui_element_observer(_threadMgr, _activateFlags);
    cxxime_tsf::trace_activation_step("ui_element_observer", "complete", S_OK, false);

    cxxime_tsf::trace_activation_step("display_attribute", "attempt", S_OK, false);
    const HRESULT display_attribute_hr = _register_display_attribute_atom() ? S_OK : E_FAIL;
    cxxime_tsf::trace_activation_step("display_attribute", "complete", display_attribute_hr,
                                            false);

    _register_switch_keys();

    // Issue #62: the language this profile runs under, now and after a switch between our
    // Chinese profiles that keeps this instance active.
    _read_active_profile_langid();
    _register_profile_activation_sink();

    cxxime_tsf::trace_activation_step("conversion_sink", "attempt", S_OK, false);
    _register_conversion_compartment_sink();
    _register_open_close_compartment_sink();
    _keyboardOpen = false;  // opened here, whatever the thread had
    _open_keyboard("activate");
    cxxime_tsf::trace_activation_step("conversion_sink", "complete", S_OK, false);
}

void TextService::_synchronize_activation_focus() {
    if (_synchronize_effective_edit_target_from_thread_mgr("activate_complete")) {
        _focus_input_session("activate_complete");
    }

    cxxime_tsf::trace_activation_step("activate", "complete", S_OK, true);
}

HRESULT TextService::_register_thread_mgr_event_sink() {
    ITfSource* source = nullptr;
    const HRESULT source_hr =
        _threadMgr ? _threadMgr->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source))
                   : E_POINTER;
    if (FAILED(source_hr) || !source) {
        return FAILED(source_hr) ? source_hr : E_NOINTERFACE;
    }

    const HRESULT result =
        source->AdviseSink(IID_ITfThreadMgrEventSink, static_cast<ITfThreadMgrEventSink*>(this),
                           &_dwThreadMgrEventCookie);
    source->Release();
    return result;
}

HRESULT TextService::_register_thread_focus_sink() {
    ITfSource* source = nullptr;
    const HRESULT source_hr =
        _threadMgr ? _threadMgr->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source))
                   : E_POINTER;
    if (FAILED(source_hr) || !source) {
        return FAILED(source_hr) ? source_hr : E_NOINTERFACE;
    }

    const HRESULT result = source->AdviseSink(
        IID_ITfThreadFocusSink, static_cast<ITfThreadFocusSink*>(this), &_dwThreadFocusCookie);
    source->Release();
    return result;
}

HRESULT TextService::_register_profile_activation_sink() {
    ITfSource* source = nullptr;
    const HRESULT source_hr =
        _threadMgr ? _threadMgr->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source))
                   : E_POINTER;
    if (FAILED(source_hr) || !source) {
        return FAILED(source_hr) ? source_hr : E_NOINTERFACE;
    }

    const HRESULT result = source->AdviseSink(
        IID_ITfInputProcessorProfileActivationSink,
        static_cast<ITfInputProcessorProfileActivationSink*>(this), &_dwProfileActivationCookie);
    source->Release();
    if (FAILED(result)) {
        _dwProfileActivationCookie = TF_INVALID_COOKIE;
    }
    return result;
}

void TextService::_unregister_profile_activation_sink() {
    if (_threadMgr && _dwProfileActivationCookie != TF_INVALID_COOKIE) {
        ITfSource* source = nullptr;
        if (SUCCEEDED(_threadMgr->QueryInterface(IID_ITfSource,
                                                 reinterpret_cast<void**>(&source))) &&
            source) {
            source->UnadviseSink(_dwProfileActivationCookie);
            source->Release();
        }
    }
    _dwProfileActivationCookie = TF_INVALID_COOKIE;
}

void TextService::_read_active_profile_langid() {
    _profileLangId = cxxime::kTextServiceLanguageId;
    ITfInputProcessorProfileMgr* profile_mgr = nullptr;
    if (FAILED(CoCreateInstance(CLSID_TF_InputProcessorProfiles, nullptr, CLSCTX_INPROC_SERVER,
                                IID_ITfInputProcessorProfileMgr,
                                reinterpret_cast<void**>(&profile_mgr))) ||
        !profile_mgr) {
        return;
    }
    TF_INPUTPROCESSORPROFILE profile = {};
    if (SUCCEEDED(profile_mgr->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD, &profile)) &&
        IsEqualCLSID(profile.clsid, c_clsidTextService) &&
        cxxime::is_text_service_language(profile.langid)) {
        _profileLangId = profile.langid;
    }
    profile_mgr->Release();
    CXXIME_LOG(L"profile_langid event=activate langid=0x%04x", _profileLangId);
}

STDMETHODIMP TextService::OnActivated(DWORD dwProfileType,
                                      LANGID langid,
                                      REFCLSID clsid,
                                      REFGUID /*catid*/,
                                      REFGUID /*guidProfile*/,
                                      HKL /*hkl*/,
                                      DWORD dwFlags) {
    if (dwProfileType == TF_PROFILETYPE_INPUTPROCESSOR &&
        (dwFlags & TF_IPSINK_FLAG_ACTIVE) != 0 && IsEqualCLSID(clsid, c_clsidTextService) &&
        cxxime::is_text_service_language(langid) && langid != _profileLangId) {
        _profileLangId = langid;
        CXXIME_LOG(L"profile_langid event=switch langid=0x%04x", _profileLangId);
    }
    return S_OK;
}

void TextService::_unregister_thread_sinks() {
    if (!_threadMgr) {
        _dwThreadFocusCookie = TF_INVALID_COOKIE;
        _dwThreadMgrEventCookie = TF_INVALID_COOKIE;
        return;
    }

    ITfSource* source = nullptr;
    const DWORD thread_focus_cookie = _dwThreadFocusCookie;
    const DWORD thread_mgr_cookie = _dwThreadMgrEventCookie;
    const HRESULT source_hr = _threadMgr->QueryInterface(
        IID_ITfSource, reinterpret_cast<void**>(&source));
    HRESULT thread_focus_hr = E_NOINTERFACE;
    HRESULT thread_mgr_hr = E_NOINTERFACE;
    bool thread_focus_attempted = false;
    bool thread_mgr_attempted = false;
    if (SUCCEEDED(source_hr) && source) {
        if (thread_focus_cookie != TF_INVALID_COOKIE) {
            thread_focus_attempted = true;
            thread_focus_hr = source->UnadviseSink(thread_focus_cookie);
        }
        if (thread_mgr_cookie != TF_INVALID_COOKIE) {
            thread_mgr_attempted = true;
            thread_mgr_hr = source->UnadviseSink(thread_mgr_cookie);
        }
        source->Release();
    }
    cxxime_tsf::trace_thread_sinks(
        "unadvise", source_hr,
        thread_focus_attempted, thread_focus_hr, thread_focus_cookie,
        thread_mgr_attempted, thread_mgr_hr, thread_mgr_cookie);
    _dwThreadFocusCookie = TF_INVALID_COOKIE;
    _dwThreadMgrEventCookie = TF_INVALID_COOKIE;
}

HRESULT TextService::_register_key_event_sink() {
    if (!_threadMgr)
        return E_FAIL;

    ITfKeystrokeMgr* pKeystrokeMgr = nullptr;
    if (FAILED(_threadMgr->QueryInterface(IID_ITfKeystrokeMgr, (void**)&pKeystrokeMgr)))
        return E_FAIL;

    HRESULT hr = pKeystrokeMgr->AdviseKeyEventSink(_clientId, static_cast<ITfKeyEventSink*>(this), TRUE);
    pKeystrokeMgr->Release();
    return hr;
}

HRESULT TextService::_unregister_key_event_sink() {
    if (!_threadMgr)
        return E_FAIL;

    ITfKeystrokeMgr* pKeystrokeMgr = nullptr;
    if (FAILED(_threadMgr->QueryInterface(IID_ITfKeystrokeMgr, (void**)&pKeystrokeMgr)))
        return E_FAIL;

    HRESULT hr = pKeystrokeMgr->UnadviseKeyEventSink(_clientId);
    pKeystrokeMgr->Release();
    return hr;
}

namespace {

std::string utf8_of(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                         nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>((std::max)(size, 0)), '\0');
    if (size > 0) {
        WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(),
                            size, nullptr, nullptr);
    }
    return out;
}

}  // namespace

uint64_t TextService::_app_language_flags() {
    if (_config.input_methods.memory_scope != "app") return 0;
    com_ptr<ITfDocumentMgr> document;
    com_ptr<ITfContext> context;
    if (!_threadMgr || FAILED(_threadMgr->GetFocus(&document)) || !document ||
        FAILED(document->GetTop(&context)) || !_context_matches_effective_edit_target(context.Get()) ||
        !_context_allows_input(context.Get())) return 0;
    // A reused document can move into a password field before the first
    // keystroke. Ask for privacy only. No scope or a refused read is fine.
    const auto generation = _uiTargetGeneration;
    bool asked = false, ordinary = false;
    const auto scope = read_text_before_caret(context.Get(), _clientId, 0, nullptr, &asked, 0, nullptr, &ordinary);
    if (scope == TextBeforeCaret::kPrivate) return cxxime::kAppLanguagePrivate;
    // The first switch here can precede the first letter. Lift the previous
    // box's privacy flag exactly as a successful context read would.
    if (_contextReportedPrivate && asked && generation == _uiTargetGeneration &&
        _context_matches_effective_edit_target(context.Get()) &&
        _client.set_context(_sessionId, {}, cxxime::kContextNewInputBox)) {
        _contextReportedPrivate = false;
    }
    return 0;
}

void TextService::_report_input_target() {
    if (!_collects_input() || !_sessionId) {
        _reportedInputTarget.clear();
        return;
    }
    wchar_t module[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, module, MAX_PATH);
    std::wstring app = module;
    const size_t slash = app.find_last_of(L"\\/");
    if (slash != std::wstring::npos) app.erase(0, slash + 1);
    wchar_t title[256] = {};
    if (HWND window = GetForegroundWindow()) {
        GetWindowTextW(window, title, static_cast<int>(std::size(title)));
    }
    const std::wstring target = app + L"\n" + title;
    if (target == _reportedInputTarget) return;
    if (_client.set_input_target(_sessionId, utf8_of(app), utf8_of(title))) {
        _reportedInputTarget = target;
    }
}

// The context alone does not tell input boxes apart where the IMM layer serves several edit windows of a thread with one
// context: the focused window does.
uintptr_t TextService::input_box_of(ITfContext* context) {
    return reinterpret_cast<uintptr_t>(context) ^ (reinterpret_cast<uintptr_t>(GetFocus()) << 1);
}

TextBeforeCaret TextService::_send_text_before_caret(ITfContext* context, bool* asked, std::wstring* read_text,
                                                     size_t after_units) {
    if (asked) *asked = false;
    if (read_text) read_text->clear();
    if (!_sessionId || !context) return TextBeforeCaret::kUnavailable;
    // F4: the most any running role uses (a plugin its number, the built-in model up to its cap), at most
    // 1024 UTF-16 units; 0 still asks whether the box is private (context_budget.h).
    size_t max_units = static_cast<size_t>(cxxime::context_read_units(_config));
    // 高级模型 also gets the text after the caret; 混输 has numbers of its own.
    after_units = (std::max)(after_units, static_cast<size_t>(cxxime::uni_after_units(_config)));
    if (_mixed_typing()) {
        // The engine's own words read the text too, however little the user's own model gets.
        max_units = (std::max)({max_units, static_cast<size_t>(cxxime::convert_chars(_config)),
                                static_cast<size_t>((std::max)(_config.mixed.before_chars, 0))});
        after_units = (std::max)(after_units, static_cast<size_t>(_config.mixed.after_chars));
    }
    std::wstring text;
    std::wstring after;
    bool box_asked = false;
    bool ordinary = false;
    const TextBeforeCaret read = read_text_before_caret(
        context, _clientId, max_units, &text, &box_asked, after_units, &after,
        _config.input_methods.memory_scope == "app" ? &ordinary : nullptr);
    if (asked) *asked = box_asked;
    uint32_t flags = 0;
    const uintptr_t target = input_box_of(context);
    if (target != _contextReadTarget) {
        flags |= cxxime::kContextNewInputBox;
        _contextReadTarget = target;
    }
    if (read == TextBeforeCaret::kPrivate) text.clear();  // a password: no context at all
    if (read_text && read == TextBeforeCaret::kRead) *read_text = text;
    if (read != TextBeforeCaret::kUnavailable) flags |= cxxime::kContextTextRead;
    if (read == TextBeforeCaret::kPrivate) flags |= cxxime::kContextPrivate;
    // Asked and not private (an IMM box, or 0 units: no text is read) after the server last heard of a
    // private box in this target (a password field of the same page, or a fail-closed guess): lift it.
    if (read == TextBeforeCaret::kUnavailable && box_asked && _contextReportedPrivate) {
        flags |= cxxime::kContextNewInputBox;
    }
    // F4 §3.1: how long the read took since the key came (R1: a program slow at 1024 units is to be capped).
    const long long read_us = std::chrono::duration_cast<std::chrono::microseconds>(
                                  std::chrono::steady_clock::now() - _key_event_start)
                                  .count();
    char line[160];
    snprintf(line, sizeof(line), "[ZhiyiIME] context: %s, %u chars of %u, %lld us%s\n",
             read == TextBeforeCaret::kRead ? "read" : read == TextBeforeCaret::kPrivate ? "private" : "unavailable",
             static_cast<unsigned>(text.size()), static_cast<unsigned>(max_units), read_us,
             (flags & cxxime::kContextNewInputBox) ? ", new input box" : "");
    OutputDebugStringA(line);  // lengths only, never the text
    const std::string sent = utf8_of(text);
    if (flags != 0) {
        _client.set_context(_sessionId, sent, flags);
        _contextReportedPrivate = (flags & cxxime::kContextPrivate) != 0;
    }
    // SET_CONTEXT forgot the last one; without it the last one, of an earlier place, is taken back here. Nothing after
    // the caret of a private box is ever read.
    if (!after.empty() || (flags == 0 && _textAfterCaretSent)) _client.set_text_after_caret(_sessionId, utf8_of(after));
    _textAfterCaretSent = !after.empty();
    // Should this word move to another session: every box is new to that one, and this one stays private.
    _typedKeys.keep_context(sent, cxxime::kContextNewInputBox | (flags & cxxime::kContextTextRead) |
                                      (_contextReportedPrivate ? cxxime::kContextPrivate : 0));
    return read;
}

void TextService::_report_private_box(ITfContext* context) {
    bool asked = false;
    bool ordinary = false;
    const bool is_private = read_text_before_caret(
        context, _clientId, 0, nullptr, &asked, 0, nullptr,
        _config.input_methods.memory_scope == "app" ? &ordinary : nullptr) == TextBeforeCaret::kPrivate;
    if (!asked) return;
    const uint32_t flags = cxxime::kContextNewInputBox | (is_private ? cxxime::kContextPrivate : 0);
    if (is_private != _contextReportedPrivate) {
        _client.set_context(_sessionId, {}, flags);
        _contextReportedPrivate = is_private;
    }
    _typedKeys.keep_context(std::string(), flags);  // for a new session, as above
}

void TextService::_report_box_for_voice() {
    // 10.2 rule 5 (voice_service.cc): the server lets a voice plugin hear the box it last heard of, and
    // only a typed key reports one; the voice key types nothing. Ask the box in focus now.
    ITfContext* context = _current_edit_context_for_composition();
    bool asked = false;
    const TextBeforeCaret read =
        context ? _send_text_before_caret(context, &asked) : TextBeforeCaret::kUnavailable;
    _typedKeys.clear();  // no word begins with the voice key: its context is not kept
    // kUnavailable after the box was asked (an IMM box, or every context number 0: only the input scope
    // is asked) is a box known not to be private. A box that could not be asked at all counts as private
    // for a voice plugin (fail closed). The next read in it then counts as a new box (kContextNewInputBox), so the next key
    // that reaches it lifts this again instead of the guess sticking to the box.
    if (read == TextBeforeCaret::kUnavailable && !asked && cxxime::voice_plugin_chosen(_config)) {
        _client.set_context(_sessionId, std::string(), cxxime::kContextPrivate);
        _contextReportedPrivate = true;
        _contextReadTarget = 0;
    }
    if (context) context->Release();
}

void TextService::_register_switch_keys() {
    const bool mixed_held = _keyGestures.owner(_mixedShortcut.virtual_key) == kMixedKeySlot;
    const auto previous = _mixedShortcut;
    _unregister_switch_keys();
    _configure_key_gestures();  // the shortcuts as read (also with no keystroke manager)
    if (mixed_held && _mixedShortcut == previous) {
        // A settings refresh during a press must not turn auto-repeat into a new toggle.
        // Restore the tracker's down state without running the press again.
        _keyGestures.key(previous.virtual_key, false, previous.modifiers, _composing, GetTickCount64());
        _update_key_gesture_timer();
    }
    _update_key_hook();
    if (!_threadMgr) return;
    ITfKeystrokeMgr* keystroke_mgr = nullptr;
    if (FAILED(_threadMgr->QueryInterface(IID_ITfKeystrokeMgr,
                                          reinterpret_cast<void**>(&keystroke_mgr)))) {
        return;
    }
    const struct {
        const GUID* guid;
        cxxime::KeyboardShortcut key;
        const wchar_t* description;
    } keys[] = {
        {&c_guidPreservedKeyAsciiToggle, _config.ascii_toggle_shortcut, L"Chinese/English"},
        {&c_guidPreservedKeyStyle, _config.english_style_shortcut, L"Input style"},
        {&c_guidPreservedKeyPunct, _config.punct_toggle_shortcut, L"Punctuation"},
        {&c_guidPreservedKeyShape, _config.shape_toggle_shortcut, L"Full/half width"},
        {&c_guidPreservedKeyVoice, _switch_key(4), L"Voice input"},  // none with voice input off
        {&c_guidPreservedKeyCorrect, _switch_key(kCorrectionKeySlot), L"Correct text"},  // none with 改错 off
        {&c_guidPreservedKeyMixed, _switch_key(kMixedKeySlot), L"Mixed typing"},
    };
    static_assert(std::size(keys) == kSwitchKeySlots);
    for (size_t i = 0; i < std::size(keys); ++i) {
        if (!keys[i].key.enabled()) continue;
        TF_PRESERVEDKEY preserved = {};
        preserved.uVKey = keys[i].key.virtual_key;
        if (keys[i].key.modifiers & cxxime::kKeyModifierControl) preserved.uModifiers |= TF_MOD_CONTROL;
        if (keys[i].key.modifiers & cxxime::kKeyModifierAlt) preserved.uModifiers |= TF_MOD_ALT;
        if (keys[i].key.modifiers & cxxime::kKeyModifierShift) preserved.uModifiers |= TF_MOD_SHIFT;
        const HRESULT hr = keystroke_mgr->PreserveKey(
            _clientId, *keys[i].guid, &preserved, keys[i].description,
            static_cast<ULONG>(wcslen(keys[i].description)));
        if (SUCCEEDED(hr)) {
            _preservedSwitchKeys[i] = keys[i].key;
        } else {
            // E.g. another text service preserved the same key in this thread.
            cxxime_tsf::trace_activation_step("switch_key", "preserve_failed", hr, false);
        }
    }
    keystroke_mgr->Release();
}

void TextService::_unregister_switch_keys() {
    ITfKeystrokeMgr* keystroke_mgr = nullptr;
    if (_threadMgr && SUCCEEDED(_threadMgr->QueryInterface(
                          IID_ITfKeystrokeMgr, reinterpret_cast<void**>(&keystroke_mgr)))) {
        const GUID* guids[] = {&c_guidPreservedKeyAsciiToggle, &c_guidPreservedKeyStyle,
                               &c_guidPreservedKeyPunct, &c_guidPreservedKeyShape,
                               &c_guidPreservedKeyVoice, &c_guidPreservedKeyCorrect,
                               &c_guidPreservedKeyMixed};
        static_assert(std::size(guids) == kSwitchKeySlots);
        for (size_t i = 0; i < std::size(guids); ++i) {
            if (!_preservedSwitchKeys[i].enabled()) continue;
            TF_PRESERVEDKEY preserved = {};
            preserved.uVKey = _preservedSwitchKeys[i].virtual_key;
            const uint32_t m = _preservedSwitchKeys[i].modifiers;
            if (m & cxxime::kKeyModifierControl) preserved.uModifiers |= TF_MOD_CONTROL;
            if (m & cxxime::kKeyModifierAlt) preserved.uModifiers |= TF_MOD_ALT;
            if (m & cxxime::kKeyModifierShift) preserved.uModifiers |= TF_MOD_SHIFT;
            keystroke_mgr->UnpreserveKey(*guids[i], &preserved);
        }
        keystroke_mgr->Release();
    }
    for (auto& key : _preservedSwitchKeys) key = {};
    if (_keyHook) cxxime::remove_thread_key_hook();
    _keyHook = false;
    _altTap.reset();
    _keyGestures.clear();
    _voiceHoldArmed = false;
    _update_key_gesture_timer();
}

bool TextService::_register_display_attribute_atom() {
    ITfCategoryMgr* category_mgr = nullptr;
    HRESULT hr = E_UNEXPECTED;
    if ((_activateFlags & TF_TMAE_COMLESS) != 0) {
        hr = cxxime::create_tsf_category_manager_without_com(&category_mgr);
    } else {
        hr = CoCreateInstance(CLSID_TF_CategoryMgr, nullptr, CLSCTX_INPROC_SERVER,
                              IID_ITfCategoryMgr, reinterpret_cast<void**>(&category_mgr));
    }
    if (FAILED(hr) || !category_mgr)
        return false;

    hr = category_mgr->RegisterGUID(c_guidDisplayAttribute, &_displayAttributeAtom);
    if (FAILED(hr)) {
        _displayAttributeAtom = 0;
        category_mgr->Release();
        CXXIME_LOG(L"Register display attribute atom failed: hr=0x%08x", hr);
        return false;
    }
    hr = category_mgr->RegisterGUID(
        c_guidConvertedDisplayAttribute, &_convertedDisplayAttributeAtom);
    if (FAILED(hr)) {
        _convertedDisplayAttributeAtom = 0;
        category_mgr->Release();
        CXXIME_LOG(L"Register converted display attribute atom failed: hr=0x%08x", hr);
        return false;
    }
    hr = category_mgr->RegisterGUID(c_guidFocusedDisplayAttribute, &_focusedDisplayAttributeAtom);
    if (FAILED(hr)) {
        _focusedDisplayAttributeAtom = 0;
        category_mgr->Release();
        CXXIME_LOG(L"Register focused display attribute atom failed: hr=0x%08x", hr);
        return false;
    }
    hr = category_mgr->RegisterGUID(c_guidFocusedConvertedDisplayAttribute,
                                    &_focusedConvertedDisplayAttributeAtom);
    // F1 aux codes: only the error look depends on it; without it the suffix keeps the input one.
    if (SUCCEEDED(hr) &&
        FAILED(category_mgr->RegisterGUID(c_guidAuxErrorDisplayAttribute,
                                          &_auxErrorDisplayAttributeAtom))) {
        _auxErrorDisplayAttributeAtom = 0;
        CXXIME_LOG(L"%s", L"Register aux error display attribute atom failed");
    }
    // Issue #64: only the faded keys depend on it; without it they keep the focus look.
    if (SUCCEEDED(hr) &&
        FAILED(category_mgr->RegisterGUID(c_guidCorrectedDisplayAttribute,
                                          &_correctedDisplayAttributeAtom))) {
        _correctedDisplayAttributeAtom = 0;
        CXXIME_LOG(L"%s", L"Register corrected display attribute atom failed");
    }
    category_mgr->Release();
    if (FAILED(hr)) {
        _focusedConvertedDisplayAttributeAtom = 0;
        CXXIME_LOG(L"Register focused converted display attribute atom failed: hr=0x%08x", hr);
        return false;
    }

    return true;
}

STDMETHODIMP TextService::EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo** ppEnum) {
    if (!ppEnum)
        return E_INVALIDARG;
    auto* pEnum = new (std::nothrow) ::EnumDisplayAttributeInfo();
    *ppEnum = pEnum;
    return pEnum ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP TextService::GetDisplayAttributeInfo(REFGUID rguid,
                                                  ITfDisplayAttributeInfo** ppInfo) {
    if (!ppInfo)
        return E_INVALIDARG;
    *ppInfo = nullptr;

    *ppInfo = create_display_attribute_info(rguid);
    return *ppInfo ? S_OK : E_INVALIDARG;
}
