// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "language_bar.h"

#include <cwchar>
#include <iterator>
#include <string>

#include <cxxime/logging.h>

#include "globals.h"
#include "menu_owner.h"
#include "resource_loader.h"

#ifndef CONNECT_E_CANNOTCONNECT
#define CONNECT_E_CANNOTCONNECT 0x80040200
#endif
#ifndef CONNECT_E_ADVISELIMIT
#define CONNECT_E_ADVISELIMIT 0x80040201
#endif
#ifndef CONNECT_E_NOCONNECTION
#define CONNECT_E_NOCONNECTION 0x80040202
#endif

namespace {

// The taskbar theme is read at most this often, except when the registry said it changed.
constexpr auto kThemeReadInterval = std::chrono::milliseconds(1500);

// Which of the states, whatever the theme (an icon change between states).
UINT mode_icon_id(bool chinese_mode, bool caps_lock, bool traditional, bool mixed, bool mixed_english) {
    return cxxime_tsf::indicator_icon_id(cxxime_tsf::IndicatorTheme::kLight, chinese_mode,
                                         caps_lock, traditional, mixed, mixed_english);
}

// Who has the foreground when the menu opens: a window of another thread or process (the taskbar,
// a player) is what the menu has to show over.
void log_menu_foreground() {
    const HWND foreground = GetForegroundWindow();
    DWORD process_id = 0;
    const DWORD thread_id = foreground ? GetWindowThreadProcessId(foreground, &process_id) : 0;
    wchar_t class_name[64] = L"";
    if (foreground) GetClassNameW(foreground, class_name, static_cast<int>(std::size(class_name)));
    CXXIME_LOG(L"IndicatorMenu open: foreground=%p class=%s same_thread=%d same_process=%d pid=%lu",
               foreground, class_name, thread_id == GetCurrentThreadId() ? 1 : 0,
               process_id == GetCurrentProcessId() ? 1 : 0, process_id);
}

}  // namespace

CLangBarItemButton::CLangBarItemButton(TfClientId tid, REFGUID guid,
                                       cxxime_tsf::IndicatorIconHooks hooks)
    : _clientId(tid), _guid(guid), _chinese_mode(true), _hooks(std::move(hooks)),
      _pSink(nullptr) {
    DllAddRef();
    if (!_hooks.read_theme) _hooks.read_theme = cxxime_tsf::read_indicator_theme;
    if (!_hooks.load_icon) _hooks.load_icon = cxxime_tsf::load_resource_icon;
    if (!_hooks.now) _hooks.now = [] { return std::chrono::steady_clock::now(); };
    // The icons are loaded when the taskbar first asks for one of them (GetIcon).
    _icon_cx = GetSystemMetrics(SM_CXSMICON);
    _icon_cy = GetSystemMetrics(SM_CYSMICON);
}

CLangBarItemButton::~CLangBarItemButton() {
    if (_pSink) {
        _pSink->Release();
        _pSink = nullptr;
    }
    for (auto& [id, icon] : _icons) {
        if (icon) DestroyIcon(icon);
    }
    _icons.clear();
    DllRelease();
}

cxxime_tsf::IndicatorTheme CLangBarItemButton::_current_theme() {
    if (!_theme) {
        _theme = _hooks.read_theme(std::nullopt);
        _last_theme_read = _hooks.now();
    }
    return *_theme;
}

HICON CLangBarItemButton::_icon(UINT icon_id) {
    auto it = _icons.find(icon_id);
    if (it == _icons.end()) {
        it = _icons.emplace(icon_id, _hooks.load_icon(icon_id, _icon_cx, _icon_cy)).first;
        if (!it->second) {
            CXXIME_LOG(L"ModeButton icon load failed: iconId=%u", icon_id);
        }
    }
    return it->second;
}

void CLangBarItemButton::refresh_theme(bool force_read) {
    const auto now = _hooks.now();
    if (!force_read && _last_theme_read && now - *_last_theme_read < kThemeReadInterval) {
        return;
    }
    _last_theme_read = now;
    const cxxime_tsf::IndicatorTheme theme = _hooks.read_theme(_theme);
    _theme = theme;
    // Nothing to replace before the taskbar took an icon; it gets this theme's when it asks.
    if (!_shown_theme || *_shown_theme == theme) {
        return;
    }
    if (_pSink) {
        _shown_theme = theme;
        const HRESULT hr = _pSink->OnUpdate(TF_LBI_ICON);
        CXXIME_LOG(L"ModeButton theme=%s OnUpdate hr=0x%08x",
                   cxxime_tsf::indicator_theme_name(theme), hr);
    }
}

