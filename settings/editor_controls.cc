// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "editor_app_internal.h"

#include "i18n.h"

#include <algorithm>
#include <cwchar>
#include <map>
#include <string>
#include <vector>

#include <dwmapi.h>
#include <shlobj.h>
#include <shobjidl.h>

namespace cxxime {
namespace settings {
namespace {

struct Card {
    RECT rect;
    std::wstring title;
    bool visible = true;
};
struct OpenCard {
    int top = 0;
    std::wstring title;
};
std::map<HWND, std::vector<Card>> g_cards;
std::map<HWND, int> g_scroll;  // scrollable pages: how far they are scrolled
std::map<HWND, OpenCard> g_open_cards;

HFONT g_title_font = nullptr;
HFONT g_small_font = nullptr;
std::map<int, HFONT> g_icon_fonts;

int card_radius() { return S(8); }
int card_pad_top() { return S(12); }
int card_title_height() { return S(30); }
int card_pad_bottom() { return S(10); }
int card_gap() { return S(12); }

bool font_installed(const wchar_t* face) {
    LOGFONTW query = {};
    query.lfCharSet = DEFAULT_CHARSET;
    wcscpy_s(query.lfFaceName, face);
    bool found = false;
    HDC dc = GetDC(nullptr);
    EnumFontFamiliesExW(
        dc, &query,
        [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM found_flag) -> int {
            *reinterpret_cast<bool*>(found_flag) = true;
            return 0;
        },
        reinterpret_cast<LPARAM>(&found), 0);
    ReleaseDC(nullptr, dc);
    return found;
}

}  // namespace

float g_dpi = 1.0f;
HFONT g_hFont = nullptr;
int kListW = 0;
int kPadX = 0;
int kPadY = 0;
int kCtrlH = 0;
int kRowH = 0;
int kPanelPadTop = 0;
int kPanelPadLeft = 0;
int kLblW = 0;
int kCtlX = 0;

int S(int value) { return static_cast<int>(value * g_dpi + 0.5f); }

void init_layout() {
    kListW = S(176);
    kPadX = S(192);
    kPadY = S(16);
    kCtrlH = S(kFontPt + 14);
    kRowH = S(kFontPt + 20);
    kPanelPadTop = 0;
    kPanelPadLeft = S(20);  // inside a card
    kLblW = S(110);
    kCtlX = kPanelPadLeft + kLblW + S(8);
}

HFONT get_font() {
    if (!g_hFont) {
        g_hFont = CreateFontW(-S(kFontPt), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, 0,
                              L"Microsoft YaHei UI");
    }
    return g_hFont;
}

HFONT get_title_font() {
    if (!g_title_font) {
        g_title_font = CreateFontW(-S(kFontPt + 1), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
    }
    return g_title_font;
}

HFONT get_small_font() {
    if (!g_small_font) {
        g_small_font = CreateFontW(-S(kFontPt - 2), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, 0, L"Microsoft YaHei UI");
    }
    return g_small_font;
}

HFONT get_icon_font(int point) {
    HFONT& font = g_icon_fonts[point];
    if (!font) {
        static const wchar_t* const face =
            font_installed(L"Segoe Fluent Icons") ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets";
        font = CreateFontW(-S(point), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, 0, face);
    }
    return font;
}

void release_shared_fonts() {
    for (HFONT* font : {&g_hFont, &g_title_font, &g_small_font}) {
        if (*font) {
            DeleteObject(*font);
            *font = nullptr;
        }
    }
    for (auto& [point, font] : g_icon_fonts) {
        if (font) DeleteObject(font);
    }
    g_icon_fonts.clear();
}

int card_begin(HWND panel, int top, const wchar_t* title) {
    g_open_cards[panel] = {top, title ? title : L""};
    return top + card_pad_top() + (title && *title ? card_title_height() : S(4));
}

int card_end(HWND panel, int content_bottom) {
    const OpenCard open = g_open_cards[panel];
    g_open_cards.erase(panel);
    RECT client = {};
    GetClientRect(panel, &client);
    const int bottom = content_bottom + card_pad_bottom();
    g_cards[panel].push_back({{0, open.top, client.right, bottom}, open.title});
    return bottom + card_gap();
}

void clear_cards() {
    g_cards.clear();
    g_open_cards.clear();
    g_scroll.clear();
}

void make_panel_scrollable(HWND panel) {
    // The bar shows from the start (disabled while everything fits), so the page is laid out
    // in the width that is left beside it.
    SetWindowLongPtrW(panel, GWL_STYLE, GetWindowLongPtrW(panel, GWL_STYLE) | WS_VSCROLL);
    SetWindowPos(panel, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    SCROLLINFO info = {sizeof(info), SIF_ALL | SIF_DISABLENOSCROLL, 0, 0, 1, 0, 0};
    SetScrollInfo(panel, SB_VERT, &info, FALSE);
    g_scroll[panel] = 0;
}

void update_panel_scroll(HWND panel) {
    if (g_scroll.find(panel) == g_scroll.end()) return;
    int bottom = 0;
    for (const Card& card : g_cards[panel]) bottom = (std::max)(bottom, static_cast<int>(card.rect.bottom));
    RECT client = {};
    GetClientRect(panel, &client);
    SCROLLINFO info = {sizeof(info), SIF_RANGE | SIF_PAGE | SIF_DISABLENOSCROLL};
    info.nMin = 0;
    info.nMax = bottom + card_gap() + g_scroll[panel];
    info.nPage = static_cast<UINT>(client.bottom);
    SetScrollInfo(panel, SB_VERT, &info, TRUE);
}

namespace {

void scroll_panel_to(HWND panel, int position) {
    SCROLLINFO info = {sizeof(info), SIF_ALL};
    GetScrollInfo(panel, SB_VERT, &info);
    const int last = (std::max)(0, info.nMax - static_cast<int>(info.nPage) + 1);
    position = (std::max)(0, (std::min)(position, last));
    const int old = g_scroll[panel];
    if (position == old) return;
    g_scroll[panel] = position;
    info.fMask = SIF_POS;
    info.nPos = position;
    SetScrollInfo(panel, SB_VERT, &info, TRUE);
    // Cards are kept in page coordinates of the moment they were made: move them along.
    for (Card& card : g_cards[panel]) OffsetRect(&card.rect, 0, old - position);
    ScrollWindowEx(panel, 0, old - position, nullptr, nullptr, nullptr, nullptr,
                   SW_SCROLLCHILDREN | SW_INVALIDATE | SW_ERASE);
    // The controls too, now: left to the idle loop they lag behind the page while the wheel
    // turns (about 2 ms for the General page).
    RedrawWindow(panel, nullptr, nullptr, RDW_UPDATENOW | RDW_ALLCHILDREN);
}

}  // namespace

int clear_panel(HWND panel) {
    for (HWND child = GetWindow(panel, GW_CHILD); child;) {
        const HWND next = GetWindow(child, GW_HWNDNEXT);
        DestroyWindow(child);
        child = next;
    }
    g_cards.erase(panel);
    g_open_cards.erase(panel);
    int position = 0;
    const auto scroll = g_scroll.find(panel);
    if (scroll != g_scroll.end()) {
        position = scroll->second;
        scroll->second = 0;
        SetScrollPos(panel, SB_VERT, 0, TRUE);
    }
    InvalidateRect(panel, nullptr, TRUE);
    return position;
}

void scroll_panel(HWND panel, int position) {
    if (g_scroll.find(panel) != g_scroll.end()) scroll_panel_to(panel, position);
}

namespace {

// WM_VSCROLL / WM_MOUSEWHEEL on a scrollable page; false for any other page.
bool scroll_message(HWND panel, UINT message, WPARAM wparam) {
    if (g_scroll.find(panel) == g_scroll.end()) return false;
    SCROLLINFO info = {sizeof(info), SIF_ALL};
    GetScrollInfo(panel, SB_VERT, &info);
    int position = g_scroll[panel];
    const int line = kRowH;
    if (message == WM_MOUSEWHEEL) {
        position -= GET_WHEEL_DELTA_WPARAM(wparam) * line / WHEEL_DELTA * 2;
    } else {
        switch (LOWORD(wparam)) {
        case SB_LINEUP: position -= line; break;
        case SB_LINEDOWN: position += line; break;
        case SB_PAGEUP: position -= static_cast<int>(info.nPage); break;
        case SB_PAGEDOWN: position += static_cast<int>(info.nPage); break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: position = info.nTrackPos; break;
        case SB_TOP: position = 0; break;
        case SB_BOTTOM: position = info.nMax; break;
        default: return true;
        }
    }
    scroll_panel_to(panel, position);
    return true;
}

}  // namespace

void set_card_visible(HWND panel, int index, bool visible) {
    auto found = g_cards.find(panel);
    if (found == g_cards.end() || index < 0 || index >= static_cast<int>(found->second.size()) ||
        found->second[index].visible == visible) {
        return;
    }
    found->second[index].visible = visible;
    InvalidateRect(panel, &found->second[index].rect, TRUE);
}

void paint_panel(HWND panel, HDC dc) {
    RECT client = {};
    GetClientRect(panel, &client);
    FillRect(dc, &client, window_brush());
    const UiColors& colors = ui_colors();
    const auto found = g_cards.find(panel);
    if (found == g_cards.end()) return;
    HGDIOBJ old_font = SelectObject(dc, get_title_font());
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, colors.text);
    for (const Card& card : found->second) {
        if (!card.visible) continue;
        RECT rect = card.rect;
        rect.right -= 1;  // the outline inside the page
        fill_round_rect(dc, rect, card_radius(), colors.card, colors.border);
        if (!card.title.empty()) {
            RECT title = {rect.left + kPanelPadLeft, rect.top + card_pad_top(),
                          rect.right - kPanelPadLeft, rect.top + card_pad_top() + card_title_height()};
            DrawTextW(dc, card.title.c_str(), -1, &title,
                      DT_SINGLELINE | DT_TOP | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
        }
    }
    SelectObject(dc, old_font);
}

int make_label(const wchar_t* text, int x, int y, HWND parent) {
    HDC dc = GetDC(parent);
    HFONT old_font = static_cast<HFONT>(SelectObject(dc, get_font()));
    SIZE size;
    GetTextExtentPoint32W(dc, text, static_cast<int>(wcslen(text)), &size);
    SelectObject(dc, old_font);
    ReleaseDC(parent, dc);
    int width = size.cx + S(4);
    HWND control =
        CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_RIGHT, x, y, width, kCtrlH,
                        parent, nullptr, GetModuleHandle(nullptr), nullptr);
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(get_font()), TRUE);
    return x + width + S(8);
}

int label_width(std::initializer_list<const char*> keys) {
    HDC dc = GetDC(nullptr);
    HGDIOBJ old_font = SelectObject(dc, get_font());
    int width = 0;
    for (const char* key : keys) {
        const wchar_t* text = tr(key);
        SIZE size = {};
        GetTextExtentPoint32W(dc, text, static_cast<int>(wcslen(text)), &size);
        width = (std::max)(width, static_cast<int>(size.cx));
    }
    SelectObject(dc, old_font);
    ReleaseDC(nullptr, dc);
    return width + S(8);
}

// Labels are centered on the row, like the text of the control next to them.
void make_aligned_label(const wchar_t* text, int y, HWND parent) {
    HWND control = CreateWindowExW(0, L"STATIC", text,
                                   WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_CENTERIMAGE,
                                   kPanelPadLeft, y, kLblW, kCtrlH, parent, nullptr,
                                   GetModuleHandle(nullptr), nullptr);
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(get_font()), TRUE);
}

int make_aligned_label(const wchar_t* text, int x, int width, int y, HWND parent) {
    HWND control = CreateWindowExW(0, L"STATIC", text,
                                   WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_CENTERIMAGE, x, y, width,
                                   kCtrlH, parent, nullptr, GetModuleHandle(nullptr), nullptr);
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(get_font()), TRUE);
    return x + width + S(8);
}

