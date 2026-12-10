// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// "Manage..." beside the scheme dropdowns on the General page (F8 design §5.2): a modal window
// with the schemes of one kind (a tab each for shuangpin and aux codes), built-in and imported,
// with their name, source, version, author, licence and state. For the selected scheme: export
// to a .zip, delete an imported one (to the Recycle Bin; a scheme in use falls back to the
// default and the user is told), check an imported one again, view a shuangpin scheme's keys or
// an aux scheme's code table, open its folder. The logic is in scheme_manager.h (tested without a
// window); this file only shows it.

#include "editor_app.h"

#include <string>
#include <vector>

#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <uxtheme.h>

#include <json.hpp>

#include <cxxime/control_client.h>
#include <cxxime/data_path.h>
#include <cxxime/problem_log.h>
#include <cxxime/shuangpin_pack.h>

#include "editor_app_internal.h"
#include "i18n.h"
#include "scheme_choices.h"
#include "scheme_dialogs.h"
#include "scheme_manager.h"

namespace cxxime {
namespace settings {
namespace {

constexpr wchar_t kManagerClass[] = L"ZhiyiSchemeManager";
constexpr int kTabShuangpinId = 6900;
constexpr int kTabAuxId = 6901;
constexpr int kListId = 6902;
constexpr int kExportId = 6903;
constexpr int kDeleteId = 6904;
constexpr int kRecheckId = 6905;
constexpr int kViewId = 6906;
constexpr int kOpenFolderId = 6907;
constexpr int kCloseId = 6908;
constexpr int kPatchTimeoutMs = 10000;
constexpr std::size_t kIssuesShown = 12;

namespace sm = scheme_manager;

struct ManagerState {
    SchemePageHost host;
    SchemeKind kind = SchemeKind::kShuangpin;
    bool chinese = true;
    sm::Places places;
    std::vector<sm::Entry> entries;
    std::vector<std::string> syllabary;  // read once, for the key map and the re-check
    HWND tabs[2] = {};
    HWND list = nullptr;
    HWND details = nullptr;
    HWND export_button = nullptr, delete_button = nullptr, recheck_button = nullptr, view_button = nullptr,
         folder_button = nullptr;
    int footer_top = 0;
    bool done = false;
};

std::wstring fill_in(std::wstring text, const std::vector<std::wstring>& values) {
    for (std::size_t i = 0; i < values.size(); ++i) {
        const std::wstring mark = L"{" + std::to_wstring(i) + L"}";
        for (std::size_t at = text.find(mark); at != std::wstring::npos; at = text.find(mark, at + values[i].size())) {
            text.replace(at, mark.size(), values[i]);
        }
    }
    return text;
}

// "key: details" (scheme_manager.h's form of an error) in words.
std::wstring error_text(const std::string& error) {
    if (error.empty()) return tr("scheme.err_load_failed");
    const std::size_t colon = error.find(':');
    const std::string key = error.substr(0, colon);
    std::vector<std::wstring> args;
    if (colon != std::string::npos && colon + 2 <= error.size()) args.push_back(utf8_to_wstr(error.substr(colon + 2)));
    return fill_in(tr(key.c_str()), args);
}

std::wstring issue_text(const SchemeIssue& issue) {
    std::vector<std::wstring> args;
    for (const std::string& arg : issue.args) args.push_back(utf8_to_wstr(arg));
    std::wstring text = fill_in(tr(issue.key.c_str()), args);
    if (!issue.where.empty()) text += L" (" + utf8_to_wstr(issue.where) + L")";
    return text;
}

std::wstring name_of(const sm::Entry& entry) {
    if (!entry.label_key.empty()) return tr(entry.label_key.c_str());
    return utf8_to_wstr(entry.name.empty() ? entry.id : entry.name);
}

std::wstring source_of(const sm::Entry& entry) {
    if (entry.builtin) return tr("scheme.source_builtin");
    if (!entry.format.empty()) return fill_in(tr("scheme.source_converted"), {utf8_to_wstr(entry.format)});
    return tr("scheme.source_imported");
}

std::wstring state_of(const sm::Entry& entry) {
    switch (entry.state) {
    case sm::State::kOk:
        return tr("scheme.state_ok");
    case sm::State::kWarnings:
        return fill_in(tr("scheme.state_warnings"), {std::to_wstring(entry.warnings)});
    case sm::State::kFailed:
        return fill_in(tr("scheme.state_failed"), {error_text(entry.error)});
    case sm::State::kChanged:
        return tr("scheme.changed");
    case sm::State::kNotChecked:
        return tr("scheme.state_not_checked");
    case sm::State::kNoData:
        return tr(entry.id == "user" ? "scheme.state_no_user_table" : "scheme.state_no_data");
    }
    return L"";
}

const sm::Entry* selected(const ManagerState& state) {
    const int row = ListView_GetNextItem(state.list, -1, LVNI_SELECTED);
    if (row < 0 || row >= static_cast<int>(state.entries.size())) return nullptr;
    return &state.entries[static_cast<std::size_t>(row)];
}

void set_details(const ManagerState& state, const std::wstring& text) {
    // The edit box wants CR LF.
    std::wstring shown;
    shown.reserve(text.size() + 16);
    for (const wchar_t c : text) {
        if (c == L'\n') shown += L'\r';
        shown += c;
    }
    SetWindowTextW(state.details, shown.c_str());
}

// The buttons the selected scheme allows, and a line about it.
void show_selection(ManagerState& state) {
    const sm::Entry* entry = selected(state);
    EnableWindow(state.export_button, entry && entry->can_export());
    EnableWindow(state.delete_button, entry && entry->can_delete());
    EnableWindow(state.recheck_button, entry && !entry->builtin);
    EnableWindow(state.view_button, entry != nullptr);
    EnableWindow(state.folder_button, entry && !entry->folder.empty());
    if (!entry) {
        set_details(state, L"");
        return;
    }
    std::wstring text = name_of(*entry) + L"  (" + utf8_to_wstr(entry->ref) + L")";
    text += L"\n" + state_of(*entry);
    if (entry->builtin) text += L"\n" + std::wstring(tr("scheme.builtin_note"));
    set_details(state, text);
}

void fill_list(ManagerState& state, const std::string& keep_ref = {}) {
    state.entries = sm::list_entries(state.kind, state.places, state.chinese);
    ListView_DeleteAllItems(state.list);
    int keep_row = state.entries.empty() ? -1 : 0;
    for (int row = 0; row < static_cast<int>(state.entries.size()); ++row) {
        const sm::Entry& entry = state.entries[static_cast<std::size_t>(row)];
        if (!keep_ref.empty() && entry.ref == keep_ref) keep_row = row;
        std::wstring cells[] = {name_of(entry),
                                source_of(entry),
                                utf8_to_wstr(entry.version),
                                utf8_to_wstr(entry.author),
                                utf8_to_wstr(entry.license),
                                state_of(entry)};
        LVITEMW item = {};
        item.mask = LVIF_TEXT;
        item.iItem = row;
        item.pszText = cells[0].data();
        ListView_InsertItem(state.list, &item);
        for (int column = 1; column < 6; ++column) {
            ListView_SetItemText(state.list, row, column, cells[column].data());
        }
    }
    if (keep_row >= 0) {
        ListView_SetItemState(state.list, keep_row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        ListView_EnsureVisible(state.list, keep_row, FALSE);
    }
    SetWindowTextW(state.view_button, tr(state.kind == SchemeKind::kShuangpin ? "scheme.view_keys" : "scheme.view_table"));
    set_button_selected(state.tabs[0], state.kind == SchemeKind::kShuangpin);
    set_button_selected(state.tabs[1], state.kind == SchemeKind::kAuxCode);
    show_selection(state);
}

std::wstring key_map_text(const sm::KeyMap& map) {
    if (!map.ok) return error_text(map.error);
    std::wstring text = std::wstring(tr("scheme.keys_heading")) + L"\n";
    const std::wstring initials = tr("scheme.keys_initials");
    const std::wstring finals = tr("scheme.keys_finals");
    const auto joined = [](const std::vector<std::string>& items) {
        std::wstring out;
        for (const std::string& item : items) out += (out.empty() ? L"" : L" ") + utf8_to_wstr(item);
        return out;
    };
    for (const sm::KeyCell& cell : map.keys) {
        if (cell.initials.empty() && cell.finals.empty()) continue;
        text += std::wstring(1, static_cast<wchar_t>(cell.key >= 'a' && cell.key <= 'z' ? cell.key - 'a' + 'A' : cell.key));
        if (!cell.initials.empty()) text += L"   " + initials + L" " + joined(cell.initials);
        if (!cell.finals.empty()) text += L"   " + finals + L" " + joined(cell.finals);
        text += L"\n";
    }
    const auto pairs = [&](const std::vector<std::pair<std::string, std::vector<std::string>>>& list) {
        std::wstring out;
        for (const auto& [syllable, codes] : list) {
            out += (out.empty() ? L"" : L", ") + utf8_to_wstr(syllable) + L" = " + joined(codes);
        }
        return out;
    };
    if (!map.zero_initials.empty()) text += fill_in(tr("scheme.keys_zero"), {pairs(map.zero_initials)}) + L"\n";
    if (!map.exceptions.empty()) text += fill_in(tr("scheme.keys_exceptions"), {pairs(map.exceptions)}) + L"\n";
    if (!map.single_key_codes.empty()) {
        text += fill_in(tr("scheme.keys_single"), {joined(map.single_key_codes)}) + L"\n";
    }
    text += map.erhua_key ? fill_in(tr("scheme.keys_erhua"), {std::wstring(1, static_cast<wchar_t>(map.erhua_key))})
                          : std::wstring(tr("scheme.keys_no_erhua"));
    return text;
}

std::wstring table_text(const sm::TableSummary& summary) {
    if (!summary.ok) return error_text(summary.error);
    std::wstring text = fill_in(tr("scheme.table_stats"),
                                {std::to_wstring(summary.lines_read), std::to_wstring(summary.skipped),
                                 std::to_wstring(summary.characters), std::to_wstring(summary.max_code_len)});
    const std::size_t percent = summary.common_total ? summary.common_covered * 100 / summary.common_total : 0;
    text += L"\n" + fill_in(tr("scheme.table_common"), {std::to_wstring(summary.common_covered),
                                                         std::to_wstring(summary.common_total),
                                                         std::to_wstring(percent)});
    std::wstring samples;
    for (const auto& [character, codes] : summary.samples) {
        std::wstring item = utf8_to_wstr(character) + L" ";
        for (std::size_t i = 0; i < codes.size(); ++i) item += (i ? L"," : L"") + utf8_to_wstr(codes[i]);
        samples += (samples.empty() ? L"" : L"   ") + item;
    }
    if (!samples.empty()) text += L"\n" + fill_in(tr("scheme.table_samples"), {samples});
    return text;
}

const std::vector<std::string>& syllabary_of(ManagerState& state) {
    if (state.syllabary.empty()) read_syllabary_file(data_path("pinyin.spellings.bin"), &state.syllabary);
    return state.syllabary;
}

// The Save dialog for the export; false when cancelled.
bool pick_export_path(HWND owner, const std::string& id, std::wstring* path) {
    IFileSaveDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
        return false;
    }
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT);
    dialog->SetTitle(tr("scheme.export_title"));
    const std::wstring zips = tr("scheme.filter_zip");
    const COMDLG_FILTERSPEC filters[] = {{zips.c_str(), L"*.zip"}};
    dialog->SetFileTypes(1, filters);
    dialog->SetDefaultExtension(L"zip");
    dialog->SetFileName((utf8_to_wstr(id) + L".zip").c_str());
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

void style_list(HWND list) {
    const UiColors& colors = ui_colors();
    ListView_SetBkColor(list, colors.control);
    ListView_SetTextBkColor(list, colors.control);
    ListView_SetTextColor(list, colors.text);
    SetWindowTheme(list, colors.dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
    SetWindowTheme(ListView_GetHeader(list), colors.dark ? L"DarkMode_ItemsView" : L"ItemsView", nullptr);
}

// The dialog's controls are not on a settings page: the window's colors, edit boxes in the
// control color (what EditorApp::control_colors gives them).
LRESULT popup_control_colors(UINT message, HDC dc, HWND control) {
    const UiColors& colors = ui_colors();
    wchar_t class_name[16] = {};
    GetClassNameW(control, class_name, 16);
    if (message == WM_CTLCOLOREDIT || message == WM_CTLCOLORLISTBOX || _wcsicmp(class_name, L"Edit") == 0) {
        SetTextColor(dc, colors.text);
        SetBkColor(dc, colors.control);
        return reinterpret_cast<LRESULT>(control_brush());
    }
    SetBkColor(dc, colors.window);
    SetTextColor(dc, colors.text);
    return reinterpret_cast<LRESULT>(window_brush());
}

LRESULT CALLBACK scheme_manager_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
void scheme_manager_command(HWND window, int id);

}  // namespace

void EditorApp::run_scheme_manager(SchemeKind kind) {
    settings::run_scheme_manager(scheme_page_host(), kind);
}

void run_scheme_manager(const SchemePageHost& host, SchemeKind kind) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc = {sizeof(wc)};
        wc.style = CS_DROPSHADOW;
        wc.lpfnWndProc = scheme_manager_proc;
        wc.hInstance = GetModuleHandle(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kManagerClass;
        registered = RegisterClassExW(&wc) != 0;
    }
    const int pad = S(24);
    const int width = S(760);
    const int field_width = width - 2 * pad;
    const int list_height = S(240);
    const int details_height = S(150);
    const int tabs_top = pad + S(40);
    const int list_top = tabs_top + S(42);
    const int details_top = list_top + list_height + S(10);
    const int actions_top = details_top + details_height + S(10);
    const int footer_top = actions_top + S(32) + S(14);
    const int height = footer_top + S(72);
    RECT owner = {};
    GetWindowRect(host.owner, &owner);
    const int x = owner.left + ((owner.right - owner.left) - width) / 2;
    const int y = owner.top + ((owner.bottom - owner.top) - height) / 2;