// IUnknown
STDMETHODIMP CLangBarItemButton::QueryInterface(REFIID riid, void** ppvObj) {
    if (!ppvObj)
        return E_INVALIDARG;
    *ppvObj = nullptr;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfLangBarItem) ||
        IsEqualIID(riid, IID_ITfLangBarItemButton))
        *ppvObj = static_cast<ITfLangBarItemButton*>(this);
    else if (IsEqualIID(riid, IID_ITfSource))
        *ppvObj = static_cast<ITfSource*>(this);

    if (*ppvObj) {
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) CLangBarItemButton::AddRef() {
    return InterlockedIncrement(&_cRef);
}

STDMETHODIMP_(ULONG) CLangBarItemButton::Release() {
    LONG cr = InterlockedDecrement(&_cRef);
    if (cr == 0)
        delete this;
    return cr;
}

// ITfLangBarItem
STDMETHODIMP CLangBarItemButton::GetInfo(TF_LANGBARITEMINFO* pInfo) {
    if (!pInfo)
        return E_INVALIDARG;

    pInfo->clsidService = c_clsidTextService;
    pInfo->guidItem = _guid;
    pInfo->dwStyle = TF_LBI_STYLE_SHOWNINTRAY | TF_LBI_STYLE_BTN_BUTTON | TF_LBI_STYLE_BTN_MENU;
    pInfo->ulSort = 0;
    wcscpy_s(pInfo->szDescription, cxxime_tsf::localized_display_name());
    return S_OK;
}

STDMETHODIMP CLangBarItemButton::GetStatus(DWORD* pdwStatus) {
    if (pdwStatus) {
        *pdwStatus = 0;
        if (!_visible) {
            *pdwStatus |= TF_LBI_STATUS_HIDDEN;
            return S_OK;
        }
        if (_chinese_mode)
            *pdwStatus |= TF_LBI_STATUS_BTN_TOGGLED;
    }
    return S_OK;
}

STDMETHODIMP CLangBarItemButton::Show(BOOL fShow) {
    bool visible = !!fShow;
    if (_visible == visible)
        return S_OK;

    _visible = visible;
    if (_pSink) {
        HRESULT hr = _pSink->OnUpdate(TF_LBI_STATUS);
        CXXIME_LOG(L"ModeButton Show: visible=%d, hr=0x%08x", _visible ? 1 : 0, hr);
    }
    return S_OK;
}

STDMETHODIMP CLangBarItemButton::GetTooltipString(BSTR* pbstrToolTip) {
    if (!pbstrToolTip)
        return E_INVALIDARG;
    // Every state at a glance, e.g. "知意 - 中文 · 全拼 · 半角 · 中文标点".
    const std::wstring tip = std::wstring(_menu_chinese ? L"知意 - " : L"Zhiyi - ") +
                             cxxime::ime_status_summary(_status, _menu_chinese,
                                                        imported_scheme_name());
    *pbstrToolTip = SysAllocString(tip.c_str());
    return S_OK;
}

// ITfLangBarItemButton
STDMETHODIMP CLangBarItemButton::OnClick(TfLBIClick click, POINT pt, const RECT* prcArea) {
    CXXIME_LOG(L"OnClick: click=%d, has_callback=%d", static_cast<int>(click),
               _toggle_chinese_cb ? 1 : 0);
    if (click == TF_LBI_CLK_LEFT) {
        if (_toggle_chinese_cb) {
            _toggle_chinese_cb();
        }
    } else if (click == TF_LBI_CLK_RIGHT) {
        const std::vector<cxxime::ImeMenuRow> rows = menu_rows();
        const RECT button = prcArea ? *prcArea : RECT{pt.x, pt.y, pt.x + 1, pt.y + 1};
        const bool dark = _current_theme() != cxxime_tsf::IndicatorTheme::kLight;
        if (_show_menu_cb && _show_menu_cb({rows, _menu_chinese, dark, button, pt.x})) return S_OK;

        HMENU hMenu = CreatePopupMenu();
        if (!hMenu) return E_FAIL;

        for (const cxxime::ImeMenuRow& row : rows) {
            if (row.starts_group) {
                AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
            }
            AppendMenuW(hMenu, MF_STRING | (row.checked ? MF_CHECKED : 0), static_cast<UINT>(row.command),
                        row.label.c_str());
        }

        // Owned by this thread's hidden window, which keeps the menu above "always on top"
        // windows while it is open (WM_ENTERIDLE, so no TPM_NONOTIFY). The foreground stays where
        // it is: the program keeps its focus and composition (dev/design/bugs/menu_topmost.md).
        log_menu_foreground();
        HWND owner = cxxime_tsf::menu_owner_window();
        TPMPARAMS params = {};
        const bool exclude = cxxime_tsf::menu_exclude_params(prcArea, &params);
        UINT wID = 0;
        if (owner) {
            // rcExclude: the menu does not cover the button, it opens above or below it.
            wID = TrackPopupMenuEx(hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_VERTICAL,
                                   pt.x, pt.y, owner, exclude ? &params : nullptr);
            const DWORD error = wID ? 0 : GetLastError();  // 0 also when closed without a choice
            PostMessageW(owner, WM_NULL, 0, 0);            // KB135788
            CXXIME_LOG(L"IndicatorMenu closed: command=%u error=%lu raises=%d", wID, error,
                       cxxime_tsf::menu_raise_count());
        } else {
            CXXIME_LOG(L"IndicatorMenu no owner window: error=%lu", GetLastError());
        }
        DestroyMenu(hMenu);

        if (wID > 0) {
            OnMenuSelect(wID);
        }
    }
    return S_OK;
}

