// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/user_backup.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

#include <windows.h>
#include <bcrypt.h>

#include <json.hpp>
#include <miniz.h>

#include <cxxime/version.h>

namespace cxxime {
namespace {

constexpr char kManifestPath[] = "manifest.json";
// The manifest lists every entry (about 200 bytes each).
constexpr std::uint64_t kMaxManifestSize = 32ULL * 1024ULL * 1024ULL;
constexpr char kFilesPrefix[] = "files/";
constexpr std::size_t kMaxFilePathSize = 1024;
constexpr std::size_t kMaxFilePathParts = 16;
constexpr std::size_t kMaxManifestTextFieldSize = 128;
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

struct KnownBackupPath {
    const char* path;
    UserBackupComponent component;
    // In backups of older versions only: accepted and left out of what is read.
    bool retired = false;
    // Added after the first backups: a backup of its component without it is still complete.
    bool optional = false;
};

constexpr KnownBackupPath kKnownPaths[] = {
    {"config/settings.json", UserBackupComponent::kSettings},
    {"config/device.json", UserBackupComponent::kDeviceSettings},
    // Chinese/English and punctuation, the Profile page's counts, the record of AI changes and the
    // notes of 记忆 (since 1.9.3): each left out when there is none.
    {"state/input_state.json", UserBackupComponent::kSettings, false, true},
    {"state/profile_stats.json", UserBackupComponent::kSettings, false, true},
    {"state/ai_changes.json", UserBackupComponent::kSettings, false, true},
    {"state/notes.json", UserBackupComponent::kSettings, false, true},
    // The voice sample (since 1.9.5; versions before refuse a backup that has it).
    {"state/own-voice-sample.wav", UserBackupComponent::kSettings, false, true},
    {"lexicon/user_pinyin.tsv", UserBackupComponent::kUserLexicon},
    {"lexicon/user_wubi.tsv", UserBackupComponent::kUserLexicon},
    {"ranking/candidate_order_pinyin.tsv", UserBackupComponent::kCandidateOrder},
    {"ranking/candidate_order_wubi.tsv", UserBackupComponent::kCandidateOrder},
    {"learning/learning_pinyin.tsv", UserBackupComponent::kLearning},
    {"learning/learning_wubi.tsv", UserBackupComponent::kLearning},
    // Sentences learned before 1.4.0, now part of learning_pinyin.tsv; not carried over.
    {"learning/learning_composition.tsv", UserBackupComponent::kLearning, true},
    {"learning/learning_english.json", UserBackupComponent::kLearning},
    // Fuzzy pinyin picks per group: newer than the other learning files, older backups lack it.
    {"learning/learning_fuzzy.txt", UserBackupComponent::kLearning, false, true},
    // Issue #64's inputs not to correct again: newer still.
    {"learning/learning_typo.txt", UserBackupComponent::kLearning, false, true},
    {"disabled/disabled_pinyin.tsv", UserBackupComponent::kDisabledSystemLexicon},
    {"disabled/disabled_wubi.tsv", UserBackupComponent::kDisabledSystemLexicon},
    {"wordlists/wordlists.json", UserBackupComponent::kWordLists},
    {"phrases/phrases.ini", UserBackupComponent::kPhrases},
    // Traditional Chinese's own user data (#62, kept apart from Simplified's): left out when empty.
    {"lexicon/user_pinyin_hant.tsv", UserBackupComponent::kUserLexicon, false, true},
    {"lexicon/user_wubi_hant.tsv", UserBackupComponent::kUserLexicon, false, true},
    {"ranking/candidate_order_pinyin_hant.tsv", UserBackupComponent::kCandidateOrder, false, true},
    {"ranking/candidate_order_wubi_hant.tsv", UserBackupComponent::kCandidateOrder, false, true},
    {"learning/learning_pinyin_hant.tsv", UserBackupComponent::kLearning, false, true},
    {"learning/learning_wubi_hant.tsv", UserBackupComponent::kLearning, false, true},
    {"disabled/disabled_pinyin_hant.tsv", UserBackupComponent::kDisabledSystemLexicon, false, true},
    {"disabled/disabled_wubi_hant.tsv", UserBackupComponent::kDisabledSystemLexicon, false, true},
    // 粵拼's own (#62 J4; zhuyin's are Traditional pinyin's above): left out when empty.
    {"lexicon/user_jyutping.tsv", UserBackupComponent::kUserLexicon, false, true},
    {"ranking/candidate_order_jyutping.tsv", UserBackupComponent::kCandidateOrder, false, true},
    {"learning/learning_jyutping.tsv", UserBackupComponent::kLearning, false, true},
    {"disabled/disabled_jyutping.tsv", UserBackupComponent::kDisabledSystemLexicon, false, true},
    // Wubi 86's words (造词, #76; an imported table's are under files/tables/): left out when empty.
    {"lexicon/words_wubi.tsv", UserBackupComponent::kUserLexicon, false, true},
    {"lexicon/words_wubi_hant.tsv", UserBackupComponent::kUserLexicon, false, true},
};

// The folders whose files are "files/" entries, as many as there are.
struct BackupFolder {
    const char* prefix;
    UserBackupComponent component;
    // Only the user's aux-code tables, aux_user*.tsv, straight in the folder (not the data an
    // older version downloaded there).
    bool aux_user_files_only = false;
};

constexpr BackupFolder kBackupFolders[] = {
    {"files/tables/", UserBackupComponent::kTables},
    {"files/schemes/shuangpin/", UserBackupComponent::kSchemes},
    {"files/schemes/aux_code/", UserBackupComponent::kSchemes},
    {"files/auxcode/", UserBackupComponent::kSchemes, true},
    {"files/skins/", UserBackupComponent::kSkins},
    {"files/plugins/", UserBackupComponent::kPlugins},
};

void set_error(unsigned long* error_code, unsigned long value) {
    if (error_code) {
        *error_code = value;
    }
}

std::string utc_timestamp() {
    SYSTEMTIME time = {};
    GetSystemTime(&time);
    char text[32] = {};
    snprintf(text, sizeof(text), "%04u-%02u-%02uT%02u:%02u:%02uZ", time.wYear, time.wMonth,
             time.wDay, time.wHour, time.wMinute, time.wSecond);
    return text;
}

class Sha256 {
public:
    Sha256() {
        ok_ = BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
              BCryptCreateHash(algorithm_, &hash_, nullptr, 0, nullptr, 0, 0) >= 0;
    }
    ~Sha256() {
        if (hash_) {
            BCryptDestroyHash(hash_);
        }
        if (algorithm_) {
            BCryptCloseAlgorithmProvider(algorithm_, 0);
        }
    }
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;

