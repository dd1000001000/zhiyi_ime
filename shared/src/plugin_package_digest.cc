// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/plugin_package_digest.h>

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <utility>
#include <vector>

namespace cxxime {
namespace {

constexpr DWORD kPiece = 1024 * 1024;

struct File {
    std::string relative;  // UTF-8, '/' between the parts
    std::wstring path;     // \\?\ path to open
};

// Strict: a name with an unpaired surrogate has no UTF-8 form, and is an error.
bool to_utf8(const std::wstring& text, std::string* out) {
    out->clear();
    if (text.empty()) return true;
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
                                         static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0) return false;
    out->resize(static_cast<std::size_t>(size));
    return WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                               &(*out)[0], size, nullptr, nullptr) == size;
}

// The folder as an absolute \\?\ path without a trailing '\' (long paths work); empty on failure.
std::wstring long_path(const std::wstring& folder) {
    const DWORD needed = GetFullPathNameW(folder.c_str(), 0, nullptr, nullptr);
    if (needed == 0) return {};
    std::wstring full(needed, L'\0');
    const DWORD length = GetFullPathNameW(folder.c_str(), needed, &full[0], nullptr);
    if (length == 0 || length >= needed) return {};
    full.resize(length);
    while (full.size() > 3 && (full.back() == L'\\' || full.back() == L'/')) full.pop_back();
    if (full.rfind(L"\\\\?\\", 0) == 0) return full;
    if (full.rfind(L"\\\\", 0) == 0) return L"\\\\?\\UNC\\" + full.substr(2);
    return L"\\\\?\\" + full;
}

std::string where(const std::string& relative) { return relative.empty() ? "the folder" : relative; }

// A junction, a symbolic link or a mount point (a name surrogate). Other reparse points (a file
// compressed by compact.exe, a cloud placeholder, deduplication) hold the file's own data.
bool is_link(DWORD attributes, DWORD tag) {
    return (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 && IsReparseTagNameSurrogate(tag);
}

// Every regular file under `root`, not yet sorted.
bool list_files(const std::wstring& root, std::vector<File>* files, std::string* error) {
    std::vector<std::pair<std::wstring, std::string>> pending{{root, std::string()}};
    while (!pending.empty()) {
        const auto [folder, prefix] = std::move(pending.back());
        pending.pop_back();
        WIN32_FIND_DATAW data = {};
        HANDLE find = FindFirstFileExW((folder + L"\\*").c_str(), FindExInfoBasic, &data,
                                       FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (find == INVALID_HANDLE_VALUE) {
            *error = "cannot list " + where(prefix) + " (error " + std::to_string(GetLastError()) + ")";
            return false;
        }
        bool good = true;
        do {
            const std::wstring name = data.cFileName;
            if (name == L"." || name == L"..") continue;
            std::string name_utf8;
            if (!to_utf8(name, &name_utf8)) {
                *error = "a file name in " + where(prefix) + " is not valid Unicode";
                good = false;
                break;
            }
            const std::string relative = prefix.empty() ? name_utf8 : prefix + "/" + name_utf8;
            const bool folder_entry = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            if (is_link(data.dwFileAttributes, data.dwReserved0)) {
                *error = "a link (junction or symbolic link) is not allowed in a plugin folder: " + relative;
                good = false;
                break;
            }
            if (folder_entry) {
                if (name != L"__pycache__") pending.emplace_back(folder + L"\\" + name, relative);
                continue;
            }
            files->push_back({relative, folder + L"\\" + name});
        } while (FindNextFileW(find, &data));
        const DWORD last = good ? GetLastError() : ERROR_NO_MORE_FILES;
        FindClose(find);
        if (!good) return false;
        if (last != ERROR_NO_MORE_FILES) {
            *error = "cannot list " + where(prefix) + " (error " + std::to_string(last) + ")";
            return false;
        }
    }
    return true;
}

class Sha256 {
public:
    Sha256() {
        if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) &&
            BCRYPT_SUCCESS(BCryptCreateHash(algorithm_, &hash_, nullptr, 0, nullptr, 0, 0))) {
            good_ = true;
        }
    }
    ~Sha256() {
        if (hash_) BCryptDestroyHash(hash_);
        if (algorithm_) BCryptCloseAlgorithmProvider(algorithm_, 0);
    }
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;

    bool good() const { return good_; }
    void add(const void* data, std::size_t size) {
        if (good_ && size > 0 &&
            !BCRYPT_SUCCESS(BCryptHashData(hash_, static_cast<PUCHAR>(const_cast<void*>(data)),
                                           static_cast<ULONG>(size), 0))) {
            good_ = false;
        }
    }
    std::string hex() {
        unsigned char digest[32] = {};
        if (!good_ || !BCRYPT_SUCCESS(BCryptFinishHash(hash_, digest, sizeof(digest), 0))) return {};
        static const char* digits = "0123456789abcdef";
        std::string out;
        for (const unsigned char byte : digest) {
            out += digits[byte >> 4];
            out += digits[byte & 15];
        }
        return out;
    }

private:
    BCRYPT_ALG_HANDLE algorithm_ = nullptr;
    BCRYPT_HASH_HANDLE hash_ = nullptr;
    bool good_ = false;
};

