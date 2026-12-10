// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/skin_manage.h>

#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <shlobj.h>

#include <algorithm>
#include <cctype>
#include <cwchar>
#include <set>

namespace cxxime {
namespace {

using json = nlohmann::json;

constexpr std::size_t kMaxFiles = 200;
constexpr std::uint64_t kMaxBytes = 64ull * 1024 * 1024;
constexpr std::size_t kMaxDepth = 8;
constexpr std::uint64_t kMaxTextBytes = 256 * 1024;  // README, LICENSE, AGENTS.md
constexpr std::size_t kMaxNames = 500;               // entries of .names.json
constexpr std::uint64_t kStagingMaxAge = 36000000000ull;  // one hour, in 100 ns

// ---- strings and paths ----

std::wstring to_wide(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                         nullptr, 0);
    if (size <= 0) return {};
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &result[0], size);
    return result;
}

std::string to_utf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                         nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string result(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &result[0], size,
                        nullptr, nullptr);
    return result;
}

bool valid_utf8(const std::string& text) {
    if (text.empty()) return true;
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                               static_cast<int>(text.size()), nullptr, 0) > 0;
}

std::size_t code_points(const std::string& text) {
    std::size_t count = 0;
    for (const char c : text) count += (static_cast<unsigned char>(c) & 0xC0) != 0x80 ? 1 : 0;
    return count;
}

std::string with_separator(std::string folder) {
    if (!folder.empty() && folder.back() != '\\' && folder.back() != '/') folder += '\\';
    return folder;
}

// Absolute, '\' separated, without a trailing '\' (except after a drive).
std::wstring full_path(const std::wstring& path) {
    if (path.empty()) return {};
    std::wstring result(32768, L'\0');
    const DWORD length = GetFullPathNameW(path.c_str(), static_cast<DWORD>(result.size()),
                                          &result[0], nullptr);
    result.resize(length < result.size() ? length : 0);
    while (result.size() > 3 && result.back() == L'\\') result.pop_back();
    return result;
}

std::wstring file_name(const std::wstring& path) {
    return path.substr(path.find_last_of(L"\\/") + 1);
}

std::wstring parent_of(const std::wstring& path) {
    const std::size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
}

bool same_path(const std::wstring& left, const std::wstring& right) {
    return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_EQUAL;
}

DWORD attributes_of(const std::wstring& path) { return GetFileAttributesW(path.c_str()); }
bool exists(const std::wstring& path) { return attributes_of(path) != INVALID_FILE_ATTRIBUTES; }
bool is_directory(const std::wstring& path) {
    const DWORD attributes = attributes_of(path);
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}
bool is_file(const std::wstring& path) {
    const DWORD attributes = attributes_of(path);
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}
bool is_link(const std::wstring& path) {
    const DWORD attributes = attributes_of(path);
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

// Creates `folder` and its missing parents.
bool make_folders(const std::wstring& folder) {
    if (folder.empty()) return false;
    if (is_directory(folder)) return true;
    const std::wstring parent = parent_of(folder);
    if (parent.size() > 2 && parent.size() < folder.size()) make_folders(parent);
    CreateDirectoryW(folder.c_str(), nullptr);
    return is_directory(folder);
}

std::string lower_ascii(std::string text) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

bool ends_with_nocase(const std::wstring& text, const wchar_t* suffix) {
    const std::size_t n = std::wcslen(suffix);
    return text.size() >= n &&
           CompareStringOrdinal(text.c_str() + text.size() - n, static_cast<int>(n), suffix,
                                static_cast<int>(n), TRUE) == CSTR_EQUAL;
}

bool read_file(const std::wstring& path, std::uint64_t limit, std::string* bytes) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size = {};
    bool ok = GetFileSizeEx(file, &size) && static_cast<std::uint64_t>(size.QuadPart) <= limit;
    if (ok) {
        bytes->assign(static_cast<std::size_t>(size.QuadPart), '\0');
        DWORD read = 0;
        ok = bytes->empty() || (ReadFile(file, &(*bytes)[0], static_cast<DWORD>(bytes->size()),
                                         &read, nullptr) &&
                                read == bytes->size());
    }
    CloseHandle(file);
    return ok;
}

// Deletes a folder this module made itself (staging): files and folders, links are removed but
// never followed. This is the app's own temporary data, never the user's.
void remove_tree(const std::wstring& folder) {
    WIN32_FIND_DATAW found = {};
    HANDLE search = FindFirstFileW((folder + L"\\*").c_str(), &found);
    if (search != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring name = found.cFileName;
            if (name == L"." || name == L"..") continue;
            const std::wstring path = folder + L"\\" + name;
            SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
            if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
                !(found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                remove_tree(path);
            } else if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                RemoveDirectoryW(path.c_str());
            } else {
                DeleteFileW(path.c_str());
            }
        } while (FindNextFileW(search, &found));
        FindClose(search);
    }
    RemoveDirectoryW(folder.c_str());
}

// Folders of replaced skins that are kept aside in the staging folder while a replace is under way:
// `.staging\old-<pid>-<tick>\<id>`. They are never deleted by this module, only recycled.
constexpr wchar_t kAsidePrefix[] = L"old-";
// The same folder once the new skin is in place and only the recycling of the old one failed:
// `.staging\gone-<pid>-<tick>\<id>`. That skin was replaced, so it is never moved back (the
// user may delete the new one later); the next import tries the recycler again.
constexpr wchar_t kGonePrefix[] = L"gone-";

bool starts_with_prefix(const std::wstring& name, const wchar_t* prefix) {
    return name.compare(0, std::wcslen(prefix), prefix) == 0;
}

