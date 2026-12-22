// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/safe_zip.h>

#include <windows.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <cwchar>
#include <set>
#include <utility>

#include <miniz.h>

namespace cxxime {
namespace {

constexpr std::uint32_t kLocalHeaderSignature = 0x04034b50;
constexpr std::size_t kLocalHeaderSize = 30;
constexpr std::size_t kLocalHeaderFlagsOffset = 6;
constexpr std::size_t kLocalHeaderMethodOffset = 8;
constexpr std::size_t kLocalHeaderCrcOffset = 14;
constexpr std::size_t kLocalHeaderCompressedSizeOffset = 18;
constexpr std::size_t kLocalHeaderUncompressedSizeOffset = 22;
constexpr std::size_t kLocalHeaderFilenameSizeOffset = 26;
constexpr std::size_t kLocalHeaderExtraSizeOffset = 28;
constexpr std::uint16_t kDataDescriptorFlag = 1U << 3;
constexpr std::uint64_t kRatioFrom = 1ull << 20;  // smaller entries are not checked for the ratio
constexpr std::size_t kLongPathFrom = 240;        // characters; longer paths get the \\?\ prefix

std::wstring to_wide(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                         nullptr, 0);
    if (size <= 0) return {};
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &result[0], size);
    return result;
}

bool valid_utf8(const std::string& text) {
    // MB_ERR_INVALID_CHARS makes the conversion fail on malformed sequences.
    if (text.empty()) return true;
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                               static_cast<int>(text.size()), nullptr, 0) > 0;
}

// The DOS device names Windows redirects to a device whatever follows: an extension, trailing spaces
// ("NUL .txt") or, for COM and LPT, a superscript digit (U+00B9, U+00B2, U+00B3).
bool device_name(const std::string& component) {
    std::string stem = component.substr(0, component.find('.'));
    while (!stem.empty() && (stem.back() == ' ' || stem.back() == '.')) stem.pop_back();
    for (char& c : stem) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" || stem == "CONIN$" ||
        stem == "CONOUT$") {
        return true;
    }
    if (stem.size() < 4 || (stem.compare(0, 3, "COM") != 0 && stem.compare(0, 3, "LPT") != 0)) return false;
    const std::string digit = stem.substr(3);
    if (digit.size() == 1) return digit[0] >= '0' && digit[0] <= '9';
    return digit == "\xC2\xB9" || digit == "\xC2\xB2" || digit == "\xC2\xB3";
}

void fail(ZipError* error, const std::string& zh, const std::string& en) {
    if (error) {
        error->zh = zh;
        error->en = en;
    }
}

// Checks one entry name and gives it in the form used from here on: '/' separated, relative.
// `directory` is set for names that end in a separator. On false `why_*` say what is wrong.
bool normalize_name(std::string name, const ZipLimits& limits, bool* directory, std::string* out,
                    std::string* why_zh, std::string* why_en) {
    const auto reject = [&](const char* zh, const char* en) {
        *why_zh = zh;
        *why_en = en;
        return false;
    };
    // The name is UTF-8 here (decode_entry_name). Only now '\\' is a separator: 0x5C is also the
    // second byte of some GBK characters, which must not be split before they are decoded.
    if (!valid_utf8(name)) return reject("文件名不是 UTF-8", "a file name is not valid UTF-8");
    for (char& c : name) {
        if (c == '\\') c = '/';
    }
    *directory = !name.empty() && name.back() == '/';
    if (*directory) name.pop_back();
    if (name.empty()) return reject("文件名是空的", "an entry has an empty name");
    if (name.front() == '/') return reject("文件名是绝对路径", "an entry name is an absolute path");
    if (to_wide(name).size() > limits.max_path_chars) {  // UTF-16 units, as Windows counts
        return reject("文件路径太长", "an entry path is too long");
    }
    for (const char c : name) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u < 0x20 || u == 0x7F) return reject("文件名里有控制字符", "an entry name has control characters");
        if (c == ':') return reject("文件名里有冒号（盘符或数据流）", "an entry name has a colon (a drive or a stream)");
        if (c == '<' || c == '>' || c == '"' || c == '|' || c == '?' || c == '*') {
            return reject("文件名里有 Windows 不允许的字符", "an entry name has a character Windows does not allow");
        }
    }
    std::size_t depth = 0, start = 0;
    while (start <= name.size()) {
        std::size_t end = name.find('/', start);
        if (end == std::string::npos) end = name.size();
        const std::string component = name.substr(start, end - start);
        if (component.empty()) return reject("文件名里有空的一级", "an entry name has an empty component");
        if (component == "." || component == "..") {
            return reject("文件名里有 . 或 ..", "an entry name has a . or .. component");
        }
        if (component.back() == '.' || component.back() == ' ') {
            return reject("文件名以点或空格结尾", "an entry name ends with a dot or a space");
        }
        if (device_name(component)) {
            return reject("文件名是 Windows 的设备名", "an entry name is a Windows device name");
        }
        ++depth;
        start = end + 1;
    }
    if (depth > limits.max_depth) return reject("文件夹层次太深", "folders are nested too deeply");
    *out = std::move(name);
    return true;
}

