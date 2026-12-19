// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "scheme_manager.h"

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>
#include <system_error>

#include <json.hpp>
#include <miniz.h>

#include <cxxime/data_path.h>
#include <cxxime/safe_zip.h>
#include <cxxime/scheme_chars.h>
#include <cxxime/shuangpin_compiler.h>
#include <cxxime/shuangpin_pack.h>

#include "scheme_choices.h"

namespace cxxime {
namespace settings {
namespace scheme_manager {
namespace {

#include "../engine/src/common_characters.inc"

namespace fs = std::filesystem;

constexpr std::uint64_t kCharsMaxBytes = 64ull << 20;
constexpr std::uint64_t kLicenseMaxBytes = 1ull << 20;
constexpr std::uint64_t kReportMaxBytes = 64ull << 10;
// The keyboard's order, for the key map.
constexpr char kKeyboardOrder[] = "qwertyuiopasdfghjkl;zxcvbnm";

fs::path path_of(const std::string& utf8) { return fs::u8path(utf8); }

bool read_file(const fs::path& path, std::uint64_t limit, std::string* out) {
    std::error_code error;
    if (!fs::is_regular_file(path, error) || fs::is_symlink(fs::symlink_status(path, error))) return false;
    const std::uintmax_t size = fs::file_size(path, error);
    if (error || size > limit) return false;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out->assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return static_cast<bool>(in) || in.eof();
}

bool is_file(const fs::path& path) {
    std::error_code error;
    return fs::is_regular_file(path, error);
}

// "key: arg1, arg2" (the list's and the logs' form of an issue).
std::string issue_string(const SchemeIssue& issue) {
    std::string text = issue.key;
    for (std::size_t i = 0; i < issue.args.size(); ++i) text += (i == 0 ? ": " : ", ") + issue.args[i];
    return text;
}

std::string first_error(const SchemeReport& report) {
    for (const SchemeIssue& issue : report.issues()) {
        if (issue.error) return issue_string(issue);
    }
    return {};
}

std::size_t warning_count(const SchemeReport& report) {
    return report.issues().size() - report.error_count();
}

void take_manifest(const SchemeManifest& manifest, bool chinese, Entry* entry) {
    entry->name = manifest.display_name(chinese);
    entry->version = manifest.version;
    entry->author = manifest.author;
    entry->license = manifest.license;
    if (manifest.has_converted_from) entry->format = manifest.converted_from.format;
}

// The files a pack's check covers: scheme.json and, for aux codes, chars.tsv.
std::vector<const wchar_t*> checked_files(SchemeKind kind) {
    if (kind == SchemeKind::kAuxCode) return {L"scheme.json", L"chars.tsv"};
    return {L"scheme.json"};
}

std::int64_t write_time(const fs::path& path) {
    std::error_code error;
    const auto time = fs::last_write_time(path, error);
    return error ? 0 : static_cast<std::int64_t>(time.time_since_epoch().count());
}

// The state the saved report gives (an imported pack whose manifest reads).
void read_report(const fs::path& folder, SchemeKind kind, Entry* entry) {
    std::string text;
    if (!read_file(folder / kReportFile, kReportMaxBytes, &text)) {
        entry->state = State::kNotChecked;
        return;
    }
    const nlohmann::json report = nlohmann::json::parse(text, nullptr, false);
    if (report.is_discarded() || !report.is_object() || report.value("report_version", 0) != kReportVersion ||
        report.value("compiler", 0) != kShuangpinCompilerVersion || !report.contains("files") ||
        !report["files"].is_object()) {
        entry->state = State::kNotChecked;
        return;
    }
    const nlohmann::json& files = report["files"];
    for (const wchar_t* name : checked_files(kind)) {
        const fs::path path = folder / name;
        const std::string key = fs::path(name).u8string();
        const bool there = is_file(path);
        const auto it = files.find(key);
        if (there != (it != files.end())) {
            entry->state = State::kChanged;
            return;
        }
        if (!there) continue;
        std::error_code error;
        const auto size = static_cast<std::int64_t>(fs::file_size(path, error));
        if (!it->is_object() || it->value("size", std::int64_t{-1}) != size ||
            it->value("mtime", std::int64_t{-1}) != write_time(path)) {
            entry->state = State::kChanged;
            return;
        }
    }
    const int errors = report.value("errors", 0);
    entry->warnings = report.value("warnings", std::size_t{0});
    if (errors > 0) {
        entry->state = State::kFailed;
        entry->error = report.value("first_error", std::string("scheme.err_load_failed"));
    } else {
        entry->state = entry->warnings > 0 ? State::kWarnings : State::kOk;
    }
}

// An imported pack's entry: its manifest and its report.
Entry imported_entry(SchemeKind kind, const fs::path& folder, const std::string& id, bool chinese) {
    Entry entry;
    entry.kind = kind;
    entry.id = id;
    entry.ref = std::string(kCustomSchemePrefix) + id;
    entry.folder = folder.u8string();
    entry.name = id;
    std::string text, why;
    if (!read_scheme_json(entry.folder, &text, &why)) {
        entry.state = State::kFailed;
        entry.error = why;
        return entry;
    }
    entry.pack_files = true;
    SchemeParseOptions options;
    options.origin = SchemeOrigin::kImported;
    options.folder_id = id;
    SchemeManifest manifest;
    SchemeReport report;
    const bool parsed = parse_scheme_manifest(text, options, &manifest, &report);
    if (!manifest.name.empty()) take_manifest(manifest, chinese, &entry);
    if (!parsed) {
        entry.state = State::kFailed;
        entry.error = first_error(report);
        return entry;
    }
    if (manifest.kind != kind) {
        entry.state = State::kFailed;
        entry.error = "scheme.err_field: kind";
        return entry;
    }
    if (kind == SchemeKind::kAuxCode && (manifest.aux_code.data != "chars.tsv" || !is_file(folder / L"chars.tsv"))) {
        entry.state = State::kFailed;
        entry.error = "scheme.err_no_rows: chars.tsv";
        return entry;
    }
    read_report(folder, kind, &entry);
    return entry;
}

// A built-in shuangpin pack (the installer's).
void fill_builtin_shuangpin(const Places& places, bool chinese, Entry* entry) {
    const fs::path folder = path_of(places.shuangpin_builtin) / fs::u8path(entry->id);
    entry->folder = folder.u8string();
    std::string text, why;
    if (places.shuangpin_builtin.empty() || !read_scheme_json(entry->folder, &text, &why)) {
        entry->state = State::kFailed;
        entry->error = why.empty() ? "scheme.err_not_found" : why;
        return;
    }
    entry->pack_files = true;
    SchemeParseOptions options;
    options.origin = SchemeOrigin::kBuiltin;
    options.folder_id = entry->id;
    SchemeManifest manifest;
    SchemeReport report;
    if (!parse_scheme_manifest(text, options, &manifest, &report)) {
        entry->state = State::kFailed;
        entry->error = first_error(report);
        return;
    }
    take_manifest(manifest, chinese, entry);
    entry->state = State::kOk;
}

// A built-in aux scheme: its flat pack (the program's data\auxcode, else one an older version
// downloaded), as AuxCodeTable::load_scheme reads it, else the column file of the release before
// the packs; "user": aux_user.tsv.
void fill_builtin_aux(const Places& places, bool chinese, Entry* entry) {
    if (entry->id == "user") {
        entry->folder = places.aux.builtin;
        entry->state = !places.aux.builtin.empty() && is_file(path_of(places.aux.builtin) / kAuxUserFile)
                           ? State::kOk
                           : State::kNoData;
        return;
    }
    for (const std::string& root : {places.aux.builtin_fallback, places.aux.builtin}) {
        if (root.empty()) continue;
        const fs::path manifest_path = path_of(root) / fs::u8path(flat_scheme_file_name(entry->id, "scheme.json"));
        std::string text;
        if (!read_file(manifest_path, kSchemeJsonMaxBytes, &text)) continue;
        entry->folder = root;
        entry->pack_files = true;
        SchemeParseOptions options;
        options.origin = SchemeOrigin::kBuiltin;
        options.folder_id = entry->id;
        SchemeManifest manifest;
        SchemeReport report;
        if (!parse_scheme_manifest(text, options, &manifest, &report)) {
            entry->state = State::kFailed;
            entry->error = first_error(report);
            return;
        }
        take_manifest(manifest, chinese, entry);
        if (!is_file(path_of(root) / fs::u8path(flat_scheme_file_name(entry->id, "chars.tsv")))) {
            entry->state = State::kFailed;
            entry->error = "scheme.err_no_rows: chars.tsv";
            entry->pack_files = false;
            return;
        }
        entry->state = State::kOk;
        return;
    }
    for (const std::string& root : {places.aux.builtin, places.aux.builtin_fallback}) {
        int version = 0;
        if (root.empty() || find_aux_data_file(root, &version).empty()) continue;
        entry->folder = root;
        entry->version = std::to_string(version);
        entry->state = State::kOk;
        return;
    }
    entry->state = State::kNoData;
}

// The pack's files for export: (path on disk, name in the pack).
std::vector<std::pair<fs::path, std::string>> pack_files_of(const Entry& entry) {
    std::vector<std::pair<fs::path, std::string>> files;
    if (!entry.can_export() || entry.folder.empty()) return files;
    const fs::path folder = path_of(entry.folder);
    const bool flat = entry.builtin && entry.kind == SchemeKind::kAuxCode;
    for (const char* name : {"scheme.json", "chars.tsv", "LICENSE.txt"}) {
        if (entry.kind == SchemeKind::kShuangpin && std::string(name) == "chars.tsv") continue;
        const fs::path path = flat ? folder / fs::u8path(flat_scheme_file_name(entry.id, name)) : folder / name;
        if (is_file(path)) files.emplace_back(path, name);
    }
    if (files.empty() || files.front().second != "scheme.json") files.clear();
    return files;
}

std::string utf8_of(char32_t c) {
    std::string out;
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xC0 | (c >> 6));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xE0 | (c >> 12));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (c >> 18));
        out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
    return out;
}

// The initial of a pinyin syllable ("zh", "b"); empty for a zero-initial one.
std::string initial_of(const std::string& syllable) {
    if (syllable.size() >= 2 && syllable[1] == 'h' && (syllable[0] == 'z' || syllable[0] == 'c' || syllable[0] == 's')) {
        return syllable.substr(0, 2);
    }
    if (!syllable.empty() && std::string("bpmfdtnlgkhjqxrzcsyw").find(syllable[0]) != std::string::npos) {
        return syllable.substr(0, 1);
    }
    return {};
}

void add_once(std::vector<std::string>* list, const std::string& item) {
    if (std::find(list->begin(), list->end(), item) == list->end()) list->push_back(item);
}

}  // namespace

