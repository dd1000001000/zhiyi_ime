// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// "Skin" under Appearance on the General page (docs/skins.md): the candidate window's skin, from
// the user's and the installed skin folders. Settings only stores the id and shows what is wrong
// with a skin; zhiyi-server loads and draws it.

#include "editor_app.h"

#include <algorithm>
#include <filesystem>
#include <system_error>

#include <shellapi.h>

#include <cxxime/data_path.h>
#include <cxxime/skin_package.h>

#include "editor_app_internal.h"
#include "i18n.h"

namespace cxxime {
namespace settings {
namespace {

constexpr int kSkinId = 5040;
constexpr int kSkinOpenId = 5041;
constexpr int kSkinRefreshId = 5042;

std::wstring with_value(const char* key, const std::wstring& value) {
    std::wstring text = tr(key);
    const std::size_t at = text.find(L"{0}");
    if (at != std::wstring::npos) text.replace(at, 3, value);
    return text;
}

} // namespace

// The list with its two buttons (from `x`, the page's control column) and a status line under
// them. Returns the y of the next row.
int EditorApp::create_skin_row(HWND panel, int x, int y) {
    RECT client = {};
    GetClientRect(panel, &client);
    const int list_width = S(160);
    const int gap = S(8);
    const int open_width = label_width({"general.skin_open"}) + S(28);
    const int refresh_width = (std::max)(label_width({"general.skin_refresh"}) + S(28), S(72));
    hSkin_ = make_combo(kSkinId, x, y, list_width, panel);
    int button_x = x + list_width + gap;
    // Under the list when the buttons do not fit beside it.
    if (button_x + open_width + gap + refresh_width >
        static_cast<int>(client.right) - kPanelPadLeft) {
        button_x = x;
        y += kRowH;
    }
    make_button(kSkinOpenId, tr("general.skin_open"), button_x, y - S(2), open_width, panel);
    make_button(kSkinRefreshId, tr("general.skin_refresh"), button_x + open_width + gap, y - S(2),
                refresh_width, panel);
    y += kRowH;
    hSkinStatus_ = make_hint(L"", x, y - S(4), S(480), panel, 2);
    // Messages quote file names: '&' is a character, not an access key.
    SetWindowLongPtrW(hSkinStatus_, GWL_STYLE,
                      GetWindowLongPtrW(hSkinStatus_, GWL_STYLE) | SS_NOPREFIX);
    return y + S(36);
}

// "None", then every skin that loads. The configured one stays listed while it is broken or
// missing, so that saving the other settings does not drop it.
void EditorApp::fill_skin_combo(const std::string& selected) {
    if (!hSkin_) return;
    const SkinRoots roots = default_skin_roots();
    const bool english = ui_language_.rfind("en", 0) == 0;
    std::vector<std::string> ids(1);
    std::vector<std::wstring> names(1, tr("general.skin_none"));
    bool listed = selected.empty();
    auto add = [&](const std::string& id, std::wstring name) {
        // Two skins of one name are told apart by their folder names.
        if (std::find(names.begin(), names.end(), name) != names.end()) {
            name += L" (" + utf8_to_wstr(id) + L")";
        }
        ids.push_back(id);
        names.push_back(std::move(name));
        listed = listed || id == selected;
    };
    for (const std::string& id : list_skin_ids(roots)) {
        const SkinLoadResult skin = load_skin(roots, id);
        if (skin.ok()) {
            const SkinPackage& package = *skin.light;
            add(id, utf8_to_wstr(english && !package.name_en.empty() ? package.name_en
                                                                     : package.name));
        } else if (id == selected) {
            add(id, with_value("general.skin_broken_item", utf8_to_wstr(id)));
        }
    }
    if (!listed) add(selected, with_value("general.skin_broken_item", utf8_to_wstr(selected)));

    SendMessageW(hSkin_, CB_RESETCONTENT, 0, 0);
    int index = 0;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        combo_add(hSkin_, names[i].c_str());
        if (ids[i] == selected) index = static_cast<int>(i);
    }
    skin_ids_ = std::move(ids);
    combo_set_index(hSkin_, index);
}

std::string EditorApp::chosen_skin() const {
    const int index = combo_index(hSkin_);
    if (index < 0 || index >= static_cast<int>(skin_ids_.size())) return config_.skin;
    return skin_ids_[static_cast<std::size_t>(index)];
}

// What is wrong with the chosen skin: its files as they are now, and for the saved one what the
// server made of them (skin_status.json).
void EditorApp::show_skin_status() {
    if (!hSkinStatus_) return;
    const std::string id = chosen_skin();
    const bool english = ui_language_.rfind("en", 0) == 0;
    auto message = [english](const SkinDiagnostic& item) {
        std::wstring text = utf8_to_wstr(english ? item.en : item.zh);
        if (!item.pointer.empty()) text += L" (" + utf8_to_wstr(item.pointer) + L")";
        return text;
    };
    std::wstring text;
    if (id.empty()) {
        text = tr("general.skin_hint");
    } else if (const SkinRoots roots = default_skin_roots(); find_skin_folder(roots, id).empty()) {
        text = tr("general.skin_missing");
    } else {
        SkinStatus status;
        const bool reported = id == loaded_config_.skin &&
                              read_skin_status(local_data_path(kSkinStatusName), &status) &&
                              status.id == id;
        const SkinLoadResult skin = load_skin(roots, id);
        if (!skin.ok()) {
            const auto error = std::find_if(skin.diagnostics.begin(), skin.diagnostics.end(),
                                            [](const SkinDiagnostic& item) { return item.error; });
            text = with_value(reported && status.using_last_good ? "general.skin_last_good"
                                                                 : "general.skin_error",
                              error != skin.diagnostics.end() ? message(*error) : std::wstring());
        } else if (reported && status.images_disabled && !status.warnings.empty()) {
            text = message(status.warnings.back());  // the crash guard's message comes last
        } else if (!skin.diagnostics.empty()) {
            text = with_value("general.skin_warning", message(skin.diagnostics.front()));
        }
    }
    SetWindowTextW(hSkinStatus_, text.c_str());
    InvalidateRect(hSkinStatus_, nullptr, TRUE);
}

void EditorApp::open_skin_folder() {
    std::wstring folder = utf8_to_wstr(default_skin_roots().user);
    while (!folder.empty() && folder.back() == L'\\') folder.pop_back();
    if (folder.empty()) return;
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    ShellExecuteW(hwnd_, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

bool EditorApp::handle_skin_command(int control_id, int notification) {
    switch (control_id) {
    case kSkinId:
        if (notification == CBN_SELCHANGE) show_skin_status();
        return true;
    case kSkinOpenId:
        if (notification == BN_CLICKED) open_skin_folder();
        return true;
    case kSkinRefreshId:
        if (notification == BN_CLICKED) {
            fill_skin_combo(chosen_skin());
            show_skin_status();
        }
        return true;
    default:
        return false;
    }
}

} // namespace settings
} // namespace cxxime