bool ascii_only(const std::string& text) {
    return std::all_of(text.begin(), text.end(),
                       [](char c) { return static_cast<unsigned char>(c) < 0x80; });
}

std::string wide_to_utf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                         nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string result(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &result[0], size,
                        nullptr, nullptr);
    return result;
}

// The Info-ZIP Unicode Path extra field (0x7075) of the entry's central header, which 7-Zip and
// WinRAR write next to a name in the local code page: version 1, the CRC-32 of the stored name,
// then the name in UTF-8. Empty when there is none, or when its CRC is of another name (a tool
// renamed the entry and left the field stale).
std::string unicode_path_field(mz_zip_archive* zip, const mz_zip_archive_file_stat& stat,
                               const std::string& stored) {
    constexpr std::uint32_t kCentralHeaderSignature = 0x02014b50;
    constexpr std::size_t kCentralHeaderSize = 46;
    constexpr std::uint16_t kUnicodePathId = 0x7075;
    const std::uint64_t archive_size = mz_zip_get_archive_size(zip);
    const std::uint64_t at = zip->m_central_directory_file_ofs + stat.m_central_dir_ofs;
    std::array<unsigned char, kCentralHeaderSize> header = {};
    if (at > archive_size || archive_size - at < kCentralHeaderSize ||
        mz_zip_read_archive_data(zip, at, header.data(), header.size()) != header.size() ||
        MZ_READ_LE32(header.data()) != kCentralHeaderSignature) {
        return {};
    }
    const std::uint16_t name_size = MZ_READ_LE16(header.data() + 28);
    const std::uint16_t extra_size = MZ_READ_LE16(header.data() + 30);
    const std::uint64_t extra_at = at + kCentralHeaderSize + name_size;
    if (extra_size == 0 || name_size != stored.size() || extra_at > archive_size ||
        archive_size - extra_at < extra_size) {
        return {};
    }
    std::string extra(extra_size, '\0');
    if (mz_zip_read_archive_data(zip, extra_at, &extra[0], extra.size()) != extra.size()) return {};
    const auto* bytes = reinterpret_cast<const unsigned char*>(extra.data());
    std::size_t pos = 0;
    while (pos + 4 <= extra.size()) {
        const std::uint16_t id = MZ_READ_LE16(bytes + pos);
        const std::uint16_t size = MZ_READ_LE16(bytes + pos + 2);
        if (size > extra.size() - pos - 4) break;
        if (id == kUnicodePathId) {
            if (size < 5 || bytes[pos + 4] != 1) return {};
            const mz_ulong crc = mz_crc32(MZ_CRC32_INIT,
                                          reinterpret_cast<const unsigned char*>(stored.data()),
                                          stored.size());
            if (MZ_READ_LE32(bytes + pos + 5) != static_cast<std::uint32_t>(crc)) return {};
            std::string name(extra, pos + 9, size - 5);
            if (name.empty() || !valid_utf8(name) || std::strlen(name.c_str()) != name.size()) {
                return {};
            }
            return name;
        }
        pos += 4 + static_cast<std::size_t>(size);
    }
    return {};
}