    void add(const void* data, std::size_t size) {
        const auto* bytes = static_cast<const unsigned char*>(data);
        while (ok_ && size > 0) {
            const ULONG part = static_cast<ULONG>((std::min)(size, std::size_t{1} << 30));
            ok_ = BCryptHashData(hash_, const_cast<PUCHAR>(bytes), part, 0) >= 0;
            bytes += part;
            size -= part;
        }
    }

    // Lowercase hex; false when hashing failed.
    bool finish(std::string* output) {
        unsigned char digest[32] = {};
        ok_ = ok_ && BCryptFinishHash(hash_, digest, sizeof(digest), 0) >= 0;
        if (!ok_) {
            return false;
        }
        static constexpr char kHex[] = "0123456789abcdef";
        output->resize(sizeof(digest) * 2);
        for (std::size_t index = 0; index < sizeof(digest); ++index) {
            (*output)[index * 2] = kHex[digest[index] >> 4];
            (*output)[index * 2 + 1] = kHex[digest[index] & 0x0f];
        }
        return true;
    }

private:
    BCRYPT_ALG_HANDLE algorithm_ = nullptr;
    BCRYPT_HASH_HANDLE hash_ = nullptr;
    bool ok_ = false;
};

bool sha256(const std::string& contents, std::string* output) {
    Sha256 hash;
    hash.add(contents.data(), contents.size());
    return hash.finish(output);
}

std::wstring utf8_to_wide(const std::string& text) {
    if (text.empty()) {
        return {};
    }
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                          static_cast<int>(text.size()), nullptr, 0);
    std::wstring result(static_cast<std::size_t>((std::max)(count, 0)), L'\0');
    if (count <= 0 || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                          static_cast<int>(text.size()), &result[0],
                                          count) != count) {
        return {};
    }
    return result;
}

