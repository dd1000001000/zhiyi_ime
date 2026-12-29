// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
//
// Modified by Zhiyi IME Contributors: English learning data, the Privacy page's switches kept per
// computer, items that cannot be used left out and named; the folders of imported schemes and tables, skins and model
// plugins, and Traditional Chinese's user data (#62: one backup to move to another computer); typing statistics, the
// record of AI changes, the input state and the voice sample.

#include "phrase_service.h"
#include "user_backup_service.h"

#include <algorithm>
#include <filesystem>
#include <iterator>
#include <map>
#include <memory>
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
#include <cxxime/own_voice.h>
#include <cxxime/profile_stats.h>
#include <cxxime/scheme_package.h>
#include <cxxime/shuangpin_pack.h>
#include <cxxime/skin_manage.h>
#include <cxxime/skin_package.h>
#include <cxxime/table_source.h>
#include <cxxime/user_backup.h>
#include <cxxime/user_backup_control.h>
#include <cxxime/user_data_merge.h>
#include <cxxime/user_lexicon.h>

#include "config_store.h"
#include "config_write_coordinator.h"
#include "memory_store.h"
#include "plugin_manifest.h"
#include "session_manager.h"
#include "word_list_service.h"

namespace {

struct UserDataMapping {
    const char* archive_path;
    const char* file_name;
    cxxime::UserBackupComponent component;
    // Not in older backups (shared/src/user_backup.cc): one without it imports the rest. Empty
    // (learning_fuzzy.txt without picks): left out of a backup.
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
// saved first); imported through the dictionary when it is open, else merged into the file the
// same way. Empty ones are left out of a backup.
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

using cxxime::UserBackupProblems;

void add_problem(UserBackupProblems* problems, const char* reason, const std::string& name) {
    (*problems)[reason].push_back(name);
}

void add_bad_lines(UserBackupProblems* problems, const std::string& name, std::size_t lines) {
    if (lines != 0) {
        add_problem(problems, cxxime::kBackupBadLines, name + " (" + std::to_string(lines) + ")");
    }
}

// A file edited by hand may start with a BOM, which the readers take for part of the first line.
std::string without_bom(const std::string& contents) {
    return contents.compare(0, 3, "\xEF\xBB\xBF") == 0 ? contents.substr(3) : contents;
}

bool valid_user_data(cxxime::UserBackupComponent component, cxxime::UserDictKind kind,
                     const std::string& contents) {
    switch (component) {
    case cxxime::UserBackupComponent::kUserLexicon:
        return cxxime::UserLexicon::validate_contents(contents, kind);
    case cxxime::UserBackupComponent::kCandidateOrder:
        return cxxime::ManualCandidateOrder::validate_contents(contents, kind);
    case cxxime::UserBackupComponent::kLearning:
        return cxxime::CandidatePreference::validate_contents(contents);
    case cxxime::UserBackupComponent::kDisabledSystemLexicon:
        return cxxime::DisabledSystemLexicon::validate_contents(contents);
    default:
        return false;
    }
}

cxxime::LexiconResource resource_of(cxxime::UserBackupComponent component) {
    switch (component) {
    case cxxime::UserBackupComponent::kCandidateOrder:
        return cxxime::LexiconResource::kManualCandidateOrder;
    case cxxime::UserBackupComponent::kLearning:
        return cxxime::LexiconResource::kCandidatePreference;
    case cxxime::UserBackupComponent::kDisabledSystemLexicon:
        return cxxime::LexiconResource::kDisabledSystemLexicon;
    default:
        return cxxime::LexiconResource::kUserLexicon;
    }
}

// A user file for a backup: without the lines that cannot be used (versions before 1.9.3 refuse
// a whole backup over one).
std::string usable_user_data(const std::string& name, cxxime::UserBackupComponent component,
                             cxxime::UserDictKind kind, const std::string& file_contents,
                             UserBackupProblems* problems) {
    std::string contents = without_bom(file_contents);
    if (valid_user_data(component, kind, contents)) return contents;
    cxxime::UserDataMergeResult usable;
    if (!cxxime::merge_lexicon_resource_contents(resource_of(component), kind, "", contents,
                                                 &usable)) {
        add_problem(problems, cxxime::kBackupBroken, name);
        return {};
    }
    add_bad_lines(problems, name, usable.skipped_count);
    return usable.imported_count == 0 ? std::string() : usable.contents;
}

// Merges `contents` into the user file `name` whose dictionary is not open, as the dictionary does.
bool merge_closed_user_file(const std::string& name, cxxime::UserBackupComponent component,
                            cxxime::UserDictKind kind, const std::string& contents,
                            cxxime::UserDataMergeResult* merged) {
    const std::string path = cxxime::user_data_path(name.c_str());
    const auto merge = [&](auto file) {
        return file->load(path) && file->merge_contents_and_save(contents, merged);
    };
    switch (resource_of(component)) {
    case cxxime::LexiconResource::kManualCandidateOrder:
        return merge(std::make_unique<cxxime::ManualCandidateOrder>(kind));
    case cxxime::LexiconResource::kCandidatePreference:
        return merge(std::make_unique<cxxime::CandidatePreference>(kind));
    case cxxime::LexiconResource::kDisabledSystemLexicon:
        return merge(std::make_unique<cxxime::DisabledSystemLexicon>(kind));
    default:
        return merge(std::make_unique<cxxime::UserLexicon>(kind));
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

bool is_utf8(const std::string& text) {
    return text.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                               static_cast<int>(text.size()), nullptr, 0) > 0;
}

// "code<Tab>text" of a words line (a weight column dropped); "" for a comment, an empty line or
// one that is not a word.
std::string word_key(const std::string& line) {
    if (line.empty() || line[0] == '#' || !is_utf8(line)) return {};
    const std::size_t tab = line.find('\t');
    if (tab == std::string::npos || tab == 0 || tab + 1 >= line.size()) return {};
    return line.substr(0, line.find('\t', tab + 1));
}

// A words file for a backup: without the lines that are not words (as usable_user_data).
std::string usable_words(const std::string& name, const std::string& contents,
                         UserBackupProblems* problems) {
    std::string usable;
    std::size_t bad_lines = 0;
    for (const std::string& line : text_lines(without_bom(contents))) {
        const bool comment = line.empty() || (line[0] == '#' && is_utf8(line));
        if (comment || !word_key(line).empty()) {
            usable += line + '\n';
        } else {
            ++bad_lines;
        }
    }
    add_bad_lines(problems, name, bad_lines);
    return usable;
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

// The folders a backup carries file by file (the "files/" entries of user_backup.h); the plugins
// only come in from older ones. An item is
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
// .order.tsv, .disabled.tsv, .words.tsv (settings/tables_service.h); "" for anything else. A
// built-in table (cangjie5, ...) has user files only.
std::string table_item_id(const FolderEntry& item) {
    if (item.folder) {
        return cxxime::valid_table_id(item.name) ? item.name : std::string();
    }
    const std::size_t dot = item.name.find('.');
    const std::string id = item.name.substr(0, dot);
    const std::string kind = dot == std::string::npos ? std::string() : item.name.substr(dot);
    for (const char* known : {".user.tsv", ".learning.tsv", ".order.tsv", ".disabled.tsv", ".words.tsv"}) {
        if (kind == known && (cxxime::valid_table_id(id) || cxxime::is_builtin_table_id(id))) {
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
        case FolderItems::kPluginFolders:  // not exported
            break;
        }
        if (take) {
            taken.push_back(entry);
        }
    }
    return taken;
}

// Why the file at `path` cannot go into a backup; null when it can. Read shared for writing:
// another program may have it open.
const char* file_problem(const std::wstring& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return GetLastError() == ERROR_SHARING_VIOLATION ? cxxime::kBackupInUse
                                                         : cxxime::kBackupBroken;
    }
    LARGE_INTEGER size = {};
    const bool sized = GetFileSizeEx(file, &size) != FALSE;
    CloseHandle(file);
    if (!sized) return cxxime::kBackupBroken;
    return static_cast<std::uint64_t>(size.QuadPart) > cxxime::kMaxUserBackupFileSize
               ? cxxime::kBackupTooLarge
               : nullptr;
}

// Adds the files of `path` (a file, or a folder and everything in it) as "files/" entries. `name`
// is the path under the user data folder.
void add_folder_files(const BackupFolder& folder, const std::wstring& path,
                      const std::string& archive_path, const std::string& name, bool is_folder,
                      std::vector<cxxime::UserBackupEntry>* entries, UserBackupProblems* problems) {
    if (!is_folder) {
        cxxime::UserBackupComponent component;
        // A name the format does not take is one Windows itself would not make, or too long.
        const char* problem = cxxime::user_backup_component_for_path(archive_path, &component)
                                  ? file_problem(path)
                                  : cxxime::kBackupBroken;
        if (problem) {
            add_problem(problems, problem, name);
            return;
        }
        cxxime::UserBackupEntry entry;
        entry.component = folder.component;
        entry.path = archive_path;
        entry.file = path;
        entries->push_back(std::move(entry));
        return;
    }
    for (const FolderEntry& entry : list_folder(path)) {
        add_folder_files(folder, path + L"\\" + utf8_to_wide(entry.name),
                         archive_path + "/" + entry.name, name + "\\" + entry.name, entry.folder,
                         entries, problems);
    }
}

// Whether an item of `root` (one of kBackupFolders, or its copy in the staging folder) loads as it
// would in place. An imported table's source: table_loads.
bool valid_folder_item(const BackupFolder& folder, const std::wstring& root,
                       const FolderEntry& item) {
    const std::string root_utf8 = wide_to_utf8(root);
    const std::string path = root_utf8 + "\\" + item.name;
    std::string error;
    switch (folder.items) {
    case FolderItems::kTables:
        return !table_item_id(item).empty();
    case FolderItems::kAuxUserFiles:  // lines that do not parse are skipped when read
        return !item.folder;
    case FolderItems::kSchemeFolders: {
        std::string text;
        cxxime::SchemeParseOptions options;
        options.folder_id = item.name;
        cxxime::SchemeManifest manifest;
        cxxime::SchemeReport report;
        const cxxime::SchemeKind kind = std::string(folder.folder) == "schemes\\shuangpin"
                                            ? cxxime::SchemeKind::kShuangpin
                                            : cxxime::SchemeKind::kAuxCode;
        return item.folder && cxxime::valid_scheme_id(item.name) &&
               cxxime::read_scheme_json(path, &text, &error) &&
               cxxime::parse_scheme_manifest(text, options, &manifest, &report) &&
               manifest.kind == kind;
    }
    case FolderItems::kSkinFolders:
        return item.folder && cxxime::valid_skin_id(item.name) &&
               cxxime::load_skin_folder(path).ok();
    case FolderItems::kPluginFolders: {
        cxxime::plugin::Manifest manifest;
        return item.folder &&
               cxxime::plugin::load_manifest(root_utf8, item.name, &manifest, &error);
    }
    }
    return false;
}

std::string folder_item_name(const BackupFolder& folder, const std::string& item) {
    return std::string(folder.folder) + "\\" + item;
}

// The imported tables of a backup (#76) that come in: a table is its "shape_tables" entry, its
// source folder tables\<id>\ and its user files tables\<id>.*.tsv, imported or skipped as one.
struct TablesPlan {
    std::set<std::string> taken;  // ids that come in
    std::set<std::string> kept;   // ids this computer has: its table stays, with its settings
    nlohmann::json entries = nlohmann::json::array();  // the backup's "shape_tables" entries of `taken`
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

// A "shape_tables" path of table `id` ("tables/<id>/source/<name>") under `root` (the user data
// folder, or an import's staging folder); "" when the path is not one, or is not there.
std::wstring table_file(const std::wstring& root, const std::string& id,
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
    const std::wstring file = root + L"\\" + utf8_to_wide(relative);
    const DWORD attributes = GetFileAttributesW(file.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY)
               ? file
               : std::wstring();
}

const cxxime::UserBackupEntry* find_entry(const cxxime::UserBackupArchive& archive,
                                          const char* path) {
    const auto found =
        std::find_if(archive.entries.begin(), archive.entries.end(),
                     [&](const cxxime::UserBackupEntry& entry) { return entry.path == path; });
    return found == archive.entries.end() ? nullptr : &*found;
}

// Whether the source of table `id` under `root` reads, with its entry in `entries` ("shape_tables")
// and the limits of `config`.
bool table_loads(const std::wstring& root, const std::string& id, const nlohmann::json& entries,
                 const cxxime::Config& config, nlohmann::json* found) {
    const auto entry = std::find_if(entries.begin(), entries.end(), [&](const nlohmann::json& e) {
        return table_entry_id(e) == id;
    });
    if (entry == entries.end()) {
        return false;
    }
    const std::wstring file = table_file(root, id, entry->value("file", nlohmann::json()));
    const nlohmann::json schema = entry->value("schema", nlohmann::json(""));
    const std::wstring schema_file = schema == "" ? std::wstring() : table_file(root, id, schema);
    cxxime::TableSource source;
    if (file.empty() || (schema != "" && schema_file.empty()) ||
        !cxxime::read_table_source(wide_to_utf8(file), wide_to_utf8(schema_file),
                                   cxxime::table_limits(config), &source)
             .ok()) {
        return false;
    }
    if (found) {
        *found = *entry;
    }
    return true;
}

// The package's settings with the user's over them.
cxxime::Config config_with(const std::string& user_config) {
    cxxime::Config config;
    config.load(cxxime::data_path("default.json"));
    if (!user_config.empty()) {
        config.load_user_json(user_config);
    }
    return config;
}

// The folders' files for a backup of `components`. An item an import would not take is left out
// and named in *problems.
std::vector<cxxime::UserBackupEntry> snapshot_folder_files(std::uint32_t components,
                                                           const std::string& user_config,
                                                           UserBackupProblems* problems) {
    std::vector<cxxime::UserBackupEntry> entries;
    for (const BackupFolder& folder : kBackupFolders) {
        if (!includes(components, folder.component)) {
            continue;
        }
        const std::wstring root = user_folder(folder.folder);
        const std::vector<FolderEntry> items = folder_items(root, folder.items);
        std::set<std::string> broken;  // by item name; the tables' by id
        if (folder.items == FolderItems::kTables) {
            const std::wstring user_data = std::filesystem::path(root).parent_path().wstring();
            const nlohmann::json tables = shape_tables_of(user_config);
            const cxxime::Config config = config_with(user_config);
            std::set<std::string> ids;
            for (const FolderEntry& item : items) ids.insert(table_item_id(item));
            for (const std::string& id : ids) {
                if (!cxxime::is_builtin_table_id(id) &&
                    !table_loads(user_data, id, tables, config, nullptr)) {
                    broken.insert(id);
                }
            }
        } else {
            for (const FolderEntry& item : items) {
                if (!valid_folder_item(folder, root, item)) {
                    broken.insert(item.name);
                }
            }
        }
        for (const std::string& item : broken) {
            add_problem(problems, cxxime::kBackupBroken, folder_item_name(folder, item));
        }
        for (const FolderEntry& item : items) {
            const bool table = folder.items == FolderItems::kTables;
            const std::string name = table ? table_item_id(item) : item.name;
            if (broken.count(name) != 0) {
                continue;
            }
            add_folder_files(folder, root + L"\\" + utf8_to_wide(item.name),
                             folder.archive_prefix + item.name, folder_item_name(folder, item.name),
                             item.folder, &entries, problems);
        }
    }
    if (includes(components, cxxime::UserBackupComponent::kSkins)) {
        const std::string skins = cxxime::user_data_path("skins");
        for (const auto& [id, name] : cxxime::read_skin_names({skins, {}})) {
            for (cxxime::UserBackupEntry& entry : entries) {
                if (entry.path == "files/skins/" + id + "/skin.json") entry.note = name;
            }
        }
    }
    return entries;
}

// Takes the items of the import that do not load out of `staging` and names them in *problems.
void remove_broken_items(const std::wstring& staging, std::uint32_t components,
                         UserBackupProblems* problems) {
    for (const BackupFolder& folder : kBackupFolders) {
        const std::wstring root = staging + L"\\" + utf8_to_wide(folder.folder);
        for (const FolderEntry& item : list_folder(root)) {
            if (!includes(components, folder.component) || valid_folder_item(folder, root, item)) {
                continue;
            }
            std::error_code error;
            std::filesystem::remove_all(root + L"\\" + utf8_to_wide(item.name), error);
            add_problem(problems, cxxime::kBackupBroken, folder_item_name(folder, item.name));
        }
    }
}

// Which of the tables the import put in `staging` come in: those that read, with a "shape_tables"
// entry in the backup's settings and an id this computer does not have (in its settings or under
// tables\). One that does not read is named in *problems.
TablesPlan plan_tables(const cxxime::UserBackupArchive& archive, const std::wstring& staging,
                       const std::string& local_config, std::uint32_t components,
                       UserBackupProblems* problems) {
    TablesPlan plan;
    if (!includes(components, cxxime::UserBackupComponent::kTables)) {
        return plan;
    }
    std::set<std::string> staged;
    for (const FolderEntry& item : list_folder(staging + L"\\tables")) {
        const std::string id = table_item_id(item);
        if (!cxxime::is_builtin_table_id(id)) staged.insert(id);  // else: merge_builtin_table_files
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
    // The limits the tables are loaded with here afterwards: the backup's settings may have
    // raised tables.import_max_entries for one of them.
    cxxime::Config config = config_with(local_config);
    if (settings && includes(components, cxxime::UserBackupComponent::kSettings)) {
        config.load_user_json(settings->contents);
    }
    for (const std::string& id : staged) {
        nlohmann::json entry;
        if (local.count(id) != 0) {
            plan.kept.insert(id);
        } else if (table_loads(staging, id, entries, config, &entry)) {
            plan.taken.insert(id);
            plan.entries.push_back(std::move(entry));
        } else {
            add_problem(problems, cxxime::kBackupBroken, "tables\\" + id);
        }
    }
    return plan;
}

// Moves the import's items from `staging` into place; one whose name is taken there is skipped
// (this computer's stays: delete it first to take the backup's). Under tables\ only the items of
// `tables.taken` move (their ids are not here: they all move). *moved are the items moved, as
// {from, to}, for put_back; *moved_count counts them, a table once. One that does not move for
// another reason is named in *problems; false when it is a taken table's.
bool move_folder_items(const std::wstring& staging, std::uint32_t components,
                       const TablesPlan& tables,
                       std::vector<std::pair<std::wstring, std::wstring>>* moved,
                       std::size_t* moved_count, std::size_t* skipped,
                       UserBackupProblems* problems) {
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
                continue;  // kept, or a built-in table's (merge_builtin_table_files)
            }
            const std::wstring name = utf8_to_wide(item.name);
            const std::wstring source = from + L"\\" + name;
            const std::wstring destination = to + L"\\" + name;
            std::error_code error;
            std::filesystem::create_directories(to, error);
            const bool here = GetFileAttributesW(destination.c_str()) != INVALID_FILE_ATTRIBUTES;
            if (!here && MoveFileExW(source.c_str(), destination.c_str(), 0)) {
                moved->emplace_back(source, destination);
                *moved_count += table_folder ? 0 : 1;
            } else if (table_folder) {
                tables_moved = false;
            } else if (here) {
                ++*skipped;
            } else {
                add_problem(problems, cxxime::kBackupNotWritten, folder_item_name(folder, item.name));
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

// A whole file; missing = empty. False when it cannot be read.
bool read_whole_file(const std::wstring& path, std::string* contents) {
    contents->clear();
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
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

bool read_user_file(const char* name, std::string* contents) {
    return read_whole_file(user_folder(name), contents);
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

// The switches of the Privacy page, and the one that lets plugins into private boxes, stay as they are on each computer
// (docs/privacy.md): they are in no backup, and one that has them does not change them. Besides these, the whole
// "privacy" section.
struct PrivacySwitch {
    const char* section;
    const char* key;
};
constexpr PrivacySwitch kPrivacySwitches[] = {{"profile", "enabled"}, {"diagnostics", "trace_mode"},
                                              {"plugins", "in_private_boxes"}};

void take_privacy_switches(nlohmann::json* config) {
    config->erase("privacy");
    for (const PrivacySwitch& item : kPrivacySwitches) {
        const auto section = config->find(item.section);
        if (section == config->end()) continue;
        if (section->is_object()) section->erase(item.key);
        // One that is no object would replace this computer's section, the switch with it.
        if (!section->is_object() || section->empty()) config->erase(section);
    }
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

// The settings as a backup has them.
bool portable_config(const std::string& config_json, std::string* portable) {
    try {
        nlohmann::json config = nlohmann::json::parse(config_json);
        if (!config.is_object()) {
            return false;
        }
        complete_punctuation_tables(&config, true);
        take_privacy_switches(&config);
        *portable = config.dump(4) + "\n";
        return true;
    } catch (const nlohmann::json::exception&) {
        return false;
    }
}

// A backup without the keys for punctuation and full/half width is from before 1.9.5 and means the old ones
// (Config::load_user): this computer's are removed, with the other switch keys the backup lacks, so that no key
// is given twice. For a backup without kWholeSettingsNote (the others replace all of the settings).
void bring_old_switch_keys(const nlohmann::json& portable, nlohmann::json* imported) {
    const nlohmann::json keys = portable.value("shortcuts", nlohmann::json::object());
    if (keys.contains("punct_toggle") && keys.contains("shape_toggle")) return;
    for (const char* key : {"ascii_toggle", "english_style", "punct_toggle", "shape_toggle", "voice_input"}) {
        if (!keys.contains(key)) (*imported)["shortcuts"][key] = nullptr;
    }
}

// A section of a merge patch that sets nothing: null, or nulls only.
bool only_removes(const nlohmann::json& section) {
    return section.is_null() ||
           (section.is_object() && !section.empty() &&
            std::all_of(section.begin(), section.end(), [](const nlohmann::json& value) { return value.is_null(); }));
}

// Adds a null for every key of `local` that `patch` lacks: merged into `local`, it gives `patch`.
void remove_other_keys(const nlohmann::json& local, nlohmann::json* patch) {
    for (const auto& [key, value] : local.items()) {
        if (!patch->contains(key)) {
            (*patch)[key] = nullptr;
        } else if (value.is_object() && (*patch)[key].is_object()) {
            remove_other_keys(value, &(*patch)[key]);
        }
    }
}

// This computer's settings that a whole backup's replace: not the ones that stay on the
// computer, its tables and their settings.
nlohmann::json replaced_settings(const std::string& local_config) {
    nlohmann::json local = nlohmann::json::parse(local_config);
    take_privacy_switches(&local);
    local.erase("shape_tables");
    if (local.contains("methods") && local["methods"].is_object()) {
        for (auto& language : local["methods"]) {
            for (const nlohmann::json& table : shape_tables_of(local_config)) {
                if (language.is_object()) language.erase("table:" + table_entry_id(table));
            }
        }
    }
    return local;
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
            take_privacy_switches(&portable);  // an older backup has some of them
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
            if (entry->note == cxxime::kWholeSettingsNote) {
                // No fuzzy pairs is written out: settings without the key are an earlier version's
                // (settle_first_settings in config_store.cc).
                nlohmann::json& engine = imported["engine"];
                if (engine.is_null()) engine = nlohmann::json::object();
                if (engine.is_object() && !engine.contains("fuzzy_groups")) {
                    engine["fuzzy_groups"] = nlohmann::json::array();
                }
                const nlohmann::json replaced = replaced_settings(local_config);
                for (const PrivacySwitch& item : kPrivacySwitches) {
                    // Not the whole section goes: this computer's switch stays in it.
                    if (replaced.contains(item.section) && !imported.contains(item.section)) {
                        imported[item.section] = nlohmann::json::object();
                    }
                }
                remove_other_keys(replaced, &imported);
            } else {
                bring_old_switch_keys(portable, &imported);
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
    if (includes(components, cxxime::UserBackupComponent::kSettings)) {
        std::string portable;
        if (!portable_config(config_json, &portable)) {
            return {};
        }
        entries.push_back({cxxime::UserBackupComponent::kSettings, "config/settings.json",
                           std::move(portable), {}, 0, cxxime::kWholeSettingsNote});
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
    return std::all_of(std::begin(kUserDataMappings), std::end(kUserDataMappings),
                       [&](const UserDataMapping& mapping) {
                           return !includes(components, mapping.component) ||
                                  mapping.optional || find_entry(archive, mapping.archive_path);
                       });
}

// The settings with `patch` merged in load on top of the package defaults.
bool valid_config_patch(const std::string& local_config, const std::string& patch) {
    nlohmann::json merged = nlohmann::json::parse(local_config.empty() ? "{}" : local_config);
    merged.merge_patch(nlohmann::json::parse(patch));
    cxxime::Config config;
    return config.load(cxxime::data_path("default.json")) && config.load_user_json(merged.dump());
}

cxxime::UserDictKind kind_of(const UserDataMapping& mapping) {
    return std::string(mapping.file_name).find("wubi") != std::string::npos
               ? cxxime::UserDictKind::WUBI
               : cxxime::UserDictKind::PINYIN;
}

// The user data of `components` as it is now, by file name. False when it cannot be saved; what
// cannot be read or used is left out and named in *problems.
bool snapshot_user_data(SessionManager* sessions, std::uint32_t components,
                        std::map<std::string, std::string>* files, UserBackupProblems* problems) {
    for (const UserDataMapping& mapping : kUserDataMappings) {
        if (!includes(components, mapping.component)) {
            continue;
        }
        const std::string name = mapping.file_name;
        std::map<std::string, std::string> one;
        if (sessions->snapshot_user_data({name}, &one)) {
            (*files)[name] = std::move(one[name]);
            continue;
        }
        std::string contents;
        const bool read = read_user_file(mapping.file_name, &contents);
        if (read && sessions->validate_user_data({{name, contents}})) {
            return false;  // the file is good: what is in memory could not be saved
        }
        if (read && ends_with(name, ".tsv")) {
            (*files)[name] =
                usable_user_data(name, mapping.component, kind_of(mapping), contents, problems);
        } else {
            add_problem(problems, cxxime::kBackupBroken, name);
            (*files)[name].clear();
        }
    }
    return true;
}

// What an import did with the user data files.
struct UserDataImport {
    std::size_t imported = 0;
    std::size_t skipped = 0;  // files with nothing new, and a voice sample this computer has its own of
    UserBackupProblems* problems = nullptr;
};

// Merges a backup's file into a dictionary that is open.
void merge_into_open(SessionManager* sessions, const std::string& name, const std::string& contents,
                     UserDataImport* import) {
    std::size_t imported = 0;
    std::size_t bad_lines = 0;
    std::vector<std::string> failed;
    sessions->merge_user_data({{name, without_bom(contents)}}, &imported, &bad_lines, &failed);
    import->imported += imported;
    add_bad_lines(import->problems, name, bad_lines);
    if (!failed.empty()) {
        add_problem(import->problems, cxxime::kBackupNotWritten, name);
    }
}

// Merges a backup's file of a dictionary that is opened when first used (Traditional's, a table's).
void merge_user_file(SessionManager* sessions, const std::string& name,
                     cxxime::UserBackupComponent component, cxxime::UserDictKind kind,
                     const std::string& contents, UserDataImport* import) {
    if (sessions->user_file_dictionary_open(name)) {
        merge_into_open(sessions, name, contents, import);
        return;
    }
    cxxime::UserDataMergeResult merged;
    if (!merge_closed_user_file(name, component, kind, without_bom(contents), &merged)) {
        add_problem(import->problems, cxxime::kBackupNotWritten, name);
        return;
    }
    import->imported += merged.imported_count;
    add_bad_lines(import->problems, name, merged.skipped_count);
}

// Adds a backup's words (造词) to the words file `name`; an open table reads the file again.
void merge_words_file(const std::string& name, const std::string& contents, UserDataImport* import) {
    const std::string words = usable_words(name, contents, import->problems);
    std::string current;
    std::size_t added = 0;
    if (!read_user_file(name.c_str(), &current)) {
        add_problem(import->problems, cxxime::kBackupNotWritten, name);
        return;
    }
    const std::string merged = merge_words(current, words, &added);
    if (added == 0) {
        ++import->skipped;
    } else if (write_user_file(name.c_str(), merged)) {
        ++import->imported;
    } else {
        add_problem(import->problems, cxxime::kBackupNotWritten, name);
    }
}

// The user files of the built-in tables (tables\cangjie5.learning.tsv, ...) the import put in
// `staging`: every computer has these tables, so they are merged.
void merge_builtin_table_files(SessionManager* sessions, const std::wstring& staging,
                               UserDataImport* import) {
    const std::pair<const char*, cxxime::UserBackupComponent> kinds[] = {
        {".user.tsv", cxxime::UserBackupComponent::kUserLexicon},
        {".learning.tsv", cxxime::UserBackupComponent::kLearning},
        {".order.tsv", cxxime::UserBackupComponent::kCandidateOrder},
        {".disabled.tsv", cxxime::UserBackupComponent::kDisabledSystemLexicon},
    };
    const std::wstring folder = staging + L"\\tables";
    for (const FolderEntry& item : list_folder(folder)) {
        if (!cxxime::is_builtin_table_id(table_item_id(item))) {
            continue;
        }
        const std::string name = "tables\\" + item.name;
        std::string contents;
        if (!read_whole_file(folder + L"\\" + utf8_to_wide(item.name), &contents)) {
            add_problem(import->problems, cxxime::kBackupTooLarge, name);
            continue;
        }
        if (contents.empty()) {
            continue;
        }
        std::error_code error;
        std::filesystem::create_directories(user_folder("tables"), error);
        if (ends_with(name, ".words.tsv")) {
            merge_words_file(name, contents, import);
            continue;
        }
        for (const auto& [suffix, component] : kinds) {
            if (ends_with(name, suffix)) {
                merge_user_file(sessions, name, component, cxxime::UserDictKind::WUBI, contents,
                                import);
            }
        }
    }
}

// The files that go with the settings. But for the voice sample their contents are in memory while the
// server runs: the entry is made from there and an import goes in there, so a later save does not undo it.
constexpr char kInputStatePath[] = "state/input_state.json";
constexpr char kProfileStatsPath[] = "state/profile_stats.json";
constexpr char kAiChangesPath[] = "state/ai_changes.json";
constexpr char kNotesPath[] = "state/notes.json";
constexpr char kVoiceSamplePath[] = "state/own-voice-sample.wav";
constexpr std::size_t kMaxStateFileSize = 16 * 1024 * 1024;

std::string state_file_name(const std::string& archive_path) {
    return archive_path.substr(archive_path.find('/') + 1);
}

void add_state_entries(SessionManager* sessions, const AiChangesBackup& ai_changes,
                       std::vector<cxxime::UserBackupEntry>* entries, UserBackupProblems* problems) {
    const auto add = [&](const char* path, std::string contents) {
        if (contents.size() > kMaxStateFileSize) {
            add_problem(problems, cxxime::kBackupTooLarge, state_file_name(path));
        } else if (!contents.empty()) {
            entries->push_back({cxxime::UserBackupComponent::kSettings, path, std::move(contents)});
        }
    };
    add(kInputStatePath, sessions->input_state_json());
    const nlohmann::json stats = cxxime::ProfileStats::instance().to_json();
    if (!stats["days"].empty()) add(kProfileStatsPath, stats.dump(1));
    std::string changes;
    if (ai_changes.save && !ai_changes.save(&changes)) {
        add_problem(problems, cxxime::kBackupBroken, state_file_name(kAiChangesPath));
    }
    add(kAiChangesPath, std::move(changes));
    std::string notes;
    if (!MemoryStore::instance().backup(&notes)) add_problem(problems, cxxime::kBackupInUse, state_file_name(kNotesPath));
    add(kNotesPath, std::move(notes));
    std::vector<float> sample;
    if (cxxime::voice::read_own_voice_sample(&sample)) {
        add(kVoiceSamplePath, cxxime::voice::own_voice_sample_to_wav(sample));
    } else if (GetFileAttributesW(cxxime::voice::own_voice_sample_path().c_str()) !=
               INVALID_FILE_ATTRIBUTES) {
        add_problem(problems, cxxime::kBackupBroken, state_file_name(kVoiceSamplePath));
    }
}

// The statistics and the input state are saved again later when they cannot be written now.
const char* merge_profile_stats(const std::string& contents, bool* changed) {
    cxxime::ProfileStats& stats = cxxime::ProfileStats::instance();
    if (!stats.merge(nlohmann::json::parse(contents, nullptr, false), changed)) {
        return cxxime::kBackupBroken;
    }
    return !*changed || stats.flush(true) ? nullptr : cxxime::kBackupNotWritten;
}

const char* import_input_state(SessionManager* sessions, const std::string& contents, bool* changed) {
    if (!sessions->import_input_state(contents, changed)) return cxxime::kBackupBroken;
    return !*changed || sessions->save_input_state() ? nullptr : cxxime::kBackupNotWritten;
}

// Taken when this computer has none: its own stays.
const char* import_voice_sample(const std::string& contents, bool* changed, std::size_t* skipped) {
    std::vector<float> sample;
    if (!cxxime::voice::own_voice_sample_from_wav(contents, &sample)) return cxxime::kBackupBroken;
    std::vector<float> mine;
    if (cxxime::voice::read_own_voice_sample(&mine)) {
        ++*skipped;
        return nullptr;
    }
    *changed = cxxime::voice::write_own_voice_sample(sample);
    return *changed ? nullptr : cxxime::kBackupNotWritten;
}

// After the settings: the statistics' latency bounds, the record's length and the ticked languages
// are the backup's then.
void import_state_entries(const cxxime::UserBackupArchive& archive, SessionManager* sessions,
                          const AiChangesBackup& ai_changes, UserDataImport* import) {
    const auto take = [&](const char* path, const auto& merge) {
        const auto* entry = find_entry(archive, path);
        if (!entry) return;
        bool changed = false;
        const char* problem = entry->contents.size() > kMaxStateFileSize
                                  ? cxxime::kBackupTooLarge
                                  : merge(without_bom(entry->contents), &changed);
        if (problem) {
            add_problem(import->problems, problem, state_file_name(path));
        } else if (changed) {
            ++import->imported;
        }
    };
    take(kProfileStatsPath, &merge_profile_stats);
    if (ai_changes.merge) take(kAiChangesPath, ai_changes.merge);
    take(kNotesPath, [](const std::string& contents, bool* changed) { return MemoryStore::instance().merge(contents, changed); });
    take(kInputStatePath, [&](const std::string& contents, bool* changed) {
        return import_input_state(sessions, contents, changed);
    });
    take(kVoiceSamplePath, [&](const std::string& contents, bool* changed) {
        return import_voice_sample(contents, changed, &import->skipped);
    });
}

// Gives the skins that came in (`moved`, move_folder_items) the names the user had given them.
void restore_skin_names(const cxxime::UserBackupArchive& archive,
                        const std::vector<std::pair<std::wstring, std::wstring>>& moved,
                        UserBackupProblems* problems) {
    const std::string skins = cxxime::user_data_path("skins");
    for (const cxxime::UserBackupEntry& entry : archive.entries) {
        const std::string prefix = "files/skins/";
        if (entry.note.empty() || entry.path.compare(0, prefix.size(), prefix) != 0) {
            continue;
        }
        const std::string id =
            entry.path.substr(prefix.size(), entry.path.find('/', prefix.size()) - prefix.size());
        const std::wstring folder = user_folder("skins") + L"\\" + utf8_to_wide(id);
        const bool came_in = std::any_of(moved.begin(), moved.end(),
                                         [&](const auto& item) { return item.second == folder; });
        if (came_in && !cxxime::rename_user_skin({skins, {}}, id, entry.note).ok) {
            add_problem(problems, cxxime::kBackupNotWritten, "skins\\.names.json");
        }
    }
}

} // namespace

UserBackupService::UserBackupService(SessionManager* session_manager,
                                     ConfigWriteCoordinator* config_writer,
                                     AiChangesBackup ai_changes)
    : session_manager_(session_manager)
    , config_writer_(config_writer)
    , ai_changes_(std::move(ai_changes)) {}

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
        result.succeeded = export_backup(path, request.components, &result, &error);
        result.error_code = result.succeeded
                                ? ERROR_SUCCESS
                                : (error == ERROR_SUCCESS ? ERROR_INVALID_DATA : error);
        return cxxime::encode_user_backup_result(result, response_payload);
    }
    if (request.operation != cxxime::UserBackupOperation::kImport) {
        result.error_code = ERROR_INVALID_DATA;
        return cxxime::encode_user_backup_result(result, response_payload);
    }

    // Import: a damaged archive or settings that are refused import nothing; else an item that
    // cannot be used is left out and named, and the rest comes in. The folders' files are unpacked
    // to a staging folder first and checked there.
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
    if (includes(request->components, cxxime::UserBackupComponent::kSettings) ||
        includes(request->components, cxxime::UserBackupComponent::kTables)) {
        if (!config_writer_->snapshot_user_config(&local_config, &error)) {
            result->error_code = error == ERROR_SUCCESS ? ERROR_INVALID_DATA : error;
            return;
        }
    }
    remove_broken_items(staging, request->components, &result->problems);
    const TablesPlan tables =
        plan_tables(archive, staging, local_config, request->components, &result->problems);
    const bool import_config =
        includes(request->components, cxxime::UserBackupComponent::kSettings) ||
        !tables.taken.empty();
    std::string config_patch;
    if (import_config &&
        (!make_config_patch(archive, request->components, local_config, tables, &config_patch) ||
         !valid_config_patch(local_config, config_patch))) {
        result->error_code = ERROR_INVALID_DATA;
        return;
    }

    // The folders' items first, so that a skin or scheme the settings choose is there when they
    // are applied; then the settings in one change (all taken or none; if not, the items go back
    // out), then the user data.
    std::vector<std::pair<std::wstring, std::wstring>> moved;
    std::size_t moved_items = 0;
    std::size_t skipped_items = tables.kept.size();
    if (!move_folder_items(staging, request->components, tables, &moved, &moved_items,
                           &skipped_items, &result->problems)) {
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
                if (!only_removes(*section) && section.key() != "shape_tables") {
                    ++result->imported_count;
                }
            }
        }
    }
    restore_skin_names(archive, moved, &result->problems);
    UserDataImport data;
    data.problems = &result->problems;
    for (const UserDataMapping& mapping : kUserDataMappings) {
        const auto* entry = includes(request->components, mapping.component)
                                ? find_entry(archive, mapping.archive_path)
                                : nullptr;
        if (!entry || entry->contents.empty()) {
            continue;
        }
        // The dictionaries take the lines they can use; the other files are read as a whole.
        if (!ends_with(mapping.file_name, ".tsv") &&
            !session_manager_->validate_user_data({{mapping.file_name, entry->contents}})) {
            add_problem(data.problems, cxxime::kBackupBroken, mapping.file_name);
            continue;
        }
        merge_into_open(session_manager_, mapping.file_name, entry->contents, &data);
    }
    for (const HantDataFile& file : kHantDataFiles) {
        const auto* entry = includes(request->components, file.component)
                                ? find_entry(archive, file.archive_path)
                                : nullptr;
        if (entry) {
            merge_user_file(session_manager_, file.file_name, file.component, file.kind,
                            entry->contents, &data);
        }
    }
    for (const WordsFile& file : kWordsFiles) {
        const auto* entry =
            includes(request->components, cxxime::UserBackupComponent::kUserLexicon)
                ? find_entry(archive, file.archive_path)
                : nullptr;
        if (entry) {
            merge_words_file(file.file_name, entry->contents, &data);
        }
    }
    if (includes(request->components, cxxime::UserBackupComponent::kTables)) {
        merge_builtin_table_files(session_manager_, staging, &data);
    }
    if (word_lists) {
        merge_word_lists_backup(session_manager_, word_lists->contents, &data.imported,
                                &data.skipped, data.problems);
    }
    session_manager_->apply_word_lists();  // what was learned of a disabled list's words may have come in
    if (phrases) {
        merge_custom_phrases_backup(phrases->contents, &data.imported, data.problems);
    }
    if (includes(request->components, cxxime::UserBackupComponent::kSettings)) {
        import_state_entries(archive, session_manager_, ai_changes_, &data);
        std::string imported_config;
        if (config_writer_->snapshot_user_config(&imported_config, &error)) {
            cxxime::Config config = config_with(imported_config);
            for (const std::string& id : take_out_missing_plugins(&config)) {
                add_problem(&result->problems, cxxime::kBackupNoPlugin, id);
            }
        }
    }
    result->imported_count += data.imported + moved_items;
    result->skipped_count += data.skipped + skipped_items;
    result->succeeded = true;
    result->error_code = ERROR_SUCCESS;
}

bool UserBackupService::export_backup(const std::wstring& path, std::uint32_t components,
                                      cxxime::UserBackupControlResult* result,
                                      unsigned long* error) {
    UserBackupProblems* problems = &result->problems;
    std::string snapshot_config;
    std::map<std::string, std::string> current_user_data;
    const bool needs_config = includes(components, cxxime::UserBackupComponent::kSettings) ||
                              includes(components, cxxime::UserBackupComponent::kTables);
    if ((needs_config && !config_writer_->snapshot_user_config(&snapshot_config, error)) ||
        !snapshot_user_data(session_manager_, components, &current_user_data, problems)) {
        return false;
    }
    auto entries = make_entries(snapshot_config, current_user_data, components);
    if (!entries.empty() && includes(components, cxxime::UserBackupComponent::kSettings)) {
        add_state_entries(session_manager_, ai_changes_, &entries, problems);
    }
    if (!entries.empty() && includes(components, cxxime::UserBackupComponent::kPhrases)) {
        std::string phrases = snapshot_custom_phrases(problems);
        if (!phrases.empty()) {  // none: left out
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
            add_problem(problems, cxxime::kBackupBroken, file.file_name);
            continue;
        }
        contents = usable_user_data(file.file_name, file.component, file.kind, contents, problems);
        if (!contents.empty()) {  // as the phrases
            entries.push_back({file.component, file.archive_path, std::move(contents)});
        }
    }
    for (const WordsFile& file : kWordsFiles) {
        if (entries.empty() || !includes(components, cxxime::UserBackupComponent::kUserLexicon)) {
            continue;
        }
        std::string contents;
        if (!read_user_file(file.file_name, &contents)) {
            add_problem(problems, cxxime::kBackupBroken, file.file_name);
            continue;
        }
        contents = usable_words(file.file_name, contents, problems);
        if (!contents.empty()) {  // as the phrases
            entries.push_back({cxxime::UserBackupComponent::kUserLexicon, file.archive_path,
                               std::move(contents)});
        }
    }
    if (!entries.empty() && includes(components, cxxime::UserBackupComponent::kWordLists)) {
        // Last of the entries held in memory: the lists get the room the others leave.
        std::uint64_t used = 0;
        for (const cxxime::UserBackupEntry& entry : entries) used += entry.contents.size();
        const std::uint64_t room =
            cxxime::kMaxUserBackupArchiveSize - (std::min)(used, cxxime::kMaxUserBackupArchiveSize);
        std::string word_lists = snapshot_word_lists(
            static_cast<std::size_t>((std::min)(room, cxxime::kMaxUserBackupEntrySize)), problems);
        if (!word_lists.empty()) {  // as the phrases
            entries.push_back({cxxime::UserBackupComponent::kWordLists, "wordlists/wordlists.json",
                               std::move(word_lists)});
        }
    }
    if (!entries.empty()) {
        std::vector<cxxime::UserBackupEntry> files =
            snapshot_folder_files(components, snapshot_config, problems);
        entries.insert(entries.end(), std::make_move_iterator(files.begin()),
                       std::make_move_iterator(files.end()));
    }
    return !entries.empty() && cxxime::write_user_backup_archive(path, entries, &result->summary, error);
}