// Names without general purpose bit 11 (issue #55, B1). Windows Explorer ("Send to > Compressed
// folder"), old WinRAR and 2345 好压 store them in the OEM code page (936 on Chinese Windows);
// macOS Archive Utility and Info-ZIP on Linux store UTF-8, also without the bit. Many GBK names are
// valid UTF-8 as well (图片.png is CD BC C6 AC, "ͼƬ.png" as UTF-8), so one name cannot tell, and
// the choice is made once for the whole archive, from the names that need it: bit 11 clear, not
// pure ASCII, no valid Unicode Path field (0x7075). Those names are in the local code page when
//  1. one of them is not valid UTF-8, or the archive has a valid 0x7075 field anywhere (WinRAR
//     and 7-Zip write it next to a name in the local code page; Info-ZIP writes it next to every
//     non-ASCII name, which leaves no name to decide); otherwise, when all of them are UTF-8,
//  2. one of them was made on DOS or Windows (version made by, high byte: 0 FAT, 6 HPFS, 10 and
//     11 NTFS (PKWARE and Info-ZIP number it differently), 14 VFAT; Unix 3 and OS X 19 are not),
//  3. none of them has a UTF-8 character from U+0800 up (a three- or four-byte sequence, as every
//     Chinese, Japanese or Korean character is: real UTF-8 from a Windows tool that does not set
//     the bit; GBK bytes decoded as UTF-8 give two-byte characters such as ͼ or Ƭ), and
//  4. every one of them decodes in the local code page.
// Otherwise they are UTF-8. The local code page is this machine's OEM code page when that is a
// double-byte one (936, 950, 932, 949), else 936; a single-byte one (437, 850, ...) would accept
// any bytes at all, and UTF-8 is not a "local" page. A name that the local code page does not
// decode stays as it is (UTF-8 if valid, else normalize_name refuses it). Whatever is chosen, the
// result is checked by normalize_name like any other name, and the bytes stored in the archive
// stay the reference for the local header check.

// The name decoded from the local code page, in UTF-8; empty when it is not valid there.
std::string from_local_code_page(const std::string& stored) {
    CPINFO oem = {};
    const bool oem_double_byte = GetCPInfo(CP_OEMCP, &oem) && oem.MaxCharSize == 2;
    for (const UINT code_page : {oem_double_byte ? static_cast<UINT>(CP_OEMCP) : 936u, 936u}) {
        const int size = MultiByteToWideChar(code_page, MB_ERR_INVALID_CHARS, stored.data(),
                                             static_cast<int>(stored.size()), nullptr, 0);
        if (size <= 0) continue;
        std::wstring wide(static_cast<std::size_t>(size), L'\0');
        if (MultiByteToWideChar(code_page, MB_ERR_INVALID_CHARS, stored.data(),
                                static_cast<int>(stored.size()), &wide[0], size) != size) {
            continue;
        }
        std::string utf8 = wide_to_utf8(wide);
        if (!utf8.empty()) return utf8;
    }
    return {};
}

bool dos_or_windows_host(unsigned host) {
    return host == 0 || host == 6 || host == 10 || host == 11 || host == 14;
}

// Whether valid UTF-8 `text` has a character from U+0800 up (a lead byte 0xE0 or more).
bool has_three_byte_utf8(const std::string& text) {
    return std::any_of(text.begin(), text.end(),
                       [](char c) { return static_cast<unsigned char>(c) >= 0xE0; });
}

constexpr std::uint16_t kUtf8NameFlag = 1U << 11;

// The stored name of entry `index` in full (the stat copy may be cut); false when unreadable.
bool stored_name(mz_zip_archive* zip, mz_uint index, std::string* out) {
    std::string stored(mz_zip_reader_get_filename(zip, index, nullptr, 0), '\0');
    if (stored.empty() ||
        mz_zip_reader_get_filename(zip, index, &stored[0], static_cast<mz_uint>(stored.size())) !=
            stored.size()) {
        return false;
    }
    stored.pop_back();  // the terminating NUL
    *out = std::move(stored);
    return true;
}

// Rules 1 to 4 above, for the whole archive: true when the names that need a choice are in the
// local code page. An entry that cannot be read is left to the checks of SafeZip::open.
bool names_in_local_code_page(mz_zip_archive* zip, mz_uint count) {
    bool any = false, not_utf8 = false, unicode_field = false, windows = false, three_byte = false;
    bool all_decode = true;
    for (mz_uint index = 0; index < count; ++index) {
        mz_zip_archive_file_stat stat = {};
        if (!mz_zip_reader_file_stat(zip, index, &stat)) continue;
        if ((stat.m_bit_flag & kUtf8NameFlag) != 0) continue;
        std::string stored;
        if (!stored_name(zip, index, &stored)) continue;
        if (!unicode_path_field(zip, stat, stored).empty()) {
            unicode_field = true;
            continue;
        }
        if (ascii_only(stored)) continue;
        any = true;
        if (!valid_utf8(stored)) {
            not_utf8 = true;
        } else if (has_three_byte_utf8(stored)) {
            three_byte = true;
        }
        if (dos_or_windows_host(stat.m_version_made_by >> 8)) windows = true;
        if (all_decode && from_local_code_page(stored).empty()) all_decode = false;
    }
    if (!any) return false;
    if (not_utf8 || unicode_field) return true;  // rule 1
    return windows && !three_byte && all_decode;  // rules 2 to 4
}

