// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "aux_code_data.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>

#include <cxxime/aux_code.h>
#include <cxxime/scheme_package.h>

namespace cxxime {
namespace settings {
namespace aux_data {
namespace {

namespace fs = std::filesystem;

constexpr std::uintmax_t kMaxUserTableBytes = 16u << 20;

fs::path utf8_path(const std::string& text) { return fs::u8path(text); }

// The text of a user's table, or nothing when it is not there (`present` false) or too big.
bool read_text(const fs::path& path, std::string* text, bool* present) {
    std::error_code error;
    if (!fs::is_regular_file(path, error)) return false;
    *present = true;
    if (fs::file_size(path, error) > kMaxUserTableBytes || error) return false;
    std::ifstream in(path, std::ios::binary);
    std::stringstream buffer;
    buffer << in.rdbuf();
    *text = buffer.str();
    return true;
}

}  // namespace

UserTables read_user_tables(const std::string& directory) {
    UserTables tables;
    if (directory.empty()) return tables;
    const fs::path folder = utf8_path(directory);
    AuxCodeFiles files;
    read_text(folder / kAuxUserFile, &files.user, &files.user_present);
    for (int s = 0; s < kAuxBuiltinSchemeCount; ++s) {
        read_text(folder / kAuxUserSupplementFiles[s], &files.supplements[s], &files.supplements_present[s]);
    }
    const auto table = AuxCodeTable::parse(files);  // no data file: never null
    if (!table) return tables;
    for (const AuxCodeSource source :
         {AuxCodeSource::kUser, AuxCodeSource::kComponents, AuxCodeSource::kWubi, AuxCodeSource::kStrokes}) {
        const AuxFileStats& stats = table->stats(source);
        tables.present = tables.present || stats.present;
        tables.chars += stats.chars;
        tables.skipped += stats.skipped;
    }
    return tables;
}

bool uses_builtin_data(const std::string& scheme) {
    SchemeRef ref;
    if (parse_scheme_ref(scheme, &ref) && ref.custom) return false;
    AuxScheme parsed = AuxScheme::kComponents;
    if (!parse_aux_scheme(scheme, &parsed)) return true;  // read as the default (components)
    return parsed != AuxScheme::kUser && parsed != AuxScheme::kCustom;
}

StatusLine status_line(const std::string& scheme, const PackState& pack) {
    StatusLine line;
    SchemeRef ref;
    if (parse_scheme_ref(scheme, &ref) && ref.custom) {
        line.kind = !pack.present  ? LineKind::kImportedMissing
                    : pack.failed  ? LineKind::kImportedFailed
                    : pack.changed ? LineKind::kImportedChanged
                                   : LineKind::kImportedReady;
        if (line.kind == LineKind::kImportedFailed) line.error = pack.error;
        return line;
    }
    if (!uses_builtin_data(scheme)) {  // "user"
        line.kind = pack.present && !pack.failed ? LineKind::kUserReady : LineKind::kUserMissing;
        return line;
    }
    // Built in: the program's own pack (never downloaded).
    line.kind = !pack.present ? LineKind::kBuiltinMissing
                : pack.failed ? LineKind::kBuiltinFailed
                              : LineKind::kBuiltinReady;
    if (line.kind == LineKind::kBuiltinFailed) line.error = pack.error;
    return line;
}

}  // namespace aux_data
}  // namespace settings
}  // namespace cxxime
