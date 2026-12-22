// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The aux codes in Settings (docs/aux-code.md, F1; F8 §5.1): the window-free parts of the General
// page's line under the aux scheme and of the Advanced page's card. The built-in schemes' data
// comes with the installer (user decision 2026-12-08: the program's data\auxcode, read by
// zhiyi-server's AuxCodeService); nothing is downloaded. The user's own tables (aux_user*.tsv)
// live in <data folder>\zhiyi\auxcode (aux_code_directory()).
#ifndef CXXIME_SETTINGS_AUX_CODE_DATA_H_
#define CXXIME_SETTINGS_AUX_CODE_DATA_H_

#include <cstddef>
#include <string>
#include <vector>

#include <cxxime/scheme_package.h>

namespace cxxime {
namespace settings {
namespace aux_data {

// The combo items of advanced.aux_code_key and _match, in combo order; the first is the default
// (config.h). The scheme is a dropdown by id (scheme_choices.h, F8).
inline constexpr const char* kKeyValues[] = {"`", "/"};
// The items of aux_gather_key (issue #93; "," #97): the lead key in use is left out of the list.
inline constexpr const char* kGatherKeyValues[] = {"`", "/", ","};
inline constexpr const char* kMatchValues[] = {"last", "any"};

// The item of `value` (0, the default, for anything else).
template <std::size_t N>
int index_of(const char* const (&values)[N], const std::string& value) {
    for (std::size_t i = 0; i < N; ++i) {
        if (value == values[i]) return static_cast<int>(i);
    }
    return 0;
}

// The value of item `index` (the default for an index the combo does not have).
template <std::size_t N>
const char* value_at(const char* const (&values)[N], int index) {
    return index >= 0 && index < static_cast<int>(N) ? values[index] : values[0];
}

// The user's tables in `directory`: aux_user.tsv and aux_user.<scheme>.tsv together, read as the
// engine reads them (scheme_chars.h).
struct UserTables {
    bool present = false;      // at least one of them is there
    std::size_t chars = 0;     // lines read
    std::size_t skipped = 0;   // lines that did not parse
    std::vector<SchemeIssue> problems;  // a file that cannot be read (not UTF-8), why lines were skipped
};
UserTables read_user_tables(const std::string& directory);

// Whether the scheme (advanced.aux_code_scheme) reads the built-in shape data (the packs in the
// program's data\auxcode): components, wubi, strokes, and a value that is not a scheme id (read
// as the default); not "user" (aux_user.tsv) nor an imported "custom:<id>" scheme, which brings
// its own codes (F8).
bool uses_builtin_data(const std::string& scheme);

// The General page's line under the aux scheme (F8 §5.1, M3). The scheme's pack, as
// scheme_manager::find_entry reads it: a built-in scheme's pack in the program's data\auxcode, an
// imported scheme's own pack, or for "user" aux_user.tsv.
struct PackState {
    bool present = false;  // the pack (the table) is there
    bool failed = false;   // it cannot be used: `error` (a scheme.* key, maybe ": details")
    bool changed = false;  // imported: edited since its last check
    std::string error;
};
enum class LineKind {
    kBuiltinReady,    // comes with the program
    kBuiltinMissing,  // the program's data\auxcode lacks it: a broken install (reinstall)
    kBuiltinFailed,   // it is there but cannot be used: `error`
    kUserReady, kUserMissing,                                             // "user": aux_user.tsv
    kImportedReady, kImportedChanged, kImportedFailed, kImportedMissing,  // an imported scheme's pack
};
struct StatusLine {
    LineKind kind = LineKind::kBuiltinMissing;
    std::string error;  // kBuiltinFailed, kImportedFailed
};
StatusLine status_line(const std::string& scheme, const PackState& pack);

}  // namespace aux_data
}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_AUX_CODE_DATA_H_