bool Entry::can_export() const { return pack_files; }

Places default_places() {
    Places places;
    places.schemes_root = user_data_path("schemes");
    places.shuangpin_builtin = default_shuangpin_roots().builtin;
    places.aux = default_aux_pack_roots();
    return places;
}

std::vector<Entry> list_entries(SchemeKind kind, const Places& places, bool chinese) {
    std::vector<Entry> entries;
    // The built-in ones, in the dropdowns' order (scheme_choices.h).
    for (const schemes::Choice& choice : schemes::list_choices(kind, "", "", chinese)) {
        if (choice.label_key.empty()) continue;
        Entry entry;
        entry.kind = kind;
        entry.ref = entry.id = choice.ref;
        entry.builtin = true;
        entry.label_key = choice.label_key;
        if (kind == SchemeKind::kShuangpin) {
            fill_builtin_shuangpin(places, chinese, &entry);
        } else {
            fill_builtin_aux(places, chinese, &entry);
        }
        entries.push_back(std::move(entry));
    }
    // The imported ones, by name.
    std::vector<Entry> imported;
    if (!places.schemes_root.empty()) {
        const fs::path folder = path_of(schemes::kind_folder(places.schemes_root, kind));
        std::error_code error;
        for (const auto& item : fs::directory_iterator(folder, error)) {
            if (!item.is_directory(error) || item.is_symlink(error)) continue;
            const std::string id = item.path().filename().u8string();
            if (!valid_scheme_id(id)) continue;  // ".staging-..." and anything else
            imported.push_back(imported_entry(kind, item.path(), id, chinese));
        }
    }
    std::sort(imported.begin(), imported.end(), [](const Entry& a, const Entry& b) {
        return a.name != b.name ? a.name < b.name : a.id < b.id;
    });
    for (Entry& entry : imported) entries.push_back(std::move(entry));
    return entries;
}