HWND make_page_button(int id, const wchar_t* text, int x, int y, int width, int height,
                      HWND parent) {
    HWND control = CreateWindowExW(0, L"BUTTON", text,
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, x, y, width,
                                   height, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                   GetModuleHandle(nullptr), nullptr);
    SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(get_font()), TRUE);
    enable_button_hover(control);
    return control;
}

HWND make_button(int id, const wchar_t* text, int x, int y, int width, HWND parent) {
    return make_page_button(id, text, x, y, width, S(30), parent);
}

HWND make_edit(int id, int x, int y, int width, HWND parent) {
    HWND edit =
        CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | ES_NUMBER, x, y,
                        width, kCtrlH, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                        GetModuleHandle(nullptr), nullptr);
    SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(get_font()), TRUE);
    return edit;
}

namespace {

LRESULT CALLBACK ComboWheelProc(HWND combo, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id,
                                DWORD_PTR) {
    if (message == WM_MOUSEWHEEL && !SendMessageW(combo, CB_GETDROPPEDSTATE, 0, 0)) {
        return SendMessageW(GetParent(combo), WM_MOUSEWHEEL, wparam, lparam);
    }
    if (message == WM_NCDESTROY) RemoveWindowSubclass(combo, ComboWheelProc, id);
    return DefSubclassProc(combo, message, wparam, lparam);
}

}  // namespace