bool starts_with(const std::string& text, const char* prefix) {
    return text.compare(0, std::strlen(prefix), prefix) == 0;
}

bool ends_with(const std::string& text, const char* suffix) {
    const std::size_t size = std::strlen(suffix);
    return text.size() >= size && text.compare(text.size() - size, size, suffix) == 0;
}

// CON, PRN, AUX, NUL, COM1-9, LPT1-9, also with an extension ("nul.txt").
bool windows_device_name(const std::string& part) {
    std::string stem = part.substr(0, part.find('.'));
    while (!stem.empty() && stem.back() == ' ') {
        stem.pop_back();
    }
    for (char& c : stem) {
        c = static_cast<char>(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c);
    }
    if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL") {
        return true;
    }
    return stem.size() == 4 && (starts_with(stem, "COM") || starts_with(stem, "LPT")) &&
           stem[3] >= '1' && stem[3] <= '9';
}

// A file or folder name Windows takes as it is.
bool valid_path_part(const std::string& part) {
    if (part.empty() || part == "." || part == ".." || part.back() == ' ' || part.back() == '.' ||
        windows_device_name(part)) {
        return false;
    }
    return std::none_of(part.begin(), part.end(), [](char c) {
        const auto byte = static_cast<unsigned char>(c);
        return byte < 0x20 || byte == 0x7f || std::strchr("\\:*?\"<>|", byte) != nullptr;
    });
}

const BackupFolder* find_backup_folder(const std::string& path) {
    const auto found = std::find_if(std::begin(kBackupFolders), std::end(kBackupFolders),
                                    [&](const BackupFolder& folder) {
                                        return starts_with(path, folder.prefix);
                                    });
    return found == std::end(kBackupFolders) ? nullptr : &*found;
}

// A "files/" path that is allowed (user_backup.h), and its folder.
const BackupFolder* valid_file_path(const std::string& path) {
    const BackupFolder* folder = find_backup_folder(path);
    if (!folder || path.size() > kMaxFilePathSize || utf8_to_wide(path).empty()) {
        return nullptr;
    }
    const std::string relative = path.substr(std::strlen(folder->prefix));
    std::size_t parts = 0;
    std::size_t begin = 0;
    while (true) {
        const std::size_t end = relative.find('/', begin);
        const std::string part = relative.substr(begin, end == std::string::npos ? end : end - begin);
        if (!valid_path_part(part) || ++parts > kMaxFilePathParts) {
            return nullptr;
        }
        if (end == std::string::npos) {
            break;
        }
        begin = end + 1;
    }
    if (folder->aux_user_files_only &&
        (parts != 1 || !starts_with(relative, "aux_user") || !ends_with(relative, ".tsv"))) {
        return nullptr;
    }
    return folder;
}

const KnownBackupPath* find_known_path(const std::string& path) {
    const auto found = std::find_if(std::begin(kKnownPaths), std::end(kKnownPaths),
                                    [&](const KnownBackupPath& item) { return path == item.path; });
    return found == std::end(kKnownPaths) ? nullptr : &*found;
}

bool components_are_complete(const std::set<std::string>& paths, std::uint32_t components) {
    return std::all_of(std::begin(kKnownPaths), std::end(kKnownPaths),
                       [&](const KnownBackupPath& item) {
                           return item.retired || item.optional ||
                                  (components & user_backup_component_flag(item.component)) == 0 ||
                                  paths.find(item.path) != paths.end();
                       });
}

// The size of the file on disk; false when it cannot be opened or is too large.
bool file_size_of(const std::wstring& path, std::uint64_t* size) {
    WIN32_FILE_ATTRIBUTE_DATA data = {};
    if (path.empty() || !GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) ||
        (data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
        return false;
    }
    *size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    return *size <= kMaxUserBackupFileSize;
}