// What an earlier replace left behind: a skin whose recycling failed (`gone-`: always recycled), or
// one that was set aside when the import died before the new folder was in place (`old-`). Of the
// latter a skin that is missing from the skins folder is moved back; the rest goes to the recycler
// (a failure keeps it for the next import).
void settle_leftovers(const std::wstring& user_root, const std::wstring& staging,
                      const std::function<bool(const std::wstring&)>& recycle) {
    const auto list = [](const std::wstring& folder, bool only_aside) {
        std::vector<std::wstring> names;
        WIN32_FIND_DATAW found = {};
        HANDLE search = FindFirstFileW((folder + L"\\*").c_str(), &found);
        if (search == INVALID_HANDLE_VALUE) return names;
        do {
            const std::wstring name = found.cFileName;
            if (name == L"." || name == L".." || !(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
                (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                continue;
            }
            if (only_aside && !starts_with_prefix(name, kAsidePrefix) && !starts_with_prefix(name, kGonePrefix)) {
                continue;
            }
            names.push_back(name);
        } while (FindNextFileW(search, &found));
        FindClose(search);
        return names;
    };
    for (const std::wstring& aside : list(staging, true)) {
        const std::wstring aside_folder = staging + L"\\" + aside;
        const bool replaced = starts_with_prefix(aside, kGonePrefix);
        for (const std::wstring& name : list(aside_folder, false)) {
            const std::wstring old_skin = aside_folder + L"\\" + name;
            const std::wstring home = user_root + name;
            if (!replaced && !exists(home)) {
                MoveFileExW(old_skin.c_str(), home.c_str(), 0);
            } else {
                recycle(old_skin);
            }
        }
        RemoveDirectoryW(aside_folder.c_str());  // only when empty
    }
}

// Staging folders of an import that died, older than an hour.
void clean_staging(const std::wstring& staging) {
    WIN32_FIND_DATAW found = {};
    HANDLE search = FindFirstFileW((staging + L"\\*").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) return;
    FILETIME now = {};
    GetSystemTimeAsFileTime(&now);
    const auto value = [](const FILETIME& time) {
        return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
    };
    do {
        const std::wstring name = found.cFileName;
        if (name == L"." || name == L".." || !(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            continue;
        }
        if (starts_with_prefix(name, kAsidePrefix) || starts_with_prefix(name, kGonePrefix)) {
            continue;  // an old skin: see settle_leftovers
        }
        const std::uint64_t born = (std::max)(value(found.ftCreationTime), value(found.ftLastWriteTime));
        if (value(now) > born && value(now) - born > kStagingMaxAge) remove_tree(staging + L"\\" + name);
    } while (FindNextFileW(search, &found));
    FindClose(search);
}

// ---- the display-name overlay ----

std::wstring names_path(const SkinRoots& roots) {
    return roots.user.empty() ? std::wstring() : to_wide(with_separator(roots.user) + kSkinNamesFile);
}

bool write_names(const SkinRoots& roots, const std::map<std::string, std::string>& names) {
    if (roots.user.empty() || names.size() > kMaxNames) return false;
    json document = json::object();
    for (const auto& [id, name] : names) document[id] = name;
    return write_file_atomically(with_separator(roots.user) + kSkinNamesFile,
                                 document.dump(2, ' ', false, json::error_handler_t::replace) + "\n");
}

void forget_name(const SkinRoots& roots, const std::string& id) {
    std::map<std::string, std::string> names = read_skin_names(roots);
    if (names.erase(id)) write_names(roots, names);
}

// ---- entries ----

SkinEntry entry_from_folder(const std::string& id, SkinOrigin origin, const std::string& folder,
                            const SkinLoadOptions& options) {
    SkinEntry entry;
    entry.id = id;
    entry.origin = origin;
    entry.folder = folder;
    const SkinLoadResult result = load_skin_folder(folder, options);
    for (const SkinDiagnostic& item : result.diagnostics) {
        if (!item.error) {
            ++entry.warnings;
        } else if (entry.problem_en.empty()) {
            entry.problem_zh = item.zh;
            entry.problem_en = item.en;
        }
    }
    entry.ok = result.ok();
    if (result.ok()) {
        const SkinPackage& package = *result.package;
        entry.name = package.name;
        entry.name_en = package.name_en;
        entry.author = package.author;
        entry.version = package.version;
        entry.description = package.description;
        entry.base = package.base;
        entry.package = result.package;
    } else {
        entry.name = id;
    }
    return entry;
}

// The ids of the folders of `root` that hold a skin.json.
std::vector<std::string> ids_in(const std::string& root) {
    std::vector<std::string> ids;
    if (root.empty()) return ids;
    WIN32_FIND_DATAW found = {};
    HANDLE search = FindFirstFileW(to_wide(with_separator(root) + "*").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) return ids;
    do {
        if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        const std::string id = to_utf8(found.cFileName);
        if (valid_skin_id(id) && is_file(to_wide(with_separator(root) + id + "\\skin.json"))) {
            ids.push_back(id);
        }
    } while (FindNextFileW(search, &found));
    FindClose(search);
    std::sort(ids.begin(), ids.end());
    return ids;
}

bool id_taken(const SkinRoots& roots, const std::string& id) {
    for (const std::string& root : {roots.user, roots.builtin}) {
        if (!root.empty() && exists(to_wide(with_separator(root) + id))) return true;
    }
    return false;
}

// ---- import helpers ----

// What a skin folder may hold: skin.json, PNG and JPEG pictures, and short notes.
enum class Kind { kSkinJson, kImage, kText, kOther };

Kind kind_of(const std::string& relative) {
    const std::size_t slash = relative.rfind('/');
    const std::string base = lower_ascii(slash == std::string::npos ? relative : relative.substr(slash + 1));
    if (base == "skin.json") return slash == std::string::npos ? Kind::kSkinJson : Kind::kOther;
    for (const char c : relative) {
        const bool allowed = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                             (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '@' ||
                             c == '/' || c == '-';
        if (!allowed) return Kind::kOther;
    }
    const std::size_t dot = base.rfind('.');
    const std::string extension = dot == std::string::npos ? "" : base.substr(dot);
    if (extension == ".png" || extension == ".jpg" || extension == ".jpeg") return Kind::kImage;
    if (extension == ".md" || extension == ".txt") return Kind::kText;
    return Kind::kOther;
}

// A component that starts with '.' (previews, version control) or the macOS junk folder.
bool hidden_path(const std::string& relative) {
    std::size_t start = 0;
    while (start <= relative.size()) {
        std::size_t end = relative.find('/', start);
        if (end == std::string::npos) end = relative.size();
        if (end > start && (relative[start] == '.' || relative.compare(start, end - start, "__MACOSX") == 0)) {
            return true;
        }
        start = end + 1;
    }
    return false;
}

struct Wanted {
    std::wstring from;   // folder source: the file
    std::string path;    // relative, '/' separated
    std::uint64_t size = 0;
};

struct ImportError {
    std::string zh, en;
};

// Checks the size of a wanted file by its kind. False: the source is rejected. `skip` is set for
// notes that are too long (ignored, not an error).
bool check_size(Kind kind, std::uint64_t size, const std::string& path, bool* skip, ImportError* error) {
    *skip = false;
    if (kind == Kind::kSkinJson && size > kSkinMaxJsonBytes) {
        *error = {"skin.json 超过 64 KB", "skin.json is larger than 64 KB"};
        return false;
    }
    if (kind == Kind::kImage && size > kSkinMaxImageBytes) {
        // Also a picture nobody uses: the name is what lets the author find it.
        *error = {"有图片超过 4 MB：" + path, "a picture is larger than 4 MB: " + path};
        return false;
    }
    if (kind == Kind::kText && size > kMaxTextBytes) *skip = true;
    return true;
}

// The files of a folder source as relative paths ('/' separated) with sizes; hidden names and
// files that are not part of a skin are left out (counted in `ignored`).
bool walk(const std::wstring& folder, const std::wstring& relative, std::size_t depth,
          std::vector<Wanted>* wanted, std::size_t* ignored, std::uint64_t* bytes,
          ImportError* error) {
    WIN32_FIND_DATAW found = {};
    HANDLE search = FindFirstFileW((folder + L"\\" + relative + L"*").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) {
        *error = {"无法读取这个文件夹", "the folder cannot be read"};
        return false;
    }
    bool ok = true;
    do {
        const std::wstring name = found.cFileName;
        if (name == L"." || name == L".." || name.empty() || name[0] == L'.') continue;
        if (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
            *error = {"文件夹里有链接，不能导入", "the folder has a link and cannot be imported"};
            ok = false;
        } else if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth >= kMaxDepth) {
                *error = {"文件夹层次太深", "folders are nested too deeply"};
                ok = false;
            } else {
                ok = walk(folder, relative + name + L"\\", depth + 1, wanted, ignored, bytes, error);
            }
        } else {
            std::string path = to_utf8(relative + name);
            std::replace(path.begin(), path.end(), '\\', '/');
            const std::uint64_t size =
                (static_cast<std::uint64_t>(found.nFileSizeHigh) << 32) | found.nFileSizeLow;
            const Kind kind = kind_of(path);
            bool skip = false;
            if (kind == Kind::kOther) {
                ++*ignored;
            } else if (!check_size(kind, size, path, &skip, error)) {
                ok = false;
            } else if (skip) {
                ++*ignored;
            } else {
                *bytes += size;
                Wanted file;
                file.from = folder + L"\\" + relative + name;
                file.path = path;
                file.size = size;
                wanted->push_back(std::move(file));
                if (wanted->size() > kMaxFiles || *bytes > kMaxBytes) {
                    *error = {"文件太多或太大，这不像一个皮肤文件夹（最多 200 个文件、64 MB）",
                              "too many or too large files for a skin folder (at most 200 files, 64 MB)"};
                    ok = false;
                }
            }
        }
    } while (ok && FindNextFileW(search, &found));
    FindClose(search);
    return ok;
}

// The name `path` has on disk, in the case it was written in; empty when it does not exist.
std::wstring name_on_disk(const std::wstring& path) {
    WIN32_FIND_DATAW found = {};
    HANDLE search = FindFirstFileW(path.c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) return {};
    FindClose(search);
    return found.cFileName;
}

// A skin.json somewhere below `folder` ('/' separated, relative to the folder that was picked), for
// the message that tells where skin.json has to be. Hidden folders and links are not entered.
bool find_nested_skin_json(const std::wstring& folder, const std::wstring& relative,
                           std::size_t depth, std::string* path) {
    WIN32_FIND_DATAW found = {};
    HANDLE search = FindFirstFileW((folder + L"\\" + relative + L"*").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) return false;
    bool done = false;
    do {
        const std::wstring name = found.cFileName;
        if (name == L"." || name == L".." || name.empty() || name[0] == L'.' ||
            (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            continue;
        }
        if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth < kMaxDepth) done = find_nested_skin_json(folder, relative + name + L"\\", depth + 1, path);
        } else if (lower_ascii(to_utf8(name)) == "skin.json") {
            *path = to_utf8(relative + name);
            std::replace(path->begin(), path->end(), '\\', '/');
            done = true;
        }
    } while (!done && FindNextFileW(search, &found));
    FindClose(search);
    return done;
}

// The skin folder inside `folder`: itself, or its only subfolder that holds a skin.json.
bool find_skin_root(const std::wstring& folder, std::wstring* root, ImportError* error) {
    if (is_file(folder + L"\\skin.json")) {
        *root = folder;
        return true;
    }
    std::vector<std::wstring> found_roots;
    WIN32_FIND_DATAW found = {};
    HANDLE search = FindFirstFileW((folder + L"\\*").c_str(), &found);
    if (search != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring name = found.cFileName;
            if (name == L"." || name == L".." || name[0] == L'.' ||
                !(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
                (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                continue;
            }
            if (is_file(folder + L"\\" + name + L"\\skin.json")) found_roots.push_back(folder + L"\\" + name);
        } while (FindNextFileW(search, &found));
        FindClose(search);
    }
    if (found_roots.size() == 1) {
        *root = found_roots[0];
        return true;
    }
    std::string nested;
    if (found_roots.empty() && find_nested_skin_json(folder, L"", 0, &nested)) {
        // The parent of the skin's folder was picked (or the skin is nested deeper still).
        *error = {"skin.json 的位置不对：找到的是 " + nested +
                      "。它必须在你选的文件夹里，或在它唯一的一个子文件夹里",
                  "skin.json is in the wrong place (found at " + nested +
                      "): it must be in the folder you picked, or in its one subfolder"};
        return false;
    }
    *error = found_roots.empty()
                 ? ImportError{"这个文件夹里没有 skin.json", "there is no skin.json in this folder"}
                 : ImportError{"这个文件夹里有不止一个皮肤", "there is more than one skin in this folder"};
    return false;
}

// The first of the names that gives a real id (not the fallback "skin").
std::string id_from_names(const std::vector<std::string>& names) {
    for (const std::string& name : names) {
        const std::string id = derive_skin_id(name);
        if (id != "skin" || lower_ascii(name) == "skin") return id;
    }
    return "skin";
}

}  // namespace

// ---- names ----

std::map<std::string, std::string> read_skin_names(const SkinRoots& roots) {
    std::map<std::string, std::string> names;
    std::string text;
    const std::wstring path = names_path(roots);
    if (path.empty() || !read_file(path, 64 * 1024, &text)) return names;
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);
    const json document = json::parse(text, nullptr, false);
    if (!document.is_object()) return names;
    for (const auto& [id, value] : document.items()) {
        if (!valid_skin_id(id) || !value.is_string()) continue;
        const std::string name = value.get<std::string>();
        if (!name.empty() && valid_utf8(name) && code_points(name) <= kSkinMaxNameChars) {
            names[id] = name;
        }
        if (names.size() >= kMaxNames) break;
    }
    return names;
}

