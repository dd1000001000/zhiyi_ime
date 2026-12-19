// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
//
// Modified by Zhiyi IME Contributors: English learning data, privacy choices kept per
// computer, all-or-nothing import; the folders of imported schemes and tables, skins and model
// plugins, and Traditional Chinese's user data (#62: one backup to move to another computer).

#include "phrase_service.h"
#include "user_backup_service.h"

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <windows.h>

#include <json.hpp>

#include <cxxime/candidate_preference.h>
#include <cxxime/config.h>
#include <cxxime/data_path.h>
#include <cxxime/disabled_system_lexicon.h>
#include <cxxime/input_methods.h>
#include <cxxime/ipc_protocol.h>
#include <cxxime/manual_candidate_order.h>
#include <cxxime/scheme_package.h>
#include <cxxime/shuangpin_pack.h>
#include <cxxime/skin_package.h>
#include <cxxime/table_source.h>
#include <cxxime/user_backup.h>
#include <cxxime/user_backup_control.h>
#include <cxxime/user_lexicon.h>

#include "config_write_coordinator.h"
#include "plugin_manifest.h"
#include "session_manager.h"
#include "word_list_service.h"

namespace {

struct UserDataMapping {
    const char* archive_path;
    const char* file_name;
    cxxime::UserBackupComponent component;
    // Not in older backups (shared/src/user_backup.cc): one without it imports the rest. Empty
    // (learning_fuzzy.txt without picks): left out of a backup, which then reads in older versions.
    bool optional = false;
};

constexpr UserDataMapping kUserDataMappings[] = {
    {"lexicon/user_pinyin.tsv", "user_pinyin.tsv", cxxime::UserBackupComponent::kUserLexicon},
    {"lexicon/user_wubi.tsv", "user_wubi.tsv", cxxime::UserBackupComponent::kUserLexicon},
    {"ranking/candidate_order_pinyin.tsv", "candidate_order_pinyin.tsv",
     cxxime::UserBackupComponent::kCandidateOrder},
    {"ranking/candidate_order_wubi.tsv", "candidate_order_wubi.tsv",
     cxxime::UserBackupComponent::kCandidateOrder},
    {"learning/learning_pinyin.tsv", "learning_pinyin.tsv", cxxime::UserBackupComponent::kLearning},
    {"learning/learning_wubi.tsv", "learning_wubi.tsv", cxxime::UserBackupComponent::kLearning},
    {"learning/learning_english.json", "learning_english.json",
     cxxime::UserBackupComponent::kLearning},
    {"learning/learning_fuzzy.txt", "learning_fuzzy.txt", cxxime::UserBackupComponent::kLearning,
     true},
    {"learning/learning_typo.txt", "learning_typo.txt", cxxime::UserBackupComponent::kLearning, true},
    {"disabled/disabled_pinyin.tsv", "disabled_pinyin.tsv",
     cxxime::UserBackupComponent::kDisabledSystemLexicon},
    {"disabled/disabled_wubi.tsv", "disabled_wubi.tsv",
     cxxime::UserBackupComponent::kDisabledSystemLexicon},
};

// Traditional Chinese's own user data (#62). Taken from the disk (what an open dictionary holds is
// saved first); imported through the dictionary (merged like the files above) when the
// Traditional pinyin or 粵拼 one is open, else only where this computer has none. Empty ones are
// left out of a backup.
struct HantDataFile {
    const char* archive_path;
    const char* file_name;
    cxxime::UserBackupComponent component;
    cxxime::UserDictKind kind;
};

constexpr HantDataFile kHantDataFiles[] = {
    {"lexicon/user_pinyin_hant.tsv", "user_pinyin_hant.tsv",
     cxxime::UserBackupComponent::kUserLexicon, cxxime::UserDictKind::PINYIN},
    {"lexicon/user_wubi_hant.tsv", "user_wubi_hant.tsv", cxxime::UserBackupComponent::kUserLexicon,
     cxxime::UserDictKind::WUBI},
    {"ranking/candidate_order_pinyin_hant.tsv", "candidate_order_pinyin_hant.tsv",
     cxxime::UserBackupComponent::kCandidateOrder, cxxime::UserDictKind::PINYIN},
    {"ranking/candidate_order_wubi_hant.tsv", "candidate_order_wubi_hant.tsv",
     cxxime::UserBackupComponent::kCandidateOrder, cxxime::UserDictKind::WUBI},
    {"learning/learning_pinyin_hant.tsv", "learning_pinyin_hant.tsv",
     cxxime::UserBackupComponent::kLearning, cxxime::UserDictKind::PINYIN},
    {"learning/learning_wubi_hant.tsv", "learning_wubi_hant.tsv",
     cxxime::UserBackupComponent::kLearning, cxxime::UserDictKind::WUBI},
    {"disabled/disabled_pinyin_hant.tsv", "disabled_pinyin_hant.tsv",
     cxxime::UserBackupComponent::kDisabledSystemLexicon, cxxime::UserDictKind::PINYIN},
    {"disabled/disabled_wubi_hant.tsv", "disabled_wubi_hant.tsv",
     cxxime::UserBackupComponent::kDisabledSystemLexicon, cxxime::UserDictKind::WUBI},
    // 粵拼's own (J4; zhuyin types with Traditional pinyin's files above).
    {"lexicon/user_jyutping.tsv", "user_jyutping.tsv", cxxime::UserBackupComponent::kUserLexicon,
     cxxime::UserDictKind::PINYIN},
    {"ranking/candidate_order_jyutping.tsv", "candidate_order_jyutping.tsv",
     cxxime::UserBackupComponent::kCandidateOrder, cxxime::UserDictKind::PINYIN},
    {"learning/learning_jyutping.tsv", "learning_jyutping.tsv", cxxime::UserBackupComponent::kLearning,
     cxxime::UserDictKind::PINYIN},
    {"disabled/disabled_jyutping.tsv", "disabled_jyutping.tsv",
     cxxime::UserBackupComponent::kDisabledSystemLexicon, cxxime::UserDictKind::PINYIN},
};

bool valid_hant_data(const HantDataFile& file, const std::string& contents) {
    switch (file.component) {
    case cxxime::UserBackupComponent::kUserLexicon:
        return cxxime::UserLexicon::validate_contents(contents, file.kind);
    case cxxime::UserBackupComponent::kCandidateOrder:
        return cxxime::ManualCandidateOrder::validate_contents(contents, file.kind);
    case cxxime::UserBackupComponent::kLearning:
        return cxxime::CandidatePreference::validate_contents(contents);
    case cxxime::UserBackupComponent::kDisabledSystemLexicon:
        return cxxime::DisabledSystemLexicon::validate_contents(contents);
    default:
        return false;
    }
}

// The words of Wubi 86 (造词, #76: "code<Tab>text" lines, engine/include/cxxime/table_words.h);
// an imported table's are in tables\ (<id>.words.tsv). Empty ones are left out of a backup;
// imported, the backup's words this computer lacks are added to its file.
struct WordsFile {
    const char* archive_path;
    const char* file_name;
};

constexpr WordsFile kWordsFiles[] = {
    {"lexicon/words_wubi.tsv", "words_wubi.tsv"},
    {"lexicon/words_wubi_hant.tsv", "words_wubi_hant.tsv"},
};

std::vector<std::string> text_lines(const std::string& contents) {
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (start < contents.size()) {
        std::size_t end = contents.find('\n', start);
        if (end == std::string::npos) end = contents.size();
        std::string line = contents.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
        start = end + 1;
    }
    return lines;
}

// "code<Tab>text" of a words line (a weight column dropped); "" for a comment or empty line.
std::string word_key(const std::string& line) {
    if (line.empty() || line[0] == '#') return {};
    const std::size_t tab = line.find('\t');
    if (tab == std::string::npos || tab == 0 || tab + 1 >= line.size()) return {};
    return line.substr(0, line.find('\t', tab + 1));
}

bool valid_words_file(const std::string& contents) {
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, contents.data(),
                            static_cast<int>(contents.size()), nullptr, 0) <= 0) {
        return false;
    }
    for (const std::string& line : text_lines(contents)) {
        if (!line.empty() && line[0] != '#' && word_key(line).empty()) return false;
    }
    return true;
}