// Opens the file itself: a link made since it was listed is refused, never followed.
HANDLE open_file(const File& file, std::string* error) {
    const DWORD share = FILE_SHARE_READ | FILE_SHARE_DELETE;
    HANDLE handle = CreateFileW(file.path.c_str(), GENERIC_READ, share, nullptr, OPEN_EXISTING,
                                FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        *error = "cannot read " + file.relative + " (error " + std::to_string(GetLastError()) + ")";
        return INVALID_HANDLE_VALUE;
    }
    FILE_ATTRIBUTE_TAG_INFO info = {};
    if (!GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &info, sizeof(info))) {
        *error = "cannot read " + file.relative + " (error " + std::to_string(GetLastError()) + ")";
        CloseHandle(handle);
        return INVALID_HANDLE_VALUE;
    }
    if (is_link(info.FileAttributes, info.ReparseTag) || (info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        *error = "a link (junction or symbolic link) is not allowed in a plugin folder: " + file.relative;
        CloseHandle(handle);
        return INVALID_HANDLE_VALUE;
    }
    if ((info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0) return handle;
    // Compressed, a placeholder or deduplicated: the data is read through the file system.
    CloseHandle(handle);
    handle = CreateFileW(file.path.c_str(), GENERIC_READ, share, nullptr, OPEN_EXISTING,
                         FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        *error = "cannot read " + file.relative + " (error " + std::to_string(GetLastError()) + ")";
    }
    return handle;
}

PackageDigest failure(std::string error) {
    PackageDigest result;
    result.error = std::move(error);
    return result;
}

PackageDigest stopped() {
    PackageDigest result = failure("stopped");
    result.stopped = true;
    return result;
}

}  // namespace

PackageDigest plugin_package_digest(const std::filesystem::path& folder) {
    return plugin_package_digest(folder, {});
}

PackageDigest plugin_package_digest(const std::filesystem::path& folder,
                                    const std::function<bool()>& stop) {
    if (folder.empty()) return failure("no folder given");
    const std::wstring root = long_path(folder.wstring());
    if (root.empty()) return failure("cannot read the folder");
    const DWORD attributes = GetFileAttributesW(root.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        return failure("the folder does not exist");
    }
    std::vector<File> files;
    std::string error;
    if (!list_files(root, &files, &error)) return failure(error);
    if (files.empty()) return failure("the folder holds no files");
    std::sort(files.begin(), files.end(),
              [](const File& a, const File& b) { return a.relative < b.relative; });

    Sha256 sha;
    if (!sha.good()) return failure("SHA-256 is not available");
    std::vector<unsigned char> piece(kPiece);
    PackageDigest result;
    for (const File& file : files) {
        if (stop && stop()) return stopped();
        HANDLE handle = open_file(file, &error);
        if (handle == INVALID_HANDLE_VALUE) return failure(error);
        LARGE_INTEGER size = {};
        if (!GetFileSizeEx(handle, &size)) {
            CloseHandle(handle);
            return failure("cannot read " + file.relative);
        }
        const auto expected = static_cast<std::uint64_t>(size.QuadPart);
        unsigned char size_bytes[8];
        for (int i = 0; i < 8; ++i) size_bytes[i] = static_cast<unsigned char>(expected >> (8 * i));
        sha.add(file.relative.data(), file.relative.size());
        sha.add("", 1);  // the 0 byte
        sha.add(size_bytes, sizeof(size_bytes));
        std::uint64_t read_total = 0;
        for (;;) {
            DWORD got = 0;
            if (!ReadFile(handle, piece.data(), kPiece, &got, nullptr)) {
                const DWORD code = GetLastError();
                CloseHandle(handle);
                return failure("cannot read " + file.relative + " (error " + std::to_string(code) + ")");
            }
            if (got == 0) break;
            read_total += got;
            if (read_total > expected) break;
            sha.add(piece.data(), got);
            if (stop && stop()) {
                CloseHandle(handle);
                return stopped();
            }
        }
        CloseHandle(handle);
        if (read_total != expected) return failure(file.relative + " changed while it was read");
        ++result.files;
        result.bytes += expected;
    }
    result.hex = sha.hex();
    if (result.hex.empty()) return failure("SHA-256 failed");
    result.ok = true;
    return result;
}

}  // namespace cxxime