// ---- listing ----

SkinEntry builtin_skin_entry(bool dark) {
    SkinEntry entry;
    entry.id = dark ? kSkinDarkId : kSkinLightId;
    entry.origin = SkinOrigin::kBuiltinLook;
    entry.name = dark ? "知意深色" : "知意浅色";
    entry.name_en = dark ? "Zhiyi Dark" : "Zhiyi Light";
    entry.ok = true;
    entry.base = dark ? "moon_dark" : "moon_light";
    return entry;
}

std::vector<SkinEntry> list_skins(const SkinRoots& roots, const SkinLoadOptions& options) {
    std::vector<SkinEntry> entries;
    entries.push_back(builtin_skin_entry(false));
    entries.push_back(builtin_skin_entry(true));
    const std::map<std::string, std::string> names = read_skin_names(roots);
    std::set<std::string> user_ids;
    for (const std::string& id : ids_in(roots.user)) {
        user_ids.insert(id);
        SkinEntry entry = entry_from_folder(id, SkinOrigin::kUser, with_separator(roots.user) + id + "\\", options);
        const auto renamed = names.find(id);
        if (renamed != names.end()) entry.name = entry.name_en = renamed->second;
        entries.push_back(std::move(entry));
    }
    for (const std::string& id : ids_in(roots.builtin)) {
        if (user_ids.count(id)) continue;
        entries.push_back(entry_from_folder(id, SkinOrigin::kPackaged,
                                            with_separator(roots.builtin) + id + "\\", options));
    }
    return entries;
}