bool read_manifest(const Entry& entry, SchemeManifest* out) {
    if (!entry.pack_files || entry.folder.empty()) return false;
    std::string text;
    if (entry.builtin && entry.kind == SchemeKind::kAuxCode) {
        const fs::path path = path_of(entry.folder) / fs::u8path(flat_scheme_file_name(entry.id, "scheme.json"));
        if (!read_file(path, kSchemeJsonMaxBytes, &text)) return false;
    } else {
        std::string why;
        if (!read_scheme_json(entry.folder, &text, &why)) return false;
    }
    SchemeParseOptions options;
    options.origin = entry.builtin ? SchemeOrigin::kBuiltin : SchemeOrigin::kImported;
    options.folder_id = entry.id;
    SchemeReport report;
    return parse_scheme_manifest(text, options, out, &report) && out->kind == entry.kind;
}

Entry find_entry(SchemeKind kind, const std::string& ref, const Places& places, bool chinese) {
    for (Entry& entry : list_entries(kind, places, chinese)) {
        if (entry.ref == ref) return std::move(entry);
    }
    Entry missing;
    missing.kind = kind;
    missing.ref = ref;
    SchemeRef parsed;
    missing.id = parse_scheme_ref(ref, &parsed) ? parsed.id : ref;
    missing.name = missing.id;
    missing.state = State::kFailed;
    missing.error = "scheme.err_not_found";
    return missing;
}