// The entry name in UTF-8: as stored with bit 11, from a valid 0x7075 field, as stored when pure
// ASCII, else by the archive's choice (names_in_local_code_page).
std::string decode_entry_name(mz_zip_archive* zip, const mz_zip_archive_file_stat& stat,
                              const std::string& stored, bool local_code_page) {
    if ((stat.m_bit_flag & kUtf8NameFlag) != 0) return stored;
    std::string unicode = unicode_path_field(zip, stat, stored);
    if (!unicode.empty()) return unicode;
    if (ascii_only(stored) || !local_code_page) return stored;
    std::string decoded = from_local_code_page(stored);
    return decoded.empty() ? stored : decoded;  // as stored: UTF-8, or refused by normalize_name
}

std::wstring lower_wide(const std::string& utf8) {
    std::wstring wide = to_wide(utf8);
    if (!wide.empty()) CharLowerBuffW(&wide[0], static_cast<DWORD>(wide.size()));
    return wide;
}

bool junk_name(const std::string& path) {
    if (path.compare(0, 9, "__MACOSX/") == 0 || path == "__MACOSX") return true;
    const std::size_t slash = path.rfind('/');
    const std::size_t base = slash == std::string::npos ? 0 : slash + 1;
    return path.compare(base, 2, "._") == 0;
}

std::wstring long_path(const std::wstring& path) {
    if (path.size() < kLongPathFrom || path.compare(0, 4, L"\\\\?\\") == 0 || path.size() < 3 ||
        path[1] != L':') {
        return path;
    }
    return L"\\\\?\\" + path;
}

// Whether the folder exists and nothing is in it.
bool empty_folder(const std::wstring& folder) {
    const DWORD attributes = GetFileAttributesW(long_path(folder).c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        return false;
    }
    WIN32_FIND_DATAW found = {};
    HANDLE search = FindFirstFileW(long_path(folder + L"\\*").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) return false;
    bool empty = true;
    do {
        empty = std::wcscmp(found.cFileName, L".") == 0 || std::wcscmp(found.cFileName, L"..") == 0;
    } while (empty && FindNextFileW(search, &found));
    FindClose(search);
    return empty;
}

// The central directory says what the entry is; the local header must say the same, or the
// archive is lying about one of them (copied from user_backup.cc).
bool valid_local_entry(mz_zip_archive* zip, const mz_zip_archive_file_stat& stat,
                       const std::string& name_in_archive) {
    std::array<unsigned char, kLocalHeaderSize> header = {};
    const std::uint64_t archive_size = mz_zip_get_archive_size(zip);
    if (archive_size < kLocalHeaderSize ||
        stat.m_local_header_ofs > archive_size - kLocalHeaderSize ||
        mz_zip_read_archive_data(zip, stat.m_local_header_ofs, header.data(), header.size()) !=
            header.size() ||
        MZ_READ_LE32(header.data()) != kLocalHeaderSignature ||
        MZ_READ_LE16(header.data() + kLocalHeaderMethodOffset) != stat.m_method) {
        return false;
    }
    const std::uint16_t flags = MZ_READ_LE16(header.data() + kLocalHeaderFlagsOffset);
    const std::uint16_t filename_size =
        MZ_READ_LE16(header.data() + kLocalHeaderFilenameSizeOffset);
    const std::uint16_t extra_size = MZ_READ_LE16(header.data() + kLocalHeaderExtraSizeOffset);
    const std::uint64_t data_offset =
        stat.m_local_header_ofs + kLocalHeaderSize + filename_size + extra_size;
    if (filename_size != name_in_archive.size() || data_offset > archive_size ||
        stat.m_comp_size > archive_size - data_offset) {
        return false;
    }
    std::string local_name(filename_size, '\0');
    if (mz_zip_read_archive_data(zip, stat.m_local_header_ofs + kLocalHeaderSize, &local_name[0],
                                 local_name.size()) != local_name.size() ||
        local_name != name_in_archive) {
        return false;
    }
    if ((flags & kDataDescriptorFlag) == 0 &&
        (MZ_READ_LE32(header.data() + kLocalHeaderCrcOffset) != stat.m_crc32 ||
         MZ_READ_LE32(header.data() + kLocalHeaderCompressedSizeOffset) != stat.m_comp_size ||
         MZ_READ_LE32(header.data() + kLocalHeaderUncompressedSizeOffset) != stat.m_uncomp_size)) {
        // 32-bit fields hold 0xFFFFFFFF in a zip64 entry: those compare the real sizes elsewhere.
        const bool zip64 = MZ_READ_LE32(header.data() + kLocalHeaderCompressedSizeOffset) == 0xFFFFFFFFu ||
                           MZ_READ_LE32(header.data() + kLocalHeaderUncompressedSizeOffset) == 0xFFFFFFFFu;
        if (!zip64 || MZ_READ_LE32(header.data() + kLocalHeaderCrcOffset) != stat.m_crc32) {
            return false;
        }
    }
    return true;
}