STDMETHODIMP CLangBarItemButton::InitMenu(ITfMenu* pMenu) {
    if (!pMenu) return E_INVALIDARG;

    for (const cxxime::ImeMenuRow& row : menu_rows()) {
        if (row.starts_group) {
            pMenu->AddMenuItem(0, TF_LBMENUF_SEPARATOR, nullptr, nullptr,
                               nullptr, 0, nullptr);
        }
        pMenu->AddMenuItem(static_cast<UINT>(row.command), row.checked ? TF_LBMENUF_CHECKED : 0,
                           nullptr, nullptr, row.label.c_str(), static_cast<ULONG>(row.label.size()),
                           nullptr);
    }

    return S_OK;
}

STDMETHODIMP CLangBarItemButton::OnMenuSelect(UINT wID) {
    const cxxime::ImeMenuItem* selected = cxxime::find_ime_menu_item(wID);
    if (selected && _menu_command_cb) {
        _menu_command_cb(selected->command);
    }
    return S_OK;
}

STDMETHODIMP CLangBarItemButton::GetIcon(HICON* phIcon) {
    if (!phIcon) return E_INVALIDARG;
    const cxxime_tsf::IndicatorTheme theme = _current_theme();
    _shown_theme = theme;
    UINT iconId = cxxime_tsf::indicator_icon_id(theme, _chinese_mode, _caps_lock, _traditional, _mixed, _mixed_english);
    HICON source = _fallback_ids.count(iconId) ? nullptr : _icon(iconId);
    const UINT lightId = cxxime_tsf::light_indicator_icon_id(iconId);
    if (!source && lightId != iconId) {
        // A damaged resource DLL: the light icon, as before #56. Logged and tried once.
        if (_fallback_ids.insert(iconId).second) {
            CXXIME_LOG(L"ModeButton icon %u missing, using %u", iconId, lightId);
        }
        iconId = lightId;
        source = _icon(iconId);
    }
    *phIcon = source ? CopyIcon(source) : nullptr;
    if (!*phIcon) {
        CXXIME_LOG(L"ModeButton GetIcon failed: chinese=%d, caps=%d, iconId=%u",
                   _chinese_mode ? 1 : 0, _caps_lock ? 1 : 0, iconId);
    }
    return (*phIcon == nullptr) ? E_FAIL : S_OK;
}

STDMETHODIMP CLangBarItemButton::GetText(BSTR* pbstrText) {
    if (!pbstrText)
        return E_INVALIDARG;
    *pbstrText = SysAllocString(cxxime_tsf::localized_display_name());
    return S_OK;
}

// ITfSource
STDMETHODIMP CLangBarItemButton::AdviseSink(REFIID riid, IUnknown* punk, DWORD* pdwCookie) {
    CXXIME_LOG(L"AdviseSink called, riid=?");
    if (!IsEqualIID(riid, IID_ITfLangBarItemSink))
        return CONNECT_E_CANNOTCONNECT;

    // If already have a sink, release it first (handle re-advise)
    if (_pSink != nullptr) {
        CXXIME_LOG(L"AdviseSink: releasing existing sink=0x%p", _pSink);
        _pSink->Release();
        _pSink = nullptr;
    }

    if (punk->QueryInterface(IID_ITfLangBarItemSink, (LPVOID*)&_pSink) != S_OK) {
        _pSink = nullptr;
        CXXIME_LOG(L"AdviseSink: QI for ITfLangBarItemSink FAILED");
        return E_NOINTERFACE;
    }
    *pdwCookie = LANGBARITEMSINK_COOKIE;
    CXXIME_LOG(L"AdviseSink: OK, sink=0x%p", _pSink);
    return S_OK;
}

