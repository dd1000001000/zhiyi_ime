// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The Skin page (docs/skins.md, docs/settings-guide.md): the looks of the candidate box. A list of
// the two built-in looks (white and black; they cannot be renamed or deleted), then the skins
// the user imported. A skin is chosen with "Use" (or a double click) and applies at once: its id
// and base theme go to zhiyi-server in a patch (patch_user_config) and into config_, so a later
// Apply does not undo it. Import (a folder or a .zip), rename and delete (to the Recycle Bin) work
// on the files in the user's skins folder through skin_manage.h; the server is only asked when the
// skin in use changes. The Settings window's own light / dark look is not part of this page
// (General > ui.settings_theme).

#include "editor_app.h"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <system_error>
#include <vector>

#include <shellapi.h>

#include <json.hpp>

#include <cxxime/control_client.h>
#include <cxxime/data_path.h>
#include <cxxime/problem_log.h>
#include <cxxime/skin_manage.h>
#include <cxxime/skin_package.h>

#include "editor_app_internal.h"
#include "i18n.h"
#include "skin_page_util.h"

namespace cxxime {
namespace settings {
namespace {

// Ids 7000-7099 belong to this page (6900-6999: Custom models; 5100-5699 and 6300-6699: lists).
constexpr int kSkinListId = 7000;
constexpr int kSkinUseId = 7001;
constexpr int kSkinImportId = 7002;
constexpr int kSkinRenameId = 7003;
constexpr int kSkinDeleteId = 7004;
constexpr int kSkinRefreshId = 7005;
constexpr int kSkinOpenId = 7006;
constexpr int kSkinFirstId = 7000;
constexpr int kSkinLastId = 7099;

constexpr int kVisibleRows = 4;     // the list's height; more rows scroll inside it
constexpr int kRowHeight = 64;      // DIP
constexpr int kSwatchWidth = 132;   // DIP, the preview of the candidate box
constexpr int kSwatchHeight = 44;
constexpr int kMaxNameChars = 40;   // the longest display name (as skin.json allows)
constexpr int kMinNameWidth = 72;   // DIP of a long name kept before its tags (the rest is cut)
constexpr int kPatchTimeoutMs = 10000;  // the server applies the settings before it answers

// One row of the list.
struct SkinRow {
    SkinEntry entry;                            // entry.package: its colors, for the preview
    std::wstring name;                          // as shown (the user's own name first)
    bool missing = false;                       // configured, but there is no such folder
    bool builtin() const { return entry.builtin_look(); }
};

// The page's state. EditorApp is one window; these are made again with the page (DPI change,
// language change) and filled by populate_skin().
std::vector<SkinRow> g_rows;
HWND g_list = nullptr;
HWND g_status = nullptr;
HWND g_use = nullptr, g_rename = nullptr, g_delete = nullptr;
std::string g_chosen_id;  // the row picked in the list (not the one in use), kept outside the control
std::wstring g_note;      // a one-time line under the list (imported, ...)

// `text` with {0}, {1} replaced, in one pass (skin_page_util.h).
std::wstring format(const wchar_t* text, std::initializer_list<std::wstring> values) {
    return skins::format_text(text, values);
}

// A diagnostic as the page shows it: the text in the UI language, then its place in skin.json.
std::wstring diagnostic_text(const SkinDiagnostic& item, bool english) {
    std::wstring text = utf8_to_wstr(english ? item.en : item.zh);
    if (!item.pointer.empty()) text += L" (" + utf8_to_wstr(item.pointer) + L")";
    return text;
}

// Text from a file the user wrote (names, descriptions) on one line: no control characters.
std::wstring one_line(const std::string& utf8) {
    std::wstring text = utf8_to_wstr(utf8);
    for (wchar_t& ch : text) {
        if (ch < 0x20 || (ch >= 0x7F && ch <= 0x9F) || (ch >= 0x2028 && ch <= 0x202E) ||
            (ch >= 0x2066 && ch <= 0x2069)) {  // line breaks and direction overrides
            ch = L' ';
        }
    }
    return text;
}

SkinRow* chosen_row() {
    for (SkinRow& row : g_rows) {
        if (row.entry.id == g_chosen_id) return &row;
    }
    return nullptr;
}

int row_index(const std::string& id) {
    for (std::size_t i = 0; i < g_rows.size(); ++i) {
        if (g_rows[i].entry.id == id) return static_cast<int>(i);
    }
    return -1;
}

// Enter in the list is "Use" (to the dialog loop it would be OK, which saves and closes the window).
LRESULT CALLBACK SkinListProc(HWND list, UINT message, WPARAM wparam, LPARAM lparam,
                              UINT_PTR id, DWORD_PTR) {
    if (message == WM_GETDLGCODE && lparam) {
        const MSG* key = reinterpret_cast<const MSG*>(lparam);
        if (key->message == WM_KEYDOWN && key->wParam == VK_RETURN) {
            return DLGC_WANTMESSAGE | DefSubclassProc(list, message, wparam, lparam);
        }
    }
    if (message == WM_KEYDOWN && wparam == VK_RETURN) {
        SendMessageW(GetParent(list), WM_COMMAND, MAKEWPARAM(kSkinListId, LBN_DBLCLK),
                     reinterpret_cast<LPARAM>(list));
        return 0;
    }
    if (message == WM_NCDESTROY) RemoveWindowSubclass(list, SkinListProc, id);
    return DefSubclassProc(list, message, wparam, lparam);
}

// The buttons that depend on the chosen row.
void update_buttons() {
    const SkinRow* row = chosen_row();
    // A disabled button cannot keep the keyboard focus (it would be lost): the list gets it first.
    const auto enable = [](HWND button, bool on) {
        if (!button) return;
        if (!on && GetFocus() == button && IsWindow(g_list)) SetFocus(g_list);
        EnableWindow(button, on);
    };
    enable(g_use, row && row->entry.ok && !row->missing);
    enable(g_rename, row && !row->missing && row->entry.renamable());
    enable(g_delete, row && !row->missing && row->entry.deletable());
}

// ---- Drawing ----

COLORREF color_of(const std::optional<SkinColor>& skin, COLORREF otherwise, COLORREF under) {
    if (!skin) return otherwise;
    const SkinColor flat = skin_flatten(*skin, SkinColor{GetRValue(under), GetGValue(under),
                                                         GetBValue(under), 255});
    return RGB(flat.r, flat.g, flat.b);
}

COLORREF scheme_color(int value, COLORREF otherwise) {
    return value < 0 ? otherwise : static_cast<COLORREF>(value);  // 0x00BBGGRR, as COLORREF
}

// The colors of a miniature candidate box: the skin's, each missing one from its base theme.
struct Look {
    COLORREF background, border, text, highlight_background, highlight_text;
};

Look look_of(const SkinRow& row, const Config& config) {
    std::string base = row.entry.id == kSkinDarkId ? "moon_dark" : "moon_light";
    const SkinPackage* package = row.entry.package.get();
    if (package) base = package->base;
    const bool dark = base == "moon_dark";
    Look look = {dark ? RGB(32, 32, 32) : RGB(255, 255, 255),
                 dark ? RGB(70, 70, 70) : RGB(200, 200, 200),
                 dark ? RGB(240, 240, 240) : RGB(40, 40, 40),
                 dark ? RGB(0, 95, 184) : RGB(0, 103, 192), RGB(255, 255, 255)};
    const auto scheme = config.preset_color_schemes.find(base);
    if (scheme != config.preset_color_schemes.end()) {
        const Config::SchemeColors& colors = scheme->second;
        look.background = scheme_color(colors.back_color, look.background);
        look.border = scheme_color(colors.border_color, look.border);
        look.text = scheme_color(colors.candidate_text_color, look.text);
        look.highlight_background =
            scheme_color(colors.hilited_candidate_back_color, look.highlight_background);
        look.highlight_text = scheme_color(colors.hilited_candidate_text_color, look.highlight_text);
    }
    if (package) {
        const SkinColors& colors = package->horizontal.colors;
        const COLORREF under = look.background;
        look.background = color_of(colors.background, look.background, under);
        look.border = color_of(colors.border, look.border, look.background);
        look.text = color_of(colors.text, look.text, look.background);
        look.highlight_background =
            color_of(colors.highlight_background, look.highlight_background, look.background);
        look.highlight_text = color_of(colors.highlight_text, look.highlight_text,
                                      look.highlight_background);
    }
    return look;
}

void draw_swatch(HDC dc, const RECT& box, const SkinRow& row, const Config& config) {
    const Look look = look_of(row, config);
    fill_round_rect(dc, box, S(6), look.background, look.border);
    const int pad = S(8);
    const RECT first = {box.left + pad, box.top + S(9), box.left + S(66), box.bottom - S(9)};
    fill_round_rect(dc, first, S(4), look.highlight_background, look.highlight_background);
    HGDIOBJ old_font = SelectObject(dc, get_small_font());
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, look.highlight_text);
    RECT text = first;
    DrawTextW(dc, L"1 你好", -1, &text, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
    SetTextColor(dc, look.text);
    text = {first.right + S(4), box.top, box.right - S(4), box.bottom};
    DrawTextW(dc, L"2 知意", -1, &text, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
    SelectObject(dc, old_font);
}

}  // namespace

// ---- The page ----

void EditorApp::create_skin_panel(HWND panel) {
    const int x0 = kPanelPadLeft;
    RECT client = {};
    GetClientRect(panel, &client);
    const int width = static_cast<int>(client.right) - x0 * 2;

    int y = card_begin(panel, kPanelPadTop, tr("skin.card"));
    const int hint_count = hint_lines(tr("skin.hint"), x0, width, panel);
    make_hint(tr("skin.hint"), x0, y, width, panel, hint_count);
    y += S(hint_count * (kFontPt + 6) + 6);

    g_list = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY |
                                 LBS_OWNERDRAWFIXED | LBS_NOINTEGRALHEIGHT,
                             x0, y, width, S(kVisibleRows * kRowHeight + 4), panel,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(kSkinListId)),
                             GetModuleHandle(nullptr), nullptr);
    SendMessageW(g_list, WM_SETFONT, reinterpret_cast<WPARAM>(get_font()), TRUE);
    SendMessageW(g_list, LB_SETITEMHEIGHT, 0, S(kRowHeight));
    scroll_page_on_wheel_unless_list_scrolls(g_list);
    SetWindowSubclass(g_list, SkinListProc, 2, 0);
    y += S(kVisibleRows * kRowHeight + 4 + 10);

