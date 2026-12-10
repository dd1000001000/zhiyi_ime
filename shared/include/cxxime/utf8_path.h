// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_UTF8_PATH_H_
#define CXXIME_UTF8_PATH_H_

// Paths are UTF-8 std::string inside the product; every file API gets UTF-16. Never pass a UTF-8
// path to a narrow API (std::ifstream(std::string), fopen, CreateFileA, ...): those read the bytes
// in the ANSI code page (936 on Chinese Windows), so D:\【软件安装处】\知意输入法 becomes another
// file name (issue #55).

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace cxxime {

// UTF-8 -> UTF-16 (MB_ERR_INVALID_CHARS). Invalid UTF-8 gives an empty string, so an open fails
// instead of opening some other file.
std::wstring utf8_to_wide_path(std::string_view utf8);
std::string wide_to_utf8_path(std::wstring_view wide);

// Never std::filesystem::path(std::string): MSVC reads that in the ANSI code page.
inline std::filesystem::path utf8_fs_path(std::string_view utf8) {
    return std::filesystem::path(utf8_to_wide_path(utf8));
}

// The whole file into *text (bytes as they are). false when missing, unreadable, a directory or
// larger than max_bytes.
bool read_text_file_utf8(const std::string& utf8_path, std::string* text,
                         std::uint64_t max_bytes = 64ull << 20);

// GetFileAttributesExW on the UTF-8 path; false when missing or a directory.
bool file_size_utf8(const std::string& utf8_path, std::uint64_t* size);

// The FILE_SHARE_* values (this header needs no <windows.h>).
constexpr unsigned long kShareRead = 0x1;                     // FILE_SHARE_READ
constexpr unsigned long kShareReadWriteDelete = 0x1 | 0x2 | 0x4;  // + FILE_SHARE_WRITE | FILE_SHARE_DELETE

// CreateFileW(GENERIC_READ, share_mode, OPEN_EXISTING). Returns a HANDLE (void* so this header
// needs no <windows.h>); INVALID_HANDLE_VALUE on failure. read_text_file_utf8 shares everything,
// as std::ifstream did (_SH_DENYNO); the dictionary manifest and the wubi index keep
// FILE_SHARE_READ so nobody rewrites the file under them.
void* open_read_handle_utf8(const std::string& utf8_path, unsigned long share_mode = kShareRead);

}  // namespace cxxime

#endif
