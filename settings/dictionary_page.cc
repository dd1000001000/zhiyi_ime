// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "dictionary_page.h"

#include <cstdio>
#include <set>

#include <windows.h>

namespace cxxime {
namespace settings {
namespace dictionary {
namespace {

std::wstring with_slash(std::wstring path) {
    if (!path.empty() && path.back() != L'\\') path += L'\\';
    return path;
}

}  // namespace

std::string utf8_of(const std::wstring& text) {
    if (text.empty()) return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(length > 0 ? length : 0, '\0');
    if (length > 0) {
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), length, nullptr, nullptr);
    }
    return out;
}

std::wstring wide_of(const std::string& text) {
    if (text.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(length > 0 ? length : 0, L'\0');
    if (length > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), length);
    return out;
}

const std::vector<std::string>& paths() {
    static const std::vector<std::string> list = {"engine.candidate_learning"};
    return list;
}

nlohmann::json value(const Config& config, const std::string& path) {
    if (path == "engine.candidate_learning") return config.candidate_learning;
    return nullptr;
}

general::SetError set(Config& config, const std::string& path, const nlohmann::json& value) {
    if (path != "engine.candidate_learning") return general::SetError::kUnknownPath;
    if (!value.is_boolean()) return general::SetError::kWrongType;
    config.candidate_learning = value.get<bool>();
    return general::SetError::kNone;
}

std::wstring backup_file_path(const std::wstring& folder, const std::wstring& prefix, int year, int month, int day,
                              int hour, int minute, const std::function<bool(const std::wstring&)>& exists) {
    wchar_t stamp[32] = {};
    swprintf_s(stamp, L"%04d%02d%02d-%02d%02d", year, month, day, hour, minute);
    const std::wstring base = with_slash(folder) + prefix + stamp;
    std::wstring path = base + L".zhiyi-backup";
    for (int i = 2; exists && exists(path); ++i) path = base + L" (" + std::to_wstring(i) + L").zhiyi-backup";
    return path;
}

std::string size_text(std::uint64_t bytes) {
    char text[32] = {};
    if (bytes < 1024 * 1024) {
        std::snprintf(text, sizeof(text), "%llu KB", static_cast<unsigned long long>((bytes + 1023) / 1024));
    } else {
        std::snprintf(text, sizeof(text), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    }
    return text;
}

std::string local_time_text(const std::string& utc) {
    unsigned year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    if (sscanf_s(utc.c_str(), "%u-%u-%uT%u:%u:%uZ", &year, &month, &day, &hour, &minute, &second) != 6) return utc;
    SYSTEMTIME time = {};
    time.wYear = static_cast<WORD>(year);
    time.wMonth = static_cast<WORD>(month);
    time.wDay = static_cast<WORD>(day);
    time.wHour = static_cast<WORD>(hour);
    time.wMinute = static_cast<WORD>(minute);
    time.wSecond = static_cast<WORD>(second);
    SYSTEMTIME local = time;
    SystemTimeToTzSpecificLocalTime(nullptr, &time, &local);
    char text[32] = {};
    std::snprintf(text, sizeof(text), "%04u-%02u-%02u %02u:%02u", local.wYear, local.wMonth, local.wDay, local.wHour,
                  local.wMinute);
    return text;
}

const char* export_error_key(std::uint32_t error_code) {
    return error_code == ERROR_INVALID_DATA ? "backup.export_failed_data" : "backup.export_failed";
}

const char* import_error_key(bool sent, std::uint32_t error_code) {
    if (!sent) return "backup.import_failed";
    switch (error_code) {
    case ERROR_FILE_NOT_FOUND: return "backup.import_missing";
    case ERROR_HOTKEY_ALREADY_REGISTERED: return "backup.import_hotkey";
    case ERROR_INVALID_DATA: return "backup.import_invalid";
    default: return "backup.import_failed";
    }
}

nlohmann::json missing_packs(const Config& config,
                             const std::function<bool(const std::string&, const std::string&)>& installed) {
    nlohmann::json out = nlohmann::json::array();
    const std::pair<std::string, std::string> wanted[] = {{"zh", config.chinese_gloss_target},
                                                          {"en", config.english_gloss_target}};
    for (const auto& [source, target] : wanted) {
        if (!target.empty() && !(installed && installed(source, target))) {
            out.push_back({{"source", source}, {"target", target}});
        }
    }
    return out;
}

std::string fill_named(std::string text, const std::vector<std::pair<std::string, std::string>>& fields) {
    for (const auto& [name, value] : fields) {
        const std::string mark = "{" + name + "}";
        for (std::size_t at = text.find(mark); at != std::string::npos; at = text.find(mark, at + value.size())) {
            text.replace(at, mark.size(), value);
        }
    }
    return text;
}

std::wstring trim_folder(std::wstring folder) {
    while (folder.size() > 3 && (folder.back() == L'\\' || folder.back() == L'/')) folder.pop_back();
    return folder;
}

bool bad_target(const DataPlaces& from, const DataPlaces& to, const std::wstring& install_base,
                const std::wstring& windows_dir) {
    return path_within(to.user, from.user) || path_within(from.user, to.user) || path_within(to.user, from.local) ||
           (!install_base.empty() && path_within(to.user, with_slash(install_base))) ||
           (!windows_dir.empty() && path_within(to.user, with_slash(windows_dir)));
}

bool enough_space(std::uint64_t free_bytes, std::uint64_t bytes) {
    return free_bytes >= bytes + 64ull * 1024 * 1024;
}

std::string size_mb(std::uint64_t bytes) {
    return std::to_string((bytes + 1024 * 1024 - 1) / (1024 * 1024));
}

nlohmann::json folder_json(const std::wstring& chosen, bool unavailable, const std::wstring& user_dir,
                           const std::wstring& default_user_dir) {
    const std::wstring shown = unavailable ? with_slash(chosen) + L"zhiyi\\" : user_dir;
    nlohmann::json hint = unavailable
                              ? nlohmann::json{{"key", "general.data_unavailable"}, {"args", {utf8_of(default_user_dir)}}}
                              : nlohmann::json{{"key", "general.data_hint"}, {"args", nlohmann::json::array()}};
    return {{"path", utf8_of(shown)}, {"unavailable", unavailable}, {"hint", hint}, {"chosen", !chosen.empty()}};
}

namespace {

namespace fs = std::filesystem;

std::wstring lower_path(const fs::path& path) {
    std::wstring text = path.lexically_normal().wstring();
    while (text.size() > 3 && (text.back() == L'\\' || text.back() == L'/')) text.pop_back();
    if (!text.empty()) CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
    return text;
}

struct Skips {
    std::set<std::wstring> paths;  // lower_path() of folders left out
    bool has(const fs::path& path) const { return paths.count(lower_path(path)) != 0; }
    void add(const fs::path& path) {
        if (!path.empty()) paths.insert(lower_path(path));
    }
};

Skips skips_of(const DataPlaces& places) {
    Skips skips;
    skips.add(nested_local(places));
    skips.add(fs::path(places.local) / kBrowserProfileFolder);
    return skips;
}

std::uint64_t size_without(const fs::path& root, const Skips& skips) {
    std::uint64_t total = 0;
    std::error_code error;
    for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, error);
         it != fs::recursive_directory_iterator(); it.increment(error)) {
        if (error) break;
        if (skips.has(it->path())) {
            it.disable_recursion_pending();
            continue;
        }
        if (it->is_regular_file(error)) total += it->file_size(error);
    }
    return total;
}

bool copy_without(const fs::path& from, const fs::path& to, const Skips& skips, std::uint64_t& done,
                  const std::function<void(std::uint64_t)>& progress) {
    std::error_code error;
    fs::create_directories(to, error);
    if (error) return false;
    if (!fs::exists(from, error)) return true;
    for (auto it = fs::recursive_directory_iterator(from, error); it != fs::recursive_directory_iterator();
         it.increment(error)) {
        if (error) return false;
        if (skips.has(it->path())) {
            it.disable_recursion_pending();
            continue;
        }
        const fs::path target = to / fs::relative(it->path(), from, error);
        if (error) return false;
        if (it->is_directory(error)) {
            fs::create_directories(target, error);
            if (error) return false;
            continue;
        }
        if (!it->is_regular_file(error)) continue;
        if (!CopyFileW(it->path().c_str(), target.c_str(), FALSE)) return false;
        const std::uint64_t size = it->file_size(error);
        if (error) return false;
        const std::uint64_t copied = fs::file_size(target, error);
        if (error || copied != size) return false;
        done += size;
        if (progress) progress(done);
    }
    return true;
}

// Deletes `dir` but the skipped folders; returns how many files could not be deleted.
std::uint64_t remove_without(const fs::path& dir, const Skips& skips) {
    std::uint64_t left = 0;
    std::error_code error;
    if (!fs::exists(dir, error)) return 0;
    std::vector<fs::path> dirs;
    for (auto it = fs::recursive_directory_iterator(dir, error); it != fs::recursive_directory_iterator();
         it.increment(error)) {
        if (error) break;
        if (skips.has(it->path())) {
            it.disable_recursion_pending();
            continue;
        }
        if (it->is_directory(error)) {
            dirs.push_back(it->path());
        } else {
            SetFileAttributesW(it->path().c_str(), FILE_ATTRIBUTE_NORMAL);
            if (!DeleteFileW(it->path().c_str())) ++left;
        }
    }
    for (auto d = dirs.rbegin(); d != dirs.rend(); ++d) RemoveDirectoryW(d->c_str());
    RemoveDirectoryW(dir.c_str());  // fails while a kept folder is in it
    return left;
}

}  // namespace