    y = layout_button_row(panel, x0, y,
                          {{kSkinUseId, tr("skin.use"), true, &g_use},
                           {kSkinImportId, tr("skin.import"), false, nullptr},
                           {kSkinRenameId, tr("skin.rename"), false, &g_rename},
                           {kSkinDeleteId, tr("skin.delete"), false, &g_delete},
                           {kSkinRefreshId, tr("skin.refresh"), false, nullptr},
                           {kSkinOpenId, tr("skin.open_folder"), false, nullptr}});
    y += S(8);
    g_status = make_hint(L"", x0, y, width, panel, 2);
    // Messages quote file names: '&' is a character, not an access key.
    SetWindowLongPtrW(g_status, GWL_STYLE, GetWindowLongPtrW(g_status, GWL_STYLE) | SS_NOPREFIX);
    y += S(2 * (kFontPt + 6) + 4);
    y = card_end(panel, y);

    create_box_card(panel, y);
    g_rows.clear();
}

// The list again from the folders; the row in use is marked, the chosen one kept.
void EditorApp::populate_skin() {
    if (!g_list) return;
    const SkinRoots roots = default_skin_roots();
    const bool english = ui_language_.rfind("en", 0) == 0;

    g_rows.clear();
    for (SkinEntry& entry : list_skins(roots)) {
        SkinRow row;
        row.entry = std::move(entry);
        if (row.builtin()) {
            row.name = tr(row.entry.id == kSkinDarkId ? "skin.builtin_dark" : "skin.builtin_light");
        } else {
            row.name = one_line(skin_display_name(row.entry, english));
            if (row.name.empty()) row.name = utf8_to_wstr(row.entry.id);
        }
        g_rows.push_back(std::move(row));
    }
    // The configured skin stays listed when its folder is gone, so that saving the other settings
    // does not drop it.
    if (!config_.skin.empty() && row_index(config_.skin) < 0) {
        SkinRow row;
        row.entry.id = config_.skin;
        row.entry.origin = SkinOrigin::kUser;
        row.entry.ok = false;
        row.missing = true;
        row.name = one_line(config_.skin);
        g_rows.push_back(std::move(row));
    }
    // Two skins of one name are told apart by their folder names.
    for (std::size_t i = 0; i < g_rows.size(); ++i) {
        for (std::size_t j = i + 1; j < g_rows.size(); ++j) {
            if (g_rows[i].name == g_rows[j].name) {
                for (std::size_t k : {i, j}) {
                    if (g_rows[k].name.find(L" (" + utf8_to_wstr(g_rows[k].entry.id) + L")") ==
                        std::wstring::npos) {
                        g_rows[k].name += L" (" + utf8_to_wstr(g_rows[k].entry.id) + L")";
                    }
                }
            }
        }
    }

    const std::string in_use = skin_entry_id(SkinSelection{config_.skin, config_.theme});
    if (row_index(g_chosen_id) < 0) g_chosen_id = in_use;
    if (row_index(g_chosen_id) < 0 && !g_rows.empty()) g_chosen_id = g_rows.front().entry.id;

    const int top = static_cast<int>(SendMessageW(g_list, LB_GETTOPINDEX, 0, 0));
    SendMessageW(g_list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(g_list, LB_RESETCONTENT, 0, 0);
    for (std::size_t i = 0; i < g_rows.size(); ++i) {
        SendMessageW(g_list, LB_ADDSTRING, 0, static_cast<LPARAM>(i));  // the item data is the row
    }
    if (top > 0 && top < static_cast<int>(g_rows.size())) SendMessageW(g_list, LB_SETTOPINDEX, top, 0);
    SendMessageW(g_list, LB_SETCURSEL, row_index(g_chosen_id), 0);
    SendMessageW(g_list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_list, nullptr, TRUE);

    update_buttons();
    show_skin_status();
}

// Nothing: the choice is in config_, which this page keeps in step with the server itself.
void EditorApp::read_skin() {}

// What the chosen row says: a built-in look, a missing or broken skin, and for a good one what is
// worth knowing (the skin's own warnings, what the server made of it).
void EditorApp::show_skin_status() {
    if (!g_status) return;
    const bool english = ui_language_.rfind("en", 0) == 0;
    auto message = [english](const SkinDiagnostic& item) { return diagnostic_text(item, english); };
    std::wstring text;
    const SkinRow* row = chosen_row();
    const std::string in_use = skin_entry_id(SkinSelection{config_.skin, config_.theme});
    if (!g_note.empty()) {
        text = g_note;
    } else if (!row) {
        text = tr("skin.status_pick");
    } else if (row->builtin()) {
        text = tr("skin.status_builtin");
    } else if (row->missing) {
        text = tr("skin.status_missing");
    } else {
        const SkinRoots roots = default_skin_roots();
        SkinStatus status;
        // What the server made of it: only for the skin it was given.
        const bool reported = row->entry.id == loaded_config_.skin &&
                              read_skin_status(local_data_path(kSkinStatusName), &status) &&
                              status.id == row->entry.id;
        const SkinLoadResult skin = load_skin(roots, row->entry.id);
        if (!skin.ok()) {
            const auto error = std::find_if(skin.diagnostics.begin(), skin.diagnostics.end(),
                                            [](const SkinDiagnostic& item) { return item.error; });
            text = format(reported && status.using_last_good ? tr("skin.status_last_good")
                                                             : tr("skin.status_error"),
                          {error != skin.diagnostics.end() ? message(*error) : std::wstring()});
        } else if (reported && status.images_disabled && !status.warnings.empty()) {
            text = message(status.warnings.back());  // the crash guard's message comes last
        } else if (!skin.diagnostics.empty()) {
            text = format(tr("skin.status_warning"), {message(skin.diagnostics.front())});
        } else {
            text = tr(row->entry.id == in_use ? "skin.status_in_use" : "skin.status_pick");
        }
    }
    SetWindowTextW(g_status, text.c_str());
    InvalidateRect(g_status, nullptr, TRUE);
}

void EditorApp::open_skin_folder() {
    std::wstring folder = utf8_to_wstr(default_skin_roots().user);
    while (!folder.empty() && folder.back() == L'\\') folder.pop_back();
    if (folder.empty()) return;
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    ShellExecuteW(hwnd_, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

bool EditorApp::patch_skin_selection(const std::string& skin, const std::string& theme) {
    if (!ensure_server_running()) return false;
    nlohmann::json patch = nlohmann::json::object();
    patch["skin"] = skin;
    if (!theme.empty()) patch["theme"] = theme;
    // The Settings window's look is frozen in memory while the file has no ui.settings_theme (a
    // file written before the key existed). The box's theme changes here, so the frozen value is
    // written now: the next run must not take the window's look from the new box theme.
    bool freeze_settings_theme = false;
    if (!loaded_config_.settings_theme.empty()) {
        Config on_disk;
        freeze_settings_theme = !read_config_files(on_disk, false) || on_disk.settings_theme.empty();
        if (freeze_settings_theme) patch["ui"]["settings_theme"] = loaded_config_.settings_theme;
    }
    unsigned long error_code = ERROR_SUCCESS;
    bool saved = false;
    {
        WaitCursor wait;
        saved = patch_user_config(patch.dump(), nullptr, &error_code, 1500, L"", kPatchTimeoutMs);
    }
    if (!saved) {
        log_problem("settings", "applying the skin failed: " + windows_error_text(error_code));
        MessageBoxW(hwnd_, tr("skin.apply_failed"), tr("window.title"), MB_OK | MB_ICONERROR);
        return false;
    }
    // The server has it: the file holds it, so Apply must not write the old value back.
    config_.skin = loaded_config_.skin = skin;
    if (!theme.empty()) config_.theme = loaded_config_.theme = theme;
    return true;
}

void EditorApp::use_chosen_skin() {
    const SkinRow* row = chosen_row();
    if (!row || !row->entry.ok || row->missing) return;
    const SkinSelection next = select_skin_entry(row->entry, SkinSelection{config_.skin, config_.theme});
    if (!patch_skin_selection(next.skin, next.theme)) return;
    g_note.clear();
    populate_skin();
}

void EditorApp::import_chosen_skin() {
    // Skins are imported from a .zip file only (no folder choice); a folder can still be
    // imported with "zhiyi-skin import" or by putting it in the skins folder and pressing Refresh.
    std::wstring path;
    if (!pick_zip_file(hwnd_, &path)) return;
    const bool english = ui_language_.rfind("en", 0) == 0;
    const SkinRoots roots = default_skin_roots();
    const std::string utf8_path = wstr_to_utf8(path);
    SkinImportOptions options;
    SkinImportResult result;
    {
        WaitCursor wait;  // up to 64 MB of files
        result = import_skin(roots, utf8_path, options);
    }
    if (!result.ok && result.id_taken) {
        const std::wstring question =
            format(tr("skin.import_exists"),
                   {utf8_to_wstr(result.id), utf8_to_wstr(result.suggested_id)});
        const int answer = MessageBoxW(hwnd_, question.c_str(), tr("window.title"),
                                       MB_YESNOCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2);
        if (answer == IDCANCEL) return;
        options.collision = answer == IDYES ? SkinCollision::kReplace : SkinCollision::kRename;
        WaitCursor wait;
        result = import_skin(roots, utf8_path, options);
    }
    if (!result.ok) {
        std::wstring reason;
        for (const SkinDiagnostic& item : result.diagnostics) {
            if (!item.error) continue;
            reason = utf8_to_wstr(english ? item.en : item.zh);
            if (!item.pointer.empty()) reason += L" (" + utf8_to_wstr(item.pointer) + L")";
            break;
        }
        if (reason.empty()) reason = utf8_to_wstr(english ? result.error_en : result.error_zh);
        if (reason.empty()) reason = tr("skin.import_unknown");
        const std::wstring text = format(tr("skin.import_failed"), {reason});
        MessageBoxW(hwnd_, text.c_str(), tr("window.title"), MB_OK | MB_ICONERROR);
        return;
    }
    // A skin that is in use was replaced: the server reads it again (best effort; it may not run).
    if (result.replaced && result.id == loaded_config_.skin) {
        unsigned long ignored = ERROR_SUCCESS;
        patch_user_config("{}", nullptr, &ignored, 1500, L"", kPatchTimeoutMs);
    }
    g_chosen_id = result.id;
    // The note is shown before anything else: it carries the first warning (SK-K4).
    g_note = skins::import_note(result, format(tr("skin.import_done"), {utf8_to_wstr(result.id)}),
                                tr("skin.status_warning"),
                                [english](const SkinDiagnostic& item) { return diagnostic_text(item, english); });
    populate_skin();
}

void EditorApp::rename_chosen_skin() {
    const SkinRow* row = chosen_row();
    if (!row || row->missing || !row->entry.renamable()) return;
    const std::string id = row->entry.id;
    std::wstring name = row->name;
    // The name without the " (folder)" that tells two equal names apart.
    const std::wstring suffix = L" (" + utf8_to_wstr(id) + L")";
    if (name.size() > suffix.size() &&
        name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
        name.resize(name.size() - suffix.size());
    }
    const std::wstring before = name;
    if (!prompt_text(hwnd_, tr("skin.rename_title"), tr("skin.rename_prompt"), &name,
                     kMaxNameChars) ||
        name == before) {
        return;
    }
    const bool english = ui_language_.rfind("en", 0) == 0;
    const SkinRenameResult result = rename_user_skin(default_skin_roots(), id, wstr_to_utf8(name));
    if (!result.ok) {
        std::wstring reason = utf8_to_wstr(english ? result.error_en : result.error_zh);
        if (reason.empty()) reason = tr("skin.rename_failed_unknown");
        const std::wstring text = format(tr("skin.rename_failed"), {reason});
        MessageBoxW(hwnd_, text.c_str(), tr("window.title"), MB_OK | MB_ICONERROR);
        return;
    }
    g_note.clear();
    populate_skin();
}

void EditorApp::delete_chosen_skin() {
    const SkinRow* row = chosen_row();
    if (!row || row->missing || !row->entry.deletable()) return;
    const std::string id = row->entry.id;
    const std::wstring name = row->name;
    const std::string folder = row->entry.folder;
    const bool in_use = id == config_.skin || id == loaded_config_.skin;
    const std::string skin_before = loaded_config_.skin;  // put back when the delete fails
    std::wstring question = format(tr("skin.delete_confirm"), {name});
    if (in_use) question += L"\n\n" + std::wstring(tr("skin.delete_in_use"));
    if (MessageBoxW(hwnd_, question.c_str(), tr("window.title"),
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
        return;
    }
    // The server keeps the last good version of a skin whose files vanish, so it must let go of
    // this one first; the box then shows the built-in look of the theme it had.
    if (in_use && !patch_skin_selection("", "")) return;
    const bool english = ui_language_.rfind("en", 0) == 0;
    SkinRemoveResult result;
    {
        WaitCursor wait;
        result = remove_user_skin(default_skin_roots(), id);
    }
    if (!result.ok) {
        // The skin stays: the one switched away from above is in use again (SK-R7, SU-DEL-11).
        std::error_code gone;
        const bool still_there =
            !folder.empty() && std::filesystem::exists(std::filesystem::path(utf8_to_wstr(folder)), gone);
        const skins::SkinDeleteUndo undo = skins::failed_skin_delete_undo(id, skin_before, in_use, still_there);
        if (undo.restore) patch_skin_selection(undo.skin, "");
        std::wstring reason = utf8_to_wstr(english ? result.error_en : result.error_zh);
        if (reason.empty()) reason = tr("skin.delete_failed_unknown");
        const std::wstring text = format(tr("skin.delete_failed"), {reason});
        MessageBoxW(hwnd_, text.c_str(), tr("window.title"), MB_OK | MB_ICONERROR);
    } else {
        g_note.clear();
    }
    if (g_chosen_id == id) g_chosen_id.clear();
    populate_skin();
}

bool EditorApp::handle_skin_command(int control_id, int notification) {
    if (control_id < kSkinFirstId || control_id > kSkinLastId) return false;
    switch (control_id) {
    case kSkinListId:
        if (notification == LBN_SELCHANGE) {
            const int index = static_cast<int>(SendMessageW(g_list, LB_GETCURSEL, 0, 0));
            if (index >= 0 && index < static_cast<int>(g_rows.size())) {
                g_chosen_id = g_rows[static_cast<std::size_t>(index)].entry.id;
                g_note.clear();
                update_buttons();
                show_skin_status();
            }
        } else if (notification == LBN_DBLCLK) {
            use_chosen_skin();
        }
        return true;
    case kSkinUseId:
        if (notification == BN_CLICKED) use_chosen_skin();
        return true;
    case kSkinImportId:
        if (notification == BN_CLICKED) import_chosen_skin();
        return true;
    case kSkinRenameId:
        if (notification == BN_CLICKED) rename_chosen_skin();
        return true;
    case kSkinDeleteId:
        if (notification == BN_CLICKED) delete_chosen_skin();
        return true;
    case kSkinRefreshId:
        if (notification == BN_CLICKED) {
            g_note.clear();
            populate_skin();
        }
        return true;
    case kSkinOpenId:
        if (notification == BN_CLICKED) open_skin_folder();
        return true;
    default:
        return true;
    }
}

// WM_MEASUREITEM and WM_DRAWITEM of the list: a preview of the box, the name with its tags and a
// line about the skin; the chosen row as a pill, like the page list on the left.
bool EditorApp::handle_skin_item(UINT message, LPARAM lparam) {
    if (message == WM_MEASUREITEM) {
        auto* measure = reinterpret_cast<MEASUREITEMSTRUCT*>(lparam);
        if (measure->CtlID != kSkinListId) return false;
        measure->itemHeight = S(kRowHeight);
        return true;
    }
    const auto* item = reinterpret_cast<const DRAWITEMSTRUCT*>(lparam);
    if (item->CtlID != kSkinListId || item->CtlType != ODT_LISTBOX) return false;
    const HDC dc = item->hDC;
    const UiColors& colors = ui_colors();
    const RECT cell = item->rcItem;
    FillRect(dc, &cell, control_brush());
    if (item->itemID == static_cast<UINT>(-1) || item->itemID >= g_rows.size()) return true;
    const SkinRow& row = g_rows[item->itemID];

    const bool selected = (item->itemState & ODS_SELECTED) != 0;
    const RECT pill = {cell.left + S(4), cell.top + S(2), cell.right - S(4), cell.bottom - S(2)};
    if (selected) fill_round_rect(dc, pill, S(6), colors.nav_selected, colors.nav_selected);

    const int swatch_top = cell.top + (cell.bottom - cell.top - S(kSwatchHeight)) / 2;
    const RECT swatch = {pill.left + S(10), swatch_top, pill.left + S(10 + kSwatchWidth),
                         swatch_top + S(kSwatchHeight)};
    draw_swatch(dc, swatch, row, config_);

    const int left = swatch.right + S(14);
    const int right = pill.right - S(10);
    SetBkMode(dc, TRANSPARENT);

    // Line 1: the name, then tags; a long name is cut so that the tags keep their room (SU-SKN-03).
    const COLORREF error_color = colors.dark ? RGB(240, 120, 110) : RGB(190, 50, 40);
    struct Tag {
        std::wstring text;
        COLORREF color;
    };
    std::vector<Tag> tags;
    const std::string in_use = skin_entry_id(SkinSelection{config_.skin, config_.theme});
    if (row.entry.id == in_use) tags.push_back({tr("skin.tag_in_use"), colors.nav_selected_text});
    if (row.builtin()) tags.push_back({tr("skin.tag_builtin"), colors.hint});
    if (row.entry.origin == SkinOrigin::kPackaged) tags.push_back({tr("skin.tag_packaged"), colors.hint});
    if (row.missing || (!row.builtin() && !row.entry.ok)) {
        tags.push_back({tr("skin.tag_broken"), error_color});
    } else if (row.entry.warnings > 0) {
        tags.push_back({tr("skin.tag_warnings"), colors.hint});
    }
    HGDIOBJ old_font = SelectObject(dc, get_small_font());
    std::vector<int> tag_widths;
    for (const Tag& tag : tags) {
        RECT size = {0, 0, 0, 0};
        DrawTextW(dc, tag.text.c_str(), -1, &size, DT_SINGLELINE | DT_LEFT | DT_NOPREFIX | DT_CALCRECT);
        tag_widths.push_back(static_cast<int>(size.right - size.left));
    }
    SelectObject(dc, get_title_font());
    SetTextColor(dc, selected ? colors.nav_selected_text : colors.text);
    RECT measured = {left, cell.top + S(9), right, cell.top + S(33)};
    DrawTextW(dc, row.name.c_str(), -1, &measured,
              DT_SINGLELINE | DT_NOPREFIX | DT_CALCRECT | DT_LEFT);
    const skins::RowLine line = skins::name_and_tags(left, right, static_cast<int>(measured.right) - left,
                                                     tag_widths, S(12), S(kMinNameWidth));
    RECT name_rect = {left, cell.top + S(9), line.name_right, cell.top + S(33)};
    DrawTextW(dc, row.name.c_str(), -1, &name_rect,
              DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);

    SelectObject(dc, get_small_font());
    for (std::size_t i = 0; i < tags.size(); ++i) {
        if (line.tag_left[i] < 0) continue;  // no room left in a very narrow row
        RECT tag_rect = {line.tag_left[i], cell.top + S(9), right, cell.top + S(33)};
        SetTextColor(dc, tags[i].color);
        DrawTextW(dc, tags[i].text.c_str(), -1, &tag_rect,
                  DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
    }

    // Line 2: author, version and description, or what is wrong.
    std::wstring detail;
    COLORREF detail_color = colors.hint;
    const bool english = ui_language_.rfind("en", 0) == 0;
    if (row.builtin()) {
        detail = tr(row.entry.id == kSkinDarkId ? "skin.builtin_dark_hint" : "skin.builtin_light_hint");
    } else if (row.missing) {
        detail = tr("skin.status_missing");
        detail_color = error_color;
    } else if (!row.entry.ok) {
        detail = one_line(english ? row.entry.problem_en : row.entry.problem_zh);
        detail_color = error_color;
    } else {
        for (const std::string& part : {row.entry.author,
                                        row.entry.version.empty() ? std::string()
                                                                  : "v" + row.entry.version,
                                        row.entry.description}) {
            const std::wstring text = one_line(part);
            if (text.empty()) continue;
            if (!detail.empty()) detail += L" · ";
            detail += text;
        }
    }
    SetTextColor(dc, detail_color);
    RECT detail_rect = {left, cell.top + S(34), right, cell.top + S(56)};
    DrawTextW(dc, detail.c_str(), -1, &detail_rect,
              DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(dc, old_font);

    if ((item->itemState & ODS_FOCUS) != 0 && (item->itemState & ODS_NOFOCUSRECT) == 0) {
        RECT focus = pill;
        InflateRect(&focus, -S(2), -S(2));
        DrawFocusRect(dc, &focus);
    }
    return true;
}

} // namespace settings
} // namespace cxxime
