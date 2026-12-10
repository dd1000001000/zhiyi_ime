// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The Advanced page: U mode and V mode (docs/uv-mode.md, issue #41), as in Microsoft Pinyin's
// advanced settings, the aux codes (docs/aux-code.md, F1) and the custom punctuation
// (editor_punctuation.cc). Saved with Apply; the aux codes' shape data comes with the installer
// (aux_code_data.h). (The experimental model plugins have a page of their own:
// editor_models_panel.cc.)

#include "editor_app.h"

#include <string>

#include <shellapi.h>

#include <cxxime/aux_code.h>

#include "aux_code_data.h"
#include "editor_app_internal.h"
#include "i18n.h"

namespace cxxime {
namespace settings {
namespace {

constexpr int kUModeId = 6600;
constexpr int kVModeId = 6601;
// The aux codes card.
constexpr int kAuxCodeId = 6610;
constexpr int kAuxSchemeId = 6611;
constexpr int kAuxKeyId = 6612;
constexpr int kAuxMatchId = 6613;
constexpr int kAuxShowId = 6615;
constexpr int kAuxOpenFolderId = 6618;

// The combo items, in aux_data::kMatchValues order (the schemes: editor_schemes.cc, by id).
const char* const kMatchLabels[] = {"advanced.aux_code_match_last", "advanced.aux_code_match_any"};

std::wstring fill(std::wstring text, std::initializer_list<std::wstring> values) {
    int i = 0;
    for (const std::wstring& value : values) {
        const std::wstring mark = L"{" + std::to_wstring(i++) + L"}";
        const size_t at = text.find(mark);
        if (at != std::wstring::npos) text.replace(at, mark.size(), value);
    }
    return text;
}

// The lead key is a physical key, as every symbol key of the engine (design section 3.7): its item
// says what it types on this keyboard when that is not the US character.
std::wstring key_label(const char* key, UINT vk, wchar_t us_character) {
    std::wstring label = tr(key);
    const UINT mapped = MapVirtualKeyExW(vk, MAPVK_VK_TO_CHAR, GetKeyboardLayout(0));
    const wchar_t typed = static_cast<wchar_t>(mapped & 0xFFFF);  // the high bit marks a dead key
    if (typed != 0 && typed != us_character) {
        label += fill(tr("advanced.aux_code_key_layout"), {std::wstring(1, typed)});
    }
    return label;
}

std::wstring aux_directory() { return utf8_to_wstr(aux_code_directory()); }

}  // namespace

void EditorApp::create_advanced_panel(HWND panel) {
    RECT client = {};
    GetClientRect(panel, &client);
    const int x0 = kPanelPadLeft;
    const int width = client.right - x0 * 2;
    // The hints wrap to as many lines as the page's width needs.
    const auto hint = [&](const char* key, int y) {
        const int lines = hint_lines(tr(key), x0, width, panel);
        make_hint(tr(key), x0, y, width, panel, lines);
        return y + S(lines * (kFontPt + 6));
    };

    int y = card_begin(panel, kPanelPadTop, tr("advanced.card"));
    hUMode_ = make_check(kUModeId, tr("advanced.u_mode"), x0, y, width, panel);
    y += kRowH;
    y = hint("advanced.u_mode_hint", y) + S(8);
    hVMode_ = make_check(kVModeId, tr("advanced.v_mode"), x0, y, width, panel);
    y += kRowH;
    y = hint("advanced.v_mode_hint", y);
    y = create_aux_code_card(panel, card_end(panel, y));
    create_punctuation_card(panel, y);
    populate_advanced();
}

int EditorApp::create_aux_code_card(HWND panel, int top) {
    RECT client = {};
    GetClientRect(panel, &client);
    const int x0 = kPanelPadLeft;
    const int width = client.right - x0 * 2;
    const int button_x = client.right - x0 - S(206);
    const auto status = [&](int x, int y) {
        HWND control = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS | SS_NOPREFIX,
                                       x, y + S(5), button_x - S(8) - x, S(kFontPt + 8), panel, nullptr,
                                       GetModuleHandle(nullptr), nullptr);
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(get_font()), TRUE);
        return control;
    };