SkinEntry skin_entry(const SkinRoots& roots, const std::string& id, const SkinLoadOptions& options) {
    if (id == kSkinLightId) return builtin_skin_entry(false);
    if (id == kSkinDarkId) return builtin_skin_entry(true);
    if (!valid_skin_id(id)) return {};
    const std::string user = roots.user.empty() ? std::string() : with_separator(roots.user) + id + "\\";
    if (!user.empty() && is_directory(to_wide(user))) {
        SkinEntry entry = entry_from_folder(id, SkinOrigin::kUser, user, options);
        const std::map<std::string, std::string> names = read_skin_names(roots);
        const auto renamed = names.find(id);
        if (renamed != names.end()) entry.name = entry.name_en = renamed->second;
        return entry;
    }
    const std::string packaged = roots.builtin.empty() ? std::string() : with_separator(roots.builtin) + id + "\\";
    if (!packaged.empty() && is_directory(to_wide(packaged))) {
        return entry_from_folder(id, SkinOrigin::kPackaged, packaged, options);
    }
    return {};
}

std::string skin_display_name(const SkinEntry& entry, bool english) {
    if (english && !entry.name_en.empty()) return entry.name_en;
    return entry.name.empty() ? entry.id : entry.name;
}

// ---- choosing ----

std::string skin_entry_id(const SkinSelection& current) {
    if (!current.skin.empty()) return current.skin;
    return current.theme == "moon_dark" ? kSkinDarkId : kSkinLightId;
}

SkinSelection select_skin_entry(const SkinEntry& entry, const SkinSelection& current) {
    if (entry.id == kSkinLightId) return {"", "moon_light"};
    if (entry.id == kSkinDarkId) return {"", "moon_dark"};
    if (entry.ok && !entry.base.empty()) return {entry.id, entry.base};
    return {entry.id, current.theme};
}

