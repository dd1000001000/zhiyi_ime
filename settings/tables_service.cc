// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "tables_service.h"

#include <windows.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>
#include <utility>

#include <cxxime/data_path.h>
#include <cxxime/dict.h>
#include <cxxime/dictionary_manifest.h>
#include <cxxime/mapped_file.h>
#include <cxxime/safe_zip.h>
#include <cxxime/table_compiler.h>
#include <cxxime/table_files.h>
#include <cxxime/utf8_path.h>

#include "input_view_model.h"
#include "settings_view_model.h"

namespace cxxime {
namespace settings {
namespace tables {

namespace {

namespace fs = std::filesystem;

// Names the page never shows (SHAPE_DESIGN §2): a commercial scheme's, in its spellings (UTF-8
// bytes, so the name itself appears nowhere), lower case for Latin.
const char* const kBlockedNames[] = {"\xE5\x98\xB8\xE8\x9D\xA6\xE7\xB1\xB3", "\xE5\x91\x92\xE8\x99\xBE\xE7\xB1\xB3",
                                     "\xE5\x98\xB8\xE8\x99\xBE\xE7\xB1\xB3", "\xE7\x84\xA1\xE8\x9D\xA6\xE7\xB1\xB3",
                                     "\xE6\x97\xA0\xE8\x99\xBE\xE7\xB1\xB3", "boshiamy"};

// Free keys for temporary pinyin when ` is a code key (impl_shape.md §2.1, row 12).
constexpr char kLookupKeys[] = "`';[]/";

std::string with_slash(std::string dir) {
    if (!dir.empty() && dir.back() != '\\' && dir.back() != '/') dir += '\\';
    return dir;
}

std::string file_name(const std::string& path) {
    const std::size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string lower(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return text;
}

bool exists(const std::string& path) {
    std::error_code error;
    return fs::exists(utf8_fs_path(path), error);
}

void remove_tree(const std::string& path) {
    std::error_code error;
    fs::remove_all(utf8_fs_path(path), error);
}

// The compiled files of `id` out of the way. zhiyi-server may have .dict.bin / .dict.idx mapped
// (a table in use): a mapped file cannot be deleted or replaced, only renamed, so they are renamed
// aside as the server's own recompile does (table_files.cc compile_imported_table).
bool clear_compiled(const Places& places, const std::string& id) {
    const std::string prefix = cache_prefix(places, id);
    DeleteFileW(utf8_to_wide_path(prefix + ".json").c_str());
    return MappedFile::rename_away(prefix + ".dict.bin") && MappedFile::rename_away(prefix + ".dict.idx");
}

// Copies the read files into `folder` (made); the copies' paths, or false. A file in a sub-folder of
// the first file's folder keeps that sub-folder (a Rime import_tables "flypy/flypy.primary"), so the
// copy reads as the original does.
bool copy_sources(const std::vector<std::string>& files, const std::string& folder, std::vector<std::string>* copied) {
    for (const std::string& file : files) {
        const std::string target = folder + table_source_relative_path(files.front(), file);
        std::error_code error;
        fs::create_directories(utf8_fs_path(target).parent_path(), error);
        if (error) return false;
        if (!CopyFileW(utf8_to_wide_path(file).c_str(), utf8_to_wide_path(target).c_str(), TRUE)) return false;
        copied->push_back(target);
    }
    return true;
}

std::string schema_name(const std::vector<std::string>& files) {
    for (const std::string& file : files) {
        const std::string name = file_name(file);
        const std::string tail = ".schema.yaml";
        if (name.size() > tail.size() && lower(name).compare(name.size() - tail.size(), tail.size(), tail) == 0) {
            return name;
        }
    }
    return {};
}

std::string fill(std::string text, const std::string& value) {
    const std::size_t mark = text.find("{0}");
    if (mark != std::string::npos) text.replace(mark, 3, value);
    return text;
}

LanguageList& list_of(InputMethodsConfig& m, Language language) {
    return language == Language::kHant ? m.hant : m.hans;
}

std::map<std::string, TableOptions>& options_of(InputMethodsConfig& m, Language language) {
    return language == Language::kHant ? m.hant_tables : m.hans_tables;
}

bool write_file(const std::string& path, const std::string& bytes) {
    std::error_code error;
    fs::create_directories(utf8_fs_path(path).parent_path(), error);
    const std::string temporary = path + ".tmp";
    {
        std::ofstream out(utf8_fs_path(temporary), std::ios::binary | std::ios::trunc);
        if (!out || !out.write(bytes.data(), static_cast<std::streamsize>(bytes.size())) || !out.flush()) return false;
    }
    return MoveFileExW(utf8_to_wide_path(temporary).c_str(), utf8_to_wide_path(path).c_str(),
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

bool good_text(const std::string& text) {
    return !text.empty() && text.size() <= kTableMaxTextBytes && text.find_first_of("\t\r\n") == std::string::npos;
}

}  // namespace

Places default_places() {
    return {user_data_dir(), with_slash(local_data_dir()) + "tables"};
}

namespace {
std::optional<Places> g_test_places;
}  // namespace

Places current_places() {
    return g_test_places ? *g_test_places : default_places();
}

void set_places_for_test(const Places* places) {
    if (places) g_test_places = *places;
    else g_test_places.reset();
}

std::string table_folder(const Places& places, const std::string& id) {
    return with_slash(places.user_dir) + "tables\\" + id + "\\";
}

std::string source_folder(const Places& places, const std::string& id) {
    return table_folder(places, id) + "source\\";
}

std::string cache_prefix(const Places& places, const std::string& id) {
    return with_slash(places.cache_dir) + id;
}

std::string words_path(const Places& places, Language language, const std::string& method) {
    if (language == Language::kEnglish) return {};
    if (method == "wubi") return with_slash(places.user_dir) + (language == Language::kHant ? "words_wubi_hant.tsv" : "words_wubi.tsv");
    const std::string id(table_id_of(method));
    return id.empty() ? std::string() : with_slash(places.user_dir) + "tables\\" + id + ".words.tsv";
}

// ---------------------------------------------------------------- import

Inspection inspect(const std::string& path, const TableLimits& limits) {
    Inspection inspection;
    inspection.path = path;
    inspection.result = read_table_source(path, "", limits, &inspection.source);
    return inspection;
}

nlohmann::json preview_json(const Inspection& inspection) {
    if (!inspection.result.ok()) {
        nlohmann::json refused = skipped_json(inspection);
        refused["error"] = {{"code", table_source_error_name(inspection.result.error)},
                            {"detail", inspection.result.detail}};
        return refused;
    }
    const TableSource& source = inspection.source;
    nlohmann::json head = nlohmann::json::array();
    for (std::size_t i = 0; i < source.entries.size() && head.size() < 6; ++i) {
        head.push_back(source.entries[i].code + "\t" + source.entries[i].text);
    }
    nlohmann::json extra_select = nlohmann::json::array();  // [[";", 2], ["'", 3]]
    for (const auto& [key, candidate] : source.extra_select_keys) extra_select.push_back({std::string(1, key), candidate});
    const TableScriptGuess guess = guess_table_script(source.entries);
    nlohmann::json preview = {
        {"format", table_format_name(source.format)},
        {"encoding", text_encoding_name(source.encoding)},
        {"alphabet", source.alphabet},
        {"maxCodeLen", source.max_code_length},
        {"entries", source.entries.size()},
        {"selkey", source.select_keys},
        {"extraSelect", extra_select},
        {"name", blocked_name(source.name) ? std::string() : fit_name(source.name)},
        {"hasRule", source.encoder.has_value()},
        {"headLines", head},
        {"scriptGuess", {{"lang", guess.lang},
                         {"percent", guess.lang == "zh_hant" ? guess.hant_percent : guess.hans_percent}}}};
    preview.update(skipped_json(inspection));
    return preview;
}

nlohmann::json skipped_json(const Inspection& inspection) {
    const TableSourceError error = inspection.result.error;
    if (error != TableSourceError::kNone && error != TableSourceError::kTooManyBadLines &&
        error != TableSourceError::kCodeTooLong && error != TableSourceError::kUnreadable) {
        return nlohmann::json::object();
    }
    const TableSource& source = inspection.source;
    nlohmann::json bad = nlohmann::json::array();
    for (const TableBadLine& line : source.bad_lines) {
        bad.push_back({{"file", line.file}, {"line", line.line}, {"reason", line.reason}});
    }
    nlohmann::json warnings = nlohmann::json::array();  // [{code, count}]: how many lines it is about
    const auto warn = [&](const char* code, std::size_t count) {
        if (count > 0) warnings.push_back({{"code", code}, {"count", count}});
    };
    warn("use_preset_vocabulary", source.use_preset_vocabulary ? 1 : 0);
    warn("lowered_codes", source.lowered_codes);
    warn("uncoded_rows", source.uncoded_rows);
    warn("outside_rows", source.outside_rows);
    warn("command_rows", source.command_rows);
    warn("punctuation_rows", source.punctuation_rows);
    warn("lookup_rows", source.lookup_rows);
    warn("extra_columns", source.extra_column_rows);
    warn("algebra", source.algebra_skipped ? 1 : 0);
    return {{"badLines", {{"count", source.bad_line_count}, {"first", bad}}},
            {"unreadableLines", source.unreadable_lines},
            {"warnings", warnings}};
}

std::string fit_name(std::string name) {
    if (name.size() <= input::kMaxTableNameBytes) return name;
    std::size_t end = input::kMaxTableNameBytes;
    while (end > 0 && (static_cast<unsigned char>(name[end]) & 0xC0) == 0x80) --end;  // inside a character
    name.resize(end);
    return name;
}

bool blocked_name(const std::string& name) {
    const std::string text = lower(name);
    for (const char* blocked : kBlockedNames) {
        if (text.find(blocked) != std::string::npos) return true;
    }
    return false;
}

Imported import_table(const Places& places, const Inspection& inspection, Language language, const std::string& name,
                      const std::string& default_name, int number, const std::vector<std::string>& taken) {
    Imported out;
    if (!inspection.result.ok()) {
        out.error = table_source_error_name(inspection.result.error);
        out.detail = inspection.result.detail;
        return out;
    }
    // Ids in use: the config's and the folders already under tables\ (a table being deleted, Wubi's).
    std::vector<std::string> ids = taken;
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(utf8_fs_path(with_slash(places.user_dir) + "tables"), error)) {
        const std::string name = wide_to_utf8_path(entry.path().filename().wstring());
        ids.push_back(name.substr(0, name.find('.')));  // <id>\ and <id>.user.tsv alike
    }
    const std::string id = make_table_id(file_name(inspection.path), ids);
    const std::string folder = table_folder(places, id);
    std::vector<std::string> copied;
    if (!copy_sources(inspection.source.files, source_folder(places, id), &copied)) {
        remove_tree(folder);
        out.error = "copy";
        return out;
    }
    std::string chosen = name;
    if (chosen.empty() && !blocked_name(inspection.source.name)) chosen = inspection.source.name;
    if (chosen.empty()) {  // the file's name without its extension (fcitx5_字词.txt: fcitx5_字词)
        const std::string file = file_name(inspection.path);
        chosen = file.substr(0, file.find('.'));
        if (blocked_name(chosen)) chosen.clear();
    }
    if (chosen.empty()) chosen = fill(default_name, std::to_string(number));
    chosen = fit_name(std::move(chosen));

    TableCompileOptions options;
    options.id = id;
    options.name = chosen;
    options.lang = std::string(language_id(language));
    nlohmann::json meta;
    std::string compile_error;
    fs::create_directories(utf8_fs_path(places.cache_dir), error);
    if (!clear_compiled(places, id) ||  // a table deleted while still in use left its files
        !compile_table(inspection.source, options, cache_prefix(places, id), &meta, &compile_error)) {
        remove_tree(folder);
        clear_compiled(places, id);
        out.error = "compile";
        out.detail = compile_error;
        return out;
    }
    out.ok = true;
    out.table.id = id;
    out.table.name = chosen;
    out.table.lang = language;
    out.table.file = "tables/" + id + "/source/" + file_name(copied.front());
    const std::string schema = schema_name(copied);
    if (!schema.empty()) out.table.schema = "tables/" + id + "/source/" + schema;
    out.table.entries = meta.value("entries", static_cast<std::int64_t>(0));
    out.table.sha256 = table_sources_sha256(copied);
    out.options = file_options(meta);
    return out;
}

Imported reimport_table(const Places& places, const ShapeTable& old, const Inspection& inspection,
                        bool short_code_first, const std::function<bool(const std::wstring&)>& recycle) {
    Imported out;
    if (!inspection.result.ok()) {
        out.error = table_source_error_name(inspection.result.error);
        out.detail = inspection.result.detail;
        return out;
    }
    const std::string folder = table_folder(places, old.id);
    std::error_code error;
    const std::string fresh = folder + "source.new\\";
    remove_tree(fresh);
    std::vector<std::string> copied;
    if (!copy_sources(inspection.source.files, fresh, &copied)) {
        remove_tree(fresh);
        out.error = "copy";
        return out;
    }
    const nlohmann::json old_meta = read_meta(places, old.id);
    if (old_meta.is_object()) out.old_max_code_len = file_options(old_meta).max_code_len;
    TableCompileOptions options;
    options.id = old.id;
    options.name = old.name;
    options.lang = std::string(language_id(old.lang));
    options.short_code_first = short_code_first;
    nlohmann::json meta;
    std::string compile_error;
    fs::create_directories(utf8_fs_path(places.cache_dir), error);
    // The table may be in use (its files mapped by zhiyi-server); when the compile fails, the
    // server compiles the old source again on its next load.
    if (!clear_compiled(places, old.id) ||
        !compile_table(inspection.source, options, cache_prefix(places, old.id), &meta, &compile_error)) {
        remove_tree(fresh);
        out.error = "compile";
        out.detail = compile_error;
        return out;
    }
    // The old files go to the Recycle Bin, the new ones take their place.
    const std::string current = folder + "source";
    if (exists(current)) {
        const std::wstring wide_current = utf8_to_wide_path(current);
        const bool moved = recycle ? recycle(wide_current) : recycle_path(wide_current);
        if (!moved) {
            remove_tree(fresh);
            out.error = "recycle";
            return out;
        }
    }
    std::string fresh_folder = fresh;
    fresh_folder.pop_back();
    if (!MoveFileExW(utf8_to_wide_path(fresh_folder).c_str(), utf8_to_wide_path(current).c_str(), 0)) {
        out.error = "copy";
        return out;
    }
    std::vector<std::string> kept;
    for (const std::string& path : copied) kept.push_back(current + "\\" + path.substr(fresh.size()));  // sub-folders too
    out.ok = true;
    out.table = old;
    out.table.file = "tables/" + old.id + "/source/" + file_name(kept.front());
    const std::string schema = schema_name(kept);
    out.table.schema = schema.empty() ? std::string() : "tables/" + old.id + "/source/" + schema;
    out.table.entries = meta.value("entries", static_cast<std::int64_t>(0));
    out.table.sha256 = table_sources_sha256(kept);
    out.options = file_options(meta);
    return out;
}

TableOptions file_options(const nlohmann::json& meta) {
    if (!meta.is_object()) return TableOptions{};
    TableOptions options = table_file_options(meta);
    const std::string alphabet = meta.value("alphabet", std::string());
    options.pinyin_lookup = false;
    for (const char key : std::string(kLookupKeys)) {
        if (alphabet.find(key) == std::string::npos) {
            options.pinyin_lookup = true;
            options.pinyin_lookup_key = std::string(1, key);
            break;
        }
    }
    if (!options.pinyin_lookup) options.pinyin_lookup_key = "`";
    return options;
}

nlohmann::json read_meta(const Places& places, const std::string& id) {
    std::string text;
    if (!read_text_file_utf8(cache_prefix(places, id) + ".json", &text)) return nullptr;
    nlohmann::json meta = nlohmann::json::parse(text, nullptr, false);
    return meta.is_object() ? meta : nlohmann::json(nullptr);
}

// ---------------------------------------------------------------- the config

void add_table(Config& config, const Imported& imported) {
    InputMethodsConfig& m = config.input_methods;
    const std::string method = "table:" + imported.table.id;
    m.shape_tables.push_back(imported.table);
    options_of(m, imported.table.lang)[method] = imported.options;
    LanguageList& list = list_of(m, imported.table.lang);
    list.order.push_back(method);
    list.methods.push_back(method);
    m.in_user_file = true;
    normalize_languages(m);
    flat_from_input_methods(config);
}

bool update_table(Config& config, const Imported& imported) {
    InputMethodsConfig& m = config.input_methods;
    for (ShapeTable& shape : m.shape_tables) {
        if (shape.id != imported.table.id) continue;
        shape.file = imported.table.file;
        shape.schema = imported.table.schema;
        shape.entries = imported.table.entries;
        shape.sha256 = imported.table.sha256;
        auto& options = options_of(m, shape.lang);
        const auto own = options.find("table:" + shape.id);
        // Never changed by the user: the new file's longer codes can be typed to the end.
        if (own != options.end() && own->second.max_code_len == imported.old_max_code_len) {
            own->second.max_code_len = imported.options.max_code_len;
        }
        m.in_user_file = true;
        return true;
    }
    return false;
}

bool rename_table(Config& config, const std::string& id, const std::string& name) {
    if (name.empty() || name.size() > input::kMaxTableNameBytes || name.find_first_of("\t\r\n") != std::string::npos) {
        return false;
    }
    for (ShapeTable& shape : config.input_methods.shape_tables) {
        if (shape.id != id) continue;
        shape.name = name;
        config.input_methods.in_user_file = true;
        return true;
    }
    return false;
}

bool remove_table(Config& config, const std::string& id) {
    InputMethodsConfig& m = config.input_methods;
    const auto it = std::find_if(m.shape_tables.begin(), m.shape_tables.end(),
                                 [&](const ShapeTable& shape) { return shape.id == id; });
    if (it == m.shape_tables.end()) return false;
    const Language language = it->lang;
    const std::string method = "table:" + id;
    const bool in_use = language == Language::kHant && m.hant_input_style == method;
    m.shape_tables.erase(it);
    m.in_user_file = true;
    normalize_languages(m);  // its options and list entries go; a list left without a tick ticks its first
    if (in_use) m.hant_input_style = m.hant.methods.front();
    input::keep_method_in_use_ticked(config, language);
    flat_from_input_methods(config);
    return true;
}

const ShapeTable* find_table(const Config& config, const std::string& id) {
    for (const ShapeTable& shape : config.input_methods.shape_tables) {
        if (shape.id == id) return &shape;
    }
    return nullptr;
}

nlohmann::json config_patch(const Config& before, const Config& after) {
    Config written = after;
    written.input_methods.in_user_file = true;
    nlohmann::json j = nlohmann::json::object();
    write_input_methods(written, j);
    nlohmann::json patch = {{"languages", j["languages"]}, {"methods", j["methods"]}, {"shape_tables", j["shape_tables"]}};
    for (Language language : {Language::kHans, Language::kHant}) {
        const std::string l(language_id(language));
        const auto& was = language == Language::kHant ? before.input_methods.hant_tables : before.input_methods.hans_tables;
        for (const auto& [method, options] : was) {
            if (!patch["methods"][l].contains(method)) patch["methods"][l][method] = nullptr;
        }
    }
    return patch;
}

// ---------------------------------------------------------------- delete, export

bool delete_files(const Places& places, const std::string& id, const std::function<bool(const std::wstring&)>& recycle) {
    if (id.empty()) return false;
    std::string folder = table_folder(places, id);
    folder.pop_back();
    const std::string base = with_slash(places.user_dir) + "tables\\" + id;
    bool ok = true;
    for (const std::string& path : {folder, base + ".user.tsv", base + ".learning.tsv", base + ".order.tsv",
                                    base + ".disabled.tsv", base + ".words.tsv"}) {
        if (!exists(path)) continue;
        const std::wstring wide = utf8_to_wide_path(path);
        if (!(recycle ? recycle(wide) : recycle_path(wide))) ok = false;
    }
    if (ok) clear_compiled(places, id);
    return ok;
}

TableFiles table_files(const Places& places, const DictionaryManifest* manifest, Language language,
                       const std::string& method) {
    TableFiles files;
    const auto role = [&](const std::string& name) {
        const DictionaryManifestFile* file = manifest ? manifest->find_role(name) : nullptr;
        return file ? file->absolute_path : std::string();
    };
    if (language == Language::kEnglish) return files;
    if (method == "wubi") {
        files.dict = role(language == Language::kHant ? "wubi_hant_dict" : "wubi_dict");
        files.wubi86 = true;
        return files;
    }
    const std::string id(table_id_of(method));
    if (id.empty()) return files;
    if (!valid_table_id(id)) {  // a built-in table's id
        files.dict = role("table_" + id + "_dict");
        files.meta = role("table_" + id + "_meta");
    } else {
        files.dict = cache_prefix(places, id) + ".dict.bin";
        files.meta = cache_prefix(places, id) + ".json";
    }
    return files;
}

bool export_tsv(const TableFiles& files, const std::string& words_file, const std::string& out_path, std::string* error) {
    Dict dict(UserDictKind::WUBI);
    if (files.dict.empty() || !dict.open_dict(files.dict)) {
        if (error) *error = "dict";
        return false;
    }
    std::string out = "# code\ttext\tweight\n";
    const CandidateStoreView store = dict.candidate_store();
    for (std::uint32_t i = 0; i < store.entry_count; ++i) {
        const CandidateStoreEntry& e = store.entries[i];
        if (!candidate_store_range_inside(e.text_offset, e.text_len, store.string_size) ||
            !candidate_store_range_inside(e.syllable_ids_offset, e.syllable_ids_len, store.string_size)) {
            continue;
        }
        out.append(store.strings + e.syllable_ids_offset, e.syllable_ids_len);
        out += '\t';
        out.append(store.strings + e.text_offset, e.text_len);
        out += '\t' + std::to_string(e.frequency) + '\n';
    }
    for (const TableWord& word : read_words(words_file)) out += word.code + '\t' + word.text + "\t0\n";
    if (!write_file(out_path, out)) {
        if (error) *error = "write";
        return false;
    }
    return true;
}

bool export_original(const Places& places, const ShapeTable& table, const std::string& out_path, int* skipped,
                     std::string* error) {
    if (skipped) *skipped = 0;
    std::string main = with_slash(places.user_dir) + table.file;
    std::replace(main.begin(), main.end(), '/', '\\');
    if (!CopyFileW(utf8_to_wide_path(main).c_str(), utf8_to_wide_path(out_path).c_str(), FALSE)) {
        if (error) *error = exists(main) ? "write" : "missing";
        return false;
    }
    // The files it came with, sub-folders (Rime import_tables "flypy/flypy.primary") kept.
    const fs::path from = utf8_fs_path(main).parent_path();
    const fs::path to = utf8_fs_path(out_path).parent_path();
    std::error_code fs_error;
    for (const auto& entry : fs::recursive_directory_iterator(from, fs_error)) {
        if (entry.is_directory() || entry.path() == utf8_fs_path(main)) continue;
        const fs::path target = to / entry.path().lexically_relative(from);
        std::error_code ignored;
        fs::create_directories(target.parent_path(), ignored);
        if (!CopyFileW(entry.path().c_str(), target.c_str(), TRUE) && skipped) ++*skipped;  // TRUE: never over a file
    }
    return true;
}

// ---------------------------------------------------------------- words

std::vector<TableWord> read_words(const std::string& path) {
    std::vector<TableWord> words;
    std::string text;
    if (path.empty() || !read_text_file_utf8(path, &text)) return words;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const std::size_t tab = line.find('\t');
        if (tab == std::string::npos || tab == 0 || tab + 1 >= line.size()) continue;
        words.push_back({line.substr(0, tab), line.substr(tab + 1)});
    }
    return words;
}

bool write_words(const std::string& path, const std::vector<TableWord>& words) {
    std::string out = "# Zhiyi table words: code<Tab>text\n";
    for (const TableWord& word : words) out += word.code + '\t' + word.text + '\n';
    return !path.empty() && write_file(path, out);
}

bool load_word_coder(const TableFiles& files, WordCoder* coder) {
    *coder = WordCoder{};
    Dict dict(UserDictKind::WUBI);
    if (files.dict.empty() || !dict.open_dict(files.dict)) return false;
    coder->codes.add_dict(dict);
    if (files.wubi86) {
        coder->alphabet = "abcdefghijklmnopqrstuvwxyz";
        coder->max_code_length = 4;
        coder->encoder = wubi86_encoder();
        return true;
    }
    std::string text;
    if (!read_text_file_utf8(files.meta, &text)) return false;
    const nlohmann::json meta = nlohmann::json::parse(text, nullptr, false);
    if (!meta.is_object()) return false;
    coder->alphabet = meta.value("alphabet", std::string());
    coder->max_code_length = meta.value("max_code_length", 0);
    if (meta.contains("encoder")) coder->encoder = table_encoder_from_json(meta["encoder"]);
    return !coder->alphabet.empty();
}

const char* word_error_name(WordError error) {
    switch (error) {
    case WordError::kNone: return "none";
    case WordError::kText: return "bad_text";
    case WordError::kCode: return "bad_code";
    case WordError::kNoRule: return "no_rule";
    case WordError::kNoCode: return "no_code";
    case WordError::kExists: return "exists";
    case WordError::kMissing: return "missing";
    }
    return "none";
}

std::string word_code(const WordCoder& coder, const std::string& text, WordError* error) {
    WordError unused;
    if (!error) error = &unused;
    *error = WordError::kNone;
    if (!good_text(text)) {
        *error = WordError::kText;
        return {};
    }
    if (!coder.encoder) {
        *error = WordError::kNoRule;
        return {};
    }
    const std::string code = table_word_code(text, *coder.encoder, coder.codes);
    if (code.empty()) *error = WordError::kNoCode;
    return code;
}

WordError add_word(const WordCoder& coder, std::vector<TableWord>& words, const std::string& text,
                   const std::string& code) {
    if (!good_text(text)) return WordError::kText;
    std::string chosen = code;
    if (chosen.empty()) {
        WordError error = WordError::kNone;
        chosen = word_code(coder, text, &error);
        if (error != WordError::kNone) return error;
    }
    const bool keys_ok = std::all_of(chosen.begin(), chosen.end(),
                                     [&](char key) { return coder.alphabet.find(key) != std::string::npos; });
    if (!keys_ok || chosen.size() > static_cast<std::size_t>(coder.max_code_length)) return WordError::kCode;
    for (const TableWord& word : words) {
        if (word.code == chosen && word.text == text) return WordError::kExists;
    }
    words.push_back({chosen, text});
    return WordError::kNone;
}

WordError remove_word(std::vector<TableWord>& words, const std::string& text, const std::string& code) {
    const auto it = std::find_if(words.begin(), words.end(),
                                 [&](const TableWord& word) { return word.text == text && word.code == code; });
    if (it == words.end()) return WordError::kMissing;
    words.erase(it);
    return WordError::kNone;
}

}  // namespace tables
}  // namespace settings
}  // namespace cxxime