std::uint64_t data_bytes_without_browser(const DataPlaces& from) {
    const Skips skips = skips_of(from);
    return size_without(from.user, skips) + size_without(from.local, skips);
}

DataMoveResult move_data_without_browser(const DataPlaces& from, const DataPlaces& to, bool use_existing,
                                         const std::function<bool()>& switch_to,
                                         const std::function<void(std::uint64_t)>& progress) {
    DataMoveResult result;
    const Skips from_skips = skips_of(from);
    Skips to_skips;
    to_skips.add(nested_local(to));
    // Only a copy into empty folders is cleaned up after a failure (as data_move.cc).
    const bool fresh = data_size(to.user, {}) == 0 && data_size(to.local, {}) == 0;
    std::uint64_t copied = 0;
    bool ok = use_existing || (copy_without(from.user, to.user, from_skips, copied, progress) &&
                               copy_without(from.local, to.local, from_skips, copied, progress));
    if (ok) ok = switch_to && switch_to();
    if (!ok) {
        if (!use_existing && fresh) {
            remove_without(to.local, Skips());
            remove_without(to.user, to_skips);
        }
        result.copy_failed = true;
        return result;
    }
    result.ok = true;
    result.left = remove_without(from.local, from_skips) + remove_without(from.user, from_skips);
    return result;
}

}  // namespace dictionary
}  // namespace settings
}  // namespace cxxime
