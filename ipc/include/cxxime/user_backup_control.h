// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_USER_BACKUP_CONTROL_H_
#define CXXIME_USER_BACKUP_CONTROL_H_

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include <cxxime/user_backup.h>

namespace cxxime {

enum class UserBackupOperation {
    kUnknown,
    kInspect,
    kExport,
    kImport,
};

struct UserBackupControlRequest {
    UserBackupOperation operation = UserBackupOperation::kUnknown;
    std::string path;
    std::uint32_t components = 0;
};

// What an export or import left out while the rest went through, by reason, as names for the user:
// "skins\\mine", a word list's name, "user_pinyin.tsv (3)" (lines).
using UserBackupProblems = std::map<std::string, std::vector<std::string>>;
constexpr char kBackupBroken[] = "broken";          // does not read or is not complete
constexpr char kBackupBadLines[] = "bad_lines";     // so many lines of the file cannot be used
constexpr char kBackupInUse[] = "in_use";           // export: another program has the file open
constexpr char kBackupTooLarge[] = "too_large";     // export: does not fit in a backup
constexpr char kBackupNoRoom[] = "no_room";         // import: this computer has as many as it can keep
constexpr char kBackupFollowersDisabled[] = "followers_disabled"; // new list imported with its switch off
constexpr char kBackupFollowersSkipped[] = "followers_skipped";   // retained local groups and switches
constexpr char kBackupNotWritten[] = "not_written"; // import: the file cannot be written
constexpr char kBackupNoPlugin[] = "no_plugin";     // import: the settings choose it, and it is not here

struct UserBackupControlResult {
    UserBackupOperation operation = UserBackupOperation::kUnknown;
    bool succeeded = false;
    std::uint32_t error_code = 0;
    UserBackupSummary summary;
    std::uint64_t imported_count = 0;
    std::uint64_t skipped_count = 0;  // items this computer has already, kept as they are
    UserBackupProblems problems;      // encoded with at most kMaxProblemNames names each
};

constexpr std::size_t kMaxProblemNames = 20;  // then "…"

bool encode_user_backup_request(const UserBackupControlRequest& request, std::string* payload);
bool decode_user_backup_request(const std::string& payload, UserBackupControlRequest* request);
bool encode_user_backup_result(const UserBackupControlResult& result, std::string* payload);
bool decode_user_backup_result(const std::string& payload, UserBackupControlResult* result);

class UserBackupControlClient {
public:
    explicit UserBackupControlClient(int timeout_ms = 1500, const std::wstring& pipe_name = L"");

    bool inspect(const std::string& path, UserBackupControlResult* result) const;
    bool export_backup(const std::string& path, std::uint32_t components,
                       UserBackupControlResult* result) const;
    bool import_backup(const std::string& path, std::uint32_t components,
                       UserBackupControlResult* result) const;

private:
    bool execute(const UserBackupControlRequest& request, UserBackupControlResult* result) const;

    int timeout_ms_;
    std::wstring pipe_name_;
};

} // namespace cxxime

#endif // CXXIME_USER_BACKUP_CONTROL_H_