// Checks the entries; *sizes are their sizes (the "files/" ones' on disk).
bool valid_entries(const std::vector<UserBackupEntry>& entries, std::vector<std::uint64_t>* sizes,
                   std::uint32_t* components) {
    std::set<std::string> paths;
    std::uint64_t memory_size = 0;
    std::uint64_t files_size = 0;
    *components = 0;
    if (entries.empty() || entries.size() > kMaxUserBackupEntryCount) {
        return false;
    }
    for (const UserBackupEntry& entry : entries) {
        UserBackupComponent expected;
        if (!user_backup_component_for_path(entry.path, &expected) || expected != entry.component ||
            !paths.insert(entry.path).second) {
            return false;
        }
        std::uint64_t size = entry.contents.size();
        if (user_backup_is_file_path(entry.path)) {
            if (!entry.contents.empty() || !file_size_of(entry.file, &size) ||
                files_size > kMaxUserBackupFilesSize - size) {
                return false;
            }
            files_size += size;
        } else {
            if (find_known_path(entry.path)->retired || size > kMaxUserBackupEntrySize ||
                memory_size > kMaxUserBackupArchiveSize - size) {
                return false;
            }
            memory_size += size;
        }
        sizes->push_back(size);
        *components |= user_backup_component_flag(entry.component);
    }
    return (*components & ~kAllUserBackupComponents) == 0 &&
           components_are_complete(paths, *components);
}

// The manifest; `digests` are the entries' SHA-256.
std::string make_manifest(const std::vector<UserBackupEntry>& entries,
                          const std::vector<std::uint64_t>& sizes,
                          const std::vector<std::string>& digests,
                          const UserBackupSummary& summary) {
    nlohmann::json manifest = {
        {"format", "zhiyi-user-backup"},     {"format_version", summary.format_version},
        {"app_version", summary.app_version}, {"created_at_utc", summary.created_at_utc},
        {"components", summary.components},   {"files", nlohmann::json::array()},
    };
    for (std::size_t index = 0; index < entries.size(); ++index) {
        const UserBackupEntry& entry = entries[index];
        nlohmann::json listed = {
            {"path", entry.path},
            {"component", user_backup_component_name(entry.component)},
            {"size", sizes[index]},
            {"sha256", digests[index]},
        };
        if (!entry.note.empty()) {
            listed["note"] = entry.note;
        }
        manifest["files"].push_back(std::move(listed));
    }
    return manifest.dump(2) + "\n";
}

bool valid_local_entry(mz_zip_archive* zip, const mz_zip_archive_file_stat& stat,
                       const std::string& path) {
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
    if (filename_size != path.size() || data_offset > archive_size ||
        stat.m_comp_size > archive_size - data_offset) {
        return false;
    }
    std::string local_path(filename_size, '\0');
    if (mz_zip_read_archive_data(zip, stat.m_local_header_ofs + kLocalHeaderSize, &local_path[0],
                                 local_path.size()) != local_path.size() ||
        local_path != path) {
        return false;
    }
    if ((flags & kDataDescriptorFlag) == 0 &&
        (MZ_READ_LE32(header.data() + kLocalHeaderCrcOffset) != stat.m_crc32 ||
         MZ_READ_LE32(header.data() + kLocalHeaderCompressedSizeOffset) != stat.m_comp_size ||
         MZ_READ_LE32(header.data() + kLocalHeaderUncompressedSizeOffset) != stat.m_uncomp_size)) {
        return false;
    }
    return true;
}

// A "files/" entry being written: the file on disk, hashed as miniz copies it (in order).
struct FileSource {
    HANDLE handle = INVALID_HANDLE_VALUE;
    std::uint64_t size = 0;  // when it was opened: what is added to it later is not taken
    std::uint64_t read = 0;
    bool failed = false;
    Sha256 hash;
};

size_t read_file_source(void* opaque, mz_uint64 offset, void* buffer, size_t size) {
    auto* source = static_cast<FileSource*>(opaque);
    const auto wanted = static_cast<DWORD>((std::min)(
        {static_cast<std::uint64_t>(size), source->size - source->read, std::uint64_t{1} << 30}));
    DWORD read = 0;
    if (offset != source->read ||
        (wanted != 0 && !ReadFile(source->handle, buffer, wanted, &read, nullptr))) {
        source->failed = true;
        return 0;
    }
    source->hash.add(buffer, read);
    source->read += read;
    return read;
}