// The zip read through a Win32 handle (wide paths, more than 4 GB).
struct Reader {
    HANDLE file = INVALID_HANDLE_VALUE;

    static size_t read(void* opaque, mz_uint64 offset, void* buffer, size_t n) {
        auto* self = static_cast<Reader*>(opaque);
        OVERLAPPED at = {};
        at.Offset = static_cast<DWORD>(offset);
        at.OffsetHigh = static_cast<DWORD>(offset >> 32);
        size_t done = 0;
        while (done < n) {
            DWORD got = 0;
            const DWORD want =
                static_cast<DWORD>((std::min)(n - done, static_cast<size_t>(1) << 30));
            if (!ReadFile(self->file, static_cast<char*>(buffer) + done, want, &got, &at) ||
                got == 0) {
                break;
            }
            done += got;
            const mz_uint64 next = offset + done;
            at.Offset = static_cast<DWORD>(next);
            at.OffsetHigh = static_cast<DWORD>(next >> 32);
        }
        return done;
    }
};

struct WriteContext {
    HANDLE file = INVALID_HANDLE_VALUE;
    std::uint64_t written = 0;
    std::uint64_t allowed = 0;  // the declared size: more is a lie
    bool failed = false;
    DWORD write_error = 0;  // the Win32 error of a failed write (0: the data was wrong)
};

size_t write_chunk(void* opaque, mz_uint64, const void* data, size_t n) {
    auto* context = static_cast<WriteContext*>(opaque);
    if (context->failed || n > context->allowed - (std::min)(context->allowed, context->written)) {
        context->failed = true;
        return 0;
    }
    size_t done = 0;
    while (done < n) {
        DWORD wrote = 0;
        const DWORD want = static_cast<DWORD>((std::min)(n - done, static_cast<size_t>(1) << 30));
        if (!WriteFile(context->file, static_cast<const char*>(data) + done, want, &wrote,
                       nullptr) ||
            wrote == 0) {
            context->write_error = GetLastError();
            if (context->write_error == ERROR_SUCCESS) context->write_error = ERROR_WRITE_FAULT;
            context->failed = true;
            return 0;
        }
        done += wrote;
    }
    context->written += n;
    return n;
}

}  // namespace

struct SafeZip::Impl {
    ~Impl() { close(); }
    void close() {
        if (open) mz_zip_reader_end(&zip);
        open = false;
        if (reader.file != INVALID_HANDLE_VALUE) CloseHandle(reader.file);
        reader.file = INVALID_HANDLE_VALUE;
    }

    Reader reader;
    mz_zip_archive zip = {};
    bool open = false;
    ZipLimits limits;
    std::vector<ZipEntry> files;
    std::size_t junk = 0;
    std::uint64_t extracted = 0;
};

SafeZip::SafeZip() : impl_(new Impl) {}
SafeZip::~SafeZip() = default;

const std::vector<ZipEntry>& SafeZip::files() const { return impl_->files; }
std::size_t SafeZip::junk_entries() const { return impl_->junk; }

