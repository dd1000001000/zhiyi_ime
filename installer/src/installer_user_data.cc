// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/installer_user_data.h>

#include <windows.h>

#include <cxxime/data_files.h>

namespace cxxime {
namespace installer {
namespace {

constexpr wchar_t kFolderName[] = L"zhiyi";

bool is_separator(wchar_t c) { return c == L'\\' || c == L'/'; }

// "C:\..." or "\\server\share\...", not a relative path and not "\zhiyi" (which is what is left
// of "$LOCALAPPDATA\zhiyi" when the variable is empty).
bool is_full_path(const std::wstring& path) {
    if (path.size() < 3) return false;
    if (path[1] == L':') return is_separator(path[2]);
    return is_separator(path[0]) && is_separator(path[1]) && path[2] != L'?' && path[2] != L'.';
}

// The path with "." and ".." resolved, without a trailing separator; empty on failure.
std::wstring normalized(const std::wstring& path) {
    const DWORD size = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (size == 0) return {};
    std::wstring full(size, L'\0');
    const DWORD length = GetFullPathNameW(path.c_str(), size, &full[0], nullptr);
    if (length == 0 || length >= size) return {};
    full.resize(length);
    while (!full.empty() && full.back() == L'\\') full.pop_back();
    return full;
}

// Allows paths longer than MAX_PATH (plugins can nest deeply).
std::wstring long_path(const std::wstring& full) {
    return full.compare(0, 2, L"\\\\") == 0 ? L"\\\\?\\UNC\\" + full.substr(2) : L"\\\\?\\" + full;
}

// A junction or a symbolic link. Other reparse points (OneDrive's files) are the data itself.
bool is_link(const WIN32_FIND_DATAW& entry) {
    return (entry.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
           IsReparseTagNameSurrogate(entry.dwReserved0);
}

unsigned delete_entry(const std::wstring& path, const WIN32_FIND_DATAW& entry) {
    unsigned left = 0;
    const bool folder = (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    if (folder && !is_link(entry)) {
        WIN32_FIND_DATAW child = {};
        HANDLE search = FindFirstFileW((path + L"\\*").c_str(), &child);
        if (search != INVALID_HANDLE_VALUE) {
            do {
                const std::wstring name = child.cFileName;
                if (name != L"." && name != L"..") left += delete_entry(path + L"\\" + name, child);
            } while (FindNextFileW(search, &child));
            FindClose(search);
        }
    }
    if (entry.dwFileAttributes & FILE_ATTRIBUTE_READONLY && !is_link(entry)) {
        SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
    }
    // For a link both remove the link itself.
    const BOOL deleted = folder ? RemoveDirectoryW(path.c_str()) : DeleteFileW(path.c_str());
    return deleted ? left : left + 1;
}

// Deletes what is Zhiyi's in a data folder (data_files.h), then the folder when nothing else is in it.
unsigned delete_own_entries(const std::wstring& path, bool local) {
    unsigned left = 0;
    WIN32_FIND_DATAW entry = {};
    HANDLE search = FindFirstFileW((path + L"\\*").c_str(), &entry);
    if (search == INVALID_HANDLE_VALUE) return 1;
    do {
        const std::wstring name = entry.cFileName;
        if (name == L"." || name == L"..") continue;
        const std::wstring child = path + L"\\" + name;
        const bool folder = (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (is_data_entry(name, folder)) {
            left += delete_entry(child, entry);
        } else if (!local && folder && !is_link(entry) && _wcsicmp(name.c_str(), kLocalDataFolder) == 0) {
            left += delete_own_entries(child, true);
        } else {
            ++left;  // not Zhiyi's
        }
    } while (FindNextFileW(search, &entry));
    FindClose(search);
    if (left == 0 && !RemoveDirectoryW(path.c_str())) left = 1;
    return left;
}

} // namespace

bool delete_data_folder(const std::wstring& folder, unsigned* left) {
    *left = 0;
    if (!is_full_path(folder)) return false;
    const std::wstring full = normalized(folder);
    const std::size_t slash = full.rfind(L'\\');
    if (slash == std::wstring::npos || _wcsicmp(full.c_str() + slash + 1, kFolderName) != 0) {
        return false;
    }
    const std::wstring path = long_path(full);
    WIN32_FIND_DATAW entry = {};
    HANDLE search = FindFirstFileW(path.c_str(), &entry);
    if (search == INVALID_HANDLE_VALUE) return true;
    FindClose(search);
    if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    *left = is_link(entry) ? 1 : delete_own_entries(path, false);
    return true;
}

int delete_data_folder_command(const wchar_t* folder) {
    unsigned left = 0;
    if (!folder || !delete_data_folder(folder, &left)) return 64;
    return left == 0 ? 0 : 1;
}

} // namespace installer
} // namespace cxxime
