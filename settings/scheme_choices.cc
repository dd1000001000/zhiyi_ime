// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "scheme_choices.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>

#include <json.hpp>

#include <cxxime/aux_table_import.h>
#include <cxxime/candidate_store.h>
#include <cxxime/dict.h>
#include <cxxime/pinyin_scheme.h>
#include <cxxime/safe_zip.h>
#include <cxxime/scheme_chars.h>
#include <cxxime/shuangpin_compiler.h>
#include <cxxime/shuangpin_pack.h>
#include <cxxime/word_gap.h>

namespace cxxime {
namespace settings {
namespace schemes {
namespace {

namespace fs = std::filesystem;

// The built-in shuangpin schemes' labels, in built_in_pinyin_schemes() order after full pinyin.
const char* const kShuangpinLabels[] = {
    "general.shuangpin_microsoft", "general.shuangpin_xiaohe", "general.shuangpin_ziranma",
    "general.shuangpin_sogou", "general.shuangpin_abc", "general.shuangpin_shoudao",
};
// The built-in aux-code schemes (the column release and the packs) and "user" (aux_user.tsv).
const char* const kAuxIds[] = {"components", "wubi", "strokes", "user"};
const char* const kAuxLabels[] = {"advanced.aux_code_scheme_components", "advanced.aux_code_scheme_wubi",
                                  "advanced.aux_code_scheme_strokes", "advanced.aux_code_scheme_user"};

constexpr std::uint64_t kCharsMaxBytes = 64ull << 20;

fs::path path_of(const std::string& utf8) { return fs::u8path(utf8); }

bool read_file(const fs::path& path, std::uint64_t limit, std::string* out) {
    std::error_code error;
    const std::uintmax_t size = fs::file_size(path, error);
    if (error || size > limit) return false;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out->assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

// The imported packs of `kind`: (id, display name), those whose scheme.json reads without an error.
std::vector<std::pair<std::string, std::string>> imported_packs(SchemeKind kind, const std::string& schemes_root,
                                                                bool chinese) {
    std::vector<std::pair<std::string, std::string>> packs;
    if (schemes_root.empty()) return packs;
    const fs::path folder = path_of(kind_folder(schemes_root, kind));
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(folder, error)) {
        if (!entry.is_directory(error) || entry.is_symlink(error)) continue;
        const std::string id = entry.path().filename().u8string();
        if (!valid_scheme_id(id)) continue;  // ".staging-..." and anything else
        std::string text, why;
        if (!read_scheme_json(entry.path().u8string(), &text, &why)) continue;
        SchemeParseOptions options;
        options.folder_id = id;
        SchemeManifest manifest;
        SchemeReport report;
        if (!parse_scheme_manifest(text, options, &manifest, &report) || manifest.kind != kind) continue;
        packs.emplace_back(id, manifest.display_name(chinese));
    }
    std::sort(packs.begin(), packs.end(), [](const auto& a, const auto& b) {
        return a.second != b.second ? a.second < b.second : a.first < b.first;
    });
    return packs;
}

// A staging folder of our own under `parent` (created).
fs::path make_staging(const fs::path& parent) {
    static std::atomic<unsigned> counter{0};
    std::error_code error;
    fs::create_directories(parent, error);
    for (int attempt = 0; attempt < 100; ++attempt) {
        const fs::path folder = parent / (L".staging-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                                          std::to_wstring(GetTickCount64()) + L"-" + std::to_wstring(++counter));
        if (fs::create_directory(folder, error)) return folder;
    }
    return {};
}

void remove_own(const fs::path& folder) {
    if (folder.empty()) return;
    std::error_code error;
    fs::remove_all(folder, error);
}

ImportResult fail(ImportResult result, std::string key, std::vector<std::string> args = {}) {
    result.ok = false;
    result.error_key = std::move(key);
    result.error_args = std::move(args);
    return result;
}

bool is_pack_file(const std::string& name) {
    return name == "scheme.json" || name == "chars.tsv" || name == "LICENSE.txt";
}

// "Moqi Pack.zip" -> "moqi-pack": an id for a scheme.json without one; empty if none fits.
std::string id_from_file_name(const std::wstring& zip_path) {
    std::string stem = fs::path(zip_path).stem().u8string();
    std::string id;
    for (const char c : stem) {
        if (c >= 'A' && c <= 'Z') id += static_cast<char>(c - 'A' + 'a');
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-') id += c;
        else if (c == ' ') id += '-';
    }
    while (!id.empty() && (id.back() == '.' || id.back() == '-')) id.pop_back();
    return valid_scheme_id(id) ? id : std::string();
}

// The first `max_chars` characters of UTF-8 `text`.
std::string utf8_prefix(const std::string& text, std::size_t max_chars) {
    std::size_t at = 0;
    for (std::size_t chars = 0; at < text.size() && chars < max_chars; ++chars) {
        ++at;
        while (at < text.size() && (static_cast<unsigned char>(text[at]) & 0xC0) == 0x80) ++at;
    }
    return text.substr(0, at);
}

// scheme.json for a pack imported under `id` (kRename): its id changed and its names marked
// " (<number>)", cut to the format's limits (name 40, name_en 80 characters). Keys keep their order.
bool renamed_manifest(const std::string& text, const std::string& id, std::string* out) {
    nlohmann::ordered_json root = nlohmann::ordered_json::parse(text, nullptr, false);
    if (root.is_discarded() || !root.is_object()) return false;
    const std::string mark = " (" + id.substr(id.rfind('-') + 1) + ")";
    root["id"] = id;
    const std::pair<const char*, std::size_t> names[] = {{"name", 40}, {"name_en", 80}};
    for (const auto& [key, limit] : names) {
        const auto it = root.find(key);
        if (it == root.end() || !it->is_string()) continue;
        *it = utf8_prefix(it->get<std::string>(), limit - utf8_length(mark)) + mark;
    }
    *out = root.dump(2) + "\n";
    return true;
}

}  // namespace

std::string free_id(const std::string& schemes_root, SchemeKind kind, const std::string& id) {
    const fs::path folder = path_of(kind_folder(schemes_root, kind));
    for (int number = 2; number <= 99; ++number) {
        const std::string suffix = "-" + std::to_string(number);
        std::string base = id.substr(0, std::min(id.size(), 64 - suffix.size()));
        while (!base.empty() && (base.back() == '.' || base.back() == '-')) base.pop_back();
        const std::string candidate = base + suffix;
        std::error_code error;
        if (valid_scheme_id(candidate) && !fs::exists(folder / fs::u8path(candidate), error)) return candidate;
    }
    return {};
}

std::string kind_folder(const std::string& schemes_root, SchemeKind kind) {
    return (path_of(schemes_root) / (kind == SchemeKind::kShuangpin ? L"shuangpin" : L"aux_code")).u8string();
}

std::vector<Choice> list_choices(SchemeKind kind, const std::string& configured, const std::string& schemes_root,
                                 bool chinese) {
    std::vector<Choice> choices;
    if (kind == SchemeKind::kShuangpin) {
        std::size_t label = 0;
        for (const PinyinSchemeDescriptor& scheme : built_in_pinyin_schemes()) {
            if (scheme.kind != PinyinSchemeKind::kShuangpin || label >= std::size(kShuangpinLabels)) continue;
            Choice choice;
            choice.ref = scheme.id;
            choice.label_key = kShuangpinLabels[label++];
            choices.push_back(std::move(choice));
        }
    } else {
        for (std::size_t i = 0; i < std::size(kAuxIds); ++i) {
            Choice choice;
            choice.ref = kAuxIds[i];
            choice.label_key = kAuxLabels[i];
            choices.push_back(std::move(choice));
        }
    }
    for (auto& [id, name] : imported_packs(kind, schemes_root, chinese)) {
        Choice choice;
        choice.ref = "custom:" + id;
        choice.name = std::move(name);
        choice.imported = true;
        choices.push_back(std::move(choice));
    }
    if (!configured.empty() && index_of(choices, configured) < 0) {
        Choice choice;
        choice.ref = configured;
        SchemeRef ref;
        choice.name = parse_scheme_ref(configured, &ref) ? ref.id : configured;
        choice.missing = true;
        choices.push_back(std::move(choice));
    }
    return choices;
}

int index_of(const std::vector<Choice>& choices, const std::string& value) {
    for (std::size_t i = 0; i < choices.size(); ++i) {
        if (choices[i].ref == value) return static_cast<int>(i);
    }
    return -1;
}

std::string value_at(const std::vector<Choice>& choices, int index, const std::string& configured) {
    return index >= 0 && index < static_cast<int>(choices.size()) ? choices[static_cast<std::size_t>(index)].ref
                                                                  : configured;
}

AuxReadings load_aux_readings(const std::string& dict_path, const std::string& shuangpin_root,
                              const std::vector<std::string>& syllabary) {
    AuxReadings readings;
    Dict dict(UserDictKind::PINYIN);
    if (dict.open_dict(dict_path)) {
        const CandidateStoreView store = dict.candidate_store();
        for (std::uint32_t i = 0; i < store.entry_count; ++i) {
            const CandidateStoreEntry& e = store.entries[i];
            if (e.text_len > 4 || !candidate_store_range_inside(e.text_offset, e.text_len, store.string_size) ||
                !candidate_store_range_inside(e.syllable_ids_offset, e.syllable_ids_len, store.string_size)) {
                continue;
            }
            const std::string_view text(store.strings + e.text_offset, e.text_len);
            std::size_t at = 0;
            const char32_t character = text.empty() ? 0 : utf8_code_point_at(text, &at);
            if (at != text.size() || !is_aux_han(character)) continue;
            readings.syllables[character].emplace_back(store.strings + e.syllable_ids_offset, e.syllable_ids_len);
        }
    }
    std::size_t label = 0;
    for (const PinyinSchemeDescriptor& scheme : built_in_pinyin_schemes()) {
        if (scheme.kind != PinyinSchemeKind::kShuangpin || label >= std::size(kShuangpinLabels)) continue;
        const char* const key = kShuangpinLabels[label++];
        std::string text, why;
        SchemeManifest manifest;
        SchemeReport report;
        ShuangpinCompiled compiled;
        SchemeParseOptions options;
        options.folder_id = scheme.id;
        if (!read_scheme_json((path_of(shuangpin_root) / path_of(scheme.id)).u8string(), &text, &why) ||
            !parse_scheme_manifest(text, options, &manifest, &report) ||
            !compile_shuangpin(manifest.shuangpin, syllabary, {}, &compiled, &report)) {
            continue;
        }
        readings.shuangpin.emplace_back(key, std::move(compiled.codes));
    }
    return readings;
}

ImportResult import_zip(const std::wstring& zip_path, const std::string& schemes_root,
                        const std::vector<std::string>& syllabary, Collision collision,
                        const std::function<bool(const std::wstring&)>& remove_old, int column,
                        double max_bad_ratio, const std::function<AuxReadings()>& readings) {
    ImportResult result;
    if (schemes_root.empty()) return fail(std::move(result), "scheme.err_not_package");
    const fs::path root = path_of(schemes_root);
    const fs::path staging = make_staging(root);
    if (staging.empty()) return fail(std::move(result), "scheme.err_disk");
    struct Cleanup {
        fs::path folder;
        ~Cleanup() { remove_own(folder); }
    } cleanup{staging};

    // Not a zip: a plain aux-code table (issue #91), turned into scheme.json + chars.tsv in the staging folder.
    char magic[2] = {};
    std::ifstream(fs::path(zip_path), std::ios::binary).read(magic, 2);
    std::wstring extension = fs::path(zip_path).extension().wstring();
    for (wchar_t& c : extension) c = static_cast<wchar_t>(towlower(c));
    if ((magic[0] != 'P' || magic[1] != 'K') && extension != L".zip") {
        std::error_code size_error;
        const std::uintmax_t size = fs::file_size(fs::path(zip_path), size_error);
        if (!size_error && size > kCharsMaxBytes) {
            return fail(std::move(result), "scheme.err_too_big", {std::to_string(size >> 20) + " MB", "64 MB"});
        }
        std::string bytes;
        if (size_error || !read_file(fs::path(zip_path), kCharsMaxBytes, &bytes)) {
            return fail(std::move(result), "aux_import.err_read", {fs::path(zip_path).filename().u8string()});
        }
        const std::string file_name = fs::path(zip_path).filename().u8string();
        const AuxTableImport table = convert_aux_table(bytes, file_name, column, max_bad_ratio,
                                                       readings ? readings() : AuxReadings{});
        result.kind = SchemeKind::kAuxCode;
        result.converted = true;
        result.columns = table.columns;
        result.needs_column = table.needs_column;
        result.format = table.format;
        result.encoding = table.encoding;
        result.chars = table.chars;
        result.skipped = table.skipped;
        result.skipped_examples = table.skipped_examples;
        result.dropped = table.dropped;
        result.dropped_examples = table.dropped_examples;
        result.reading = table.reading;
        result.no_aux = table.no_aux;
        if (table.needs_column) return fail(std::move(result), {});
        if (!table.ok) return fail(std::move(result), table.error_key, table.error_args);
        if (table.over_limit > 0) {
            result.report.warning("scheme.warn_codes_dropped",
                                  {std::to_string(table.over_limit), std::to_string(AuxCharsLimits{}.max_codes_per_char)},
                                  "chars.tsv");
        }
        std::ofstream json(staging / L"scheme.json", std::ios::binary);
        json << table.scheme_json;
        std::ofstream chars(staging / L"chars.tsv", std::ios::binary);
        chars << table.chars_tsv;
        json.close();
        chars.close();
        if (!json || !chars) return fail(std::move(result), "scheme.err_disk");
    } else {
        ZipLimits limits;
        limits.max_entries = 50;
        limits.max_total_bytes = kCharsMaxBytes + (4u << 20);
        limits.max_archive_bytes = limits.max_total_bytes;
        ZipError zip_error;
        if (!extract_zip_safely(zip_path, staging.wstring(), limits, &zip_error)) {
            return fail(std::move(result), "scheme.err_zip", {zip_error.zh.empty() ? zip_error.en : zip_error.zh});
        }
    }

    // The pack: at the root, or in its one folder (as skins are packed).
    std::error_code error;
    fs::path pack = staging;
    std::string folder_id;
    if (!fs::exists(staging / L"scheme.json", error)) {
        std::vector<fs::path> folders;
        bool files_at_root = false;
        for (const auto& entry : fs::directory_iterator(staging, error)) {
            if (entry.is_directory(error)) folders.push_back(entry.path());
            else files_at_root = true;
        }
        if (!files_at_root && folders.size() == 1 && fs::exists(folders[0] / L"scheme.json", error)) {
            pack = folders[0];
            folder_id = pack.filename().u8string();
        }
    }
    const auto has = [&](const wchar_t* name) { return fs::exists(pack / name, error) || fs::exists(staging / name, error); };
    if (!fs::exists(pack / L"scheme.json", error)) {
        if (has(L"skin.json")) return fail(std::move(result), "scheme.err_is_skin");
        // Zhiyi's offline packages (update.h): the language pack, voice models, the translator. The old aux-code
        // data package (auxcode.json) is gone: aux codes come as scheme packs.
        if (has(L"glossary.json") || has(L"voice.json") || has(L"manifest.json")) {
            return fail(std::move(result), "scheme.err_is_offline_pack");
        }
        return fail(std::move(result), "scheme.err_not_package");
    }
    for (const auto& entry : fs::recursive_directory_iterator(pack, error)) {
        if (entry.is_directory(error)) continue;
        const fs::path relative = entry.path().lexically_relative(pack);
        const std::string name = relative.generic_u8string();
        if (!is_pack_file(name) && name != ".report.json") result.ignored_files.push_back(name);
    }
    std::sort(result.ignored_files.begin(), result.ignored_files.end());

    std::string text, why;
    if (!read_scheme_json(pack.u8string(), &text, &why)) {
        const std::size_t colon = why.find(':');
        return fail(std::move(result), why.substr(0, colon), {colon == std::string::npos ? "" : why.substr(colon + 2)});
    }
    SchemeParseOptions options;
    options.origin = SchemeOrigin::kImported;
    options.fallback_id = valid_scheme_id(folder_id) ? folder_id : id_from_file_name(zip_path);
    SchemeManifest manifest;
    if (!parse_scheme_manifest(text, options, &manifest, &result.report)) return fail(std::move(result), {});
    result.kind = manifest.kind;
    result.id = manifest.id;
    if (!valid_scheme_id(result.id)) return fail(std::move(result), "scheme.err_field", {"id", result.id});

    if (manifest.kind == SchemeKind::kShuangpin) {
        // The IME's own compiler (the same as the server's), when the syllables are known.
        if (!syllabary.empty()) {
            ShuangpinCompileOptions compile;
            compile.origin = SchemeOrigin::kImported;
            ShuangpinCompiled compiled;
            if (!compile_shuangpin(manifest.shuangpin, syllabary, compile, &compiled, &result.report)) {
                return fail(std::move(result), {});
            }
        }
    } else {
        std::string chars;
        const fs::path data = pack / fs::u8path(manifest.aux_code.data);
        if (manifest.aux_code.data != "chars.tsv" || !read_file(data, kCharsMaxBytes, &chars)) {
            result.report.error("scheme.err_no_rows", {}, manifest.aux_code.data);
            return fail(std::move(result), {});
        }
        AuxCharsTable table;
        if (!check_aux_data_hash(chars, manifest.aux_code, SchemeOrigin::kImported, &result.report) ||
            !read_aux_chars(chars, manifest.aux_code, AuxCharsKind::kData, &table, &result.report)) {
            return fail(std::move(result), {});
        }
    }

    // Into <root>\<kind>\<id>: the pack's files only, staged beside it, then renamed in.
    const fs::path kind_dir = path_of(kind_folder(schemes_root, manifest.kind));
    fs::create_directories(kind_dir, error);
    fs::path target = kind_dir / fs::u8path(result.id);
    bool exists = fs::exists(target, error);
    if (exists && collision == Collision::kFail) {
        result.id_taken = true;
        return fail(std::move(result), "scheme.import_exists", {result.id});
    }
    std::string renamed_json;
    if (exists && collision == Collision::kRename) {
        const std::string id = free_id(schemes_root, manifest.kind, result.id);
        if (id.empty() || !renamed_manifest(text, id, &renamed_json)) {
            return fail(std::move(result), "scheme.err_id_taken", {result.id});
        }
        result.id = id;
        result.renamed = true;
        target = kind_dir / fs::u8path(id);
        exists = false;
    }
    const fs::path ready = make_staging(kind_dir);
    if (ready.empty()) return fail(std::move(result), "scheme.err_disk");
    struct Cleanup2 {
        fs::path folder;
        ~Cleanup2() { remove_own(folder); }
    } cleanup_ready{ready};
    for (const wchar_t* name : {L"scheme.json", L"chars.tsv", L"LICENSE.txt"}) {
        if (manifest.kind == SchemeKind::kShuangpin && std::wstring(name) == L"chars.tsv") continue;
        if (!fs::exists(pack / name, error)) continue;
        if (result.renamed && std::wstring(name) == L"scheme.json") {
            std::ofstream out(ready / name, std::ios::binary);
            out << renamed_json;
            if (!out) return fail(std::move(result), "scheme.err_disk");
            continue;
        }
        fs::copy_file(pack / name, ready / name, error);
        if (error) return fail(std::move(result), "scheme.err_disk");
    }
    if (exists) {
        // Replaced: the old pack goes to the Recycle Bin (never deleted for good).
        unsigned long code = 0;
        const bool removed = remove_old ? remove_old(target.wstring()) : recycle_path(target.wstring(), &code);
        if (!removed) return fail(std::move(result), "scheme.err_disk");
        result.replaced = true;
    }
    if (!MoveFileExW(ready.c_str(), target.c_str(), 0)) return fail(std::move(result), "scheme.err_disk");
    cleanup_ready.folder.clear();
    result.ok = true;
    return result;
}

}  // namespace schemes
}  // namespace settings
}  // namespace cxxime