bool save_report(const std::string& folder_utf8, const SchemeReport& report) {
    const fs::path folder = path_of(folder_utf8);
    nlohmann::json files = nlohmann::json::object();
    for (const wchar_t* name : {L"scheme.json", L"chars.tsv"}) {
        const fs::path path = folder / name;
        if (!is_file(path)) continue;
        std::error_code error;
        files[fs::path(name).u8string()] = {{"size", static_cast<std::int64_t>(fs::file_size(path, error))},
                                            {"mtime", write_time(path)}};
    }
    nlohmann::json out = {{"report_version", kReportVersion},
                          {"compiler", kShuangpinCompilerVersion},
                          {"files", files},
                          {"errors", report.error_count()},
                          {"warnings", warning_count(report)},
                          {"first_error", first_error(report)}};
    nlohmann::json issues = nlohmann::json::array();
    for (const SchemeIssue& issue : report.issues()) {
        issues.push_back({{"error", issue.error}, {"key", issue.key}, {"args", issue.args}, {"where", issue.where}});
        if (issues.size() >= 100) break;
    }
    out["issues"] = std::move(issues);
    const fs::path target = folder / kReportFile;
    const fs::path temporary = folder / L".report.json.tmp";
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        stream << out.dump(2) << "\n";
        if (!stream) return false;
    }
    if (!MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        std::error_code error;
        fs::remove(temporary, error);
        return false;
    }
    return true;
}

CheckResult recheck(const Entry& entry, const std::vector<std::string>& syllabary) {
    CheckResult result;
    if (entry.builtin || entry.folder.empty()) return result;
    const fs::path folder = path_of(entry.folder);
    const auto done = [&]() {
        result.ok = result.report.ok();
        save_report(entry.folder, result.report);
        return result;
    };
    std::string text, why;
    if (!read_scheme_json(entry.folder, &text, &why)) {
        const std::size_t colon = why.find(':');
        result.report.error(why.substr(0, colon), {colon == std::string::npos ? "" : why.substr(colon + 2)});
        return done();
    }
    SchemeParseOptions options;
    options.origin = SchemeOrigin::kImported;
    options.folder_id = entry.id;
    SchemeManifest manifest;
    if (!parse_scheme_manifest(text, options, &manifest, &result.report)) return done();
    if (manifest.kind != entry.kind) {
        result.report.error("scheme.err_field", {"kind", ""});
        return done();
    }
    if (manifest.kind == SchemeKind::kShuangpin) {
        if (!syllabary.empty()) {
            ShuangpinCompileOptions compile;
            compile.origin = SchemeOrigin::kImported;
            ShuangpinCompiled compiled;
            compile_shuangpin(manifest.shuangpin, syllabary, compile, &compiled, &result.report);
        }
        return done();
    }
    std::string chars;
    if (manifest.aux_code.data != "chars.tsv" || !read_file(folder / L"chars.tsv", kCharsMaxBytes, &chars)) {
        result.report.error("scheme.err_no_rows", {}, manifest.aux_code.data);
        return done();
    }
    AuxCharsTable table;
    if (check_aux_data_hash(chars, manifest.aux_code, SchemeOrigin::kImported, &result.report)) {
        read_aux_chars(chars, manifest.aux_code, AuxCharsKind::kData, &table, &result.report);
    }
    return done();
}

