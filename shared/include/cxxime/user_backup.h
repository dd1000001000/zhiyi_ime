// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_USER_BACKUP_H_
#define CXXIME_USER_BACKUP_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace cxxime {

enum class UserBackupComponent : std::uint32_t {
    // With what the server keeps beside the settings: input_state.json, profile_stats.json,
    // ai_changes.json, notes.json and the voice sample (own_voice.h).
    kSettings = 1u << 0,
    kUserLexicon = 1u << 1,
    kCandidateOrder = 1u << 2,
    kLearning = 1u << 3,
    kDisabledSystemLexicon = 1u << 4,
    // Only read: older backups may have it (config/device.json, the switches of the Privacy page).
    // Those stay as they are on each computer, so it is neither exported nor imported.
    kDeviceSettings = 1u << 5,
    // The imported word lists (server/src/word_list_service.cc), one entry for all of them;
    // left out of a backup when there is none.
    kWordLists = 1u << 6,
    // The custom phrases (server/src/phrase_service.cc, phrases/phrases.ini); left out of a
    // backup when there is none, as the word lists.
    kPhrases = 1u << 7,
    // Folders copied file by file (the "files/" entries, written and read as streams); each left
    // out of a backup when it has nothing. Imported shape-code tables (#76): tables\<id>\ (the
    // source as imported) and the table's user files tables\<id>.*.tsv, no compiled cache:
    kTables = 1u << 8,
    // Imported shuangpin and aux-code schemes (schemes\shuangpin, schemes\aux_code) and the
    // user's own aux-code tables (auxcode\aux_user*.tsv):
    kSchemes = 1u << 9,
    kSkins = 1u << 10,    // the skins the user installed (skins\<id>)
    // Only read: older backups may have the model plugins (plugins\<id>). They are no longer
    // exported: a plugin may hold API keys, and a backup is not encrypted.
    kPlugins = 1u << 11,
};

constexpr std::uint32_t user_backup_component_flag(UserBackupComponent component) {
    return static_cast<std::uint32_t>(component);
}

constexpr std::uint32_t kPortableUserBackupComponents =
    user_backup_component_flag(UserBackupComponent::kSettings) |
    user_backup_component_flag(UserBackupComponent::kUserLexicon) |
    user_backup_component_flag(UserBackupComponent::kCandidateOrder) |
    user_backup_component_flag(UserBackupComponent::kLearning) |
    user_backup_component_flag(UserBackupComponent::kDisabledSystemLexicon) |
    user_backup_component_flag(UserBackupComponent::kWordLists) |
    user_backup_component_flag(UserBackupComponent::kPhrases) |
    user_backup_component_flag(UserBackupComponent::kTables) |
    user_backup_component_flag(UserBackupComponent::kSchemes) |
    user_backup_component_flag(UserBackupComponent::kSkins) |
    user_backup_component_flag(UserBackupComponent::kPlugins);
constexpr std::uint32_t kAllUserBackupComponents =
    kPortableUserBackupComponents |
    user_backup_component_flag(UserBackupComponent::kDeviceSettings);
constexpr std::uint32_t kUserBackupFormatVersion = 1;
// The entries read into memory (settings, user data): each, and all of them together.
constexpr std::uint64_t kMaxUserBackupEntrySize = 64ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kMaxUserBackupArchiveSize = 80ULL * 1024ULL * 1024ULL;
// The "files/" entries (streamed, never held in memory): each, and all of them together.
constexpr std::uint64_t kMaxUserBackupFileSize = 4ULL * 1024ULL * 1024ULL * 1024ULL;
constexpr std::uint64_t kMaxUserBackupFilesSize = 16ULL * 1024ULL * 1024ULL * 1024ULL;
constexpr std::size_t kMaxUserBackupEntryCount = 50000;

// An entry of the backup. The fixed paths ("config/settings.json", "lexicon/user_pinyin.tsv", ...)
// carry `contents`. A "files/" path (user_backup_is_file_path) is a file of one of the folders
// above, "files/<folder>/<relative path>" in UTF-8 with '/': it is written from `file` on disk
// and read into `file` (contents stay empty); `size` is its length.
struct UserBackupEntry {
    UserBackupComponent component = UserBackupComponent::kSettings;
    std::string path;
    std::string contents;
    std::wstring file;
    std::uint64_t size = 0;
    // Said of the entry in the manifest; versions before 1.9.3 do not read it. On
    // "config/settings.json" kWholeSettingsNote; on "files/skins/<id>/skin.json" the name the user
    // gave the skin (skins\.names.json).
    std::string note;
};

// The settings file has every setting changed on that computer: one it lacks was at its default.
constexpr char kWholeSettingsNote[] = "whole";

struct UserBackupSummary {
    std::uint32_t format_version = 0;
    std::uint32_t components = 0;
    std::string app_version;
    std::string created_at_utc;
    std::size_t entry_count = 0;
    std::uint64_t total_size = 0;
};

struct UserBackupArchive {
    UserBackupSummary summary;
    std::vector<UserBackupEntry> entries;
};

const char* user_backup_component_name(UserBackupComponent component);
// The component of a fixed path, or of a "files/" path that is allowed: under one of the folders
// (files/tables/, files/schemes/shuangpin/, files/schemes/aux_code/, files/auxcode/ (aux_user*.tsv
// only), files/skins/, files/plugins/), at most 16 parts, none empty, ".", "..", a Windows device
// name, ending in a space or '.', or with a control character or one of \ : * ? " < > |.
bool user_backup_component_for_path(const std::string& path, UserBackupComponent* component);
bool user_backup_is_file_path(const std::string& path);
// "files/skins/blue/skin.json" -> L"skins\blue\skin.json" (where it goes under a folder).
std::wstring user_backup_file_relative_path(const std::string& path);
// Written to `path`.tmp and renamed. The "files/" entries are read from disk once, as they are
// written: one another program is writing to goes in as it was read.
bool write_user_backup_archive(const std::wstring& path,
                               const std::vector<UserBackupEntry>& entries,
                               UserBackupSummary* summary, unsigned long* error_code = nullptr);
// Reads and checks the whole backup. Its "files/" entries are checked as they stream by and, with
// `files_folder` given (an empty folder), written under it at user_backup_file_relative_path
// (UserBackupEntry::file); without one they are only checked. On failure files may be left in
// `files_folder`: the caller removes the folder.
bool read_user_backup_archive(const std::wstring& path, UserBackupArchive* archive,
                              unsigned long* error_code = nullptr,
                              const std::wstring& files_folder = {});

} // namespace cxxime

#endif // CXXIME_USER_BACKUP_H_
