// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "aux_code_data.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>

#include <cxxime/aux_code.h>
#include <cxxime/scheme_chars.h>
#include <cxxime/scheme_package.h>

namespace cxxime {
namespace settings {
namespace aux_data {
namespace {

namespace fs = std::filesystem;

fs::path utf8_path(const std::string& text) { return fs::u8path(text); }

// Reads the user's file `name` into `tables`; `alphabet`: the letters of its scheme's codes.
void read_table(const fs::path& folder, const std::string& name, AuxCharsKind kind, const char* alphabet,
                UserTables* tables) {
    const fs::path path = folder / utf8_path(name);
    std::error_code error;
    if (!fs::is_regular_file(path, error)) return;
    tables->present = true;
    AuxCodeSpec spec;
    spec.alphabet = alphabet;
    spec.max_code_len = static_cast<int>(aux_code_max_length(AuxScheme::kUser));
    AuxCharsTable table;
    SchemeReport report;
    if (fs::file_size(path, error) > AuxCharsLimits{}.max_bytes || error) {
        report.error("scheme.err_too_big", {name, "64 MB"});
    } else {
        std::ifstream in(path, std::ios::binary);
        std::stringstream buffer;
        buffer << in.rdbuf();
        read_aux_chars(buffer.str(), spec, kind, &table, &report);
    }
    tables->chars += table.stats().chars;
    tables->skipped += table.stats().skipped;
    for (SchemeIssue issue : report.issues()) {
        // An empty table is no problem here; the other warnings do not concern what was read.
        if (issue.error ? issue.key == "scheme.err_no_rows" : issue.key != "scheme.warn_skipped") continue;
        if (issue.key == "scheme.err_encoding") issue.args[0] = name;
        issue.where = name;
        tables->problems.push_back(std::move(issue));
    }
}

}  // namespace

UserTables read_user_tables(const std::string& directory) {
    UserTables tables;
    if (directory.empty()) return tables;
    const fs::path folder = utf8_path(directory);
    constexpr char kLetters[] = "abcdefghijklmnopqrstuvwxyz";
    read_table(folder, kAuxUserFile, AuxCharsKind::kData, kLetters, &tables);
    for (int s = 0; s < kAuxBuiltinSchemeCount; ++s) {
        const bool strokes = static_cast<AuxScheme>(s) == AuxScheme::kStrokes;
        read_table(folder, kAuxUserSupplementFiles[s], AuxCharsKind::kSupplement, strokes ? "hspnz" : kLetters, &tables);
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