bool export_zip(const Entry& entry, const Places&, const std::wstring& zip_path, std::string* error_key) {
    const auto fail = [&](const char* key) {
        if (error_key) *error_key = key;
        return false;
    };
    const std::vector<std::pair<fs::path, std::string>> files = pack_files_of(entry);
    if (files.empty() || !valid_scheme_id(entry.id)) return fail("scheme.err_nothing_to_export");
    mz_zip_archive zip = {};
    if (!mz_zip_writer_init_heap(&zip, 0, 0)) return fail("scheme.err_export_write");
    bool ok = true;
    for (const auto& [path, name] : files) {
        std::string body;
        const std::uint64_t limit = name == "chars.tsv"     ? kCharsMaxBytes
                                    : name == "LICENSE.txt" ? kLicenseMaxBytes
                                                            : kSchemeJsonMaxBytes;
        if (!read_file(path, limit, &body)) {
            ok = false;
            break;
        }
        const std::string inner = entry.id + "/" + name;
        ok = mz_zip_writer_add_mem(&zip, inner.c_str(), body.data(), body.size(), MZ_DEFAULT_COMPRESSION) != 0;
        if (!ok) break;
    }
    void* data = nullptr;
    size_t size = 0;
    if (ok) ok = mz_zip_writer_finalize_heap_archive(&zip, &data, &size) != 0;
    mz_zip_writer_end(&zip);
    if (!ok) {
        if (data) mz_free(data);
        return fail("scheme.err_export_write");
    }
    // Written beside the target, then moved over it: a failed write leaves no half file.
    const fs::path target(zip_path);
    const fs::path temporary = target.wstring() + L".part";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
        ok = static_cast<bool>(out);
    }
    mz_free(data);
    if (ok) ok = MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE;
    if (!ok) {
        std::error_code error;
        fs::remove(temporary, error);
        return fail("scheme.err_export_write");
    }
    return true;
}

std::string default_ref(SchemeKind kind) {
    return kind == SchemeKind::kShuangpin ? "xiaohe_shuangpin" : "components";
}

DeleteResult delete_imported(const Entry& entry, const Places& places, const std::vector<std::string>& in_use,
                             const std::function<bool(const std::wstring&)>& recycle) {
    DeleteResult result;
    result.fallback = default_ref(entry.kind);
    if (entry.builtin) {
        result.error_key = "scheme.err_builtin_delete";
        return result;
    }
    // Only <schemes_root>\<kind>\<id>, a real folder (not a link).
    if (!valid_scheme_id(entry.id) || places.schemes_root.empty() ||
        entry.ref != std::string(kCustomSchemePrefix) + entry.id) {
        result.error_key = "scheme.err_delete";
        return result;
    }
    const fs::path expected = path_of(schemes::kind_folder(places.schemes_root, entry.kind)) / fs::u8path(entry.id);
    std::error_code error;
    if (path_of(entry.folder).lexically_normal() != expected.lexically_normal() ||
        !fs::is_directory(expected, error) || fs::is_symlink(fs::symlink_status(expected, error))) {
        result.error_key = "scheme.err_delete";
        return result;
    }
    unsigned long code = 0;
    const bool removed = recycle ? recycle(expected.wstring()) : recycle_path(expected.wstring(), &code);
    if (!removed) {
        result.error_key = "scheme.err_delete";
        return result;
    }
    result.ok = true;
    result.was_in_use = std::find(in_use.begin(), in_use.end(), entry.ref) != in_use.end();
    return result;
}

