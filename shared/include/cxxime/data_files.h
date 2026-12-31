// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The list of everything Zhiyi puts directly into its data folders (data_path.h: user_data_dir()
// and local_data_dir()). The uninstaller and Settings' move of the data folder delete only what is
// on it; anything else there is the user's own and stays.
//
// A new file or folder in a data folder must be added here (data_files_test checks the calls of
// user_data_path and local_data_path). Never remove a name: older versions left
// their files on users' computers.
#ifndef CXXIME_DATA_FILES_H_
#define CXXIME_DATA_FILES_H_

#include <cstddef>
#include <cwchar>
#include <string>

#include <windows.h>

namespace cxxime {

// Holds local_data_dir() when the user chose a data folder: the same list applies inside it.
constexpr wchar_t kLocalDataFolder[] = L"local";

// Folders: with everything in them.
constexpr const wchar_t* kDataFolders[] = {
    // user_data_dir()
    L".backup-staging", L"auxcode", L"glossary", L"logs", L"phrases", L"plugins", L"schemes", L"skins",
    L"tables", L"updates", L"wordlists",
    // local_data_dir(), which has a "tables" too
    L"laya-cache", L"plugin-data", L"translator", L"uni", L"uni-1.7b", L"voice", L"voice-own",
    L"voice-qwen3-asr", L"webview2",
};

constexpr const wchar_t* kDataFiles[] = {
    // user_data_dir()
    L".zhiyi-write-test", L"ai_changes.json", L"backup-state.json", L"default.json",
    L"default.json.installer.tmp", L"input_state.json", L"learning_english.json", L"learning_fuzzy.txt",
    L"learning_typo.txt", L"notes.json", L"notes.broken.json", L"notes.broken.2.json", L"profile_stats.json",
    L"update-state.json",
    L"candidate_order_jyutping.tsv", L"candidate_order_pinyin.tsv", L"candidate_order_pinyin_hant.tsv",
    L"candidate_order_wubi.tsv", L"candidate_order_wubi_hant.tsv",
    L"disabled_jyutping.tsv", L"disabled_pinyin.tsv", L"disabled_pinyin_hant.tsv", L"disabled_wubi.tsv",
    L"disabled_wubi_hant.tsv",
    L"learning_jyutping.tsv", L"learning_pinyin.tsv", L"learning_pinyin_hant.tsv", L"learning_wubi.tsv",
    L"learning_wubi_hant.tsv",
    L"user_jyutping.tsv", L"user_pinyin.tsv", L"user_pinyin_hant.tsv", L"user_wubi.tsv",
    L"user_wubi_hant.tsv",
    L"words_wubi.tsv", L"words_wubi_hant.tsv",
    // local_data_dir()
    L"app_languages.json", L"app_languages.json.tmp",
    L"own-voice-sample.wav", L"plugin_consent.json", L"plugin_status.json", L"settings-window.json", L"skin_loading",
    L"skin_status.json", L"translator-gpu.json", L"voice-gpu.json",
    // Versions before 1.4
    L"learning_composition.tsv", L"user_pinyin.tsv.noncanonical",
    // Versions before 1.6.5
    L"laya-gpu.json",
};

// `name` is `file`, or its temporary copy left by an interrupted write: <file>.tmp, .tmp<pid> or
// .tmp.<pid>.<number>.
inline bool is_data_file_or_temporary(const std::wstring& name, const wchar_t* file) {
    const std::size_t length = std::wcslen(file);
    if (_wcsnicmp(name.c_str(), file, length) != 0) return false;
    const std::wstring rest = name.substr(length);
    return rest.empty() ||
           (_wcsnicmp(rest.c_str(), L".tmp", 4) == 0 && rest.find_first_not_of(L".0123456789", 4) == std::wstring::npos);
}

// Whether an entry directly in a data folder is Zhiyi's. kLocalDataFolder is not one of them: what
// is in it has to be looked at in the same way.
inline bool is_data_entry(const std::wstring& name, bool folder) {
    if (folder) {
        for (const wchar_t* known : kDataFolders) {
            if (_wcsicmp(name.c_str(), known) == 0) return true;
        }
        return false;
    }
    for (const wchar_t* known : kDataFiles) {
        if (is_data_file_or_temporary(name, known)) return true;
    }
    return false;
}

}  // namespace cxxime

#endif  // CXXIME_DATA_FILES_H_