nlohmann::json skin_selection_patch(const SkinSelection& selection) {
    json patch = {{"skin", selection.skin}};
    if (!selection.theme.empty()) patch["theme"] = selection.theme;
    return patch;
}

// ---- ids ----

std::string derive_skin_id(const std::string& name) {
    std::string id;
    for (const char c : name) {
        char out = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const bool allowed = (out >= 'a' && out <= 'z') || (out >= '0' && out <= '9') ||
                             out == '.' || out == '_' || out == '-';
        // Bytes of non-ASCII characters (each is >= 0x80) are not allowed either.
        if (static_cast<unsigned char>(c) >= 0x80 || !allowed) out = '-';
        if (out == '-' && !id.empty() && id.back() == '-') continue;
        id += out;
    }
    const auto alnum = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
    std::size_t first = 0;
    while (first < id.size() && !alnum(id[first])) ++first;
    id.erase(0, first);
    if (id.size() > 64) id.resize(64);
    while (!id.empty() && (id.back() == '.' || id.back() == '-')) id.pop_back();
    if (id.empty() || !valid_skin_id(id)) return "skin";
    return id;
}

std::string unused_skin_id(const SkinRoots& roots, const std::string& base) {
    const std::string stem = valid_skin_id(base) ? base : derive_skin_id(base);
    if (!id_taken(roots, stem)) return stem;
    for (int number = 2; number < 10000; ++number) {
        const std::string suffix = "-" + std::to_string(number);
        std::string head = stem.size() + suffix.size() > 64 ? stem.substr(0, 64 - suffix.size()) : stem;
        while (!head.empty() && (head.back() == '.' || head.back() == '-')) head.pop_back();
        const std::string candidate = head + suffix;
        if (valid_skin_id(candidate) && !id_taken(roots, candidate)) return candidate;
    }
    return "skin-" + std::to_string(GetTickCount64());
}

// ---- import ----