void scroll_page_on_wheel(HWND combo) {
    if (combo) SetWindowSubclass(combo, ComboWheelProc, 1, 0);
}

// Never past the right edge of the card: long labels (English) move the controls right.
static int fit_width(HWND parent, int x, int width) {
    RECT client = {};
    if (!GetClientRect(parent, &client) || client.right <= 0) {
        return width;
    }
    return (std::max)(S(40), (std::min)(width, static_cast<int>(client.right) - kPanelPadLeft - x));
}

HWND make_combo(int id, int x, int y, int width, HWND parent) {
    width = fit_width(parent, x, width);
    HWND combo =
        CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                        x, y, width, 200, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                        GetModuleHandle(nullptr), nullptr);
    SendMessageW(combo, WM_SETFONT, reinterpret_cast<WPARAM>(get_font()), TRUE);
    scroll_page_on_wheel(combo);
    return combo;
}

void set_combo_drop_count(HWND combo, int count) {
    if (!combo || count <= 0) {
        return;
    }
    RECT rect = {};
    GetWindowRect(combo, &rect);
    SetWindowPos(combo, nullptr, 0, 0, rect.right - rect.left, kCtrlH * (count + 1),
                 SWP_NOMOVE | SWP_NOZORDER);
}

HWND make_check(int id, const wchar_t* text, int x, int y, int width, HWND parent) {
    width = fit_width(parent, x, width);
    HWND check =
        CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, x,
                                 y, width, kCtrlH, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                 GetModuleHandle(nullptr), nullptr);
    SendMessageW(check, WM_SETFONT, reinterpret_cast<WPARAM>(get_font()), TRUE);
    return check;
}

