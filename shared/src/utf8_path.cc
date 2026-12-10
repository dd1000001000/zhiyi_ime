// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/utf8_path.h>

#include <windows.h>

#include <algorithm>
#include <limits>
#include <utility>

namespace cxxime {

std::wstring utf8_to_wide_path(std::string_view utf8) {
    if (utf8.empty() || utf8.size() > static_cast<size_t>((std::numeric_limits<int>::max)())) {
        return {};
    }
    const int n = static_cast<int>(utf8.size());
    const int len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), n, nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), n, &out[0], len) != len) {
        return {};
    }
    return out;
}

std::string wide_to_utf8_path(std::wstring_view wide) {
    if (wide.empty() || wide.size() > static_cast<size_t>((std::numeric_limits<int>::max)())) {
        return {};
    }
    const int n = static_cast<int>(wide.size());
    const int len = WideCharToMultiByte(CP_UTF8, 0, wide.data(), n, nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), n, &out[0], len, nullptr, nullptr);
    return out;
}

static_assert(kShareRead == FILE_SHARE_READ, "FILE_SHARE_READ");
static_assert(kShareReadWriteDelete == (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE),
              "FILE_SHARE_*");

void* open_read_handle_utf8(const std::string& utf8_path, unsigned long share_mode) {
    const std::wstring wide = utf8_to_wide_path(utf8_path);
    if (wide.empty()) return INVALID_HANDLE_VALUE;
    return CreateFileW(wide.c_str(), GENERIC_READ, static_cast<DWORD>(share_mode), nullptr,
                       OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
}

bool file_size_utf8(const std::string& utf8_path, std::uint64_t* size) {
    const std::wstring wide = utf8_to_wide_path(utf8_path);
    if (wide.empty()) return false;
    WIN32_FILE_ATTRIBUTE_DATA data = {};
    if (!GetFileAttributesExW(wide.c_str(), GetFileExInfoStandard, &data)) return false;
    if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) return false;
    if (size) {
        *size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    }
    return true;
}

bool read_text_file_utf8(const std::string& utf8_path, std::string* text, std::uint64_t max_bytes) {
    if (!text) return false;
    text->clear();
    // Shared like std::ifstream (_SH_DENYNO): a config another process is writing stays readable.
    HANDLE file = static_cast<HANDLE>(open_read_handle_utf8(utf8_path, kShareReadWriteDelete));
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size = {};
    bool ok = GetFileSizeEx(file, &size) != 0 && size.QuadPart >= 0 &&
              static_cast<std::uint64_t>(size.QuadPart) <= max_bytes;
    if (ok) {
        std::string buffer(static_cast<size_t>(size.QuadPart), '\0');
        size_t done = 0;
        while (ok && done < buffer.size()) {
            const DWORD want = static_cast<DWORD>(
                (std::min)(buffer.size() - done, static_cast<size_t>(1u << 30)));
            DWORD got = 0;
            if (!ReadFile(file, &buffer[done], want, &got, nullptr)) {
                ok = false;
            } else if (got == 0) {
                buffer.resize(done);  // the file shrank while we read it
                break;
            } else {
                done += got;
            }
        }
        if (ok) *text = std::move(buffer);
    }
    CloseHandle(file);
    return ok;
}

}  // namespace cxxime