    int y = card_begin(panel, top, tr("advanced.aux_code_card"));
    // The switch and the scheme are on the General page (editor_schemes.cc, F8 §5.1).
    const int moved_lines = hint_lines(tr("advanced.aux_code_moved"), x0, width, panel);
    make_hint(tr("advanced.aux_code_moved"), x0, y, width, panel, moved_lines);
    y += S(moved_lines * (kFontPt + 6)) + S(4);
    const int lines = hint_lines(tr("advanced.aux_code_hint"), x0, width, panel);
    make_hint(tr("advanced.aux_code_hint"), x0, y, width, panel, lines);
    y += S(lines * (kFontPt + 6)) + S(8);

    const int labels = label_width({"advanced.aux_code_key", "advanced.aux_code_match", "advanced.aux_code_user"});
    const int key_x = make_aligned_label(tr("advanced.aux_code_key"), x0, labels, y, panel);
    hAuxKey_ = make_combo(kAuxKeyId, key_x, y, S(420), panel);
    combo_add(hAuxKey_, key_label("advanced.aux_code_key_backtick", VK_OEM_3, L'`').c_str());
    combo_add(hAuxKey_, key_label("advanced.aux_code_key_slash", VK_OEM_2, L'/').c_str());
    y += kRowH;
    const int match_x = make_aligned_label(tr("advanced.aux_code_match"), x0, labels, y, panel);
    hAuxMatch_ = make_combo(kAuxMatchId, match_x, y, S(420), panel);
    for (const char* key : kMatchLabels) combo_add(hAuxMatch_, tr(key));
    y += kRowH;
    hAuxShow_ = make_check(kAuxShowId, tr("advanced.aux_code_show"), x0, y, width, panel);
    y += kRowH + S(4);

    // The user's own tables (aux_user*.tsv in <data folder>\zhiyi\auxcode).
    hAuxUserStatus_ = status(make_aligned_label(tr("advanced.aux_code_user"), x0, labels, y, panel), y);
    make_button(kAuxOpenFolderId, tr("advanced.aux_code_user_open"), button_x, y, S(206), panel);
    y += kRowH;
    return card_end(panel, y + S(4));
}

void EditorApp::populate_advanced() {
    if (!hUMode_) return;
    set_check(hUMode_, config_.advanced.u_mode);
    set_check(hVMode_, config_.advanced.v_mode);
    set_check(hAuxCode_, config_.advanced.aux_code);
    combo_set_index(hAuxKey_, aux_data::index_of(aux_data::kKeyValues, config_.advanced.aux_code_key));
    combo_set_index(hAuxMatch_, aux_data::index_of(aux_data::kMatchValues, config_.advanced.aux_code_match));
    set_check(hAuxShow_, config_.advanced.aux_code_show);
    show_aux_code_state();
    populate_punctuation();
}

void EditorApp::read_advanced() {
    if (!hUMode_) return;
    config_.advanced.u_mode = get_check(hUMode_);
    config_.advanced.v_mode = get_check(hVMode_);
    config_.advanced.aux_code = get_check(hAuxCode_);
    config_.advanced.aux_code_scheme = chosen_aux_scheme();  // by id: a missing one is kept (F8 §5.1)
    config_.advanced.aux_code_key = aux_data::value_at(aux_data::kKeyValues, combo_index(hAuxKey_));
    config_.advanced.aux_code_match = aux_data::value_at(aux_data::kMatchValues, combo_index(hAuxMatch_));
    config_.advanced.aux_code_show = get_check(hAuxShow_);
}

void EditorApp::show_aux_code_state() {
    show_aux_scheme_status();
    if (!hAuxUserStatus_) return;
    const aux_data::UserTables tables = aux_data::read_user_tables(aux_code_directory());
    SetWindowTextW(hAuxUserStatus_, fill(tr("advanced.aux_code_user_status"),
                                         {std::to_wstring(tables.chars), std::to_wstring(tables.skipped)})
                                        .c_str());
}

void EditorApp::open_aux_code_folder() {
    const std::wstring directory = aux_directory();
    if (directory.empty()) return;
    CreateDirectoryW(directory.c_str(), nullptr);  // the user's tables go here; it may not exist yet
    ShellExecuteW(hwnd_, L"open", directory.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

bool EditorApp::handle_aux_code_command(int control_id, int notification) {
    switch (control_id) {
    case kAuxCodeId:
        if (notification == BN_CLICKED) update_enabled_controls();  // "show the code" follows it
        return true;
    case kAuxSchemeId:
    case kAuxKeyId:
    case kAuxMatchId:
    case kAuxShowId:
        return true;
    case kAuxOpenFolderId:
        if (notification == BN_CLICKED) open_aux_code_folder();
        return true;
    default:
        return false;
    }
}

}  // namespace settings
}  // namespace cxxime