HWND make_radio(int id, const wchar_t* text, int x, int y, int width, HWND parent, bool group) {
    width = fit_width(parent, x, width);
    HWND radio = CreateWindowExW(
        0, L"BUTTON", text,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON | (group ? WS_GROUP : 0), x, y,
        width, kCtrlH, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandle(nullptr), nullptr);
    SendMessageW(radio, WM_SETFONT, reinterpret_cast<WPARAM>(get_font()), TRUE);
    return radio;
}

void combo_add(HWND combo, const wchar_t* text) {
    SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
}

void combo_sel(HWND combo, const wchar_t* text) {
    int index = static_cast<int>(SendMessageW(combo, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1),
                                 reinterpret_cast<LPARAM>(text)));
    if (index >= 0) {
        SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(index), 0);
    }
}

std::wstring utf8_to_wstr(const std::string& text) {
    if (text.empty()) {
        return {};
    }
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                     static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0) {
        return {};
    }
    std::wstring result(length, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                        &result[0], length);
    return result;
}

std::string wstr_to_utf8(const std::wstring& text) {
    if (text.empty()) {
        return {};
    }
    int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
                                     static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (length <= 0) {
        return {};
    }
    std::string result(length, '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                        &result[0], length, nullptr, nullptr);
    return result;
}

std::string edit_text_utf8(HWND edit) {
    int length = GetWindowTextLengthW(edit);
    if (length <= 0) {
        return {};
    }
    std::wstring text(length + 1, L'\0');
    GetWindowTextW(edit, &text[0], length + 1);
    text.resize(length);
    return wstr_to_utf8(text);
}

std::wstring path_for_display(const std::string& path) {
    std::string normalized = path;
    std::replace(normalized.begin(), normalized.end(), '/', '\\');
    return utf8_to_wstr(normalized);
}

void set_edit_int(HWND edit, int value) {
    wchar_t buffer[32];
    _itow_s(value, buffer, 10);
    SetWindowTextW(edit, buffer);
}

int get_edit_int(HWND edit) {
    wchar_t buffer[32];
    GetWindowTextW(edit, buffer, 32);
    return _wtoi(buffer);
}

bool get_check(HWND control) { return SendMessageW(control, BM_GETCHECK, 0, 0) == BST_CHECKED; }

void set_check(HWND control, bool checked) {
    SendMessageW(control, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
}

int combo_index(HWND combo) {
    return combo ? static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0)) : -1;
}