// `mine` with the words of `theirs` it lacks added at the end; *added counts them.
std::string merge_words(const std::string& mine, const std::string& theirs, std::size_t* added) {
    std::set<std::string> have;
    for (const std::string& line : text_lines(mine)) have.insert(word_key(line));
    std::string merged = mine;
    if (!merged.empty() && merged.back() != '\n') merged += '\n';
    *added = 0;
    for (const std::string& line : text_lines(theirs)) {
        const std::string key = word_key(line);
        if (mine.empty() && key.empty() && !line.empty()) {
            merged += line + '\n';  // the header of a new file
        } else if (!key.empty() && have.insert(key).second) {
            merged += key + '\n';
            ++*added;
        }
    }
    return merged;
}

// The folders a backup carries file by file (the "files/" entries of user_backup.h). An item is
// what is imported or skipped as one: a skin, plugin or scheme folder, or a file.
enum class FolderItems {
    kTables,         // an imported table's <id>\ (its source) and user files <id>.*.tsv
    kAuxUserFiles,   // only aux_user*.tsv (not the data an older version downloaded there)
    kSchemeFolders,  // <id>\ with a valid scheme id
    kSkinFolders,    // <id>\ with a valid skin id (not .staging and the like)
    kPluginFolders,  // <id>\ with a valid plugin id
};

struct BackupFolder {
    const char* archive_prefix;
    const char* folder;  // under the user data folder; also under the import's staging folder
    cxxime::UserBackupComponent component;
    FolderItems items;
};

constexpr BackupFolder kBackupFolders[] = {
    {"files/tables/", "tables", cxxime::UserBackupComponent::kTables, FolderItems::kTables},
    {"files/schemes/shuangpin/", "schemes\\shuangpin", cxxime::UserBackupComponent::kSchemes,
     FolderItems::kSchemeFolders},
    {"files/schemes/aux_code/", "schemes\\aux_code", cxxime::UserBackupComponent::kSchemes,
     FolderItems::kSchemeFolders},
    {"files/auxcode/", "auxcode", cxxime::UserBackupComponent::kSchemes, FolderItems::kAuxUserFiles},
    {"files/skins/", "skins", cxxime::UserBackupComponent::kSkins, FolderItems::kSkinFolders},
    {"files/plugins/", "plugins", cxxime::UserBackupComponent::kPlugins,
     FolderItems::kPluginFolders},
};

constexpr std::uint32_t kFolderComponents =
    cxxime::user_backup_component_flag(cxxime::UserBackupComponent::kTables) |
    cxxime::user_backup_component_flag(cxxime::UserBackupComponent::kSchemes) |
    cxxime::user_backup_component_flag(cxxime::UserBackupComponent::kSkins) |
    cxxime::user_backup_component_flag(cxxime::UserBackupComponent::kPlugins);

bool includes(std::uint32_t components, cxxime::UserBackupComponent component) {
    return (components & cxxime::user_backup_component_flag(component)) != 0;
}

bool ends_with(const std::string& text, const char* suffix) {
    const std::size_t size = std::char_traits<char>::length(suffix);
    return text.size() >= size && text.compare(text.size() - size, size, suffix) == 0;
}

std::wstring utf8_to_wide(const std::string& text) {
    if (text.empty()) {
        return {};
    }
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                          static_cast<int>(text.size()), nullptr, 0);
    if (count <= 0) {
        return {};
    }
    std::wstring result(static_cast<std::size_t>(count), L'\0');
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                               static_cast<int>(text.size()), &result[0], count) == count
               ? result
               : std::wstring();
}

std::string wide_to_utf8(const std::wstring& text) {
    if (text.empty()) {
        return {};
    }
    const int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
                                          static_cast<int>(text.size()), nullptr, 0, nullptr,
                                          nullptr);
    std::string result(static_cast<std::size_t>((std::max)(count, 0)), '\0');
    if (count <= 0 ||
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
                            static_cast<int>(text.size()), &result[0], count, nullptr,
                            nullptr) != count) {
        return {};
    }
    return result;
}