STDMETHODIMP CLangBarItemButton::UnadviseSink(DWORD dwCookie) {
    if (dwCookie != LANGBARITEMSINK_COOKIE || _pSink == nullptr)
        return CONNECT_E_NOCONNECTION;
    _pSink->Release();
    _pSink = nullptr;
    return S_OK;
}

void CLangBarItemButton::update_from_status(const cxxime::ImeStatus& status) {
    const bool tooltip_changed =
        status.input_mode != _status.input_mode || status.flags != _status.flags;
    _status = status;
    if (_chinese_mode == status.chinese_mode() && _caps_lock == status.caps_lock() &&
        _traditional == status.traditional() && _mixed == status.mixed_typing() &&
        _mixed_english == status.mixed_english()) {
        if (tooltip_changed && _pSink) {
            _pSink->OnUpdate(TF_LBI_TOOLTIP);  // e.g. punctuation or full width
        }
        return;
    }
    {
        UINT old_icon = mode_icon_id(_chinese_mode, _caps_lock, _traditional, _mixed, _mixed_english);
        UINT new_icon =
            mode_icon_id(status.chinese_mode(), status.caps_lock(), status.traditional(), status.mixed_typing(),
                         status.mixed_english());
        _chinese_mode = status.chinese_mode();
        _caps_lock = status.caps_lock();
        _traditional = status.traditional();
        _mixed = status.mixed_typing();
        _mixed_english = status.mixed_english();
        if (_pSink) {
            DWORD flags = TF_LBI_STATUS | TF_LBI_TOOLTIP;
            if (old_icon != new_icon) flags |= TF_LBI_ICON;
            HRESULT hr = _pSink->OnUpdate(flags);
            CXXIME_LOG(L"ModeButton OnUpdate: chinese=%d, caps=%d, flags=0x%08x, hr=0x%08x",
                       _chinese_mode ? 1 : 0, _caps_lock ? 1 : 0, flags, hr);
        }
    }
}

void CLangBarItemButton::set_toggle_chinese_callback(ToggleChineseCallback cb) {
    _toggle_chinese_cb = std::move(cb);
}

void CLangBarItemButton::set_menu_command_callback(MenuCommandCallback cb) {
    _menu_command_cb = std::move(cb);
}

void CLangBarItemButton::set_show_menu_callback(ShowMenuCallback cb) {
    _show_menu_cb = std::move(cb);
}

void CLangBarItemButton::set_scheme_name_callback(SchemeNameCallback cb) {
    _scheme_name_cb = std::move(cb);
}

std::wstring CLangBarItemButton::imported_scheme_name() const {
    if (_status.shuangpin_scheme() != cxxime::kImportedShuangpinSchemeIndex || !_scheme_name_cb) return {};
    std::wstring chinese, english;
    if (!_scheme_name_cb(&chinese, &english)) return {};
    if (_menu_chinese) return chinese.empty() ? english : chinese;
    return english.empty() ? chinese : english;
}

std::vector<cxxime::ImeMenuRow> CLangBarItemButton::menu_rows() const {
    return cxxime::ime_menu_rows(_menu_choices, _status, _menu_chinese, imported_scheme_name());
}

void CLangBarItemButton::set_menu_language(bool chinese) {
    if (_menu_chinese == chinese) return;
    _menu_chinese = chinese;
    if (_pSink) _pSink->OnUpdate(TF_LBI_TOOLTIP);
}

void CLangBarItemButton::set_menu_choices(const cxxime::ImeMenuChoices& choices) {
    _menu_choices = choices;  // read when the menu opens; nothing shown to update
}

void CLangBarItemButton::notify_full_update() {
    if (_pSink) {
        const DWORD flags = TF_LBI_STATUS | TF_LBI_ICON | TF_LBI_TOOLTIP | TF_LBI_TEXT;
        const HRESULT hr = _pSink->OnUpdate(flags);
        CXXIME_LOG(L"ModeButton full update: flags=0x%08x, hr=0x%08x", flags, hr);
    }
}