void combo_set_index(HWND combo, int index) {
    if (combo) {
        SendMessageW(combo, CB_SETCURSEL, index, 0);
    }
}

// ---- Shared page helpers ----

int radio_row(HWND panel, int x0, int labels, int y, const char* label_key,
              std::initializer_list<std::pair<int, const char*>> items,
              std::initializer_list<HWND*> handles) {
    RECT client = {};
    GetClientRect(panel, &client);
    const int x = make_aligned_label(tr(label_key), x0, labels, y, panel);
    // S(110) apart when that fits the card; otherwise (long English labels) each as wide as its
    // text and the button.
    const int option_width = S(110);
    bool spaced = x + static_cast<int>(items.size()) * option_width <=
                  static_cast<int>(client.right) - kPanelPadLeft;
    for (const auto& item : items) {
        spaced = spaced && label_width({item.second}) + S(24) <= option_width;
    }
    auto handle = handles.begin();
    int option_x = x;
    bool first = true;
    for (const auto& [id, key] : items) {
        const int width = spaced ? option_width : label_width({key}) + S(24);
        HWND radio = make_radio(id, tr(key), option_x, y, width - S(6), panel, first);
        if (handle != handles.end()) {
            if (*handle) **handle = radio;
            ++handle;
        }
        option_x += width;
        first = false;
    }
    return x;
}

namespace {

int text_width(const wchar_t* text) {
    HDC dc = GetDC(nullptr);
    HGDIOBJ old_font = SelectObject(dc, get_font());
    SIZE size = {};
    GetTextExtentPoint32W(dc, text, static_cast<int>(wcslen(text)), &size);
    SelectObject(dc, old_font);
    ReleaseDC(nullptr, dc);
    return size.cx;
}

}  // namespace

int layout_button_row(HWND panel, int x, int y, std::initializer_list<ButtonSpec> buttons) {
    RECT client = {};
    GetClientRect(panel, &client);
    const int gap = S(8);
    const int right = static_cast<int>(client.right) - kPanelPadLeft;
    const int height = S(30);
    int button_x = x;
    for (const ButtonSpec& spec : buttons) {
        const int width = (std::max)(S(72), text_width(spec.text) + S(28));
        if (button_x > x && button_x + width > right) {  // the next row
            button_x = x;
            y += height + S(8);
        }
        HWND button = make_button(spec.id, spec.text, button_x, y, width, panel);
        if (spec.primary) set_button_primary(button, true);
        if (spec.handle) *spec.handle = button;
        button_x += width + gap;
    }
    return y + height;
}

namespace {

LRESULT CALLBACK ListWheelProc(HWND list, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id,
                               DWORD_PTR) {
    if (message == WM_MOUSEWHEEL) {
        const int count = static_cast<int>(SendMessageW(list, LB_GETCOUNT, 0, 0));
        const int height = static_cast<int>(SendMessageW(list, LB_GETITEMHEIGHT, 0, 0));
        RECT client = {};
        GetClientRect(list, &client);
        if (height <= 0 || count * height <= client.bottom) {  // nothing to scroll in the list
            return SendMessageW(GetParent(list), WM_MOUSEWHEEL, wparam, lparam);
        }
    }
    if (message == WM_NCDESTROY) RemoveWindowSubclass(list, ListWheelProc, id);
    return DefSubclassProc(list, message, wparam, lparam);
}

}  // namespace

