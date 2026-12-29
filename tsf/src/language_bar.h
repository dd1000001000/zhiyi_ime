// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_TSF_LANGUAGE_BAR_H_
#define CXXIME_TSF_LANGUAGE_BAR_H_

#include "pch.h"

#include <chrono>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <vector>

#include <cxxime/ime_menu.h>
#include <cxxime/ipc_protocol.h>
#include <cxxime/popups/indicator_menu.h>

#include "indicator_theme.h"

using ToggleChineseCallback = std::function<void()>;
using MenuCommandCallback = std::function<void(cxxime::ImeMenuCommand)>;
// Shows the menu instead of Windows; false: Windows is to show it.
using ShowMenuCallback = std::function<bool(cxxime::IndicatorMenuView)>;
// F8: the short names (Chinese, English) of the imported shuangpin scheme loaded; false when unknown.
using SchemeNameCallback = std::function<bool(std::wstring*, std::wstring*)>;

class CLangBarItemButton : public ITfLangBarItemButton,
                           public ITfSource {
public:
    // `hooks`: how the taskbar theme is read and the icons loaded (empty: the real ones).
    CLangBarItemButton(TfClientId tid, REFGUID guid, cxxime_tsf::IndicatorIconHooks hooks = {});
    ~CLangBarItemButton();

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // ITfLangBarItem
    STDMETHODIMP GetInfo(TF_LANGBARITEMINFO* pInfo) override;
    STDMETHODIMP GetStatus(DWORD* pdwStatus) override;
    STDMETHODIMP Show(BOOL fShow) override;
    STDMETHODIMP GetTooltipString(BSTR* pbstrToolTip) override;

    // ITfLangBarItemButton
    STDMETHODIMP OnClick(TfLBIClick click, POINT pt, const RECT* prcArea) override;
    STDMETHODIMP InitMenu(ITfMenu* pMenu) override;
    STDMETHODIMP OnMenuSelect(UINT wID) override;
    STDMETHODIMP GetIcon(HICON* phIcon) override;
    STDMETHODIMP GetText(BSTR* pbstrText) override;

    // ITfSource
    STDMETHODIMP AdviseSink(REFIID riid, IUnknown* punk, DWORD* pdwCookie) override;
    STDMETHODIMP UnadviseSink(DWORD dwCookie) override;

    void update_from_status(const cxxime::ImeStatus& status);
    void set_toggle_chinese_callback(ToggleChineseCallback cb);
    void set_menu_command_callback(MenuCommandCallback cb);
    void set_show_menu_callback(ShowMenuCallback cb);
    // Asked for the name when the status says an imported scheme (7) is loaded.
    void set_scheme_name_callback(SchemeNameCallback cb);
    // Menu and tooltip language (the IME interface language).
    void set_menu_language(bool chinese);
    // Issue #62: the languages and methods the menu lists (the ticked ones).
    void set_menu_choices(const cxxime::ImeMenuChoices& choices);
    void notify_full_update();
    // Issue #56: reads the taskbar theme again and, when it differs from the one of the icon the
    // taskbar last got, tells the taskbar to fetch the icon again (TF_LBI_ICON). Reads at most
    // once per 1.5 s unless `force_read` (the registry said the theme changed).
    void refresh_theme(bool force_read);

private:
    cxxime_tsf::IndicatorTheme _current_theme();
    HICON _icon(UINT icon_id);

    static const DWORD LANGBARITEMSINK_COOKIE = 0x43585849; // "CXXI"

    LONG _cRef = 1;
    TfClientId _clientId;
    GUID _guid;
    bool _chinese_mode = true;
    bool _caps_lock = false;
    bool _traditional = false;  // issue #62: 繁 instead of 中
    bool _mixed = false;        // 混输: 混, or 繁 over a line
    bool _mixed_english = false;  // its 英文: 英 over a line
    cxxime::ImeStatus _status;  // the menu's check marks and the tooltip
    cxxime_tsf::IndicatorIconHooks _hooks;
    int _icon_cx = 0;
    int _icon_cy = 0;
    // Loaded on first use; a failed load is kept as nullptr and not tried again.
    std::map<UINT, HICON> _icons;
    // Dark or white icons that failed to load: the light one of the same state stands in.
    std::set<UINT> _fallback_ids;
    // The theme last read, and the one the taskbar was last given (or told to fetch) an icon
    // for. The latter is the requested theme, not the set actually used after a fallback, so a
    // missing dark icon does not make every refresh look like a change.
    std::optional<cxxime_tsf::IndicatorTheme> _theme;
    std::optional<cxxime_tsf::IndicatorTheme> _shown_theme;
    std::optional<std::chrono::steady_clock::time_point> _last_theme_read;
    ITfLangBarItemSink* _pSink = nullptr;
    bool _visible = true;
    ToggleChineseCallback _toggle_chinese_cb;
    MenuCommandCallback _menu_command_cb;
    ShowMenuCallback _show_menu_cb;
    SchemeNameCallback _scheme_name_cb;
    // The imported scheme's name in the menu language (empty: "custom").
    std::wstring imported_scheme_name() const;
    std::vector<cxxime::ImeMenuRow> menu_rows() const;
    bool _menu_chinese = true;
    cxxime::ImeMenuChoices _menu_choices;
};

#endif // CXXIME_TSF_LANGUAGE_BAR_H_
