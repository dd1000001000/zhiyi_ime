// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Reads a .zip somebody else made (a skin or a model plugin downloaded from the internet) without
// trusting it: every entry name is checked before anything is written (no "..", no drive, no
// stream, no device name, no link, no duplicate that differs only by case), the declared sizes
// and the bytes really written are limited, and files are created only inside a folder the
// caller made (CREATE_NEW, never over an existing file). The first violation rejects the whole
// archive; the caller then deletes its own staging folder.
#ifndef CXXIME_SAFE_ZIP_H_
#define CXXIME_SAFE_ZIP_H_

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// HWND without <windows.h> (the same declaration as the one there).
struct HWND__;
typedef struct HWND__* HWND;

namespace cxxime {

struct ZipLimits {
    std::size_t max_entries = 200;                    // all entries, directories included
    std::uint64_t max_total_bytes = 64ull << 20;      // uncompressed, of what is extracted
    std::uint64_t max_archive_bytes = 64ull << 20;    // the .zip file itself; 0: no limit
    std::uint32_t max_ratio = 200;                    // uncompressed / compressed, entries >= 1 MB
    std::size_t max_depth = 8;                        // folders in a path, the file name included
    std::size_t max_path_chars = 200;                 // a path inside the archive, UTF-16 units

    // A skin: 200 entries, 64 MB.
    static ZipLimits skin() { return ZipLimits{}; }
    // A model plugin: 5000 entries, 2 GB (a model file may be big).
    static ZipLimits plugin() {
        ZipLimits limits;
        limits.max_entries = 5000;
        limits.max_total_bytes = 2ull << 30;
        limits.max_archive_bytes = 2ull << 30;
        limits.max_depth = 16;
        limits.max_path_chars = 240;
        return limits;
    }
};

struct ZipError {
    std::string zh, en;  // what is wrong with the archive (or the disk), empty when nothing
};

// The message for a file of the archive that could not be written out whole (SK-O1).
// `write_error` is the Win32 error of the write that failed, 0 when every write went through (the
// data was damaged, or of another size than declared): a full disk or quota (ERROR_DISK_FULL,
// ERROR_HANDLE_DISK_FULL, ERROR_DISK_QUOTA_EXCEEDED) says so and does not blame the file; another
// write error is named as one.
ZipError extract_failure_message(unsigned long write_error);

// A regular file of the archive.
struct ZipEntry {
    std::uint32_t index = 0;  // in the archive
    std::string path;         // checked: UTF-8, '/' separated, relative, no '.'/'..' parts
    std::uint64_t size = 0;   // uncompressed, as the archive says
};

class SafeZip {
public:
    SafeZip();
    ~SafeZip();
    SafeZip(const SafeZip&) = delete;
    SafeZip& operator=(const SafeZip&) = delete;

    // Opens the archive and checks ALL entry names and headers (limits.max_entries ...). False
    // with `error` set when any is wrong; nothing is written.
    bool open(const std::wstring& zip_path, const ZipLimits& limits, ZipError* error);

    // The regular files, in archive order. Not listed: directories, and the junk some tools add
    // (__MACOSX/ and "._name" files), counted in junk_entries().
    const std::vector<ZipEntry>& files() const;
    std::size_t junk_entries() const;

    // Writes the file to <destination>\<entry.path without `prefix`> ('/' becomes '\'),
    // creating folders. `prefix` ("" or "folder/") must be the start of entry.path. `destination`
    // is a folder the caller made (a staging folder); an existing target file is an error. The
    // sum of all sizes extracted through this object stays within limits.max_total_bytes.
    bool extract(const ZipEntry& entry, const std::wstring& destination, const std::string& prefix,
                 ZipError* error);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Extracts every file into `destination`, an existing EMPTY folder (the caller's staging
// folder). Junk entries are skipped. On false the folder may hold part of the archive: delete it.
bool extract_zip_safely(const std::wstring& zip_path, const std::wstring& destination,
                        const ZipLimits& limits, ZipError* error);

// Moves a file or folder to the Recycle Bin (IFileOperation with FOF_ALLOWUNDO |
// FOFX_RECYCLEONDELETE, WITHOUT FOF_NOCONFIRMATION: where the shell cannot recycle it asks
// instead of deleting for good). Never deletes permanently by itself. `owner` may be null. COM is
// initialized for the call when the thread has not done it. False when it did not happen.
bool move_to_recycle_bin(HWND owner, const std::wstring& path);

// The same without any window of its own (progress and error dialogs off), for tools and
// tests; `error` (may be null) gets the HRESULT or Win32 code when false.
bool recycle_path(const std::wstring& path, unsigned long* error = nullptr);

}  // namespace cxxime

#endif  // CXXIME_SAFE_ZIP_H_
