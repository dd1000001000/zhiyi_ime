// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The input schemes on the General page (F8 design §5.1, §5.3): the shuangpin scheme and the
// aux-code switch and scheme, both dropdowns listed by id (scheme_choices.h: built-in, imported,
// and a "not found" row that keeps a missing scheme's id), and "Import..." beside each, which
// installs a scheme pack from a .zip, and "Manage..." (editor_scheme_manager.cc). The aux codes'
// other settings (lead key, which character, showing the code, the user's tables) stay on the
// Advanced page (editor_advanced_panel.cc).

#include "editor_app.h"

#include <string>
#include <vector>

#include <cxxime/aux_code.h>
#include <cxxime/control_client.h>
#include <cxxime/data_path.h>
#include <cxxime/problem_log.h>
#include <cxxime/shuangpin_pack.h>

#include "editor_app_internal.h"
#include "aux_code_data.h"
#include "i18n.h"
#include "scheme_choices.h"
#include "scheme_dialogs.h"
#include "scheme_manager.h"

namespace cxxime {
namespace settings {
namespace {

// The same ids as editor_advanced_panel.cc's (its handle_aux_code_command answers them).
constexpr int kAuxCodeId = 6610;
constexpr int kAuxSchemeId = 6611;
constexpr int kShuangpinImportId = 6630;
constexpr int kAuxSchemeImportId = 6631;
constexpr int kShuangpinManageId = 6632;    // "Manage..." (editor_scheme_manager.cc)
constexpr int kAuxSchemeManageId = 6633;
constexpr int kPatchTimeoutMs = 10000;

std::wstring fill_in(std::wstring text, const std::vector<std::wstring>& values) {
    for (std::size_t i = 0; i < values.size(); ++i) {
        const std::wstring mark = L"{" + std::to_wstring(i) + L"}";
        for (std::size_t at = text.find(mark); at != std::wstring::npos; at = text.find(mark, at + values[i].size())) {
            text.replace(at, mark.size(), values[i]);
        }
    }
    return text;
}

std::wstring message_of(const std::string& key, const std::vector<std::string>& args) {
    std::vector<std::wstring> values;
    for (const std::string& arg : args) values.push_back(utf8_to_wstr(arg));
    return fill_in(tr(key.c_str()), values);
}

std::wstring issue_text(const SchemeIssue& issue) {
    std::wstring text = message_of(issue.key, issue.args);
    if (!issue.where.empty()) text += L" (" + utf8_to_wstr(issue.where) + L")";
    return text;
}

std::wstring label_of(const schemes::Choice& choice, SchemeKind kind) {
    if (!choice.label_key.empty()) return tr(choice.label_key.c_str());
    if (choice.missing) {
        // What the IME uses meanwhile: Xiaohe for shuangpin, no aux codes.
        const wchar_t* instead = kind == SchemeKind::kShuangpin ? tr("general.shuangpin_xiaohe") : tr("scheme.no_aux");
        return fill_in(tr("scheme.missing_row"), {utf8_to_wstr(choice.name), instead});
    }
    return fill_in(tr("scheme.imported_row"), {utf8_to_wstr(choice.name)});
}

void fill_combo(HWND combo, const std::vector<schemes::Choice>& choices, SchemeKind kind, const std::string& value) {
    if (!combo) return;
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    for (const schemes::Choice& choice : choices) combo_add(combo, label_of(choice, kind).c_str());
    combo_set_index(combo, schemes::index_of(choices, value));
}

std::string schemes_root() { return user_data_path("schemes"); }

}  // namespace

int EditorApp::create_scheme_rows(HWND panel, int x0, int labels, int y, int shuangpin_combo_id) {
    // Shuangpin: the scheme dropdown (filled by fill_scheme_combos) and "Import...".
    const int scheme_x = make_aligned_label(tr("general.shuangpin_scheme"), x0, labels, y, panel);
    hShuangpinScheme_ = make_combo(shuangpin_combo_id, scheme_x, y, S(300), panel);
    make_button(kShuangpinImportId, tr("scheme.import"), scheme_x + S(308), y, S(76), panel);
    make_button(kShuangpinManageId, tr("scheme.manage"), scheme_x + S(388), y, S(76), panel);
    y += kRowH;
    // Aux codes: the master switch (advanced.aux_code, §5.1) and the scheme.
    const int aux_x = make_aligned_label(tr("general.aux_code"), x0, labels, y, panel);
    hAuxCode_ = make_check(kAuxCodeId, tr("general.aux_code_on"), aux_x, y, S(80), panel);
    hAuxScheme_ = make_combo(kAuxSchemeId, aux_x + S(84), y, S(216), panel);
    make_button(kAuxSchemeImportId, tr("scheme.import"), aux_x + S(308), y, S(76), panel);
    make_button(kAuxSchemeManageId, tr("scheme.manage"), aux_x + S(388), y, S(76), panel);
    y += kRowH;
    // The scheme's data (M3): a built-in scheme's comes with the program; an imported scheme's own.
    hAuxSchemeStatus_ = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS | SS_NOPREFIX,
                                        aux_x, y + S(5), S(464), S(kFontPt + 8), panel, nullptr,
                                        GetModuleHandle(nullptr), nullptr);
    SendMessageW(hAuxSchemeStatus_, WM_SETFONT, reinterpret_cast<WPARAM>(get_font()), TRUE);
    y += kRowH;
    make_hint(tr("general.aux_code_hint"), aux_x, y - S(6), S(480), panel, 1);
    return y + S(20);
}

void EditorApp::fill_scheme_combos(const std::string& shuangpin, const std::string& aux) {
    const bool chinese = ui_language_.rfind("en", 0) != 0;
    shuangpin_choices_ = schemes::list_choices(SchemeKind::kShuangpin, shuangpin, schemes_root(), chinese);
    aux_choices_ = schemes::list_choices(SchemeKind::kAuxCode, aux, schemes_root(), chinese);
    fill_combo(hShuangpinScheme_, shuangpin_choices_, SchemeKind::kShuangpin, shuangpin);
    fill_combo(hAuxScheme_, aux_choices_, SchemeKind::kAuxCode, aux);
    show_aux_scheme_status();
}

void EditorApp::show_aux_scheme_status() {
    if (!hAuxSchemeStatus_) return;
    const std::string scheme = chosen_aux_scheme();
    // The scheme's pack: a built-in one in the program's data folder, an imported one's own, or
    // for "user" aux_user.tsv.
    // (A value that is not a scheme id reads as the default, components.)
    AuxScheme parsed = AuxScheme::kComponents;
    const bool known = parse_aux_scheme(scheme, &parsed);
    const scheme_manager::Entry entry = scheme_manager::find_entry(
        SchemeKind::kAuxCode,
        aux_data::uses_builtin_data(scheme) && !known ? scheme_manager::default_ref(SchemeKind::kAuxCode) : scheme,
        scheme_manager::default_places(), ui_language_.rfind("en", 0) != 0);
    aux_data::PackState pack;
    pack.present = !(entry.state == scheme_manager::State::kFailed && entry.error == "scheme.err_not_found") &&
                   entry.state != scheme_manager::State::kNoData;
    pack.failed = entry.state == scheme_manager::State::kFailed;
    pack.changed = entry.state == scheme_manager::State::kChanged;
    pack.error = entry.error;
    const aux_data::StatusLine line = aux_data::status_line(scheme, pack);
    const auto error_text = [&](const std::string& error) {
        const std::size_t colon = error.find(':');
        std::vector<std::string> args;
        if (colon != std::string::npos && colon + 2 <= error.size()) args.push_back(error.substr(colon + 2));
        return message_of(error.substr(0, colon), args);
    };
    std::wstring text;
    switch (line.kind) {
    case aux_data::LineKind::kBuiltinReady:
        text = tr("scheme.data_builtin_ready");
        break;
    case aux_data::LineKind::kBuiltinMissing:
        text = tr("scheme.data_builtin_missing");
        break;
    case aux_data::LineKind::kBuiltinFailed:
        text = fill_in(tr("scheme.data_builtin_failed"), {error_text(line.error)});
        break;
    case aux_data::LineKind::kUserReady:
        text = tr("scheme.data_user_ready");
        break;
    case aux_data::LineKind::kUserMissing:
        text = tr("scheme.data_user_missing");
        break;
    case aux_data::LineKind::kImportedReady:
        text = tr("scheme.data_imported_ready");
        break;
    case aux_data::LineKind::kImportedChanged:
        text = tr("scheme.changed");
        break;
    case aux_data::LineKind::kImportedFailed:
        text = fill_in(tr("scheme.data_imported_failed"), {error_text(line.error)});
        break;
    case aux_data::LineKind::kImportedMissing:
        text = tr("scheme.data_imported_missing");
        break;
    }
    SetWindowTextW(hAuxSchemeStatus_, (fill_in(tr("scheme.data_line"), {text})).c_str());
}

std::string EditorApp::chosen_shuangpin_scheme() const {
    return schemes::value_at(shuangpin_choices_, combo_index(hShuangpinScheme_), config_.shuangpin_scheme);
}

std::string EditorApp::chosen_aux_scheme() const {
    return schemes::value_at(aux_choices_, combo_index(hAuxScheme_), config_.advanced.aux_code_scheme);
}

void run_scheme_import(const SchemePageHost& host) {
    std::wstring path;
    if (!pick_zip_file(host.owner, &path)) return;
    // The shuangpin compiler checks a pack over the full pinyin syllables (as the server does).
    std::vector<std::string> syllabary;
    read_syllabary_file(data_path("pinyin.spellings.bin"), &syllabary);
    schemes::ImportResult result;
    {
        WaitCursor wait;
        result = schemes::import_zip(path, schemes_root(), syllabary);
    }
    if (!result.ok && result.id_taken) {
        // §5.3 step 5: replace the one there, or keep both (the new one as "<id>-2"), or not import.
        const std::string other = schemes::free_id(schemes_root(), result.kind, result.id);
        if (other.empty()) {
            result.error_key = "scheme.err_id_taken";
        } else {
            const std::wstring question =
                fill_in(tr("scheme.import_exists"), {utf8_to_wstr(result.id), utf8_to_wstr(other)});
            const int answer = MessageBoxW(host.owner, question.c_str(), tr("window.title"),
                                           MB_YESNOCANCEL | MB_ICONQUESTION | MB_DEFBUTTON3);
            if (answer != IDYES && answer != IDNO) return;
            WaitCursor wait;
            result = schemes::import_zip(path, schemes_root(), syllabary,
                                         answer == IDYES ? schemes::Collision::kReplace : schemes::Collision::kRename);
        }
    }
    // The import's check, kept beside the pack for "Manage..." (scheme_manager.h: .report.json).
    if (result.ok) {
        scheme_manager::save_report(
            schemes::kind_folder(schemes_root(), result.kind) + "\\" + result.id, result.report);
    }
    if (!result.ok) {
        std::wstring reason;
        for (const SchemeIssue& issue : result.report.issues()) {
            if (issue.error) {
                reason = issue_text(issue);
                break;
            }
        }
        if (reason.empty() && !result.error_key.empty()) reason = message_of(result.error_key, result.error_args);
        if (reason.empty()) reason = tr("scheme.err_not_package");
        log_problem("settings", "scheme import failed: " + wstr_to_utf8(reason));
        MessageBoxW(host.owner, fill_in(tr("scheme.import_failed"), {reason}).c_str(), tr("window.title"),
                    MB_OK | MB_ICONERROR);
        return;
    }
    // Chosen in its dropdown (saved with Apply); the other keeps what is chosen now.
    host.choose(result.kind, result.ref(), false);
    // A pack in use was replaced: the server reads it again (best effort; it may not run).
    if (result.replaced && (result.ref() == host.saved(SchemeKind::kShuangpin) ||
                            result.ref() == host.saved(SchemeKind::kAuxCode))) {
        unsigned long ignored = ERROR_SUCCESS;
        patch_user_config("{}", nullptr, &ignored, 1500, L"", kPatchTimeoutMs);
    }
    std::wstring text = fill_in(tr("scheme.import_done"), {utf8_to_wstr(result.id)});
    std::size_t shown = 0;
    for (const SchemeIssue& issue : result.report.issues()) {
        if (issue.error || shown >= 8) continue;
        text += L"\n\x2022 " + issue_text(issue);
        ++shown;
    }
    if (!result.ignored_files.empty()) {
        std::wstring names;
        for (const std::string& name : result.ignored_files) names += (names.empty() ? L"" : L", ") + utf8_to_wstr(name);
        text += L"\n\x2022 " + fill_in(tr("scheme.warn_ignored_files"), {names});
    }
    MessageBoxW(host.owner, text.c_str(), tr("window.title"), MB_OK | (shown ? MB_ICONWARNING : MB_ICONINFORMATION));
}

// What the scheme dialogs (scheme_dialogs.h) need from this window: the page's dropdowns and the
// saved values. The WebView2 window gives its own (web_host.cc).
SchemePageHost EditorApp::scheme_page_host() {
    SchemePageHost host;
    host.owner = hwnd_;
    host.chinese = ui_language_.rfind("en", 0) != 0;
    host.saved = [this](SchemeKind which) {
        return which == SchemeKind::kShuangpin ? loaded_config_.shuangpin_scheme : loaded_config_.advanced.aux_code_scheme;
    };
    host.on_page = [this](SchemeKind which) {
        return which == SchemeKind::kShuangpin ? chosen_shuangpin_scheme() : chosen_aux_scheme();
    };
    host.choose = [this](SchemeKind which, const std::string& value, bool saved_too) {
        std::string shuangpin = chosen_shuangpin_scheme();
        std::string aux = chosen_aux_scheme();
        (which == SchemeKind::kShuangpin ? shuangpin : aux) = value;
        if (saved_too) {
            (which == SchemeKind::kShuangpin ? config_.shuangpin_scheme : config_.advanced.aux_code_scheme) = value;
            (which == SchemeKind::kShuangpin ? loaded_config_.shuangpin_scheme
                                             : loaded_config_.advanced.aux_code_scheme) = value;
        }
        fill_scheme_combos(shuangpin, aux);
    };
    host.lists_changed = [this] { fill_scheme_combos(chosen_shuangpin_scheme(), chosen_aux_scheme()); };
    host.ensure_server = [this] { return ensure_server_running(); };
    return host;
}

void EditorApp::import_scheme_pack() {
    run_scheme_import(scheme_page_host());
}

bool EditorApp::handle_scheme_command(int control_id, int notification) {
    switch (control_id) {
    case kShuangpinImportId:
    case kAuxSchemeImportId:
        if (notification == BN_CLICKED) import_scheme_pack();
        return true;
    case kShuangpinManageId:
        if (notification == BN_CLICKED) run_scheme_manager(SchemeKind::kShuangpin);
        return true;
    case kAuxSchemeManageId:
        if (notification == BN_CLICKED) run_scheme_manager(SchemeKind::kAuxCode);
        return true;
    case kAuxSchemeId:
        // Another scheme: its own data line; the Advanced page's handler goes on (not handled here).
        if (notification == CBN_SELCHANGE) show_aux_scheme_status();
        return false;
    default:
        return false;
    }
}

}  // namespace settings
}  // namespace cxxime