SkinImportResult import_skin(const SkinRoots& roots, const std::string& source,
                             const SkinImportOptions& options) {
    SkinImportResult result;
    const auto fail = [&result](const std::string& zh, const std::string& en) {
        result.ok = false;
        result.error_zh = zh;
        result.error_en = en;
        return result;
    };
    if (roots.user.empty()) {
        return fail("找不到用户皮肤文件夹", "there is no user skins folder");
    }
    std::wstring given = full_path(to_wide(source));
    if (given.empty() || !exists(given)) return fail("找不到要导入的文件或文件夹", "the file or folder to import does not exist");
    if (is_link(given)) return fail("不能导入链接", "a link cannot be imported");

    // What the source is.
    const bool is_zip = is_file(given) && ends_with_nocase(given, L".zip");
    std::wstring skin_root;         // folder source: the folder that holds skin.json
    std::string prefix;             // zip source: "" or "folder/"
    std::vector<std::string> names; // candidates for the id
    SafeZip zip;
    ImportError problem;
    if (is_zip) {
        ZipError zip_error;
        if (!zip.open(given, ZipLimits::skin(), &zip_error)) return fail(zip_error.zh, zip_error.en);
        std::vector<std::string> roots_found;
        for (const ZipEntry& entry : zip.files()) {
            if (hidden_path(entry.path)) continue;
            const std::string lower = lower_ascii(entry.path);
            if (lower == "skin.json") {
                roots_found.push_back("");
            } else if (lower.size() > 10 && lower.compare(lower.size() - 10, 10, "/skin.json") == 0 &&
                       lower.find('/') == lower.size() - 10) {
                roots_found.push_back(entry.path.substr(0, entry.path.size() - 9));  // "folder/"
            }
        }
        if (roots_found.empty()) {
            // A zip of the parent folder has it one level too deep: say where it was found.
            for (const ZipEntry& entry : zip.files()) {
                const std::string lower = lower_ascii(entry.path);
                if (hidden_path(entry.path) || lower.size() < 10 ||
                    lower.compare(lower.size() - 9, 9, "skin.json") != 0 ||
                    lower[lower.size() - 10] != '/') {
                    continue;
                }
                return fail("skin.json 的位置不对：找到的是 " + entry.path +
                                "。它必须在 zip 的最外层，或在 zip 唯一的一个最外层文件夹里",
                            "skin.json is in the wrong place (found at " + entry.path +
                                "): it must be at the top of the zip or in its one top folder");
            }
            return fail("zip 里没有 skin.json", "there is no skin.json in the zip");
        }
        if (roots_found.size() > 1) {
            return fail("zip 里有不止一个皮肤（或 skin.json 不在最外层）",
                        "the zip has more than one skin (or skin.json is not at the top)");
        }
        prefix = roots_found[0];
        if (!prefix.empty()) names.push_back(prefix.substr(0, prefix.size() - 1));
        std::wstring stem = file_name(given);
        stem.resize(stem.size() - 4);
        names.push_back(to_utf8(stem));
    } else {
        std::wstring folder = given;
        if (is_file(given)) {
            if (!ends_with_nocase(given, L"\\skin.json")) {
                return fail("要导入 .zip、皮肤文件夹或 skin.json", "import a .zip, a skin folder or a skin.json");
            }
            folder = parent_of(given);
        }
        if (!is_directory(folder)) return fail("找不到皮肤文件夹", "the skin folder does not exist");
        if (!find_skin_root(folder, &skin_root, &problem)) return fail(problem.zh, problem.en);
        names.push_back(to_utf8(file_name(skin_root)));
        if (!same_path(skin_root, folder)) names.push_back(to_utf8(file_name(folder)));
    }

    // The id, and what to do when it is taken (decided before anything is copied).
    std::string id = options.id;
    if (!id.empty()) {
        if (!valid_skin_id(id)) {
            return fail("皮肤 id 无效（小写字母、数字和 . _ -）", "the skin id is not valid (a-z, 0-9 and . _ -)");
        }
    } else {
        id = id_from_names(names);
    }
    const std::wstring user_root = to_wide(with_separator(roots.user));
    bool replace = false;
    const bool user_has = exists(user_root + to_wide(id));
    const bool packaged_has = !roots.builtin.empty() && exists(to_wide(with_separator(roots.builtin) + id));
    if (user_has || packaged_has) {
        switch (options.collision) {
        case SkinCollision::kFail:
            result.id = id;
            result.id_taken = true;
            result.suggested_id = unused_skin_id(roots, id);
            return fail("已经有一个叫 " + id + " 的皮肤", "a skin called " + id + " already exists");
        case SkinCollision::kRename: id = unused_skin_id(roots, id); break;
        case SkinCollision::kReplace: {
            const std::wstring taken = user_root + to_wide(id);
            if (user_has && is_link(taken)) {
                // What a link points at is not ours to move or recycle.
                return fail("同名的皮肤文件夹是链接，不能替换", "the skin folder of that name is a link and is not replaced");
            }
            // Only a real skin is replaced: a folder that differs only in case (the file system
            // does not tell them apart) or has no skin.json is somebody's own, and the id changes.
            if (user_has && is_directory(taken) && name_on_disk(taken) == to_wide(id) &&
                is_file(taken + L"\\skin.json")) {
                replace = true;
            } else {
                id = unused_skin_id(roots, id);
            }
            break;
        }
        }
    }

    // Stage inside the user skins folder: the last step is one rename on the same volume.
    if (!make_folders(user_root.substr(0, user_root.size() - 1))) {
        return fail("无法创建用户皮肤文件夹", "cannot create the user skins folder");
    }
    const std::wstring staging = user_root + to_wide(kSkinStagingFolder);
    make_folders(staging);
    const std::function<bool(const std::wstring&)> recycler =
        options.recycle ? options.recycle : [](const std::wstring& path) { return recycle_path(path); };
    settle_leftovers(user_root, staging, recycler);
    clean_staging(staging);
    const std::wstring stage_parent =
        staging + L"\\" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    const std::wstring stage = stage_parent + L"\\" + to_wide(id);
    const auto cleanup = [&]() {
        remove_tree(stage_parent);
        RemoveDirectoryW(staging.c_str());  // only when nothing else is staged
    };
    if (!make_folders(stage)) {
        cleanup();
        return fail("无法创建临时文件夹", "cannot create the staging folder");
    }

    // The files.
    if (is_zip) {
        std::vector<ZipEntry> take;
        for (const ZipEntry& entry : zip.files()) {
            if (entry.path.compare(0, prefix.size(), prefix) != 0 || entry.path.size() == prefix.size()) {
                ++result.ignored_files;
                continue;
            }
            const std::string relative = entry.path.substr(prefix.size());
            const Kind kind = kind_of(relative);
            bool skip = false;
            if (hidden_path(relative) || kind == Kind::kOther) {
                ++result.ignored_files;
            } else if (!check_size(kind, entry.size, relative, &skip, &problem)) {
                cleanup();
                return fail(problem.zh, problem.en);
            } else if (skip) {
                ++result.ignored_files;
            } else {
                take.push_back(entry);
            }
        }
        // skin.json last, as when a folder is copied.
        std::stable_partition(take.begin(), take.end(), [&](const ZipEntry& entry) {
            return lower_ascii(entry.path.substr(prefix.size())) != "skin.json";
        });
        ZipError zip_error;
        for (const ZipEntry& entry : take) {
            if (!zip.extract(entry, stage, prefix, &zip_error)) {
                cleanup();
                return fail(zip_error.zh, zip_error.en);
            }
        }
    } else {
        std::vector<Wanted> wanted;
        std::uint64_t bytes = 0;
        if (!walk(skin_root, L"", 0, &wanted, &result.ignored_files, &bytes, &problem)) {
            cleanup();
            return fail(problem.zh, problem.en);
        }
        std::stable_partition(wanted.begin(), wanted.end(), [](const Wanted& file) {
            return lower_ascii(file.path) != "skin.json";
        });
        for (const Wanted& file : wanted) {
            std::wstring target = stage + L"\\" + to_wide(file.path);
            std::replace(target.begin(), target.end(), L'/', L'\\');
            if (!make_folders(parent_of(target)) || !CopyFileW(file.from.c_str(), target.c_str(), TRUE)) {
                cleanup();
                return fail("无法复制 " + file.path, "cannot copy " + file.path);
            }
        }
    }

    // Validate what was staged: nothing is installed when the skin has an error.
    const SkinLoadResult loaded = load_skin_folder(to_utf8(stage), options.load);
    result.diagnostics = loaded.diagnostics;
    if (!loaded.ok()) {
        cleanup();
        return fail("这个皮肤有错误，没有导入", "the skin has errors and was not imported");
    }

    // Put it in place. A skin that is replaced is set aside first (same volume, inside the staging
    // folder) and goes to the Recycle Bin only after the new one is in place; when the move fails the
    // old skin is put back.
    const std::wstring final_folder = user_root + to_wide(id);
    std::wstring aside_folder;  // `.staging\old-<pid>-<tick>`
    std::wstring aside_skin;    // `<aside_folder>\<id>`
    const std::wstring aside_tag =
        std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    if (replace) {
        aside_folder = staging + L"\\" + kAsidePrefix + aside_tag;
        aside_skin = aside_folder + L"\\" + to_wide(id);
        if (is_link(final_folder)) {  // made a link since the check above
            cleanup();
            return fail("同名的皮肤文件夹是链接，不能替换", "the skin folder of that name is a link and is not replaced");
        }
        if (!make_folders(aside_folder) || !MoveFileExW(final_folder.c_str(), aside_skin.c_str(), 0)) {
            RemoveDirectoryW(aside_folder.c_str());
            cleanup();
            return fail("无法替换原来的皮肤，可能有程序正在使用它", "cannot replace the old skin, a program may be using it");
        }
    }
    if (!MoveFileExW(stage.c_str(), final_folder.c_str(), 0)) {
        if (replace && !MoveFileExW(aside_skin.c_str(), final_folder.c_str(), 0)) {
            // The old skin stays aside; the next import puts it back (settle_leftovers).
            cleanup();
            return fail("无法把皮肤放进皮肤文件夹", "cannot move the skin into the skins folder");
        }
        if (replace) RemoveDirectoryW(aside_folder.c_str());
        cleanup();
        return fail("无法把皮肤放进皮肤文件夹", "cannot move the skin into the skins folder");
    }
    if (replace) {
        // The import has worked: a failing recycler leaves the old skin aside for the next import.
        // It is marked as replaced then (`gone-`): it must not be moved back if the new skin is
        // deleted before that import.
        if (options.recycle) options.recycle(aside_skin); else recycle_path(aside_skin);
        if (exists(aside_skin)) {
            MoveFileExW(aside_folder.c_str(), (staging + L"\\" + kGonePrefix + aside_tag).c_str(), 0);
        } else {
            RemoveDirectoryW(aside_folder.c_str());  // only when empty
        }
    }
    cleanup();
    forget_name(roots, id);  // an old display name belongs to an earlier skin of that id
    result.ok = true;
    result.id = id;
    result.folder = to_utf8(final_folder) + "\\";
    result.replaced = replace;
    return result;
}