void scroll_page_on_wheel_unless_list_scrolls(HWND list) {
    if (list) SetWindowSubclass(list, ListWheelProc, 1, 0);
}

// ---- Import: where from, file dialogs ----

namespace {

void set_start_folder(IFileOpenDialog* dialog) {
    PWSTR downloads = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &downloads))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(downloads, nullptr, IID_PPV_ARGS(&item)))) {
            dialog->SetDefaultFolder(item);
            item->Release();
        }
        CoTaskMemFree(downloads);
    }
}

bool run_open_dialog(HWND owner, std::wstring* path) {
    IFileOpenDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&dialog)))) {
        return false;
    }
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST);
    dialog->SetTitle(tr("import.pick_zip"));
    const std::wstring zips = tr("import.zip_type");
    const COMDLG_FILTERSPEC filters[] = {{zips.c_str(), L"*.zip"}, {tr("import.all_files"), L"*.*"}};
    dialog->SetFileTypes(2, filters);
    set_start_folder(dialog);
    bool chosen = false;
    IShellItem* result = nullptr;
    if (SUCCEEDED(dialog->Show(owner)) && SUCCEEDED(dialog->GetResult(&result))) {
        PWSTR name = nullptr;
        if (SUCCEEDED(result->GetDisplayName(SIGDN_FILESYSPATH, &name))) {
            *path = name;
            CoTaskMemFree(name);
            chosen = !path->empty();
        }
        result->Release();
    }
    dialog->Release();
    return chosen;
}

}  // namespace

bool pick_zip_file(HWND owner, std::wstring* path) { return run_open_dialog(owner, path); }

// ---- prompt_text: one line of text in a box of its own ----

namespace {

constexpr wchar_t kPromptClass[] = L"ZhiyiSettingsPromptClass";
constexpr int kPromptEditId = 201;

struct PromptState {
    HWND edit = nullptr;
    HWND ok = nullptr;
    bool accepted = false;
    bool done = false;
    int footer_top = 0;
};

std::wstring trimmed(std::wstring text) {
    const auto blank = [](wchar_t ch) { return ch == L' ' || ch == L'\t' || ch == L'　'; };
    while (!text.empty() && blank(text.back())) text.pop_back();
    std::size_t start = 0;
    while (start < text.size() && blank(text[start])) ++start;
    return text.substr(start);
}

std::wstring edit_text(HWND edit) {
    const int length = GetWindowTextLengthW(edit);
    if (length <= 0) return {};
    std::wstring text(static_cast<std::size_t>(length) + 1, L'\0');
    GetWindowTextW(edit, &text[0], length + 1);
    text.resize(static_cast<std::size_t>(length));
    return text;
}

LRESULT CALLBACK PromptProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* state = reinterpret_cast<PromptState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    const UiColors& colors = ui_colors();
    switch (message) {
    case WM_CTLCOLORSTATIC: {
        HDC dc = reinterpret_cast<HDC>(wparam);
        SetTextColor(dc, colors.text);
        SetBkColor(dc, colors.window);
        return reinterpret_cast<LRESULT>(window_brush());
    }
    case WM_CTLCOLOREDIT: {
        HDC dc = reinterpret_cast<HDC>(wparam);
        SetTextColor(dc, colors.text);
        SetBkColor(dc, colors.control);
        return reinterpret_cast<LRESULT>(control_brush());
    }
    case WM_DRAWITEM: {
        const auto* item = reinterpret_cast<const DRAWITEMSTRUCT*>(lparam);
        if (item->CtlType == ODT_BUTTON) {
            draw_button(*item);
            return TRUE;
        }
        break;
    }
    case WM_ERASEBKGND: {
        RECT rect;
        GetClientRect(window, &rect);
        FillRect(reinterpret_cast<HDC>(wparam), &rect, window_brush());
        return 1;
    }
    case WM_PAINT: {  // the outline, and a line above the buttons
        PAINTSTRUCT paint;
        HDC dc = BeginPaint(window, &paint);
        RECT rect;
        GetClientRect(window, &rect);
        HPEN pen = CreatePen(PS_SOLID, 1, colors.border);
        HGDIOBJ old_pen = SelectObject(dc, pen);
        HGDIOBJ old_brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        if (state) {
            MoveToEx(dc, 0, state->footer_top, nullptr);
            LineTo(dc, rect.right, state->footer_top);
        }
        Rectangle(dc, 0, 0, rect.right, rect.bottom);
        SelectObject(dc, old_brush);
        SelectObject(dc, old_pen);
        DeleteObject(pen);
        EndPaint(window, &paint);
        return 0;
    }
    case DM_GETDEFID:  // Enter in IsDialogMessage
        return MAKELRESULT(IDOK, DC_HASDEFID);
    case WM_COMMAND: {
        if (!state) break;
        const int id = LOWORD(wparam);
        if (id == kPromptEditId && HIWORD(wparam) == EN_CHANGE) {
            EnableWindow(state->ok, !trimmed(edit_text(state->edit)).empty());
        } else if (id == IDOK) {
            if (IsWindowEnabled(state->ok)) {
                state->accepted = true;
                state->done = true;
            }
        } else if (id == IDCANCEL) {
            state->done = true;
        }
        return 0;
    }
    case WM_CLOSE:
        if (state) state->done = true;
        return 0;
    default:
        break;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

}  // namespace

bool prompt_text(HWND owner, const wchar_t* title, const wchar_t* caption, std::wstring* text,
                 int max_chars) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc = {sizeof(wc)};
        wc.style = CS_DROPSHADOW;
        wc.lpfnWndProc = PromptProc;
        wc.hInstance = GetModuleHandle(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kPromptClass;
        registered = RegisterClassExW(&wc) != 0;
        if (!registered) return false;
    }
    const int pad = S(24);
    const int width = S(440);
    const int field_width = width - 2 * pad;
    const int footer_top = pad + S(40) + S(26) + kCtrlH + pad;
    const int height = footer_top + S(72);
    RECT owner_rect = {};
    GetWindowRect(owner, &owner_rect);
    const int x = owner_rect.left + ((owner_rect.right - owner_rect.left) - width) / 2;
    const int y = owner_rect.top + ((owner_rect.bottom - owner_rect.top) - height) / 2;

