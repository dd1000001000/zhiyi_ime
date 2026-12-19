// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 造词 for shape tables: the table's own words (table_words.h).

#include <cxxime/table_words.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

#include <cxxime/candidate_store.h>
#include <cxxime/dict.h>
#include <cxxime/table_word_code.h>
#include <cxxime/utf8_path.h>
#include <cxxime/word_list.h>

namespace cxxime {

namespace {

constexpr char kHeader[] = "# Zhiyi table words: code<Tab>text\n";

std::vector<std::string> characters(std::string_view text) {
    std::vector<std::string> out;
    std::size_t i = 0;
    while (i < text.size()) {
        const unsigned char lead = static_cast<unsigned char>(text[i]);
        const std::size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
        out.emplace_back(text.substr(i, length));
        i += length;
    }
    return out;
}

std::vector<TableWords::Word> read_words(const std::string& path) {
    std::vector<TableWords::Word> words;
    std::string text;
    if (!read_text_file_utf8(path, &text)) return words;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const std::size_t tab = line.find('\t');
        if (tab == std::string::npos || tab == 0 || tab + 1 >= line.size()) continue;
        std::string word_text = line.substr(tab + 1);
        const std::size_t end = word_text.find('\t');  // a weight column is not read
        if (end != std::string::npos) word_text.resize(end);
        if (!word_text.empty()) words.push_back({line.substr(0, tab), std::move(word_text)});
    }
    return words;
}

// The codes of `chars` in `dict`, and whether `text` is in it already (one pass over its entries).
TableCharacterCodes scan(const Dict& dict, const std::vector<std::string>& chars, std::string_view text,
                         bool* has_text) {
    const std::set<std::string_view> wanted(chars.begin(), chars.end());
    TableCharacterCodes codes;
    *has_text = false;
    const CandidateStoreView store = dict.candidate_store();
    for (std::uint32_t i = 0; i < store.entry_count; ++i) {
        if (!candidate_store_entry_valid(store, i)) continue;
        const CandidateStoreEntry& e = store.entries[i];
        const std::string_view entry_text(store.strings + e.text_offset, e.text_len);
        if (entry_text == text) *has_text = true;
        if (wanted.count(entry_text)) {
            codes.add(entry_text, std::string_view(store.strings + e.syllable_ids_offset, e.syllable_ids_len));
        }
    }
    return codes;
}

}  // namespace

TableWords::TableWords(std::string path, std::optional<TableEncoder> encoder)
    : path_(std::move(path)), encoder_(std::move(encoder)) {}

TableWords::Stamp TableWords::stamp() const {
    Stamp stamp;
    std::error_code error;
    const std::filesystem::path file = utf8_fs_path(path_);
    const auto size = std::filesystem::file_size(file, error);
    if (error) return stamp;
    const auto time = std::filesystem::last_write_time(file, error);
    if (error) return stamp;
    stamp.size = size;
    stamp.time = static_cast<std::int64_t>(time.time_since_epoch().count());
    return stamp;
}

void TableWords::give_words(Dict& dict) const {
    std::vector<ExtensionWord> words;
    words.reserve(words_.size());
    for (const Word& w : words_) words.push_back({w.text, w.code, 0});
    dict.set_own_words(std::move(words));
}

void TableWords::refresh(Dict& dict) {
    std::lock_guard<std::mutex> lock(mutex_);
    const Stamp now = stamp();
    if (read_ && *read_ == now) return;
    words_ = read_words(path_);
    read_ = now;
    give_words(dict);
}

std::string TableWords::code_for(const Dict& dict, std::string_view text) const {
    if (!encoder_) return {};
    bool has_text = false;
    const TableCharacterCodes codes = scan(dict, characters(text), text, &has_text);
    return table_word_code(text, *encoder_, codes);
}

bool TableWords::make_word(Dict& dict, const std::string& text) {
    if (!encoder_ || text.find_first_of("\t\r\n") != std::string::npos) return false;
    const std::vector<std::string> chars = characters(text);
    if (chars.size() < 2) return false;
    bool has_text = false;
    const TableCharacterCodes codes = scan(dict, chars, text, &has_text);
    if (has_text) return false;  // the table's own word, under whatever code
    const std::string code = table_word_code(text, *encoder_, codes);
    if (code.empty()) return false;

    std::lock_guard<std::mutex> lock(mutex_);
    if (!read_ || !(*read_ == stamp())) {  // Settings changed the file meanwhile
        words_ = read_words(path_);
    }
    if (std::any_of(words_.begin(), words_.end(), [&](const Word& w) { return w.text == text; })) return false;
    const bool new_file = stamp().size == 0;
    {
        std::ofstream file(utf8_fs_path(path_), std::ios::binary | std::ios::app);
        if (!file) return false;
        if (new_file) file << kHeader;
        file << code << '\t' << text << '\n';
        if (!file.flush()) return false;
    }
    words_.push_back({code, text});
    read_ = stamp();
    give_words(dict);
    return true;
}

std::vector<TableWords::Word> TableWords::words() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return words_;
}

}  // namespace cxxime