std::wstring user_folder(const char* name) {
    return utf8_to_wide(cxxime::user_data_path(name));
}

// The names in `folder` (files and folders, not links), UTF-8, sorted.
struct FolderEntry {
    std::string name;
    bool folder = false;
};

std::vector<FolderEntry> list_folder(const std::wstring& folder) {
    std::vector<FolderEntry> entries;
    WIN32_FIND_DATAW data = {};
    HANDLE find = FindFirstFileExW((folder + L"\\*").c_str(), FindExInfoBasic, &data,
                                   FindExSearchNameMatch, nullptr, 0);
    if (find == INVALID_HANDLE_VALUE) {
        return entries;
    }
    do {
        const std::wstring name = data.cFileName;
        if (name == L"." || name == L".." || (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
            continue;
        }
        const std::string utf8 = wide_to_utf8(name);
        if (!utf8.empty()) {
            entries.push_back({utf8, (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0});
        }
    } while (FindNextFileW(find, &data));
    FindClose(find);
    std::sort(entries.begin(), entries.end(),
              [](const FolderEntry& a, const FolderEntry& b) { return a.name < b.name; });
    return entries;
}

// The table id of an item of tables\: the folder <id>\ or a user file <id>.user.tsv, .learning.tsv,
// .order.tsv, .disabled.tsv, .words.tsv (settings/tables_service.h); "" for anything else.
std::string table_item_id(const FolderEntry& item) {
    if (item.folder) {
        return cxxime::valid_table_id(item.name) ? item.name : std::string();
    }
    const std::size_t dot = item.name.find('.');
    const std::string id = item.name.substr(0, dot);
    const std::string kind = dot == std::string::npos ? std::string() : item.name.substr(dot);
    for (const char* known : {".user.tsv", ".learning.tsv", ".order.tsv", ".disabled.tsv", ".words.tsv"}) {
        if (kind == known && cxxime::valid_table_id(id)) {
            return id;
        }
    }
    return {};
}

// The items of `folder` that a backup takes (FolderItems).
std::vector<FolderEntry> folder_items(const std::wstring& folder, FolderItems items) {
    std::vector<FolderEntry> taken;
    for (const FolderEntry& entry : list_folder(folder)) {
        bool take = false;
        switch (items) {
        case FolderItems::kTables:
            take = !table_item_id(entry).empty();
            break;
        case FolderItems::kAuxUserFiles:
            take = !entry.folder && entry.name.rfind("aux_user", 0) == 0 &&
                   ends_with(entry.name, ".tsv");
            break;
        case FolderItems::kSchemeFolders:
            take = entry.folder && cxxime::valid_scheme_id(entry.name);
            break;
        case FolderItems::kSkinFolders:
            take = entry.folder && cxxime::valid_skin_id(entry.name);
            break;
        case FolderItems::kPluginFolders:
            take = entry.folder &&
                   !cxxime::plugin::plugin_folder(wide_to_utf8(folder), entry.name).empty();
            break;
        }
        if (take) {
            taken.push_back(entry);
        }
    }
    return taken;
}

// Adds the files of `path` (a file, or a folder and everything in it) as "files/" entries.
void add_folder_files(const BackupFolder& folder, const std::wstring& path,
                      const std::string& archive_path, bool is_folder,
                      std::vector<cxxime::UserBackupEntry>* entries) {
    if (!is_folder) {
        cxxime::UserBackupComponent component;
        // A name the format does not take (one Windows itself would not make) is left out.
        if (cxxime::user_backup_component_for_path(archive_path, &component)) {
            cxxime::UserBackupEntry entry;
            entry.component = folder.component;
            entry.path = archive_path;
            entry.file = path;
            entries->push_back(std::move(entry));
        }
        return;
    }
    for (const FolderEntry& entry : list_folder(path)) {
        add_folder_files(folder, path + L"\\" + utf8_to_wide(entry.name),
                         archive_path + "/" + entry.name, entry.folder, entries);
    }
}

// The folders' files for a backup of `components`.
std::vector<cxxime::UserBackupEntry> snapshot_folder_files(std::uint32_t components) {
    std::vector<cxxime::UserBackupEntry> entries;
    for (const BackupFolder& folder : kBackupFolders) {
        if (!includes(components, folder.component)) {
            continue;
        }
        const std::wstring root = user_folder(folder.folder);
        for (const FolderEntry& item : folder_items(root, folder.items)) {
            add_folder_files(folder, root + L"\\" + utf8_to_wide(item.name),
                             folder.archive_prefix + item.name, item.folder, &entries);
        }
    }
    return entries;
}

// Every skin, plugin and scheme the import put in `staging` loads as it would once in place.
bool valid_folder_items(const std::wstring& staging) {
    for (const BackupFolder& folder : kBackupFolders) {
        const std::wstring root = staging + L"\\" + utf8_to_wide(folder.folder);
        const std::string root_utf8 = wide_to_utf8(root);
        for (const FolderEntry& item : list_folder(root)) {
            const std::string path = root_utf8 + "\\" + item.name;
            bool valid = true;
            std::string error;
            switch (folder.items) {
            case FolderItems::kTables:  // the tables' sources: plan_tables
                valid = !table_item_id(item).empty();
                break;
            case FolderItems::kAuxUserFiles:  // lines that do not parse are skipped when read
                valid = !item.folder;
                break;
            case FolderItems::kSchemeFolders: {
                std::string text;
                cxxime::SchemeParseOptions options;
                options.folder_id = item.name;
                cxxime::SchemeManifest manifest;
                cxxime::SchemeReport report;
                const cxxime::SchemeKind kind =
                    std::string(folder.folder) == "schemes\\shuangpin" ? cxxime::SchemeKind::kShuangpin
                                                                         : cxxime::SchemeKind::kAuxCode;
                valid = item.folder && cxxime::valid_scheme_id(item.name) &&
                        cxxime::read_scheme_json(path, &text, &error) &&
                        cxxime::parse_scheme_manifest(text, options, &manifest, &report) &&
                        manifest.kind == kind;
                break;
            }
            case FolderItems::kSkinFolders:
                valid = item.folder && cxxime::valid_skin_id(item.name) &&
                        cxxime::load_skin_folder(path).ok();
                break;
            case FolderItems::kPluginFolders: {
                cxxime::plugin::Manifest manifest;
                valid = item.folder &&
                        cxxime::plugin::load_manifest(root_utf8, item.name, &manifest, &error);
                break;
            }
            }
            if (!valid) {
                return false;
            }
        }
    }
    return true;
}

// The imported tables of a backup (#76) that come in: a table is its "shape_tables" entry, its
// source folder tables\<id>\ and its user files tables\<id>.*.tsv, imported or skipped as one.
struct TablesPlan {
    std::set<std::string> taken;  // ids that come in
    std::set<std::string> kept;   // ids this computer has: its table stays, with its settings
    nlohmann::json entries = nlohmann::json::array();  // the backup's "shape_tables" entries of `taken`
    std::size_t skipped = 0;      // tables in the backup that do not come in
};

// The "shape_tables" of a settings JSON; an empty array when it has none or cannot be read.
nlohmann::json shape_tables_of(const std::string& config_json) {
    const nlohmann::json config = nlohmann::json::parse(config_json, nullptr, false);
    if (config.is_object()) {
        const auto tables = config.find("shape_tables");
        if (tables != config.end() && tables->is_array()) {
            return *tables;
        }
    }
    return nlohmann::json::array();
}

std::string table_entry_id(const nlohmann::json& entry) {
    const auto id = entry.is_object() ? entry.find("id") : entry.end();
    return entry.is_object() && id != entry.end() && id->is_string() ? id->get<std::string>()
                                                                      : std::string();
}

// A "shape_tables" path of table `id` ("tables/<id>/source/<name>") in `staging`; "" when the
// path is not one, or is not there.
std::wstring staged_table_file(const std::wstring& staging, const std::string& id,
                               const nlohmann::json& path) {
    const std::string prefix = "tables/" + id + "/source/";
    if (!path.is_string()) {
        return {};
    }
    std::string relative = path.get<std::string>();
    if (relative.compare(0, prefix.size(), prefix) != 0 || relative.size() == prefix.size() ||
        relative.find("..") != std::string::npos || relative.find(':') != std::string::npos ||
        relative.find('\\') != std::string::npos) {
        return {};
    }
    std::replace(relative.begin(), relative.end(), '/', '\\');
    const std::wstring file = staging + L"\\" + utf8_to_wide(relative);
    const DWORD attributes = GetFileAttributesW(file.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY)
               ? file
               : std::wstring();
}

const cxxime::UserBackupEntry* find_entry(const cxxime::UserBackupArchive& archive,
                                          const char* path);

// Which of the tables the import put in `staging` come in: those with a "shape_tables" entry in
// the backup's settings and an id this computer does not have (in its settings or under tables\).
// False when one that would come in does not read (its entry's files missing, or not a table).
bool plan_tables(const cxxime::UserBackupArchive& archive, const std::wstring& staging,
                 const std::string& local_config, std::uint32_t components, TablesPlan* plan) {
    if (!includes(components, cxxime::UserBackupComponent::kTables)) {
        return true;
    }
    std::set<std::string> staged;
    for (const FolderEntry& item : list_folder(staging + L"\\tables")) {
        staged.insert(table_item_id(item));
    }
    std::set<std::string> local;
    for (const nlohmann::json& entry : shape_tables_of(local_config)) {
        local.insert(table_entry_id(entry));
    }
    for (const FolderEntry& item : list_folder(user_folder("tables"))) {
        local.insert(table_item_id(item));
    }
    const auto* settings = find_entry(archive, "config/settings.json");
    const nlohmann::json entries =
        settings ? shape_tables_of(settings->contents) : nlohmann::json::array();
    // The limits this computer loads its tables with (table_files.cc): the defaults, then the
    // user's settings when they read.
    cxxime::Config config;
    config.load(cxxime::data_path("default.json"));
    if (!local_config.empty()) {
        config.load_user_json(local_config);
    }
    for (const std::string& id : staged) {
        const auto entry = std::find_if(entries.begin(), entries.end(), [&](const nlohmann::json& e) {
            return table_entry_id(e) == id;
        });
        if (id.empty() || entry == entries.end() || local.count(id) != 0) {
            if (local.count(id) != 0) {
                plan->kept.insert(id);
            }
            ++plan->skipped;
            continue;
        }
        const std::wstring file = staged_table_file(staging, id, entry->value("file", nlohmann::json()));
        const nlohmann::json schema = entry->value("schema", nlohmann::json(""));
        const std::wstring schema_file =
            schema == "" ? std::wstring() : staged_table_file(staging, id, schema);
        cxxime::TableSource source;
        if (file.empty() || (schema != "" && schema_file.empty()) ||
            !cxxime::read_table_source(wide_to_utf8(file), wide_to_utf8(schema_file),
                                       cxxime::table_limits(config), &source)
                 .ok()) {
            return false;
        }
        plan->taken.insert(id);
        plan->entries.push_back(*entry);
    }
    return true;
}

// Moves the import's items from `staging` into place; one whose name is taken there is skipped
// (this computer's stays: delete it first to take the backup's). Under tables\ only the items of
// `tables.taken` move (their ids are not here: they all move). *moved are the items moved, as
// {from, to}, for put_back; *moved_count counts them, a table once. False when an item of a
// taken table did not move.
bool move_folder_items(const std::wstring& staging, std::uint32_t components,
                       const TablesPlan& tables,
                       std::vector<std::pair<std::wstring, std::wstring>>* moved,
                       std::size_t* moved_count, std::size_t* skipped) {
    bool tables_moved = true;
    for (const BackupFolder& folder : kBackupFolders) {
        if (!includes(components, folder.component)) {
            continue;
        }
        const bool table_folder = folder.items == FolderItems::kTables;
        const std::wstring from = staging + L"\\" + utf8_to_wide(folder.folder);
        const std::wstring to = user_folder(folder.folder);
        for (const FolderEntry& item : list_folder(from)) {
            if (table_folder && tables.taken.count(table_item_id(item)) == 0) {
                continue;  // counted in tables.skipped
            }
            const std::wstring name = utf8_to_wide(item.name);
            const std::wstring source = from + L"\\" + name;
            const std::wstring destination = to + L"\\" + name;
            std::error_code error;
            std::filesystem::create_directories(to, error);
            if (GetFileAttributesW(destination.c_str()) == INVALID_FILE_ATTRIBUTES &&
                MoveFileExW(source.c_str(), destination.c_str(), 0)) {
                moved->emplace_back(source, destination);
                *moved_count += table_folder ? 0 : 1;
            } else if (table_folder) {
                tables_moved = false;
            } else {
                ++*skipped;
            }
        }
    }
    *moved_count += tables.taken.size();
    return tables_moved;
}

// Takes the moved items back out (the settings change failed: nothing is imported).
void put_back(const std::vector<std::pair<std::wstring, std::wstring>>& moved) {
    for (const auto& [from, to] : moved) {
        MoveFileExW(to.c_str(), from.c_str(), 0);
    }
}

// <data>\zhiyi\.backup-staging, emptied: where an import's files go until all of it checked out.
std::wstring empty_staging_folder() {
    const std::wstring staging = user_folder(".backup-staging");
    std::error_code error;
    std::filesystem::remove_all(staging, error);
    return std::filesystem::create_directories(staging, error) ? staging : std::wstring();
}

void remove_staging_folder(const std::wstring& staging) {
    std::error_code error;
    if (!staging.empty()) {
        std::filesystem::remove_all(staging, error);
    }
}

// A file of the user data folder; missing = empty. False when it cannot be read.
bool read_user_file(const char* name, std::string* contents) {
    contents->clear();
    HANDLE file = CreateFileW(user_folder(name).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND;
    }
    LARGE_INTEGER size = {};
    bool succeeded = GetFileSizeEx(file, &size) &&
                     size.QuadPart <= static_cast<LONGLONG>(cxxime::kMaxUserBackupEntrySize);
    if (succeeded && size.QuadPart > 0) {
        contents->resize(static_cast<std::size_t>(size.QuadPart));
        DWORD read = 0;
        succeeded = ReadFile(file, &(*contents)[0], static_cast<DWORD>(contents->size()), &read,
                             nullptr) &&
                    read == contents->size();
    }
    CloseHandle(file);
    return succeeded;
}

// Writes a file of the user data folder through a temporary file and a rename.
bool write_user_file(const char* name, const std::string& contents) {
    const std::wstring path = user_folder(name);
    const std::wstring temporary = path + L".tmp";
    HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    bool succeeded = contents.empty() || (WriteFile(file, contents.data(),
                                                    static_cast<DWORD>(contents.size()), &written,
                                                    nullptr) &&
                                          written == contents.size());
    succeeded = FlushFileBuffers(file) && succeeded;
    CloseHandle(file);
    succeeded = succeeded && MoveFileExW(temporary.c_str(), path.c_str(),
                                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!succeeded) {
        DeleteFileW(temporary.c_str());
    }
    return succeeded;
}

std::wstring full_path(const std::wstring& path) {
    const DWORD required = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (required == 0) {
        return {};
    }
    std::wstring result(required, L'\0');
    const DWORD written = GetFullPathNameW(path.c_str(), required, &result[0], nullptr);
    if (written == 0 || written >= required) {
        return {};
    }
    result.resize(written);
    return result;
}

bool export_path_overwrites_user_data(const std::wstring& path) {
    const std::wstring destination = full_path(path);
    const std::wstring config = full_path(utf8_to_wide(cxxime::user_data_path("default.json")));
    if (destination.empty() ||
        (!config.empty() && _wcsicmp(destination.c_str(), config.c_str()) == 0)) {
        return true;
    }
    return std::any_of(std::begin(kUserDataMappings), std::end(kUserDataMappings),
                       [&](const UserDataMapping& mapping) {
                           const std::wstring managed =
                               full_path(utf8_to_wide(cxxime::user_data_path(mapping.file_name)));
                           return !managed.empty() &&
                                  _wcsicmp(destination.c_str(), managed.c_str()) == 0;
                       });
}

nlohmann::json take_device_settings(nlohmann::json* config) {
    nlohmann::json device = nlohmann::json::object();
    // The privacy choices are consent given on this computer (docs/privacy.md); they do not
    // move to another one with the portable settings.
    for (const char* section : {"diagnostics", "privacy"}) {
        if (config->contains(section)) {
            device[section] = (*config)[section];
            config->erase(section);
        }
    }
    return device;
}

// Issue #62 (owner 2026-12-18): one punctuation table per language, punctuation.keys
// (Simplified), punctuation.zh_hant.keys and punctuation.en.keys. A file without Traditional's
// (from before 1.9) has Simplified's keys for Traditional too (the migration, Config::load_json):
// they are written as Traditional's. `all`: each table written, an empty list for one not changed
// (a backup with punctuation has the three); else only that copy is made. A file without
// "punctuation" (nothing changed) is left so: the backup then keeps this computer's tables.
void complete_punctuation_tables(nlohmann::json* config, bool all) {
    if (!config->contains("punctuation") || !(*config)["punctuation"].is_object()) return;
    nlohmann::json& punctuation = (*config)["punctuation"];
    const auto has_keys = [&](const char* language) {
        return punctuation.contains(language) && punctuation[language].is_object() &&
               punctuation[language].contains("keys") && punctuation[language]["keys"].is_array();
    };
    const bool simplified = punctuation.contains("keys") && punctuation["keys"].is_array();
    if (!punctuation.contains("zh_hant") && (simplified || all)) {
        punctuation["zh_hant"]["keys"] = simplified ? punctuation["keys"] : nlohmann::json::array();
    }
    if (!all) return;
    if (!simplified) punctuation["keys"] = nlohmann::json::array();
    for (const char* language : {"zh_hant", "en"}) {
        if (has_keys(language)) continue;
        if (!punctuation[language].is_object()) punctuation[language] = nlohmann::json::object();
        punctuation[language]["keys"] = nlohmann::json::array();
    }
}

bool split_config(const std::string& config_json, std::string* portable, std::string* device) {
    try {
        nlohmann::json config = nlohmann::json::parse(config_json);
        if (!config.is_object()) {
            return false;
        }
        complete_punctuation_tables(&config, true);
        const nlohmann::json device_config = take_device_settings(&config);
        *portable = config.dump(4) + "\n";
        *device = device_config.dump(4) + "\n";
        return true;
    } catch (const nlohmann::json::exception&) {
        return false;
    }
}

const cxxime::UserBackupEntry* find_entry(const cxxime::UserBackupArchive& archive,
                                          const char* path) {
    const auto found =
        std::find_if(archive.entries.begin(), archive.entries.end(),
                     [&](const cxxime::UserBackupEntry& entry) { return entry.path == path; });
    return found == archive.entries.end() ? nullptr : &*found;
}

// The settings to merge in. "shape_tables" is merged by id (a merge patch would replace the
// list): this computer's tables, then the backup's that come in (`tables`); a table this computer
// has keeps its own settings (methods.<language>.table:<id>).
bool make_config_patch(const cxxime::UserBackupArchive& archive, std::uint32_t components,
                       const std::string& local_config, const TablesPlan& tables,
                       std::string* patch) {
    try {
        nlohmann::json imported = nlohmann::json::object();
        if (includes(components, cxxime::UserBackupComponent::kSettings)) {
            const auto* entry = find_entry(archive, "config/settings.json");
            if (!entry) {
                return false;
            }
            nlohmann::json portable = nlohmann::json::parse(entry->contents);
            if (!portable.is_object()) {
                return false;
            }
            take_device_settings(&portable);
            // A backup from before 1.9: its Simplified punctuation keys are Traditional's too.
            complete_punctuation_tables(&portable, false);
            imported.merge_patch(portable);
            // A backup without the per-method settings (1.8.x, or never changed there) brings
            // the old keys only: this computer's are removed (null in a merge patch), so they are
            // made again from those (docs/settings-guide.md).
            for (const char* key : {"languages", "methods"}) {
                if (!portable.contains(key)) {
                    imported[key] = nullptr;
                }
            }
            if (imported.contains("methods") && imported["methods"].is_object()) {
                for (auto& language : imported["methods"]) {
                    for (const std::string& id : tables.kept) {
                        if (language.is_object()) language.erase("table:" + id);
                    }
                }
            }
        }
        if (imported.contains("shape_tables") || !tables.taken.empty()) {
            nlohmann::json merged = shape_tables_of(local_config);
            for (const nlohmann::json& entry : tables.entries) {
                merged.push_back(entry);
            }
            imported["shape_tables"] = merged.empty() ? nlohmann::json() : merged;
        }
        if (includes(components, cxxime::UserBackupComponent::kDeviceSettings)) {
            const auto* entry = find_entry(archive, "config/device.json");
            if (!entry) {
                return false;
            }
            nlohmann::json imported_device = nlohmann::json::parse(entry->contents);
            if (!imported_device.is_object()) {
                return false;
            }
            imported.merge_patch(take_device_settings(&imported_device));
        }
        *patch = imported.dump();
        return true;
    } catch (const nlohmann::json::exception&) {
        return false;
    }
}

std::vector<cxxime::UserBackupEntry>
make_entries(const std::string& config_json, const std::map<std::string, std::string>& user_data,
             std::uint32_t components) {
    std::vector<cxxime::UserBackupEntry> entries;
    std::string portable;
    std::string device;
    if (includes(components, cxxime::UserBackupComponent::kSettings) ||
        includes(components, cxxime::UserBackupComponent::kDeviceSettings)) {
        if (!split_config(config_json, &portable, &device)) {
            return {};
        }
        if (includes(components, cxxime::UserBackupComponent::kSettings)) {
            entries.push_back({cxxime::UserBackupComponent::kSettings, "config/settings.json",
                               std::move(portable)});
        }
        if (includes(components, cxxime::UserBackupComponent::kDeviceSettings)) {
            entries.push_back({cxxime::UserBackupComponent::kDeviceSettings, "config/device.json",
                               std::move(device)});
        }
    }
    for (const UserDataMapping& mapping : kUserDataMappings) {
        if (!includes(components, mapping.component)) {
            continue;
        }
        const auto contents = user_data.find(mapping.file_name);
        if (contents == user_data.end()) {
            return {};
        }
        if (mapping.optional && contents->second.empty()) {
            continue;
        }
        entries.push_back({mapping.component, mapping.archive_path, contents->second});
    }
    return entries;
}

bool required_entries_present(const cxxime::UserBackupArchive& archive, std::uint32_t components) {
    if (includes(components, cxxime::UserBackupComponent::kSettings) &&
        !find_entry(archive, "config/settings.json")) {
        return false;
    }
    if (includes(components, cxxime::UserBackupComponent::kDeviceSettings) &&
        !find_entry(archive, "config/device.json")) {
        return false;
    }
    return std::all_of(std::begin(kUserDataMappings), std::end(kUserDataMappings),
                       [&](const UserDataMapping& mapping) {
                           return !includes(components, mapping.component) ||
                                  mapping.optional || find_entry(archive, mapping.archive_path);
                       });
}

std::map<std::string, std::string> selected_user_data(const cxxime::UserBackupArchive& archive,
                                                      std::uint32_t components) {
    std::map<std::string, std::string> files;
    for (const UserDataMapping& mapping : kUserDataMappings) {
        if (!includes(components, mapping.component)) {
            continue;
        }
        const auto* entry = find_entry(archive, mapping.archive_path);
        if (entry) {
            files[mapping.file_name] = entry->contents;
        }
    }
    return files;
}

std::vector<std::string> selected_user_data_names(std::uint32_t components) {
    std::vector<std::string> names;
    for (const UserDataMapping& mapping : kUserDataMappings) {
        if (includes(components, mapping.component)) {
            names.push_back(mapping.file_name);
        }
    }
    return names;
}

// Settings a user config may hold: they load on top of the package defaults.
bool valid_config_patch(const std::string& patch) {
    cxxime::Config config;
    return config.load(cxxime::data_path("default.json")) && config.load_user_json(patch);
}

} // namespace

UserBackupService::UserBackupService(SessionManager* session_manager,
                                     ConfigWriteCoordinator* config_writer)
    : session_manager_(session_manager)
    , config_writer_(config_writer) {}

bool UserBackupService::handle_request(const std::string& payload, std::string* response_payload) {
    cxxime::UserBackupControlRequest request;
    if (!response_payload || !cxxime::decode_user_backup_request(payload, &request)) {
        return false;
    }
    cxxime::UserBackupControlResult result;
    result.operation = request.operation;
    unsigned long error = ERROR_INVALID_DATA;
    const std::wstring path = utf8_to_wide(request.path);
    if (path.empty() || !session_manager_ || !config_writer_) {
        result.error_code = path.empty() ? ERROR_NO_UNICODE_TRANSLATION : ERROR_INVALID_HANDLE;
        return cxxime::encode_user_backup_result(result, response_payload);
    }

    if (request.operation == cxxime::UserBackupOperation::kInspect) {
        cxxime::UserBackupArchive archive;
        result.succeeded = cxxime::read_user_backup_archive(path, &archive, &error);
        result.error_code = result.succeeded
                                ? ERROR_SUCCESS
                                : (error == ERROR_SUCCESS ? ERROR_INVALID_DATA : error);
        if (result.succeeded) {
            result.summary = archive.summary;
        }
        return cxxime::encode_user_backup_result(result, response_payload);
    }

    if (request.operation == cxxime::UserBackupOperation::kExport) {
        if (export_path_overwrites_user_data(path)) {
            result.error_code = ERROR_ACCESS_DENIED;
            return cxxime::encode_user_backup_result(result, response_payload);
        }
        result.succeeded = export_backup(path, request.components, &result.summary, &error);
        result.error_code = result.succeeded
                                ? ERROR_SUCCESS
                                : (error == ERROR_SUCCESS ? ERROR_INVALID_DATA : error);
        return cxxime::encode_user_backup_result(result, response_payload);
    }
    if (request.operation != cxxime::UserBackupOperation::kImport) {
        result.error_code = ERROR_INVALID_DATA;
        return cxxime::encode_user_backup_result(result, response_payload);
    }

    // Import: everything requested must be in the backup and valid, or nothing is applied. The
    // folders' files are unpacked to a staging folder first and checked there.
    const std::wstring staging = empty_staging_folder();
    if (staging.empty()) {
        result.error_code = ERROR_CANNOT_MAKE;
        return cxxime::encode_user_backup_result(result, response_payload);
    }
    import_backup(path, &request, staging, &result);
    remove_staging_folder(staging);
    return cxxime::encode_user_backup_result(result, response_payload);
}

void UserBackupService::import_backup(const std::wstring& path,
                                      cxxime::UserBackupControlRequest* request,
                                      const std::wstring& staging,
                                      cxxime::UserBackupControlResult* result) {
    unsigned long error = ERROR_INVALID_DATA;
    cxxime::UserBackupArchive archive;
    if (!cxxime::read_user_backup_archive(path, &archive, &error, staging)) {
        result->error_code = error == ERROR_SUCCESS ? ERROR_INVALID_DATA : error;
        return;
    }
    result->summary = archive.summary;
    // A backup without word lists, custom phrases or folders' files (none were kept, or an older
    // version made it) has none to add.
    request->components &= archive.summary.components |
                            ~(cxxime::user_backup_component_flag(cxxime::UserBackupComponent::kWordLists) |
                              cxxime::user_backup_component_flag(cxxime::UserBackupComponent::kPhrases) |
                              kFolderComponents);
    const cxxime::UserBackupEntry* word_lists =
        includes(request->components, cxxime::UserBackupComponent::kWordLists)
            ? find_entry(archive, "wordlists/wordlists.json")
            : nullptr;
    const cxxime::UserBackupEntry* phrases =
        includes(request->components, cxxime::UserBackupComponent::kPhrases)
            ? find_entry(archive, "phrases/phrases.ini")
            : nullptr;
    if ((request->components & ~archive.summary.components) != 0 ||
        !required_entries_present(archive, request->components)) {
        result->error_code = ERROR_FILE_NOT_FOUND;
        return;
    }
    std::string local_config;
    TablesPlan tables;
    if (includes(request->components, cxxime::UserBackupComponent::kSettings) ||
        includes(request->components, cxxime::UserBackupComponent::kTables)) {
        if (!config_writer_->snapshot_user_config(&local_config, &error)) {
            result->error_code = error == ERROR_SUCCESS ? ERROR_INVALID_DATA : error;
            return;
        }
    }
    const bool tables_valid =
        plan_tables(archive, staging, local_config, request->components, &tables);
    const bool import_config =
        includes(request->components, cxxime::UserBackupComponent::kSettings) ||
        includes(request->components, cxxime::UserBackupComponent::kDeviceSettings) ||
        !tables.taken.empty();
    std::string config_patch;
    const auto imported_data = selected_user_data(archive, request->components);
    const bool hant_data_valid = std::all_of(
        std::begin(kHantDataFiles), std::end(kHantDataFiles), [&](const HantDataFile& file) {
            const auto* entry = find_entry(archive, file.archive_path);
            return !entry || valid_hant_data(file, entry->contents);
        });
    const bool words_valid = std::all_of(
        std::begin(kWordsFiles), std::end(kWordsFiles), [&](const WordsFile& file) {
            const auto* entry = find_entry(archive, file.archive_path);
            return !entry || valid_words_file(entry->contents);
        });
    if (!tables_valid ||
        (import_config &&
         (!make_config_patch(archive, request->components, local_config, tables, &config_patch) ||
          !valid_config_patch(config_patch))) ||
        !session_manager_->validate_user_data(imported_data) || !hant_data_valid || !words_valid ||
        (word_lists && !validate_word_lists_backup(word_lists->contents)) ||
        (phrases && !validate_custom_phrases_backup(phrases->contents)) ||
        !valid_folder_items(staging)) {
        result->error_code = ERROR_INVALID_DATA;
        return;
    }

    // The folders' items first, so that a skin or scheme the settings choose is there when they
    // are applied; then the settings in one change (all taken or none; if not, the items go back
    // out), then the user data, which was checked.
    std::vector<std::pair<std::wstring, std::wstring>> moved;
    std::size_t moved_items = 0;
    std::size_t skipped_items = tables.skipped;
    if (!move_folder_items(staging, request->components, tables, &moved, &moved_items,
                           &skipped_items)) {
        put_back(moved);
        result->error_code = ERROR_CANNOT_MAKE;
        return;
    }
    if (import_config) {
        const nlohmann::json patch = nlohmann::json::parse(config_patch);
        std::string applied_config;
        if (!patch.empty()) {
            if (!config_writer_->submit(cxxime::UserConfigMutationKind::kMergePatch, config_patch,
                                        &applied_config, &error)) {
                result->error_code = error == ERROR_SUCCESS ? ERROR_INVALID_DATA : error;
                put_back(moved);
                return;
            }
            // The sections set (not the ones only removed; the tables are counted as items).
            for (auto section = patch.begin(); section != patch.end(); ++section) {
                if (!section->is_null() && section.key() != "shape_tables") {
                    ++result->imported_count;
                }
            }
        }
    }
    std::size_t imported_data_count = 0;
    std::size_t skipped_data_count = 0;
    if (!imported_data.empty()) {
        session_manager_->merge_user_data(imported_data, &imported_data_count, &skipped_data_count);
    }
    for (const HantDataFile& file : kHantDataFiles) {
        const auto* entry = includes(request->components, file.component)
                                ? find_entry(archive, file.archive_path)
                                : nullptr;
        if (!entry) {
            continue;
        }
        if (session_manager_->user_file_dictionary_open(file.file_name)) {
            std::size_t imported = 0;
            std::size_t skipped = 0;
            session_manager_->merge_user_data({{file.file_name, entry->contents}}, &imported, &skipped);
            imported_data_count += imported;
            skipped_data_count += skipped;
            continue;
        }
        std::string current;
        if (read_user_file(file.file_name, &current) && current.empty() &&
            write_user_file(file.file_name, entry->contents)) {
            ++imported_data_count;
        } else {
            ++skipped_data_count;
        }
    }
    for (const WordsFile& file : kWordsFiles) {
        const auto* entry =
            includes(request->components, cxxime::UserBackupComponent::kUserLexicon)
                ? find_entry(archive, file.archive_path)
                : nullptr;
        std::string current;
        std::size_t added = 0;
        if (!entry || !read_user_file(file.file_name, &current)) {
            skipped_data_count += entry ? 1 : 0;
            continue;
        }
        const std::string merged = merge_words(current, entry->contents, &added);
        if (added == 0) {
            ++skipped_data_count;
        } else if (write_user_file(file.file_name, merged)) {
            ++imported_data_count;
        } else {
            ++skipped_data_count;
        }
    }
    if (word_lists) {
        merge_word_lists_backup(session_manager_, word_lists->contents, &imported_data_count,
                                &skipped_data_count);
    }
    if (phrases) {
        std::size_t added = 0;
        if (merge_custom_phrases_backup(phrases->contents, &added)) imported_data_count += added;
    }
    result->imported_count += imported_data_count + moved_items;
    result->skipped_count += skipped_data_count + skipped_items;
    result->succeeded = true;
    result->error_code = ERROR_SUCCESS;
}

bool UserBackupService::export_backup(const std::wstring& path, std::uint32_t components,
                                      cxxime::UserBackupSummary* summary, unsigned long* error) {
    std::string snapshot_config;
    std::map<std::string, std::string> current_user_data;
    const auto user_data_names = selected_user_data_names(components);
    const bool needs_config = includes(components, cxxime::UserBackupComponent::kSettings) ||
                              includes(components, cxxime::UserBackupComponent::kDeviceSettings);
    if ((needs_config && !config_writer_->snapshot_user_config(&snapshot_config, error)) ||
        (!user_data_names.empty() &&
         !session_manager_->snapshot_user_data(user_data_names, &current_user_data))) {
        return false;
    }
    auto entries = make_entries(snapshot_config, current_user_data, components);
    if (!entries.empty() && includes(components, cxxime::UserBackupComponent::kWordLists)) {
        std::string word_lists = snapshot_word_lists();
        if (!word_lists.empty()) {  // none: left out, the backup reads in older versions
            entries.push_back({cxxime::UserBackupComponent::kWordLists, "wordlists/wordlists.json",
                               std::move(word_lists)});
        }
    }
    if (!entries.empty() && includes(components, cxxime::UserBackupComponent::kPhrases)) {
        std::string phrases = snapshot_custom_phrases();
        if (!phrases.empty()) {  // as the word lists
            entries.push_back({cxxime::UserBackupComponent::kPhrases, "phrases/phrases.ini",
                               std::move(phrases)});
        }
    }
    if (!entries.empty() && !session_manager_->save_language_user_data()) {
        return false;
    }
    for (const HantDataFile& file : kHantDataFiles) {
        if (entries.empty() || !includes(components, file.component)) {
            continue;
        }
        std::string contents;
        if (!read_user_file(file.file_name, &contents)) {
            return false;
        }
        if (!contents.empty()) {  // as the word lists
            entries.push_back({file.component, file.archive_path, std::move(contents)});
        }
    }
    for (const WordsFile& file : kWordsFiles) {
        if (entries.empty() || !includes(components, cxxime::UserBackupComponent::kUserLexicon)) {
            continue;
        }
        std::string contents;
        if (!read_user_file(file.file_name, &contents)) {
            return false;
        }
        if (!contents.empty()) {  // as the word lists
            entries.push_back({cxxime::UserBackupComponent::kUserLexicon, file.archive_path,
                               std::move(contents)});
        }
    }
    if (!entries.empty()) {
        std::vector<cxxime::UserBackupEntry> files = snapshot_folder_files(components);
        entries.insert(entries.end(), std::make_move_iterator(files.begin()),
                       std::make_move_iterator(files.end()));
    }
    return !entries.empty() && cxxime::write_user_backup_archive(path, entries, summary, error);
}
