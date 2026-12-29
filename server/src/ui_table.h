// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The UI string tables data/ui.<language>.json, the same files Settings reads, for what the server shows itself. A word
// a table lacks (a damaged install) has an English fallback in the code.
#ifndef CXXIME_SERVER_UI_TABLE_H_
#define CXXIME_SERVER_UI_TABLE_H_

#include <map>
#include <mutex>
#include <string>
#include <unordered_map>

class UiTable {
public:
    explicit UiTable(const std::string& json_text);
    // `fallback` when `key` is missing, no string or empty.
    std::wstring word(const char* key, const std::wstring& fallback) const;

    // The text of the table `code` ("zh-CN", "zh-TW", "en-US"; cxxime::ime_ui_table) in the data folder.
    static std::string read(const std::string& code);

private:
    std::unordered_map<std::string, std::wstring> words_;
};

// What `make` takes out of the table `code`, read when it is first asked for.
template <typename Words>
const Words& words_of_table(const std::string& code, Words (*make)(const std::string& json_text)) {
    static std::mutex mutex;
    static std::map<std::string, Words> made;  // its entries never move or go
    const std::lock_guard<std::mutex> lock(mutex);
    const auto found = made.find(code);
    return found != made.end() ? found->second : made.emplace(code, make(UiTable::read(code))).first->second;
}

#endif  // CXXIME_SERVER_UI_TABLE_H_
