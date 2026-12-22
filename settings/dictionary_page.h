// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Settings > Dictionary without a window (INVENTORY §3.5, dev/settings_web/DESIGN.md §11 step 6): the
// self-learning switch, the texts and decisions of backup and restore (editor_backup.cc) and of moving the
// data folder (editor_data_folder.cc), so the WebView2 page (web_api_data.cc) keeps the Win32 page's rules
// and test/settings/data_pages_test.cc can test them. The work itself (the server's pipes, the registry,
// copying) is data_services.h.

#ifndef CXXIME_SETTINGS_DICTIONARY_PAGE_H_
#define CXXIME_SETTINGS_DICTIONARY_PAGE_H_

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include <json.hpp>

#include <cxxime/config.h>

#include "data_move.h"
#include "settings_view_model.h"

namespace cxxime {
namespace settings {
namespace dictionary {

std::string utf8_of(const std::wstring& text);
std::wstring wide_of(const std::string& text);

// ---- The "Candidate ordering" card: engine.candidate_learning.
const std::vector<std::string>& paths();
nlohmann::json value(const Config& config, const std::string& path);
general::SetError set(Config& config, const std::string& path, const nlohmann::json& value);

// ---- Backup and restore
// "知意输入法备份-20261007-1430" (+ " (2)" ... while `exists`), then ".zhiyi-backup", in `folder`.
std::wstring backup_file_path(const std::wstring& folder, const std::wstring& prefix, int year, int month, int day,
                              int hour, int minute, const std::function<bool(const std::wstring&)>& exists);
// "12 KB" below 1 MB, else "1.5 MB" (editor_backup.cc size_text).
std::string size_text(std::uint64_t bytes);
// "2026-10-07T06:30:00Z" -> "2026-10-07 14:30" in this computer's time zone; the text as it is when it is
// not in that form.
std::string local_time_text(const std::string& utc);
// The ui.*.json key for a failed export, by the server's error code.
const char* export_error_key(std::uint32_t error_code);
// The same for a failed import; `sent` false: the pipe failed.
const char* import_error_key(bool sent, std::uint32_t error_code);
// Translations the imported settings ask for whose pack is not on this computer: [{source, target}].
nlohmann::json missing_packs(const Config& config,
                             const std::function<bool(const std::string& source, const std::string& target)>& installed);
// Replaces every "{name}" in `text` (the backup texts use named fields).
std::string fill_named(std::string text, const std::vector<std::pair<std::string, std::string>>& fields);

// ---- The data folder
// The folder as the Win32 page writes it: a full path without a trailing '\' (except "C:\").
std::wstring trim_folder(std::wstring folder);
// The data cannot go there: into the data itself, the machine part, the program or Windows.
bool bad_target(const DataPlaces& from, const DataPlaces& to, const std::wstring& install_base,
                const std::wstring& windows_dir);
// The move must keep `bytes` plus 64 MB free on the target.
bool enough_space(std::uint64_t free_bytes, std::uint64_t bytes);
// Whole MB, rounded up ("general.data_no_space" etc.).
std::string size_mb(std::uint64_t bytes);
// "path" shown for the data location, and its hint (a chosen folder that cannot be used: the default is in
// use): {path, unavailable, hint: {key, args}, chosen}.
nlohmann::json folder_json(const std::wstring& chosen, bool unavailable, const std::wstring& user_dir,
                           const std::wstring& default_user_dir);

// The web window's browser profile (local_data_path("webview2"), web_host.cc): in use while the page is open,
// so a move from that page neither copies nor deletes it (it is only a cache; the next window makes a new one).
constexpr wchar_t kBrowserProfileFolder[] = L"webview2";
// The data's size without the browser profile.
std::uint64_t data_bytes_without_browser(const DataPlaces& from);
// data_move.h's move_data without the browser profile: copy (unless `use_existing`), size-checked, then
// `switch_to()`, then the old copies deleted; a failed copy or switch removes the partial copy and keeps
// the old data. The profile left behind is not counted in `left`.
DataMoveResult move_data_without_browser(const DataPlaces& from, const DataPlaces& to, bool use_existing,
                                         const std::function<bool()>& switch_to,
                                         const std::function<void(std::uint64_t)>& progress);

}  // namespace dictionary
}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_DICTIONARY_PAGE_H_