KeyMap key_map(const Entry& entry, const std::vector<std::string>& syllabary) {
    KeyMap map;
    if (entry.kind != SchemeKind::kShuangpin || entry.folder.empty()) {
        map.error = "scheme.err_not_found";
        return map;
    }
    std::string text, why;
    if (!read_scheme_json(entry.folder, &text, &why)) {
        map.error = why;
        return map;
    }
    SchemeParseOptions options;
    options.origin = entry.builtin ? SchemeOrigin::kBuiltin : SchemeOrigin::kImported;
    options.folder_id = entry.id;
    SchemeManifest manifest;
    SchemeReport report;
    if (!parse_scheme_manifest(text, options, &manifest, &report) || manifest.kind != SchemeKind::kShuangpin) {
        map.error = report.ok() ? std::string("scheme.err_field: kind") : first_error(report);
        return map;
    }
    ShuangpinCompileOptions compile;
    compile.origin = options.origin;
    ShuangpinCompiled compiled;
    if (syllabary.empty() || !compile_shuangpin(manifest.shuangpin, syllabary, compile, &compiled, &report)) {
        map.error = syllabary.empty() ? std::string("scheme.err_load_failed") : first_error(report);
        return map;
    }
    for (const char key : std::string(kKeyboardOrder)) {
        if (manifest.shuangpin.alphabet.find(key) == std::string::npos) continue;
        KeyCell cell;
        cell.key = key;
        map.keys.push_back(std::move(cell));
    }
    const auto cell_of = [&](char key) -> KeyCell* {
        for (KeyCell& cell : map.keys) {
            if (cell.key == key) return &cell;
        }
        return nullptr;
    };
    for (const auto& [syllable, codes] : compiled.codes) {
        if (codes.empty()) continue;
        const std::string initial = initial_of(syllable);
        if (initial.empty()) {
            map.zero_initials.emplace_back(syllable, codes);
            continue;
        }
        const std::string final = syllable.substr(initial.size());
        const std::string& code = codes.front();
        // A final starts with a vowel (or ü written v); "n", "ng", "hm" are typed as letters.
        if (code.size() != 2 || final.empty() || std::string("aeiouv").find(final[0]) == std::string::npos) continue;
        if (KeyCell* first = cell_of(code[0])) add_once(&first->initials, initial);
        if (KeyCell* second = cell_of(code[1])) add_once(&second->finals, final);
    }
    for (KeyCell& cell : map.keys) {
        std::sort(cell.initials.begin(), cell.initials.end());
        std::sort(cell.finals.begin(), cell.finals.end());
    }
    for (const auto& [syllable, codes] : manifest.shuangpin.syllables) map.exceptions.emplace_back(syllable, codes);
    map.single_key_codes = compiled.single_key_codes;
    map.erhua_key = compiled.erhua_key;
    map.ok = true;
    return map;
}

TableSummary table_summary(const Entry& entry, const Places& places, std::size_t samples) {
    TableSummary summary;
    AuxScheme slot = AuxScheme::kComponents;
    if (entry.kind != SchemeKind::kAuxCode || !parse_aux_scheme(entry.ref, &slot)) {
        summary.error = "scheme.err_not_found";
        return summary;
    }
    const std::shared_ptr<const AuxCodeTable> table = AuxCodeTable::load_scheme(entry.ref, places.aux);
    if (!table || table->failed()) {
        summary.error = table ? table->load_error() : std::string("scheme.err_load_failed");
        return summary;
    }
    summary.characters = table->size(slot);
    if (summary.characters == 0) {
        summary.error = "scheme.no_data";
        return summary;
    }
    const AuxFileStats& stats = table->stats(AuxCodeSource::kData);
    summary.lines_read = stats.chars;
    summary.skipped = stats.skipped;
    summary.max_code_len = table->max_code_length() ? table->max_code_length() : aux_code_max_length(slot);
    summary.common_total = std::size(kCommonCharacters);
    std::vector<char32_t> covered;
    for (const std::uint16_t c : kCommonCharacters) {
        if (!table->codes(c, slot).empty()) covered.push_back(c);
    }
    summary.common_covered = covered.size();
    // Spread over the list (the same ones each time for the same table).
    const std::size_t count = (std::min)(samples, covered.size());
    for (std::size_t i = 0; i < count; ++i) {
        const char32_t c = covered[i * covered.size() / count + (covered.size() / count) / 2];
        std::vector<std::string> codes;
        for (const std::string_view code : table->codes(c, slot)) codes.emplace_back(code);
        summary.samples.emplace_back(utf8_of(c), std::move(codes));
    }
    summary.ok = true;
    return summary;
}

}  // namespace scheme_manager
}  // namespace settings
}  // namespace cxxime
