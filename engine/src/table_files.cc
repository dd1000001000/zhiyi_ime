// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/table_files.h>

#include <algorithm>
#include <fstream>
#include <iterator>

#include <windows.h>

#include <cxxime/data_path.h>
#include <cxxime/dict.h>
#include <cxxime/dictionary_manifest.h>
#include <cxxime/mapped_file.h>
#include <cxxime/table_compiler.h>
#include <cxxime/table_keys.h>
#include <cxxime/table_source.h>
#include <cxxime/table_word_code.h>
#include <cxxime/table_words.h>
#include <cxxime/utf8_path.h>

namespace cxxime {

namespace {

constexpr char kTablesFolder[] = "tables";

bool is_hans_wubi(Language chinese, const std::string& method) {
    return chinese == Language::kHans && method == "wubi";
}

bool file_exists(const std::string& path) {
    const DWORD attributes = GetFileAttributesW(utf8_to_wide_path(path).c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

void make_folder(const std::string& path) { CreateDirectoryW(utf8_to_wide_path(path).c_str(), nullptr); }

std::string folder_of(const std::string& path) {
    const std::size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? std::string{} : path.substr(0, slash + 1);
}

bool read_json(const std::string& path, nlohmann::json* out) {
    std::ifstream file(utf8_to_wide_path(path), std::ios::binary);
    if (!file) return false;
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    *out = nlohmann::json::parse(text, nullptr, false);
    return out->is_object();
}

const ShapeTable* find_imported(const Config& config, Language chinese, const std::string& method) {
    const std::string_view id = table_id_of(method);
    for (const ShapeTable& table : config.input_methods.shape_tables) {
        if (table.id == id && table.lang == chinese) return &table;
    }
    return nullptr;
}

bool is_builtin_table(const DictionaryManifest& manifest, const std::string& id) {
    for (const char* part : {"dict", "index", "meta"}) {
        if (!manifest.find_role("table_" + id + "_" + part)) return false;
    }
    return true;
}

std::string role_path(const DictionaryManifest& manifest, const std::string& role) {
    const DictionaryManifestFile* file = manifest.find_role(role);
    return file ? file->absolute_path : std::string{};
}

bool short_code_first_of(const Config& config, Language chinese, const std::string& method) {
    return table_options(config.input_methods, chinese, method).short_code_first;
}

// Opens dict.bin + prefix index with the user files of the method.
bool open_dict(const std::string& dict_path, const std::string& index_path, Language chinese,
               const std::string& method, LoadedTable* out, std::string* error) {
    const TableUserFiles files = table_user_files(chinese, method);
    make_folder(user_data_path(kTablesFolder));
    auto dict = std::make_shared<Dict>(UserDictKind::WUBI);
    if (!dict->open_wubi_bundle(dict_path, user_data_path(files.user.c_str()), index_path)) {
        *error = "cannot open " + dict_path;
        return false;
    }
    if (!dict->load_candidate_preferences(user_data_path(files.learning.c_str())) ||
        !dict->load_manual_candidate_order(user_data_path(files.order.c_str())) ||
        !dict->load_disabled_system_entries(user_data_path(files.disabled.c_str()))) {
        *error = "cannot read the user files of " + method;
        return false;
    }
    out->dict = std::move(dict);
    out->traits.alphabet = std::string(out->dict->alphabet());
    out->traits.max_code_length = out->dict->max_code_length();
    return true;
}

// Key names and select keys from the table's .json.
void read_meta_traits(const nlohmann::json& meta, TableTraits* traits) {
    const auto names = meta.find("keynames");
    if (names != meta.end() && names->is_object()) {
        for (const auto& [key, name] : names->items()) {
            if (key.size() == 1 && name.is_string()) traits->key_names[key[0]] = name.get<std::string>();
        }
    }
    const auto select = meta.find("selkey");
    if (select != meta.end() && select->is_string()) traits->select_keys = select->get<std::string>();
    const auto extra = meta.find("extra_select_keys");
    if (extra != meta.end() && extra->is_object()) {
        for (const auto& [key, candidate] : extra->items()) {
            if (key.size() == 1 && candidate.is_number_integer()) traits->extra_select_keys[key[0]] = candidate.get<int>();
        }
    }
}

// Deletes <prefix>.dict.bin.old-* / .dict.idx.old-* (MappedFile::rename_away's copies) that are no
// longer mapped.
void remove_old_copies(const std::string& prefix) {
    const std::string folder = folder_of(prefix);
    WIN32_FIND_DATAW found;
    HANDLE search = FindFirstFileW(utf8_to_wide_path(prefix + ".dict.*.old-*").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) return;
    do {
        DeleteFileW((utf8_to_wide_path(folder) + found.cFileName).c_str());  // fails while mapped
    } while (FindNextFileW(search, &found));
    FindClose(search);
}

// The table's own words (造词), read now.
void attach_words(Language chinese, const std::string& method, const nlohmann::json& meta, Dict& dict) {
    auto words = std::make_shared<TableWords>(user_data_path(table_user_files(chinese, method).words.c_str()),
                                              table_words_encoder(method, meta));
    words->refresh(dict);
    dict.set_table_words(std::move(words));
}

}  // namespace

TableUserFiles table_user_files(Language chinese, const std::string& method) {
    if (method == "wubi") {
        const std::string suffix = chinese == Language::kHant ? "_wubi_hant.tsv" : "_wubi.tsv";
        return {"user" + suffix, "learning" + suffix, "candidate_order" + suffix, "disabled" + suffix,
                "words" + suffix};
    }
    const std::string prefix = std::string(kTablesFolder) + "\\" + std::string(table_id_of(method));
    return {prefix + ".user.tsv", prefix + ".learning.tsv", prefix + ".order.tsv", prefix + ".disabled.tsv",
            prefix + ".words.tsv"};
}

std::string imported_table_cache_prefix(const std::string& id) {
    const std::string folder = local_data_dir() + kTablesFolder;
    make_folder(folder);
    return folder + "\\" + id;
}

std::string imported_table_source_path(const std::string& relative) {
    if (relative.empty() || relative.find("..") != std::string::npos || relative.find(':') != std::string::npos ||
        relative.front() == '/' || relative.front() == '\\') {
        return {};
    }
    std::string path = relative;
    std::replace(path.begin(), path.end(), '/', '\\');
    return user_data_dir() + path;
}

bool imported_table_cache_current(const ShapeTable& table, bool short_code_first, nlohmann::json* meta) {
    const std::string prefix = imported_table_cache_prefix(table.id);
    const std::string source = imported_table_source_path(table.file);
    nlohmann::json read;
    if (source.empty() || !read_json(prefix + ".json", &read) || !file_exists(prefix + ".dict.bin") ||
        !file_exists(prefix + ".dict.idx")) {
        return false;
    }
    if (read.value("compiler_version", 0) != kTableCompilerVersion ||
        read.value("short_code_first", !short_code_first) != short_code_first) {
        return false;
    }
    // The sources it was compiled from, named from the folder of the table's file (Settings copies
    // them there, sub-folders kept).
    std::vector<std::string> paths;
    const auto source_info = read.find("source");
    if (source_info == read.end() || !source_info->is_object()) return false;
    const auto files = source_info->find("files");
    if (files == source_info->end() || !files->is_array() || files->empty()) return false;
    for (const auto& name : *files) {
        if (!name.is_string()) return false;
        paths.push_back(folder_of(source) + name.get<std::string>());
    }
    const std::string sha256 = table_sources_sha256(paths);
    if (sha256.empty() || read.value("source_sha256", std::string{}) != sha256) return false;
    if (meta) *meta = std::move(read);
    return true;
}

bool compile_imported_table(const ShapeTable& table, const Config& config, bool short_code_first,
                            nlohmann::json* meta, std::string* error) {
    const std::string path = imported_table_source_path(table.file);
    const std::string schema = table.schema.empty() ? std::string{} : imported_table_source_path(table.schema);
    if (path.empty() || (!table.schema.empty() && schema.empty())) {
        *error = "bad file name in shape_tables: " + table.file;
        return false;
    }
    TableSource source;
    const TableSourceResult read = read_table_source(path, schema, table_limits(config), &source);
    if (!read.ok()) {
        *error = std::string(table_source_error_name(read.error)) + " " + read.detail;
        return false;
    }
    TableCompileOptions options;
    options.id = table.id;
    options.name = table.name;
    options.lang = std::string(language_id(table.lang));
    options.short_code_first = short_code_first;
    // The files of the table opened now are mapped (a session may still type with it): they are
    // renamed out of the way, as dictionary reloads do, and the copies left by earlier rounds go.
    const std::string prefix = imported_table_cache_prefix(table.id);
    remove_old_copies(prefix);
    for (const char* suffix : {".dict.bin", ".dict.idx"}) {
        if (!MappedFile::rename_away(prefix + suffix)) {
            *error = "cannot replace " + prefix + suffix;
            return false;
        }
    }
    return compile_table(source, options, prefix, meta, error);
}

std::optional<TableEncoder> table_words_encoder(const std::string& method, const nlohmann::json& meta) {
    if (method == "wubi") return wubi86_encoder();
    const auto encoder = meta.find("encoder");
    return encoder == meta.end() ? std::nullopt : table_encoder_from_json(*encoder);
}

TableOptions table_file_options(const nlohmann::json& meta) {
    TableOptions options;
    options.max_code_len = meta.value("max_code_length", options.max_code_len);
    const auto from_file = meta.find("options_from_file");
    if (from_file != meta.end()) read_table_options(*from_file, options);
    normalize_table_options(options);
    return options;
}

std::string table_source_key(const Config& config, const DictionaryManifest& manifest, Language chinese,
                             const std::string& method) {
    if (!is_table_method(method) || is_hans_wubi(chinese, method)) return {};
    if (method == "wubi") {  // Traditional Wubi 86
        const std::string dict = role_path(manifest, "wubi_hant_dict");
        const std::string index = role_path(manifest, "wubi_hant_prefix_index");
        if (dict.empty() || index.empty()) return {};
        return "wubi_hant|" + manifest.generation + "|" + dict;
    }
    const std::string id(table_id_of(method));
    if (is_builtin_table(manifest, id)) {
        return "builtin|" + manifest.generation + "|" + role_path(manifest, "table_" + id + "_dict");
    }
    const ShapeTable* table = find_imported(config, chinese, method);
    if (!table) return {};
    return "imported|" + table->file + "|" + table->schema + "|" + table->sha256 + "|" +
           (short_code_first_of(config, chinese, method) ? "short" : "weight");
}

bool load_table(const Config& config, const DictionaryManifest& manifest, Language chinese,
                const std::string& method, LoadedTable* out, std::string* error) {
    std::string unused;
    if (!error) error = &unused;
    out->source_key = table_source_key(config, manifest, chinese, method);
    if (out->source_key.empty()) {
        *error = "no table for " + std::string(language_id(chinese)) + "/" + method;
        return false;
    }
    if (method == "wubi") {
        if (!open_dict(role_path(manifest, "wubi_hant_dict"), role_path(manifest, "wubi_hant_prefix_index"),
                       chinese, method, out, error)) {
            return false;
        }
        out->file_options = table_options(config.input_methods, chinese, method);
        attach_words(chinese, method, nlohmann::json::object(), *out->dict);
        return true;
    }
    const std::string id(table_id_of(method));
    nlohmann::json meta;
    if (is_builtin_table(manifest, id)) {
        if (!read_json(role_path(manifest, "table_" + id + "_meta"), &meta)) {
            *error = "cannot read the .json of " + method;
            return false;
        }
        if (!open_dict(role_path(manifest, "table_" + id + "_dict"), role_path(manifest, "table_" + id + "_index"),
                       chinese, method, out, error)) {
            return false;
        }
    } else {
        const ShapeTable& table = *find_imported(config, chinese, method);
        const bool short_code_first = short_code_first_of(config, chinese, method);
        const std::string prefix = imported_table_cache_prefix(table.id);
        const bool current = imported_table_cache_current(table, short_code_first, &meta);
        if (!current && !compile_imported_table(table, config, short_code_first, &meta, error)) return false;
        if (!open_dict(prefix + ".dict.bin", prefix + ".dict.idx", chinese, method, out, error)) {
            // A cache that looked current but does not open: compiled once more.
            if (!current || !compile_imported_table(table, config, short_code_first, &meta, error) ||
                !open_dict(prefix + ".dict.bin", prefix + ".dict.idx", chinese, method, out, error)) {
                return false;
            }
        }
    }
    read_meta_traits(meta, &out->traits);
    out->file_options = table_file_options(meta);
    attach_words(chinese, method, meta, *out->dict);
    return true;
}

Config table_method_config(const Config& base, Language chinese, const std::string& method,
                           const LoadedTable& table) {
    Config with_options = base;
    InputMethodsConfig& methods = with_options.input_methods;
    auto& tables = chinese == Language::kHant ? methods.hant_tables : methods.hans_tables;
    if (!is_hans_wubi(chinese, method) && tables.find(method) == tables.end()) tables[method] = table.file_options;
    Config c = method_config(with_options, chinese, method);
    apply_table_traits(c, table.traits);
    return c;
}

}  // namespace cxxime