    ManagerState state;
    state.host = host;
    state.kind = kind;
    state.chinese = host.chinese;
    state.places = sm::default_places();
    state.footer_top = footer_top;
    HWND dialog = CreateWindowExW(WS_EX_CONTROLPARENT, kManagerClass, tr("scheme.manager_title"),
                                  WS_POPUP | WS_CLIPCHILDREN, x, y, width, height, host.owner, nullptr,
                                  GetModuleHandle(nullptr), nullptr);
    if (!dialog) return;
    SetWindowLongPtrW(dialog, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&state));
    const DWORD round = 2;  // DWMWCP_ROUND (Windows 11)
    DwmSetWindowAttribute(dialog, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof(round));

    HWND heading = CreateWindowExW(0, L"STATIC", tr("scheme.manager_title"), WS_CHILD | WS_VISIBLE | SS_LEFT, pad, pad,
                                   field_width, S(30), dialog, nullptr, GetModuleHandle(nullptr), nullptr);
    SendMessageW(heading, WM_SETFONT, reinterpret_cast<WPARAM>(get_title_font()), TRUE);
    state.tabs[0] = make_page_button(kTabShuangpinId, tr("scheme.tab_shuangpin"), pad, tabs_top, S(150), S(32), dialog);
    state.tabs[1] = make_page_button(kTabAuxId, tr("scheme.tab_aux"), pad + S(158), tabs_top, S(150), S(32), dialog);