    PromptState state;
    state.footer_top = footer_top;
    HWND dialog = CreateWindowExW(WS_EX_CONTROLPARENT, kPromptClass, title,
                                  WS_POPUP | WS_CLIPCHILDREN, x, y, width, height, owner, nullptr,
                                  GetModuleHandle(nullptr), nullptr);
    if (!dialog) return false;
    SetWindowLongPtrW(dialog, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&state));
    const DWORD round = 2;  // DWMWCP_ROUND (Windows 11)
    DwmSetWindowAttribute(dialog, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof(round));

    int top = pad;
    HWND heading = CreateWindowExW(0, L"STATIC", title, WS_CHILD | WS_VISIBLE | SS_LEFT, pad, top,
                                   field_width, S(30), dialog, nullptr, GetModuleHandle(nullptr),
                                   nullptr);
    SendMessageW(heading, WM_SETFONT, reinterpret_cast<WPARAM>(get_title_font()), TRUE);
    top += S(40);
    HWND label = CreateWindowExW(0, L"STATIC", caption, WS_CHILD | WS_VISIBLE | SS_LEFT, pad, top,
                                 field_width, S(24), dialog, nullptr, GetModuleHandle(nullptr),
                                 nullptr);
    SendMessageW(label, WM_SETFONT, reinterpret_cast<WPARAM>(get_font()), TRUE);
    top += S(26);
    state.edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, pad, top,
                                 field_width, kCtrlH, dialog,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(kPromptEditId)),
                                 GetModuleHandle(nullptr), nullptr);
    SendMessageW(state.edit, WM_SETFONT, reinterpret_cast<WPARAM>(get_font()), TRUE);
    if (max_chars > 0) SendMessageW(state.edit, EM_SETLIMITTEXT, static_cast<WPARAM>(max_chars), 0);
    const int button_width = (field_width - S(10)) / 2;
    state.ok = make_page_button(IDOK, tr("button.ok"), pad, footer_top + S(20), button_width, S(32),
                                dialog);
    set_button_primary(state.ok, true);
    make_page_button(IDCANCEL, tr("button.cancel"), pad + button_width + S(10), footer_top + S(20),
                     button_width, S(32), dialog);
    SetWindowTextW(state.edit, text->c_str());
    EnableWindow(state.ok, !trimmed(*text).empty());
    style_popup(dialog);

    // Modal: the window waits while the box is up.
    EnableWindow(owner, FALSE);
    ShowWindow(dialog, SW_SHOW);
    SetFocus(state.edit);
    SendMessageW(state.edit, EM_SETSEL, 0, -1);
    MSG msg;
    bool quit = false;
    while (!state.done) {
        if (GetMessageW(&msg, nullptr, 0, 0) <= 0) {
            quit = true;
            break;
        }
        if (!IsDialogMessageW(dialog, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (state.accepted) *text = trimmed(edit_text(state.edit));
    EnableWindow(owner, TRUE);
    SetActiveWindow(owner);
    DestroyWindow(dialog);
    if (quit) PostQuitMessage(static_cast<int>(msg.wParam));
    return state.accepted;
}

LRESULT CALLBACK PanelForwardProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam,
                                  UINT_PTR subclass_id, DWORD_PTR reference_data) {
    if (message == WM_COMMAND) {
        SendMessageW(reinterpret_cast<HWND>(reference_data), WM_COMMAND, wparam, lparam);
        return 0;
    }
    if (message == WM_NOTIFY) {  // the result matters for custom drawing
        return SendMessageW(reinterpret_cast<HWND>(reference_data), WM_NOTIFY, wparam, lparam);
    }
    if (message == WM_DRAWITEM || message == WM_MEASUREITEM || message == WM_CTLCOLORSTATIC ||
        message == WM_CTLCOLORBTN || message == WM_CTLCOLOREDIT || message == WM_CTLCOLORLISTBOX) {
        return SendMessageW(reinterpret_cast<HWND>(reference_data), message, wparam, lparam);
    }
    if ((message == WM_VSCROLL || message == WM_MOUSEWHEEL) &&
        scroll_message(window, message, wparam)) {
        return 0;
    }
    // A STATIC window is transparent to the mouse (HTTRANSPARENT), its scroll bar included, so
    // the bar could not be clicked or dragged; the default hit test finds it.
    // The same transparency sent the mouse wheel over labels and empty parts of a scrolling page
    // past the page to the main window, which dropped it: the page scrolled only while the
    // pointer happened to be over a button. A scrolling page takes the mouse itself.
    if (message == WM_NCHITTEST) {
        const LRESULT hit = DefWindowProcW(window, message, wparam, lparam);
        if (hit == HTVSCROLL) return hit;
        if (hit == HTCLIENT && g_scroll.find(window) != g_scroll.end()) return HTCLIENT;
    }
    // Clicks and drags on the bar: the default handling runs the scroll loop (WM_VSCROLL above).
    if ((message == WM_NCLBUTTONDOWN || message == WM_NCLBUTTONDBLCLK) && wparam == HTVSCROLL) {
        return DefWindowProcW(window, message, wparam, lparam);
    }
    // The page draws its cards; themed check boxes ask for this background too.
    if (message == WM_ERASEBKGND || message == WM_PRINTCLIENT) {
        paint_panel(window, reinterpret_cast<HDC>(wparam));
        return 1;
    }
    if (message == WM_PAINT) {
        PAINTSTRUCT paint;
        HDC dc = BeginPaint(window, &paint);
        paint_panel(window, dc);
        EndPaint(window, &paint);
        return 0;
    }
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(window, PanelForwardProc, subclass_id);
    }
    return DefSubclassProc(window, message, wparam, lparam);
}

bool copy_text_to_clipboard(HWND owner, const wchar_t* text) {
    const size_t character_count = wcslen(text) + 1;
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, character_count * sizeof(wchar_t));
    if (!memory) {
        return false;
    }
    auto* destination = static_cast<wchar_t*>(GlobalLock(memory));
    if (!destination) {
        GlobalFree(memory);
        return false;
    }
    wcscpy_s(destination, character_count, text);
    GlobalUnlock(memory);
    if (!OpenClipboard(owner)) {
        GlobalFree(memory);
        return false;
    }
    const bool copied =
        EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
    CloseClipboard();
    if (!copied) {
        GlobalFree(memory);
    }
    return copied;
}

} // namespace settings
} // namespace cxxime