bool SafeZip::open(const std::wstring& zip_path, const ZipLimits& limits, ZipError* error) {
    Impl& s = *impl_;
    s.close();
    s.files.clear();
    s.junk = 0;
    s.extracted = 0;
    s.limits = limits;
    s.zip = {};

    s.reader.file = CreateFileW(long_path(zip_path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    LARGE_INTEGER size = {};
    if (s.reader.file == INVALID_HANDLE_VALUE || !GetFileSizeEx(s.reader.file, &size)) {
        s.close();
        fail(error, "无法打开 zip 文件", "the zip file cannot be opened");
        return false;
    }
    if (limits.max_archive_bytes && static_cast<std::uint64_t>(size.QuadPart) > limits.max_archive_bytes) {
        s.close();
        fail(error, "zip 文件太大", "the zip file is too large");
        return false;
    }
    s.zip.m_pRead = &Reader::read;
    s.zip.m_pIO_opaque = &s.reader;
    s.open = mz_zip_reader_init(&s.zip, static_cast<mz_uint64>(size.QuadPart), 0) != 0;
    if (!s.open) {
        s.close();
        fail(error, "这不是有效的 zip 文件", "this is not a valid zip file");
        return false;
    }
    const mz_uint count = mz_zip_reader_get_num_files(&s.zip);
    if (count > limits.max_entries) {
        s.close();
        fail(error, "zip 里的文件太多", "the zip has too many entries");
        return false;
    }

    const bool local_code_page_names = names_in_local_code_page(&s.zip, count);
    std::set<std::wstring> seen;
    for (mz_uint index = 0; index < count; ++index) {
        mz_zip_archive_file_stat stat = {};
        if (!mz_zip_reader_file_stat(&s.zip, index, &stat)) {
            s.close();
            fail(error, "zip 文件损坏", "the zip file is damaged");
            return false;
        }
        // The stored name in full (the stat copy may be cut) and without a NUL inside.
        std::string stored;
        if (!stored_name(&s.zip, index, &stored)) {
            s.close();
            fail(error, "zip 文件损坏", "the zip file is damaged");
            return false;
        }
        if (std::strlen(stored.c_str()) != stored.size()) {
            s.close();
            fail(error, "文件名里有空字符", "an entry name has a NUL character");
            return false;
        }
        if (stat.m_is_encrypted || !stat.m_is_supported) {
            s.close();
            fail(error, "zip 里有加密或不支持的压缩方式", "the zip has an encrypted entry or an unsupported compression method");
            return false;
        }
        // A link, or something that is neither a file nor a folder, by the attributes of the
        // system that made the entry (3 = Unix: the mode is in the high 16 bits).
        const unsigned host = stat.m_version_made_by >> 8;
        if (host == 3) {
            const unsigned type = (stat.m_external_attr >> 16) & 0170000;
            if (type != 0 && type != 0100000 && type != 040000) {
                s.close();
                fail(error, "zip 里有链接或特殊文件", "the zip has a link or a special file");
                return false;
            }
        } else if (host == 0 && (stat.m_external_attr & FILE_ATTRIBUTE_REPARSE_POINT)) {
            s.close();
            fail(error, "zip 里有链接", "the zip has a link");
            return false;
        }

        bool directory = false;
        std::string path, why_zh, why_en;
        if (!normalize_name(decode_entry_name(&s.zip, stat, stored, local_code_page_names), limits,
                            &directory, &path, &why_zh, &why_en)) {
            s.close();
            fail(error, "zip 里的路径不安全：" + why_zh, "an unsafe path in the zip: " + why_en);
            return false;
        }
        // Windows PowerShell 5.1 writes an empty folder as "name\\", which miniz takes for a file.
        const bool empty_folder = directory && stat.m_uncomp_size == 0;
        if (directory != (stat.m_is_directory != 0) && !empty_folder) {
            s.close();
            fail(error, "zip 文件损坏", "the zip file is damaged");
            return false;
        }
        if (!seen.insert(lower_wide(path)).second) {
            s.close();
            fail(error, "zip 里有只差大小写的重名文件", "the zip has names that differ only by case");
            return false;
        }
        if (directory) continue;
        if (!valid_local_entry(&s.zip, stat, stored)) {
            s.close();
            fail(error, "zip 文件损坏（文件头对不上）", "the zip file is damaged (headers do not match)");
            return false;
        }
        if (junk_name(path)) {
            ++s.junk;
            continue;
        }
        s.files.push_back({static_cast<std::uint32_t>(index), std::move(path), stat.m_uncomp_size});
    }
    return true;
}

bool SafeZip::extract(const ZipEntry& entry, const std::wstring& destination,
                      const std::string& prefix, ZipError* error) {
    Impl& s = *impl_;
    if (!s.open) {
        fail(error, "zip 没有打开", "the zip is not open");
        return false;
    }
    if (entry.path.compare(0, prefix.size(), prefix) != 0 || entry.path.size() == prefix.size()) {
        fail(error, "内部错误：路径前缀不对", "internal error: wrong path prefix");
        return false;
    }
    mz_zip_archive_file_stat stat = {};
    if (!mz_zip_reader_file_stat(&s.zip, entry.index, &stat) || stat.m_is_directory ||
        stat.m_uncomp_size != entry.size) {
        fail(error, "zip 文件损坏", "the zip file is damaged");
        return false;
    }
    if (entry.size >= kRatioFrom &&
        (stat.m_comp_size == 0 || entry.size / stat.m_comp_size > s.limits.max_ratio)) {
        fail(error, "zip 里的文件压缩比异常", "an entry of the zip has an unusual compression ratio");
        return false;
    }
    if (entry.size > s.limits.max_total_bytes ||
        s.extracted > s.limits.max_total_bytes - entry.size) {
        fail(error, "zip 解压后太大", "the zip is too large when extracted");
        return false;
    }

    // Folders first, one level at a time (the names were checked: no '..', no ':').
    std::wstring target = destination;
    while (!target.empty() && (target.back() == L'\\' || target.back() == L'/')) target.pop_back();
    const std::wstring relative = to_wide(entry.path.substr(prefix.size()));
    std::size_t start = 0;
    while (start < relative.size()) {
        std::size_t end = relative.find(L'/', start);
        const bool last = end == std::wstring::npos;
        if (last) end = relative.size();
        target += L'\\';
        target.append(relative, start, end - start);
        if (!last) {
            if (!CreateDirectoryW(long_path(target).c_str(), nullptr) &&
                GetLastError() != ERROR_ALREADY_EXISTS) {
                fail(error, "无法创建文件夹", "cannot create a folder");
                return false;
            }
            const DWORD attributes = GetFileAttributesW(long_path(target).c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
                (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                fail(error, "zip 里的路径和文件夹冲突", "a path of the zip clashes with a folder");
                return false;
            }
        }
        start = end + 1;
    }

    const std::wstring final_path = long_path(target);
    WriteContext context;
    context.file = CreateFileW(final_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
    if (context.file == INVALID_HANDLE_VALUE) {
        fail(error, "无法写入文件（可能重名）", "cannot write a file (a name used twice?)");
        return false;
    }
    context.allowed = entry.size;
    const bool extracted =
        mz_zip_reader_extract_to_callback(&s.zip, entry.index, &write_chunk, &context, 0) != 0;
    const bool complete = extracted && !context.failed && context.written == entry.size;
    CloseHandle(context.file);
    if (!complete) {
        DeleteFileW(final_path.c_str());
        const ZipError why = extract_failure_message(context.write_error);
        fail(error, why.zh, why.en);
        return false;
    }
    s.extracted += entry.size;
    return true;
}

ZipError extract_failure_message(unsigned long write_error) {
    if (write_error == ERROR_DISK_FULL || write_error == ERROR_HANDLE_DISK_FULL ||
        write_error == ERROR_DISK_QUOTA_EXCEEDED) {
        return {"磁盘空间不足，解压没有完成；腾出空间后再试",
                "not enough disk space to extract the files; free some space and try again"};
    }
    if (write_error != 0) {
        return {"写入文件失败（" + std::to_string(write_error) + "），解压没有完成",
                "writing a file failed (error " + std::to_string(write_error) + "), extraction stopped"};
    }
    return {"解压失败（文件损坏或大小不符）", "extraction failed (a damaged file or a wrong size)"};
}

bool extract_zip_safely(const std::wstring& zip_path, const std::wstring& destination,
                        const ZipLimits& limits, ZipError* error) {
    if (!empty_folder(destination)) {
        fail(error, "目标文件夹必须是已存在的空文件夹", "the destination must be an existing empty folder");
        return false;
    }
    SafeZip zip;
    if (!zip.open(zip_path, limits, error)) return false;
    std::uint64_t total = 0;
    for (const ZipEntry& entry : zip.files()) {
        total += entry.size;
        if (total > limits.max_total_bytes) {
            fail(error, "zip 解压后太大", "the zip is too large when extracted");
            return false;
        }
    }
    for (const ZipEntry& entry : zip.files()) {
        if (!zip.extract(entry, destination, "", error)) return false;
    }
    return true;
}

}  // namespace cxxime