// Copies the file into the archive; *size and *digest are of the bytes copied. Shared for writing:
// another program may have it open.
bool add_file_entry(mz_zip_archive* zip, const UserBackupEntry& entry, std::uint64_t* size,
                    std::string* digest) {
    FileSource source;
    source.handle = CreateFileW(entry.file.c_str(), GENERIC_READ,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (source.handle == INVALID_HANDLE_VALUE) {
        return false;
    }
    LARGE_INTEGER opened = {};
    bool succeeded = GetFileSizeEx(source.handle, &opened) &&
                     static_cast<std::uint64_t>(opened.QuadPart) <= kMaxUserBackupFileSize;
    source.size = static_cast<std::uint64_t>(opened.QuadPart);
    succeeded = succeeded &&
                mz_zip_writer_add_read_buf_callback(
                    zip, entry.path.c_str(), read_file_source, &source, source.size, nullptr,
                    nullptr, 0, MZ_NO_COMPRESSION, nullptr, 0, nullptr, 0) != 0 &&
                !source.failed;
    CloseHandle(source.handle);
    *size = source.read;
    return succeeded && source.hash.finish(digest);
}

// A "files/" entry being read: hashed, and written to `handle` when there is one.
struct FileSink {
    HANDLE handle = INVALID_HANDLE_VALUE;
    std::uint64_t written = 0;
    Sha256 hash;
};

size_t write_file_sink(void* opaque, mz_uint64 offset, const void* buffer, size_t size) {
    auto* sink = static_cast<FileSink*>(opaque);
    DWORD written = 0;
    if (offset != sink->written || size > MAXDWORD ||
        (sink->handle != INVALID_HANDLE_VALUE &&
         (!WriteFile(sink->handle, buffer, static_cast<DWORD>(size), &written, nullptr) ||
          written != size))) {
        return 0;
    }
    sink->hash.add(buffer, size);
    sink->written += size;
    return size;
}

// Makes the folders of `path` (a file under `root`, which exists).
bool create_parent_folders(const std::wstring& root, const std::wstring& path) {
    for (std::size_t at = path.find(L'\\', root.size() + 1); at != std::wstring::npos;
         at = path.find(L'\\', at + 1)) {
        const std::wstring folder = path.substr(0, at);
        if (!CreateDirectoryW(folder.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
            return false;
        }
    }
    return true;
}

// Streams entry `index` through its CRC and SHA-256 check, into a new file under `folder` when
// one is given; *file is that file.
bool extract_file_entry(mz_zip_archive* zip, mz_uint index, const mz_zip_archive_file_stat& stat,
                        const std::string& path, const std::wstring& folder, std::wstring* file,
                        std::string* digest) {
    FileSink sink;
    if (!folder.empty()) {
        *file = folder + L"\\" + user_backup_file_relative_path(path);
        if (!create_parent_folders(folder, *file)) {
            return false;
        }
        // CREATE_NEW: two entries that are one file to Windows ("A.txt", "a.txt") fail.
        sink.handle = CreateFileW(file->c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        if (sink.handle == INVALID_HANDLE_VALUE) {
            return false;
        }
    }
    bool succeeded = mz_zip_reader_extract_to_callback(zip, index, write_file_sink, &sink, 0) != 0 &&
                     sink.written == stat.m_uncomp_size;
    if (sink.handle != INVALID_HANDLE_VALUE) {
        CloseHandle(sink.handle);
    }
    return succeeded && sink.hash.finish(digest);
}

// The archive, read and written by miniz at offsets through a handle (miniz's own *_cfile
// functions take narrow file names; issue #55).
struct ArchiveFile {
    HANDLE handle = INVALID_HANDLE_VALUE;

    static size_t read(void* opaque, mz_uint64 offset, void* buffer, size_t size) {
        return transfer(opaque, offset, buffer, size, false);
    }
    static size_t write(void* opaque, mz_uint64 offset, const void* buffer, size_t size) {
        return transfer(opaque, offset, const_cast<void*>(buffer), size, true);
    }

private:
    static size_t transfer(void* opaque, mz_uint64 offset, void* buffer, size_t size, bool write) {
        const HANDLE handle = static_cast<ArchiveFile*>(opaque)->handle;
        size_t done = 0;
        while (done < size) {
            OVERLAPPED at = {};
            at.Offset = static_cast<DWORD>(offset + done);
            at.OffsetHigh = static_cast<DWORD>((offset + done) >> 32);
            const auto part = static_cast<DWORD>((std::min)(size - done, std::size_t{1} << 30));
            char* bytes = static_cast<char*>(buffer) + done;
            DWORD moved = 0;
            if (!(write ? WriteFile(handle, bytes, part, &moved, &at)
                        : ReadFile(handle, bytes, part, &moved, &at)) ||
                moved == 0) {
                break;
            }
            done += moved;
        }
        return done;
    }
};

} // namespace

const char* user_backup_component_name(UserBackupComponent component) {
    switch (component) {
    case UserBackupComponent::kSettings:
        return "settings";
    case UserBackupComponent::kUserLexicon:
        return "user_lexicon";
    case UserBackupComponent::kCandidateOrder:
        return "candidate_order";
    case UserBackupComponent::kLearning:
        return "learning";
    case UserBackupComponent::kDisabledSystemLexicon:
        return "disabled_system_lexicon";
    case UserBackupComponent::kDeviceSettings:
        return "device_settings";
    case UserBackupComponent::kWordLists:
        return "word_lists";
    case UserBackupComponent::kPhrases:
        return "phrases";
    case UserBackupComponent::kTables:
        return "tables";
    case UserBackupComponent::kSchemes:
        return "schemes";
    case UserBackupComponent::kSkins:
        return "skins";
    case UserBackupComponent::kPlugins:
        return "plugins";
    default:
        return "";
    }
}

bool user_backup_component_for_path(const std::string& path, UserBackupComponent* component) {
    if (!component) {
        return false;
    }
    if (const KnownBackupPath* found = find_known_path(path)) {
        *component = found->component;
        return true;
    }
    const BackupFolder* folder = valid_file_path(path);
    if (folder) {
        *component = folder->component;
    }
    return folder != nullptr;
}

bool user_backup_is_file_path(const std::string& path) {
    return starts_with(path, kFilesPrefix);
}

std::wstring user_backup_file_relative_path(const std::string& path) {
    std::wstring relative =
        user_backup_is_file_path(path) ? utf8_to_wide(path.substr(std::strlen(kFilesPrefix)))
                                       : std::wstring();
    std::replace(relative.begin(), relative.end(), L'/', L'\\');
    return relative;
}

bool write_user_backup_archive(const std::wstring& path,
                               const std::vector<UserBackupEntry>& entries,
                               UserBackupSummary* summary, unsigned long* error_code) {
    std::uint32_t components = 0;
    std::vector<std::uint64_t> sizes;
    if (path.empty() || !valid_entries(entries, &sizes, &components)) {
        set_error(error_code, ERROR_INVALID_DATA);
        return false;
    }
    UserBackupSummary result;
    result.format_version = kUserBackupFormatVersion;
    result.components = components;
    result.app_version = CXXIME_VERSION_STRING;
    result.created_at_utc = utc_timestamp();
    result.entry_count = entries.size();

    // Written as a stream (the files can be large), to a temporary file renamed at the end.
    const std::wstring temporary = path + L".tmp";
    ArchiveFile file;
    file.handle = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file.handle == INVALID_HANDLE_VALUE) {
        set_error(error_code, GetLastError());
        return false;
    }
    mz_zip_archive zip = {};
    zip.m_pWrite = &ArchiveFile::write;
    zip.m_pIO_opaque = &file;
    bool succeeded = mz_zip_writer_init(&zip, 0) != 0;
    std::vector<std::string> digests(entries.size());
    for (std::size_t index = 0; succeeded && index < entries.size(); ++index) {
        const UserBackupEntry& entry = entries[index];
        succeeded = user_backup_is_file_path(entry.path)
                        ? add_file_entry(&zip, entry, &sizes[index], &digests[index])
                        : sha256(entry.contents, &digests[index]) &&
                              mz_zip_writer_add_mem(&zip, entry.path.c_str(), entry.contents.data(),
                                                    entry.contents.size(), MZ_NO_COMPRESSION) != 0;
        result.total_size += sizes[index];
    }
    // Last: the sizes and SHA-256 are those of the bytes that went in.
    if (succeeded) {
        const std::string manifest = make_manifest(entries, sizes, digests, result);
        succeeded = mz_zip_writer_add_mem(&zip, kManifestPath, manifest.data(), manifest.size(),
                                          MZ_NO_COMPRESSION) != 0;
    }
    succeeded = succeeded && mz_zip_writer_finalize_archive(&zip) != 0;
    const bool write_failed = mz_zip_get_last_error(&zip) == MZ_ZIP_FILE_WRITE_FAILED;
    mz_zip_writer_end(&zip);
    succeeded = FlushFileBuffers(file.handle) && succeeded;
    CloseHandle(file.handle);
    unsigned long result_code = succeeded ? ERROR_SUCCESS
                                          : (write_failed ? ERROR_WRITE_FAULT : ERROR_INVALID_DATA);
    if (succeeded) {
        succeeded = MoveFileExW(temporary.c_str(), path.c_str(),
                                MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
        result_code = succeeded ? ERROR_SUCCESS : GetLastError();
    }
    if (!succeeded) {
        DeleteFileW(temporary.c_str());
    }
    set_error(error_code, result_code);
    if (succeeded && summary) {
        *summary = std::move(result);
    }
    return succeeded;
}

bool read_user_backup_archive(const std::wstring& path, UserBackupArchive* archive,
                              unsigned long* error_code, const std::wstring& files_folder) {
    if (!archive || path.empty()) {
        set_error(error_code, ERROR_INVALID_PARAMETER);
        return false;
    }
    ArchiveFile file;
    file.handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    LARGE_INTEGER size = {};
    if (file.handle == INVALID_HANDLE_VALUE || !GetFileSizeEx(file.handle, &size)) {
        set_error(error_code, GetLastError());
        if (file.handle != INVALID_HANDLE_VALUE) {
            CloseHandle(file.handle);
        }
        return false;
    }
    mz_zip_archive zip = {};
    zip.m_pRead = &ArchiveFile::read;
    zip.m_pIO_opaque = &file;
    if (!mz_zip_reader_init(&zip, static_cast<mz_uint64>(size.QuadPart), 0)) {
        CloseHandle(file.handle);
        set_error(error_code, ERROR_INVALID_DATA);
        return false;
    }
    // The "files/" entries as they streamed by: where they went, size, SHA-256.
    struct StreamedFile {
        std::wstring file;
        std::uint64_t size = 0;
        std::string sha256;
    };
    UserBackupArchive result;
    std::set<std::string> archive_paths;
    std::map<std::string, std::string> extracted;
    std::map<std::string, StreamedFile> streamed;
    std::uint64_t memory_total = 0;
    std::uint64_t files_total = 0;
    const mz_uint count = mz_zip_reader_get_num_files(&zip);
    bool succeeded = count <= kMaxUserBackupEntryCount + 1;
    for (mz_uint index = 0; succeeded && index < count; ++index) {
        mz_zip_archive_file_stat stat = {};
        succeeded = mz_zip_reader_file_stat(&zip, index, &stat) != 0 && stat.m_is_supported &&
                    !stat.m_is_directory && !stat.m_is_encrypted &&
                    (stat.m_method == 0 || stat.m_method == MZ_DEFLATED);
        const std::string entry_path = succeeded ? stat.m_filename : std::string();
        const bool is_manifest = entry_path == kManifestPath;
        const bool is_file = !is_manifest && user_backup_is_file_path(entry_path);
        if (is_manifest) {
            succeeded = succeeded && stat.m_uncomp_size <= kMaxManifestSize;
        } else if (is_file) {
            succeeded = succeeded && stat.m_uncomp_size <= kMaxUserBackupFileSize &&
                        files_total <= kMaxUserBackupFilesSize - stat.m_uncomp_size;
        } else {
            succeeded = succeeded && stat.m_uncomp_size <= kMaxUserBackupEntrySize &&
                        memory_total <= kMaxUserBackupArchiveSize - stat.m_uncomp_size;
        }
        succeeded = succeeded &&
                    mz_zip_reader_get_filename(&zip, index, nullptr, 0) == entry_path.size() + 1;
        UserBackupComponent ignored;
        succeeded =
            succeeded && (is_manifest || user_backup_component_for_path(entry_path, &ignored)) &&
            archive_paths.insert(entry_path).second && valid_local_entry(&zip, stat, entry_path);
        if (!succeeded) {
            break;
        }
        if (is_file) {
            StreamedFile& streamed_file = streamed[entry_path];
            streamed_file.size = stat.m_uncomp_size;
            files_total += stat.m_uncomp_size;
            succeeded = extract_file_entry(&zip, index, stat, entry_path, files_folder,
                                           &streamed_file.file, &streamed_file.sha256);
            continue;
        }
        if (!is_manifest) {
            memory_total += stat.m_uncomp_size;
        }
        size_t extracted_size = 0;
        void* extracted_data = mz_zip_reader_extract_to_heap(&zip, index, &extracted_size, 0);
        succeeded = extracted_data != nullptr || extracted_size == 0;
        if (succeeded) {
            if (extracted_size == 0) {
                extracted[entry_path].clear();
            } else {
                extracted[entry_path].assign(static_cast<const char*>(extracted_data),
                                             extracted_size);
            }
            const mz_ulong actual_crc = mz_crc32(
                MZ_CRC32_INIT, reinterpret_cast<const mz_uint8*>(extracted[entry_path].data()),
                extracted_size);
            succeeded = actual_crc == stat.m_crc32;
        }
        mz_free(extracted_data);
    }
    mz_zip_reader_end(&zip);
    CloseHandle(file.handle);
    auto manifest_entry = extracted.find(kManifestPath);
    if (!succeeded || manifest_entry == extracted.end()) {
        set_error(error_code, ERROR_INVALID_DATA);
        return false;
    }

    try {
        const nlohmann::json manifest = nlohmann::json::parse(manifest_entry->second);
        if (!manifest.is_object() || manifest.value("format", "") != "zhiyi-user-backup" ||
            manifest.value("format_version", 0u) != kUserBackupFormatVersion ||
            manifest.value("app_version", "").empty() ||
            manifest.value("created_at_utc", "").empty() || !manifest.contains("files") ||
            !manifest["files"].is_array() ||
            manifest["files"].size() + 1 != extracted.size() + streamed.size()) {
            throw std::runtime_error("invalid backup manifest");
        }
        const std::string app_version = manifest["app_version"].get<std::string>();
        const std::string created_at_utc = manifest["created_at_utc"].get<std::string>();
        if (app_version.size() > kMaxManifestTextFieldSize ||
            created_at_utc.size() > kMaxManifestTextFieldSize) {
            throw std::runtime_error("oversized backup metadata");
        }
        result.summary.format_version = manifest["format_version"].get<std::uint32_t>();
        result.summary.components = manifest.value("components", 0u);
        result.summary.app_version = std::move(app_version);
        result.summary.created_at_utc = std::move(created_at_utc);
        std::set<std::string> manifest_paths;
        std::uint32_t actual_components = 0;
        for (const nlohmann::json& listed : manifest["files"]) {
            const std::string entry_path = listed.at("path").get<std::string>();
            UserBackupComponent component;
            if (!manifest_paths.insert(entry_path).second ||
                !user_backup_component_for_path(entry_path, &component) ||
                listed.at("component").get<std::string>() != user_backup_component_name(component)) {
                throw std::runtime_error("invalid backup file");
            }
            const std::uint64_t size = listed.at("size").get<std::uint64_t>();
            const std::string sha256_text = listed.at("sha256").get<std::string>();
            const std::string note = listed.value("note", std::string());
            actual_components |= user_backup_component_flag(component);
            if (user_backup_is_file_path(entry_path)) {
                auto found = streamed.find(entry_path);
                if (found == streamed.end() || size != found->second.size ||
                    sha256_text != found->second.sha256) {
                    throw std::runtime_error("invalid backup file");
                }
                result.summary.total_size += size;
                result.entries.push_back(
                    {component, entry_path, {}, found->second.file, size, note});
                continue;
            }
            auto contents = extracted.find(entry_path);
            std::string digest;
            if (contents == extracted.end() || size != contents->second.size() ||
                !sha256(contents->second, &digest) || sha256_text != digest) {
                throw std::runtime_error("invalid backup file");
            }
            if (find_known_path(entry_path)->retired) {
                continue;
            }
            result.summary.total_size += size;
            result.entries.push_back(
                {component, entry_path, std::move(contents->second), {}, size, note});
        }
        if (actual_components != result.summary.components ||
            (actual_components & ~kAllUserBackupComponents) != 0 ||
            !components_are_complete(manifest_paths, actual_components)) {
            throw std::runtime_error("invalid component mask");
        }
        result.summary.entry_count = result.entries.size();
    } catch (const std::exception&) {
        set_error(error_code, ERROR_INVALID_DATA);
        return false;
    }
    *archive = std::move(result);
    set_error(error_code, ERROR_SUCCESS);
    return true;
}

} // namespace cxxime