    state.list = CreateWindowExW(0, WC_LISTVIEWW, L"",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | LVS_REPORT | LVS_SINGLESEL |
                                     LVS_SHOWSELALWAYS | LVS_NOSORTHEADER,
                                 pad, list_top, field_width, list_height, dialog,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(kListId)), GetModuleHandle(nullptr),
                                 nullptr);
    SendMessageW(state.list, WM_SETFONT, reinterpret_cast<WPARAM>(get_font()), TRUE);
    ListView_SetExtendedListViewStyle(state.list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    const int scroll = GetSystemMetrics(SM_CXVSCROLL);
    const int name_width = S(190), source_width = S(90), version_width = S(60), author_width = S(100),
              license_width = S(120);
    const struct {
        const char* title;
        int width;
    } columns[] = {{"scheme.col_name", name_width},
                   {"scheme.col_source", source_width},
                   {"scheme.col_version", version_width},
                   {"scheme.col_author", author_width},
                   {"scheme.col_license", license_width},
                   {"scheme.col_state", field_width - name_width - source_width - version_width - author_width -
                                            license_width - scroll - S(4)}};
    for (int i = 0; i < 6; ++i) {
        LVCOLUMNW column = {};
        column.mask = LVCF_TEXT | LVCF_WIDTH;
        column.pszText = const_cast<wchar_t*>(tr(columns[i].title));
        column.cx = columns[i].width;
        ListView_InsertColumn(state.list, i, &column);
    }
    state.details = CreateWindowExW(0, L"EDIT", L"",
                                    WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | WS_TABSTOP | ES_MULTILINE |
                                        ES_READONLY | ES_AUTOVSCROLL,
                                    pad, details_top, field_width, details_height, dialog, nullptr,
                                    GetModuleHandle(nullptr), nullptr);
    SendMessageW(state.details, WM_SETFONT, reinterpret_cast<WPARAM>(get_font()), TRUE);
    SetWindowTheme(state.details, ui_colors().dark ? L"DarkMode_Explorer" : nullptr, nullptr);

    const int action_width = (field_width - 4 * S(8)) / 5;
    int action_x = pad;
    const auto action = [&](int id, const char* key) {
        HWND button = make_page_button(id, tr(key), action_x, actions_top, action_width, S(32), dialog);
        action_x += action_width + S(8);
        return button;
    };
    state.export_button = action(kExportId, "scheme.export");
    state.delete_button = action(kDeleteId, "scheme.delete");
    state.recheck_button = action(kRecheckId, "scheme.recheck");
    state.view_button = action(kViewId, "scheme.view_keys");
    state.folder_button = action(kOpenFolderId, "scheme.open_folder");
    HWND close = make_page_button(kCloseId, tr("scheme.close"), width - pad - S(150), footer_top + S(20), S(150),
                                  S(32), dialog);
    set_button_primary(close, true);

    fill_list(state);
    style_popup(dialog);
    style_list(state.list);

    EnableWindow(host.owner, FALSE);
    ShowWindow(dialog, SW_SHOW);
    SetFocus(state.list);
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
    EnableWindow(host.owner, TRUE);
    SetActiveWindow(host.owner);
    DestroyWindow(dialog);
    // The dropdowns list what is there now (a deleted scheme is gone, a re-checked one may read).
    if (host.lists_changed) host.lists_changed();
    if (quit) PostQuitMessage(static_cast<int>(msg.wParam));
}

namespace {

LRESULT CALLBACK scheme_manager_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* state = reinterpret_cast<ManagerState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    switch (message) {
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLOREDIT:
        if (state) {
            return popup_control_colors(message, reinterpret_cast<HDC>(wparam), reinterpret_cast<HWND>(lparam));
        }
        break;
    case WM_NOTIFY: {
        if (!state) break;
        const auto* header = reinterpret_cast<const NMHDR*>(lparam);
        if (header->hwndFrom == state->list && header->code == LVN_ITEMCHANGED) {
            const auto* change = reinterpret_cast<const NMLISTVIEW*>(lparam);
            if ((change->uChanged & LVIF_STATE) && ((change->uNewState ^ change->uOldState) & LVIS_SELECTED)) {
                show_selection(*state);
            }
        }
        break;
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
    case WM_PAINT: {
        // A line above the buttons, and the outline.
        PAINTSTRUCT paint;
        HDC dc = BeginPaint(window, &paint);
        RECT rect;
        GetClientRect(window, &rect);
        HPEN pen = CreatePen(PS_SOLID, 1, ui_colors().border);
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
    case DM_GETDEFID:  // Enter in IsDialogMessage: Close
        return MAKELRESULT(kCloseId, DC_HASDEFID);
    case WM_COMMAND:
        if (!state) break;
        scheme_manager_command(window, LOWORD(wparam));
        return 0;
    case WM_CLOSE:
        if (state) state->done = true;
        return 0;
    default:
        break;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

void scheme_manager_command(HWND window, int id) {
    auto* state = reinterpret_cast<ManagerState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!state) return;
    const SchemePageHost& host = state->host;
    if (id == kCloseId || id == IDOK || id == IDCANCEL) {
        state->done = true;
        return;
    }
    if (id == kTabShuangpinId || id == kTabAuxId) {
        const SchemeKind kind = id == kTabShuangpinId ? SchemeKind::kShuangpin : SchemeKind::kAuxCode;
        if (kind != state->kind) {
            state->kind = kind;
            fill_list(*state);
        }
        return;
    }
    const sm::Entry* chosen = selected(*state);
    if (!chosen) return;
    const sm::Entry entry = *chosen;  // the list is filled again below
    switch (id) {
    case kExportId: {
        std::wstring path;
        if (!pick_export_path(window, entry.id, &path)) return;
        std::string error_key;
        bool exported = false;
        {
            WaitCursor wait;
            exported = sm::export_zip(entry, state->places, path, &error_key);
        }
        if (!exported) {
            log_problem("settings", "scheme export failed: " + entry.ref + " " + error_key);
            MessageBoxW(window, tr(error_key.c_str()), tr("window.title"), MB_OK | MB_ICONERROR);
        } else {
            set_details(*state, fill_in(tr("scheme.export_done"), {path}));
        }
        return;
    }
    case kRecheckId: {
        sm::CheckResult result;
        {
            WaitCursor wait;
            result = sm::recheck(entry, syllabary_of(*state));
        }
        fill_list(*state, entry.ref);
        std::wstring text;
        const std::size_t warnings = result.report.issues().size() - result.report.error_count();
        if (result.ok) {
            text = warnings ? fill_in(tr("scheme.recheck_warnings"), {std::to_wstring(warnings)})
                            : std::wstring(tr("scheme.recheck_ok"));
        } else {
            text = tr("scheme.recheck_failed");
        }
        std::size_t shown = 0;
        for (const SchemeIssue& issue : result.report.issues()) {
            if (shown++ >= kIssuesShown) break;
            text += L"\n\x2022 " + issue_text(issue);
        }
        set_details(*state, text);
        // A pack in use was checked: the server reads it again (best effort; it may not run).
        if (entry.ref == host.saved(SchemeKind::kShuangpin) || entry.ref == host.saved(SchemeKind::kAuxCode)) {
            unsigned long ignored = ERROR_SUCCESS;
            patch_user_config("{}", nullptr, &ignored, 1500, L"", kPatchTimeoutMs);
        }
        return;
    }
    case kViewId: {
        WaitCursor wait;
        if (entry.kind == SchemeKind::kShuangpin) {
            set_details(*state, key_map_text(sm::key_map(entry, syllabary_of(*state))));
        } else {
            set_details(*state, table_text(sm::table_summary(entry, state->places)));
        }
        return;
    }
    case kOpenFolderId: {
        if (entry.folder.empty()) return;
        const std::wstring folder = utf8_to_wstr(entry.folder);
        const DWORD attributes = GetFileAttributesW(folder.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY)) return;
        ShellExecuteW(window, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    case kDeleteId: {
        if (!entry.can_delete()) {
            MessageBoxW(window, tr("scheme.err_builtin_delete"), tr("window.title"), MB_OK | MB_ICONINFORMATION);
            return;
        }
        const bool shuangpin = entry.kind == SchemeKind::kShuangpin;
        const std::string saved = host.saved(entry.kind);
        const std::string on_page = host.on_page(entry.kind);
        const std::string fallback = sm::default_ref(entry.kind);
        const std::wstring fallback_name = tr(shuangpin ? "general.shuangpin_xiaohe" : "advanced.aux_code_scheme_components");
        const bool in_use = entry.ref == saved || entry.ref == on_page;
        const std::wstring question =
            in_use ? fill_in(tr("scheme.delete_in_use"), {name_of(entry), fallback_name})
                   : fill_in(tr("scheme.delete_confirm"), {name_of(entry)});
        if (MessageBoxW(window, question.c_str(), tr("window.title"), MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2) !=
            IDOK) {
            return;
        }
        sm::DeleteResult result;
        {
            WaitCursor wait;
            result = sm::delete_imported(entry, state->places, {saved, on_page});
        }
        if (!result.ok) {
            log_problem("settings", "scheme delete failed: " + entry.ref + " " + result.error_key);
            MessageBoxW(window, tr(result.error_key.c_str()), tr("window.title"), MB_OK | MB_ICONERROR);
            fill_list(*state);
            return;
        }
        std::wstring told;
        if (result.was_in_use) {
            // The dropdown shows the default now; the saved value follows at once (the server
            // would fall back on its own, but the file should not name a scheme that is gone).
            host.choose(entry.kind, result.fallback, false);
            bool saved_now = false;
            if (entry.ref == saved && host.ensure_server()) {
                nlohmann::json patch = nlohmann::json::object();
                if (shuangpin) {
                    patch["engine"]["shuangpin_scheme"] = result.fallback;
                } else {
                    patch["advanced"]["aux_code_scheme"] = result.fallback;
                }
                unsigned long error_code = ERROR_SUCCESS;
                {
                    WaitCursor wait;
                    saved_now = patch_user_config(patch.dump(), nullptr, &error_code, 1500, L"", kPatchTimeoutMs);
                }
                if (saved_now) {
                    host.choose(entry.kind, result.fallback, true);
                } else {
                    log_problem("settings", "saving the default scheme failed: " + windows_error_text(error_code));
                }
            }
            told = fill_in(tr(saved_now ? "scheme.deleted_fallback" : "scheme.deleted_save_later"),
                           {name_of(entry), fallback_name});
            MessageBoxW(window, told.c_str(), tr("window.title"), MB_OK | MB_ICONINFORMATION);
        } else if (host.lists_changed) {
            host.lists_changed();
        }
        fill_list(*state);
        if (!told.empty()) set_details(*state, told);
        return;
    }
    default:
        return;
    }
}

}  // namespace

}  // namespace settings
}  // namespace cxxime