// ---- remove, rename ----

SkinRemoveResult remove_user_skin(const SkinRoots& roots, const std::string& id,
                                  const std::function<bool(const std::wstring&)>& recycle) {
    SkinRemoveResult result;
    const auto fail = [&result](const std::string& zh, const std::string& en) {
        result.ok = false;
        result.error_zh = zh;
        result.error_en = en;
        return result;
    };
    if (!valid_skin_id(id)) return fail("皮肤 id 无效", "the skin id is not valid");
    if (roots.user.empty()) return fail("找不到用户皮肤文件夹", "there is no user skins folder");
    const std::wstring root = full_path(to_wide(roots.user));
    const std::wstring folder = full_path(to_wide(with_separator(roots.user) + id));
    if (folder.empty() || !same_path(parent_of(folder), root) || !same_path(file_name(folder), to_wide(id))) {
        return fail("这个皮肤不在用户皮肤文件夹里", "this skin is not in your skins folder");
    }
    if (!is_directory(folder)) return fail("找不到这个皮肤", "the skin does not exist");
    if (is_link(folder)) return fail("皮肤文件夹是链接，不删除", "the skin folder is a link and is not deleted");
    // Only a real skin is removed, as only a real skin is replaced (SK-I5): a folder that differs
    // only in case (the file system does not tell them apart) or has no skin.json is somebody's own.
    if (name_on_disk(folder) != to_wide(id) || !is_file(folder + L"\\skin.json")) {
        return fail("没有这个皮肤：同名的文件夹大小写不同或没有 skin.json，不删除",
                    "there is no such skin: the folder of that name differs in case or has no "
                    "skin.json, and is not deleted");
    }
    const bool recycled = recycle ? recycle(folder) : recycle_path(folder);
    if (!recycled || exists(folder)) {
        return fail("无法把皮肤移到回收站", "cannot move the skin to the Recycle Bin");
    }
    forget_name(roots, id);
    result.ok = true;
    return result;
}

SkinRenameResult rename_user_skin(const SkinRoots& roots, const std::string& id,
                                  const std::string& new_name) {
    SkinRenameResult result;
    const auto fail = [&result](const std::string& zh, const std::string& en) {
        result.ok = false;
        result.error_zh = zh;
        result.error_en = en;
        return result;
    };
    if (!valid_skin_id(id)) return fail("皮肤 id 无效", "the skin id is not valid");
    if (roots.user.empty() || !is_file(to_wide(with_separator(roots.user) + id + "\\skin.json"))) {
        return fail("只能重命名你自己的皮肤", "only your own skins can be renamed");
    }
    if (!valid_utf8(new_name)) return fail("名称不是有效的文字", "the name is not valid text");
    // Control characters out, spaces (also the wide one) off both ends.
    std::string name;
    for (const char c : new_name) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u >= 0x20 && u != 0x7F) name += c;
    }
    const auto trim = [&name]() {
        bool changed = true;
        while (changed && !name.empty()) {
            changed = false;
            if (name.front() == ' ') {
                name.erase(0, 1);
                changed = true;
            } else if (name.back() == ' ') {
                name.pop_back();
                changed = true;
            } else if (name.compare(0, 3, "\xE3\x80\x80") == 0) {
                name.erase(0, 3);
                changed = true;
            } else if (name.size() >= 3 && name.compare(name.size() - 3, 3, "\xE3\x80\x80") == 0) {
                name.resize(name.size() - 3);
                changed = true;
            }
        }
    };
    trim();
    if (name.empty()) return fail("名称不能为空", "the name cannot be empty");
    if (code_points(name) > kSkinMaxNameChars) {
        return fail("名称最多 " + std::to_string(kSkinMaxNameChars) + " 个字符",
                    "the name has at most " + std::to_string(kSkinMaxNameChars) + " characters");
    }
    std::map<std::string, std::string> names = read_skin_names(roots);
    names[id] = name;
    if (names.size() > kMaxNames || !make_folders(full_path(to_wide(roots.user))) ||
        !write_names(roots, names)) {
        return fail("无法保存名称", "cannot save the name");
    }
    result.ok = true;
    return result;
}

