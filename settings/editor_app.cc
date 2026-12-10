// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
// Win32 native controls settings editor.
//
// Modified by Zhiyi IME Contributors: fourteen pages, translated strings, language switching.

#include "editor_app.h"

#include <algorithm>

#include <cxxime/aux_code.h>
#include <cxxime/context_budget.h>
#include <cxxime/control_client.h>
#include <cxxime/server_launcher.h>
#include <cxxime/data_path.h>
#include <cxxime/problem_log.h>

#include "aux_code_data.h"
#include "cxxime_resource_ids.h"
#include "editor_app_internal.h"
#include "settings_pages.h"
#include "settings_service.h"
#include "settings_theme.h"
#include "settings_view_model.h"
#include "system_look.h"

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "uxtheme.lib")
#pragma comment(lib, "shell32.lib")

namespace cxxime {
namespace settings {
namespace {

EditorApp* g_app = nullptr;

constexpr int kListId = 1;
constexpr int kOkId = 2001;
constexpr int kCancelId = 2002;
constexpr int kApplyId = 2003;

// In the order of enum Panel (editor_app.h).
const char* const kPanelKeys[] = {"nav.general",  "nav.skin",      "nav.fuzzy",   "nav.keys",
                                  "nav.dictionary", "nav.wordlists", "nav.phrases",
                                  "nav.learning", "nav.models",    "nav.advanced", "nav.privacy",
                                  "nav.update",   "nav.about"};
// Segoe Fluent Icons / MDL2 Assets glyphs for the pages above.
const wchar_t kPanelIcons[] = {0xE713, 0xE790,  // Color
                               0xE8D2, 0xE765, 0xE82D, 0xE8F1, 0xE70B,  // QuickNote
                               0xE7BE,
                               0xE943,  // Code
                               0xE9E9,  // Equalizer
                               0xE72E, 0xE895, 0xE946};
static_assert(std::size(kPanelIcons) == std::size(kPanelKeys), "one icon per page");
static_assert(std::size(kPanelKeys) == kPanelCount, "one name per page");

UINT settings_navigate_message() {
    static const UINT message = RegisterWindowMessageW(cxxime::kSettingsNavigateMessage);
    return message;
}

// The page a request from the IME opens (settings_pages.h, the same order as enum Panel).
int settings_panel_index(cxxime::SettingsPanel panel) {
    return page_for_route(panel);
}

// Why a save failed, in the user's words (the code alone says little): settings_service.h.
std::wstring save_error_message(const SaveResult& result) {
    std::wstring message = tr(result.error_key.c_str());
    const size_t mark = message.find(L"{0}");
    if (mark != std::wstring::npos) message.replace(mark, 3, path_for_display(result.error_arg));
    if (!result.details.empty()) {
        message += L"\n\n";
        message += tr("error.save_details");
        message += L"\n";
        message += utf8_to_wstr(result.details);
    }
    return message;
}

HFONT make_ui_font(int point, int weight) {
    return CreateFontW(-S(point), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, 0,
                       L"Microsoft YaHei UI");
}

} // namespace

int EditorApp::run(HINSTANCE hInst, float dpiScale, cxxime::SettingsPanel initialPanel, int initialPage) {
    g_dpi = dpiScale;
    EditorApp app;
    g_app = &app;
    app.initial_panel_ = initialPanel;
    app.initial_page_ = initialPage;

    INITCOMMONCONTROLSEX icc = {sizeof(icc),
                                ICC_STANDARD_CLASSES | ICC_LINK_CLASS | ICC_PROGRESS_CLASS | ICC_LISTVIEW_CLASSES};
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wndproc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = reinterpret_cast<HICON>(
        LoadImageW(hInst, MAKEINTRESOURCEW(IDI_CXXIME), IMAGE_ICON,
                   GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_SHARED));
    wc.hIconSm = reinterpret_cast<HICON>(
        LoadImageW(hInst, MAKEINTRESOURCEW(IDI_CXXIME), IMAGE_ICON,
                   GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = cxxime::kSettingsWindowClass;
    RegisterClassExW(&wc);

    app.hwnd_ = CreateWindowExW(0, cxxime::kSettingsWindowClass, cxxime::kSettingsWindowTitle,
                                WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX |
                                    WS_CLIPCHILDREN,
                                CW_USEDEFAULT, CW_USEDEFAULT, S(800), S(650), nullptr, nullptr,
                                hInst, &app);
    if (!app.hwnd_) return 1;
    ShowWindow(app.hwnd_, SW_SHOW);
    UpdateWindow(app.hwnd_);
    // Started by the server for a menu click: the IME passed it the right to come forward
    // (text_service_activation.cpp); without it Windows keeps the window behind the app.
    SetForegroundWindow(app.hwnd_);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessageW(app.hwnd_, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    return (int)msg.wParam;
}

void EditorApp::create_controls(HWND window) {
    init_layout();
    SetWindowTextW(window, tr("window.title"));
    RECT client_rect;
    GetClientRect(window, &client_rect);

    const int right_margin = S(16);
    const int bottom_margin = S(12);
    const int button_width = S(88);
    const int button_height = S(30);
    const int button_gap = S(10);
    const int footer_height = S(kFontPt + 16);
    const int footer_y = client_rect.bottom - bottom_margin - footer_height;
    const int button_y = client_rect.bottom - bottom_margin - button_height;
    const int panel_y = kPadY;
    const int panel_height = button_y - S(8) - panel_y;
    const int panel_x = kPadX;
    const int panel_width = client_rect.right - kPadX - right_margin;
    const int apply_x = client_rect.right - right_margin - button_width;
    const int cancel_x = apply_x - button_gap - button_width;
    const int ok_x = cancel_x - button_gap - button_width;

    hFooterFont_ = make_ui_font(kFontPt + 4, FW_BOLD);
    hFooter_ = CreateWindowExW(0, L"STATIC", tr("app.name"),
                               WS_CHILD | WS_VISIBLE | SS_CENTER | SS_CENTERIMAGE, 0, footer_y,
                               kListW, footer_height, window, nullptr, GetModuleHandle(nullptr),
                               nullptr);
    SendMessageW(hFooter_, WM_SETFONT, reinterpret_cast<WPARAM>(hFooterFont_), TRUE);

    hList_ = CreateWindowExW(0, L"LISTBOX", L"",
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | LBS_NOTIFY | LBS_OWNERDRAWFIXED |
                                 LBS_NOINTEGRALHEIGHT,
                             S(8), kPadY, kListW - S(8), footer_y - kPadY, window,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(kListId)),
                             GetModuleHandle(nullptr), nullptr);
    hListFont_ = make_ui_font(kNavFontPt, FW_NORMAL);
    SendMessageW(hList_, WM_SETFONT, reinterpret_cast<WPARAM>(hListFont_), TRUE);
    for (const char* key : kPanelKeys) {
        SendMessageW(hList_, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(tr(key)));
    }

    for (int i = 0; i < kPanelCount; ++i) {
        hPanels_[i] = CreateWindowExW(WS_EX_CONTROLPARENT, L"STATIC", nullptr,
                                      WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, panel_x,
                                      panel_y, panel_width, panel_height, window, nullptr,
                                      GetModuleHandle(nullptr), nullptr);
        // Panels are STATIC windows: forward their children's notifications to the main window.
        SetWindowSubclass(hPanels_[i], PanelForwardProc, 3000 + i,
                          reinterpret_cast<DWORD_PTR>(window));
    }
    // Creation order is the tab order within a page. A page that can be taller than the window
    // scrolls: make_panel_scrollable() before its controls (the bar takes its width),
    // update_panel_scroll() after.
    make_panel_scrollable(hPanels_[kGeneralPanel]);
    create_general_panel(hPanels_[kGeneralPanel]);
    update_panel_scroll(hPanels_[kGeneralPanel]);
    make_panel_scrollable(hPanels_[kSkinPanel]);
    create_skin_panel(hPanels_[kSkinPanel]);
    update_panel_scroll(hPanels_[kSkinPanel]);
    create_fuzzy_panel(hPanels_[kFuzzyPanel]);
    // Five switch keys and the page keys: taller than the window at larger scales.
    make_panel_scrollable(hPanels_[kKeysPanel]);
    create_keys_panel(hPanels_[kKeysPanel]);
    update_panel_scroll(hPanels_[kKeysPanel]);
    make_panel_scrollable(hPanels_[kDictionaryPanel]);
    create_dictionary_panel(hPanels_[kDictionaryPanel]);
    update_panel_scroll(hPanels_[kDictionaryPanel]);
    make_panel_scrollable(hPanels_[kWordListPanel]);
    create_word_list_panel(hPanels_[kWordListPanel]);
    update_panel_scroll(hPanels_[kWordListPanel]);
    make_panel_scrollable(hPanels_[kPhrasePanel]);
    create_phrase_panel(hPanels_[kPhrasePanel]);
    update_panel_scroll(hPanels_[kPhrasePanel]);
    make_panel_scrollable(hPanels_[kLearningPanel]);
    create_learning_panel(hPanels_[kLearningPanel]);
    update_panel_scroll(hPanels_[kLearningPanel]);
    make_panel_scrollable(hPanels_[kModelsPanel]);
    create_models_panel();
    update_panel_scroll(hPanels_[kModelsPanel]);
    make_panel_scrollable(hPanels_[kAdvancedPanel]);
    create_advanced_panel(hPanels_[kAdvancedPanel]);
    update_panel_scroll(hPanels_[kAdvancedPanel]);
    create_privacy_panel(hPanels_[kPrivacyPanel]);
    create_update_panel(hPanels_[kUpdatePanel]);
    create_about_panel(hPanels_[kAboutPanel], panel_width);

    const struct {
        int id;
        const char* key;
        int x;
    } buttons[] = {
        {kOkId, "button.ok", ok_x},
        {kCancelId, "button.cancel", cancel_x},
        {kApplyId, "button.apply", apply_x},
    };
    for (const auto& button : buttons) {
        HWND control = make_page_button(button.id, tr(button.key), button.x, button_y,
                                        button_width, button_height, window);
        if (button.id == kOkId) set_button_primary(control, true);
    }
}

void EditorApp::destroy_controls() {
    for (HWND child = GetWindow(hwnd_, GW_CHILD); child;) {
        HWND next = GetWindow(child, GW_HWNDNEXT);
        DestroyWindow(child);
        child = next;
    }
    hList_ = hFooter_ = hAboutTitle_ = nullptr;
    hUpdateStatus_ = nullptr;  // show_update_state() waits for the new page
    hChineseTarget_ = hEnglishTarget_ = hGlossPreview_ = hPackList_ = hCheckAllPacks_ = nullptr;
    hPackTabs_[0] = hPackTabs_[1] = nullptr;
    hPackActions_.clear();
    hPackRemoves_.clear();
    hVoiceKeyText_ = hVoiceStatus_ = hVoiceAction_ = hVoiceRemove_ = hVoiceImport_ = hVoiceModelHint_ = nullptr;
    hTranslatorDevice_ = hTranslatorStatus_ = hTranslatorAction_ = hTranslatorRemove_ = nullptr;
    hTranslatorHint_ = hTranslatorImport_ = nullptr;
    hVoiceDevice_ = hVoiceLanguage_ = hVoiceItn_ = hVoiceKey_ = hVoiceDeviceHint_ = nullptr;
    hAuxCode_ = hAuxScheme_ = hAuxKey_ = hAuxMatch_ = hAuxShow_ = nullptr;
    hAuxUserStatus_ = hAuxSchemeStatus_ = nullptr;
    hints_.clear();
    clear_cards();
    for (HWND& panel : hPanels_) {
        panel = nullptr;
    }
    release_fonts();
}

// The window at the scale of `dpi` in the rectangle Windows suggested (after a drag only its size:
// the window stays where it was let go), then the pages built again at the new scale. A rebuild
// takes about 0.4 s, so it is not done for every screen the window crosses while dragged.
void EditorApp::apply_dpi(UINT dpi, const RECT& suggested, bool keep_position) {
    const float scale = static_cast<float>(dpi) / 96.0f;
    if (scale == g_dpi) return;  // dragged back to a screen of the same DPI
    RECT rect = suggested;
    if (keep_position) {
        RECT now;
        GetWindowRect(hwnd_, &now);
        OffsetRect(&rect, now.left - rect.left, now.top - rect.top);
    }
    g_dpi = scale;
    SendMessageW(hwnd_, WM_SETREDRAW, FALSE, 0);
    SetWindowPos(hwnd_, nullptr, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                 SWP_NOZORDER | SWP_NOACTIVATE);
    read_controls(false);  // keep unsaved choices across the rebuild
    rebuild_ui();
}

void EditorApp::rebuild_ui() {
    const int panel = panel_;
    SendMessageW(hwnd_, WM_SETREDRAW, FALSE, 0);
    destroy_controls();
    create_controls(hwnd_);
    populate_controls();
    apply_ui_theme(ui_colors().dark, true);  // the new controls
    show_panel(panel);
    SendMessageW(hwnd_, WM_SETREDRAW, TRUE, 0);
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

void EditorApp::show_panel(int idx) {
    if (idx < 0 || idx >= kPanelCount) {
        return;
    }
    if (hList_ && SendMessageW(hList_, LB_GETCURSEL, 0, 0) != idx) {
        SendMessageW(hList_, LB_SETCURSEL, idx, 0);
    }
    for (int i = 0; i < kPanelCount; ++i) {
        ShowWindow(hPanels_[i], i == idx ? SW_SHOW : SW_HIDE);
    }
    panel_ = idx;
    InvalidateRect(hList_, nullptr, TRUE);
    if (idx == kWordListPanel && !word_lists_loaded_) {
        load_word_lists();
    }
    if (idx == kPhrasePanel) {
        load_phrases();  // each time: the file may have been edited by hand
    }
    if (idx == kAdvancedPanel) {
        show_aux_code_state();  // the user's tables may have been edited, the pinyin style changed
    }

}

void EditorApp::release_fonts() {
    for (HFONT* font : {&hFooterFont_, &hListFont_, &hAboutTitleFont_, &hHintFont_}) {
        if (*font) {
            DeleteObject(*font);
            *font = nullptr;
        }
    }
    release_shared_fonts();
}

bool EditorApp::load_config() {
    Config config;
    if (!read_config_files(config, true)) {
        return false;
    }
    // User 2026-12-09: a file without ui.settings_theme follows the system (settings_theme.h).
    normalize_loaded(config);
    config_ = config;
    loaded_config_ = std::move(config);
    return true;
}

void EditorApp::refresh_config() {
    Config disk;
    if (!read_config_files(disk, false)) {
        return;
    }
    normalize_loaded(disk);
    read_controls(false);
    // Start from the files; a value changed on a page since the last load stays
    // (settings_view_model.h, shared with the WebView2 window).
    config_ = merge_page_edits(disk, config_, loaded_config_);
    loaded_config_ = std::move(disk);
    populate_controls();
}

bool EditorApp::read_config_files(Config& config, bool report_errors) {
    std::string failed_path;
    if (cxxime::settings::read_config_files(config, &failed_path)) return true;
    if (report_errors) {
        std::wstring message = tr("error.load");
        message += L"\n\n";
        message += path_for_display(failed_path);
        MessageBoxW(hwnd_, message.c_str(), tr("window.title"), MB_OK | MB_ICONERROR);
    }
    return false;
}

bool EditorApp::save_config() {
    if (!read_controls()) {
        return false;
    }
    refresh_config();  // keep what changed elsewhere (e.g. the taskbar menu) since the last load
    if (!ensure_server_running()) {  // it saves the settings
        return false;
    }
    SaveResult result;
    {
        WaitCursor wait;
        result = save_user_config(config_.to_user_json());
    }
    if (!result.ok) {
        MessageBoxW(hwnd_, save_error_message(result).c_str(), tr("window.title"), MB_OK | MB_ICONERROR);
        return false;
    }
    loaded_config_ = config_;
    models_context_applied();  // F4: an emptied "context" box now stands for the saved number
    show_skin_status();  // the server has loaded the saved skin
    return true;
}

LRESULT CALLBACK EditorApp::wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    EditorApp* a = g_app;
    if (!a) return DefWindowProcW(hwnd, msg, wp, lp);

    const UINT navigate_message = settings_navigate_message();
    if (a->handle_update_message(msg, wp, lp) || a->handle_learning_message(msg, wp, lp) ||
        a->handle_data_message(msg, wp, lp) ||
        a->handle_translator_message(msg, wp, lp) || a->handle_voice_message(msg, wp, lp)) {
        return 0;
    }
    if (msg == kRebuildUiMessage) {
        a->rebuild_ui();
        return 0;
    }
    if (msg == kRebuildWordListsMessage) {
        a->rebuild_word_list_panel();
        return 0;
    }
    if (msg == kRebuildPhrasesMessage) {
        a->rebuild_phrase_panel();
        return 0;
    }
    if (msg == kPluginChosenMessage || (msg >= kModelsMessageFirst && msg <= kModelsMessageLast)) {
        a->models_message_ = msg;
        a->on_models_import_done(wp, lp);
        return 0;
    }
    if (navigate_message != 0 && msg == navigate_message) {  // opened again from the IME
        a->refresh_config();
        a->show_panel(settings_panel_index(static_cast<cxxime::SettingsPanel>(wp)));
        if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
        SetForegroundWindow(hwnd);
        return 0;
    }

    switch (msg) {
    case WM_MOUSEWHEEL:
        // With the keyboard focus here (or on the page list) the wheel comes to this window:
        // scroll the page that is shown. Only a scrolling page (WS_VSCROLL): any other passes
        // the wheel back up to this window.
        for (HWND panel : a->hPanels_) {
            if (panel && IsWindowVisible(panel) && (GetWindowLongPtrW(panel, GWL_STYLE) & WS_VSCROLL)) {
                return SendMessageW(panel, msg, wp, lp);
            }
        }
        return 0;
    case WM_CREATE:
        a->hwnd_ = hwnd;
        // Strings are needed before any control exists; load_config() reports errors with them.
        load_ui_strings(resolve_ui_language(kAutoUiLanguage));
        if (!a->load_config()) {
            return -1;
        }
        a->ui_language_ = resolve_ui_language(a->config_.ui_language);
        load_ui_strings(a->ui_language_);
        // Saving goes through zhiyi-server; it is not running when startup.autostart is off or
        // after Exit in the taskbar menu, so start it while the page is read.
        start_server_on_demand();
        a->init_update();  // may open the Updates page
        a->init_learning();
        a->create_controls(hwnd);
        a->populate_controls();
        a->apply_ui_theme(ui_colors().dark, true);  // populate_controls() chose it
        a->show_panel(a->initial_page_ >= 0 ? a->initial_page_ : settings_panel_index(a->initial_panel_));
        if (a->config_.update_notify) {
            a->start_update_check(true);
            a->start_pack_check(-1);  // installed language packs
        }
        return 0;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
        // Pages in the window color (light or dark); hints in gray.
        return a->control_colors(msg, reinterpret_cast<HDC>(wp), reinterpret_cast<HWND>(lp));
    case WM_ERASEBKGND: {
        RECT rect;
        GetClientRect(hwnd, &rect);
        FillRect(reinterpret_cast<HDC>(wp), &rect, window_brush());
        return 1;
    }
    case WM_DPICHANGED:
        if (a->size_moving_) {  // built again when the drag ends
            const RECT* rect = reinterpret_cast<const RECT*>(lp);
            a->pending_dpi_ = LOWORD(wp);
            a->pending_size_ = {rect->right - rect->left, rect->bottom - rect->top};
        } else {
            a->apply_dpi(LOWORD(wp), *reinterpret_cast<const RECT*>(lp), false);
        }
        return 0;
    case WM_ENTERSIZEMOVE:
        a->size_moving_ = true;
        break;
    case WM_EXITSIZEMOVE:
        a->size_moving_ = false;
        if (a->pending_dpi_) {
            const UINT dpi = a->pending_dpi_;
            a->pending_dpi_ = 0;
            const RECT size = {0, 0, a->pending_size_.cx, a->pending_size_.cy};
            a->apply_dpi(dpi, size, true);
        }
        break;
    case WM_SETTINGCHANGE:
        // Windows' light / dark mode changed: a window that follows the system follows it.
        if (lp && wcscmp(reinterpret_cast<const wchar_t*>(lp), L"ImmersiveColorSet") == 0 && a->hList_) {
            a->apply_ui_theme(settings_theme_is_dark(a->chosen_settings_theme(), system_prefers_dark()));
        }
        break;
    case WM_ACTIVATE: {
        // Back from the taskbar menu or another program: show what changed there. Not when one of
        // this window's own message boxes closes (its caller is still updating the page).
        DWORD other_process = 0;
        if (lp) GetWindowThreadProcessId(reinterpret_cast<HWND>(lp), &other_process);
        if (LOWORD(wp) != WA_INACTIVE && a->hList_ && other_process != GetCurrentProcessId()) {
            a->refresh_config();
        }
        break;
    }
    case WM_DESTROY:
        a->release_fonts();
        PostQuitMessage(0);
        return 0;
    case WM_COMMAND: {
        const int control_id = LOWORD(wp);
        const int notification = HIWORD(wp);
        if (control_id == kListId && notification == LBN_SELCHANGE) {
            const int idx = static_cast<int>(SendMessageW(a->hList_, LB_GETCURSEL, 0, 0));
            if (idx >= 0) {
                a->refresh_config();
                a->show_panel(idx);
            }
            return 0;
        }
        switch (control_id) {
        case kOkId:
            if (a->save_config()) {
                DestroyWindow(hwnd);
            }
            return 0;
        case kCancelId:
            DestroyWindow(hwnd);
            return 0;
        case kApplyId:
            a->save_config();
            return 0;
        default:
            a->handle_command(control_id, notification);
            return 0;
        }
    }
    case WM_NOTIFY: {
        LRESULT result = 0;
        if (a->handle_models_notify(reinterpret_cast<NMHDR*>(lp), &result)) {
            return result;
        }
        if (a->draw_choice_button(lp, &result)) {
            return result;
        }
        if (a->handle_about_notify(lp)) {
            return 0;
        }
        break;
    }
    case DM_GETDEFID:  // Enter in IsDialogMessage: OK (the drawn buttons cannot be default)
        return MAKELRESULT(kOkId, DC_HASDEFID);
    case WM_MEASUREITEM:
        if (wp == kListId) {
            // 14 pages in the height of the window at 100 %: a little less than before.
            reinterpret_cast<LPMEASUREITEMSTRUCT>(lp)->itemHeight = S(36);
            return TRUE;
        }
        if (a->handle_skin_item(msg, lp)) return TRUE;
        if (a->handle_learning_item(msg, lp)) return TRUE;
        break;
    case WM_DRAWITEM: {
        const auto* dis = reinterpret_cast<const DRAWITEMSTRUCT*>(lp);
        if (a->handle_skin_item(msg, lp)) return TRUE;
        if (a->handle_learning_item(msg, lp)) return TRUE;
        if (dis->CtlType == ODT_BUTTON) {
            draw_button(*dis);
            return TRUE;
        }
        if (dis->CtlID != kListId) break;
        const int idx = static_cast<int>(dis->itemID);
        if (idx < 0 || idx >= kPanelCount) break;

        // The selected page: a tinted pill with an accent bar, like the cards' rounded corners.
        HDC dc = dis->hDC;
        const UiColors& colors = ui_colors();
        const RECT r = dis->rcItem;
        FillRect(dc, &r, window_brush());
        const RECT hr = {r.left, r.top + S(2), r.right - S(4), r.bottom - S(2)};
        const bool selected = (dis->itemState & ODS_SELECTED) != 0;
        if (selected) {
            fill_round_rect(dc, hr, S(6), colors.nav_selected, colors.nav_selected);
            const RECT bar = {hr.left, hr.top + S(9), hr.left + S(3), hr.bottom - S(9)};
            fill_round_rect(dc, bar, S(1), colors.accent, colors.accent);
        }
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, selected ? colors.nav_selected_text
                                  : (colors.dark ? colors.text : RGB(60, 60, 60)));
        RECT icon_rect = {hr.left + S(12), r.top, hr.left + S(36), r.bottom};
        HGDIOBJ old_font = SelectObject(dc, get_icon_font(kFontPt));
        DrawTextW(dc, &kPanelIcons[idx], 1, &icon_rect, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
        SelectObject(dc, old_font);
        RECT tr_rect = {hr.left + S(40), r.top, hr.right - S(4), r.bottom};
        DrawTextW(dc, tr(kPanelKeys[idx]), -1, &tr_rect, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
        return TRUE;
    }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace settings
} // namespace cxxime