// ---- the Recycle Bin ----

namespace {

std::wstring without_trailing_slashes(std::wstring path) {
    while (path.size() > 3 && (path.back() == L'\\' || path.back() == L'/')) path.pop_back();
    return path;
}

// What the Recycle Bin is allowed to take: an existing file or folder named by a full local
// path (X:\...), never a drive root and never one of the user's own folders. An empty or odd
// string would otherwise parse to a shell item (the Desktop, "This PC") and the shell would
// offer to delete THAT (a test once did exactly this with an empty path).
bool may_recycle(const std::wstring& path, std::wstring* full) {
    if (path.size() < 4 || path.find_first_of(L"*?\"<>|") != std::wstring::npos) return false;
    const bool drive_path =
        ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) &&
        path[1] == L':' && (path[2] == L'\\' || path[2] == L'/');
    if (!drive_path) return false;
    wchar_t buffer[MAX_PATH * 4];
    const DWORD length =
        GetFullPathNameW(path.c_str(), static_cast<DWORD>(sizeof(buffer) / sizeof(buffer[0])), buffer, nullptr);
    if (length == 0 || length >= sizeof(buffer) / sizeof(buffer[0])) return false;
    const std::wstring target = without_trailing_slashes(std::wstring(buffer, length));
    if (target.size() <= 3) return false;  // a drive root
    if (GetFileAttributesW(target.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    static const int kFolders[] = {CSIDL_PROFILE,        CSIDL_DESKTOPDIRECTORY, CSIDL_COMMON_DESKTOPDIRECTORY,
                                   CSIDL_PERSONAL,       CSIDL_APPDATA,          CSIDL_LOCAL_APPDATA,
                                   CSIDL_WINDOWS,        CSIDL_PROGRAM_FILES,    CSIDL_PROGRAM_FILESX86,
                                   CSIDL_SYSTEM};
    for (const int folder : kFolders) {
        wchar_t known[MAX_PATH] = {};
        if (SUCCEEDED(SHGetFolderPathW(nullptr, folder, nullptr, SHGFP_TYPE_CURRENT, known)) &&
            same_path(without_trailing_slashes(known), target)) {
            return false;
        }
    }
    wchar_t profile[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROFILE, nullptr, SHGFP_TYPE_CURRENT, profile))) {
        for (const wchar_t* name : {L"\\Downloads", L"\\Pictures", L"\\Music", L"\\Videos",
                                    L"\\Documents", L"\\OneDrive"}) {
            if (same_path(std::wstring(profile) + name, target)) return false;
        }
    }
    *full = target;
    return true;
}

bool recycle_item(HWND owner, const std::wstring& path, bool quiet, unsigned long* error) {
    std::wstring target;
    if (!may_recycle(path, &target)) {
        if (error) *error = static_cast<unsigned long>(E_INVALIDARG);
        return false;
    }
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    // S_OK and S_FALSE both need a CoUninitialize; RPC_E_CHANGED_MODE means the thread is
    // already initialized the other way and is left alone.
    const bool uninitialize = SUCCEEDED(initialized);
    HRESULT hr = E_FAIL;
    bool done = false;
    IFileOperation* operation = nullptr;
    IShellItem* item = nullptr;
    hr = CoCreateInstance(__uuidof(FileOperation), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&operation));
    if (SUCCEEDED(hr)) {
        // Deliberately without FOF_NOCONFIRMATION: where the shell cannot recycle the item
        // (too big for the bin, a network drive, the bin switched off) it asks instead of
        // deleting for good without a word.
        DWORD flags = FOF_ALLOWUNDO | FOFX_RECYCLEONDELETE;
        if (quiet) flags |= FOF_NOERRORUI | FOF_SILENT;
        hr = operation->SetOperationFlags(flags);
    }
    if (SUCCEEDED(hr) && owner) hr = operation->SetOwnerWindow(owner);
    if (SUCCEEDED(hr)) hr = SHCreateItemFromParsingName(target.c_str(), nullptr, IID_PPV_ARGS(&item));
    if (SUCCEEDED(hr)) {
        // The item must be exactly that file system path, not a shell folder it resolved to.
        PWSTR resolved = nullptr;
        hr = item->GetDisplayName(SIGDN_FILESYSPATH, &resolved);
        if (SUCCEEDED(hr) && !same_path(without_trailing_slashes(resolved), target)) hr = E_INVALIDARG;
        if (resolved) CoTaskMemFree(resolved);
    }
    if (SUCCEEDED(hr)) hr = operation->DeleteItem(item, nullptr);
    if (SUCCEEDED(hr)) hr = operation->PerformOperations();
    if (SUCCEEDED(hr)) {
        BOOL aborted = FALSE;
        hr = operation->GetAnyOperationsAborted(&aborted);
        // Trust the disk: the item must be gone.
        done = SUCCEEDED(hr) && !aborted && !exists(target);
        if (!done && SUCCEEDED(hr)) hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
    }
    if (item) item->Release();
    if (operation) operation->Release();
    if (uninitialize) CoUninitialize();
    if (!done && error) *error = static_cast<unsigned long>(hr);
    return done;
}

}  // namespace

bool move_to_recycle_bin(HWND owner, const std::wstring& path) {
    return recycle_item(owner, path, false, nullptr);
}

bool recycle_path(const std::wstring& path, unsigned long* error) {
    return recycle_item(nullptr, path, true, error);
}

}  // namespace cxxime
