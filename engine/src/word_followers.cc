// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/word_followers.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <numeric>
#include <set>
#include <unordered_set>
#include <utility>

#include <cxxime/data_path.h>
#include <cxxime/input_limits.h>
#include <cxxime/ordinary_candidate.h>
#include <cxxime/utf8_path.h>

#include "user_data_file.h"

namespace cxxime {
namespace {

// Index only published snapshots. Views stay valid for exactly the lifetime
// of the immutable table; an edit publishes the two together.
struct PublishedFollowers {
    explicit PublishedFollowers(std::shared_ptr<const WordFollowerTable> source)
        : table(std::move(source)) {
        values.reserve(table->size());
        for (const auto& group : table->groups()) {
            values.insert(group.second.begin(), group.second.end());
        }
    }
    std::shared_ptr<const WordFollowerTable> table;
    std::unordered_set<std::string_view> values;
};
std::shared_ptr<const PublishedFollowers> g_shared;

std::string_view take_until(std::string_view& rest, char delimiter) {
    const auto end = rest.find(delimiter);
    const auto field = rest.substr(0, end);
    rest.remove_prefix(end == std::string_view::npos ? rest.size() : end + 1);
    return field;
}

void skipped(std::size_t& count, std::size_t& first, std::size_t line) {
    if (count++ == 0) first = line;
}

bool invalid_character(unsigned char c) {
    return (c < ' ' && c != '\t') || c == 0x7f;
}

bool valid_field(std::string_view value) {
    return !value.empty() && value.size() < kCandidateTextCapacity &&
           value.find_first_not_of(' ') != value.npos && value.find('\t') == value.npos &&
           !std::any_of(value.begin(), value.end(), invalid_character) &&
           MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                               static_cast<int>(value.size()), nullptr, 0) > 0;
}

}  // namespace

bool parse_word_followers(std::string_view bytes, WordFollowerTable* table, WordFollowerReport* report) {
    WordFollowerReport local;
    auto& skips = report ? *report : local;
    skips = {};
    if (!table || bytes.size() > kMaxWordFollowerFileBytes) return false;
    if (bytes.substr(0, 3) == "\xEF\xBB\xBF") bytes.remove_prefix(3);

    WordFollowerTable next;
    // View stable map keys and the import buffer, never the temporary word derived from a short row.
    std::set<std::pair<std::string_view, std::string_view>> seen;
    for (std::size_t number = 1; !bytes.empty(); ++number) {
        auto line = take_until(bytes, '\n');
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty()) continue;
        if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, line.data(), static_cast<int>(line.size()),
                                 nullptr, 0)) {
            skipped(skips.bad_rows, skips.first_bad_line, number);
            return false;
        }
        if (line.find_first_not_of(" \t") == std::string_view::npos) continue;
        const bool shorthand = line.find('\t') == std::string_view::npos;
        // A leading keycap (# + optional VS16 + U+20E3) in a short row is not a comment.
        if (line.front() == '#' &&
            !(shorthand && (line.rfind("#\ufe0f\u20e3", 0) == 0 || line.rfind("#\u20e3", 0) == 0))) continue;
        auto values = line;
        std::string derived;
        std::string_view word;
        if (shorthand) {
            // 开心😄 is equivalent to 开心<Tab>开心😄. Spaces would split the saved value.
            if (line.size() >= kCandidateTextCapacity) {
                skipped(skips.too_long, skips.first_long_line, number);
                continue;
            }
            if (line.find(' ') == std::string_view::npos) derived = emoji_candidate_word(std::string(line));
            word = derived;
        } else {
            word = take_until(values, '\t');
        }
        if (word.empty() || word.find_first_not_of(' ') == std::string_view::npos ||
            values.find_first_not_of(' ') == std::string_view::npos || values.find('\t') != std::string_view::npos ||
            std::any_of(line.begin(), line.end(), invalid_character)) {
            skipped(skips.bad_rows, skips.first_bad_line, number);
            continue;
        }
        if (word.size() >= kCandidateTextCapacity) {
            skipped(skips.too_long, skips.first_long_line, number);
            continue;
        }
        std::vector<std::string>* list = nullptr;
        while (!values.empty()) {
            const auto value = take_until(values, ' ');
            // The word itself is often first in an OpenCC list. It already has its place.
            if (value.empty() || value == word) continue;
            if (value.size() >= kCandidateTextCapacity) {
                skipped(skips.too_long, skips.first_long_line, number);
            } else if (next.count_ == kMaxWordFollowers) {
                skipped(skips.over_limit, skips.first_over_limit_line, number);
            } else {
                if (!list) {
                    auto entry = next.by_word_.try_emplace(std::string(word)).first;
                    word = entry->first;
                    list = &entry->second;
                }
                if (!seen.emplace(word, value).second) {
                    skipped(skips.duplicates, skips.first_duplicate_line, number);
                    continue;
                }
                list->emplace_back(value);
                ++next.count_;
            }
        }
    }
    if (next.size() == 0) return false;
    for (const auto& [key, list] : next.by_word_) next.index_group(key, list);
    *table = std::move(next);
    return true;
}

const std::vector<std::string>* WordFollowerTable::lookup(std::string_view word) const {
    const auto found = by_word_.find(word);
    return found == by_word_.end() ? nullptr : &found->second;
}

void WordFollowerTable::index_group(const std::string& word, const std::vector<std::string>& values) {
    if (values.size() < 64) {
        indices_.erase(word);
        return;
    }
    auto& indices = indices_[word];
    indices.resize(values.size());
    std::iota(indices.begin(), indices.end(), std::size_t{0});
    std::sort(indices.begin(), indices.end(), [&](auto a, auto b) { return values[a] < values[b]; });
}

bool WordFollowerTable::contains(std::string_view word, std::string_view value) const {
    const auto* values = lookup(word);
    if (!values) return false;
    auto it = indices_.find(word);
    if (it == indices_.end()) return std::find(values->begin(), values->end(), value) != values->end();
    const auto& order = it->second;
    const auto found = std::lower_bound(order.begin(), order.end(), value,
        [&](std::size_t i, std::string_view v) { return (*values)[i] < v; });
    return found != order.end() && (*values)[*found] == value;
}

int WordFollowerTable::position(std::string_view word) const {
    const auto it = positions_.find(word);
    return it == positions_.end() ? 0 : it->second;
}

bool WordFollowerTable::set_position(std::string_view word, int pos) {
    if (pos < 0 || pos > 10 || !valid_field(word)) return false;
    const std::string key(word);
    if (pos) {
        if (!lookup(key) && word_count() >= kMaxWordFollowers) return false;
        by_word_.try_emplace(key);
        positions_[key] = pos;
    } else {
        positions_.erase(key);
        const auto* old = lookup(key);
        if (old && old->empty()) by_word_.erase(key);
    }
    return true;
}

bool WordFollowerTable::set_values(std::string_view word, const std::vector<std::string>& values) {
    if (!valid_field(word)) return false;
    const auto* old = lookup(word);
    std::size_t total = count_ - (old ? old->size() : 0);
    std::vector<std::string> unique;
    std::set<std::string_view> seen;
    for (const auto& value : values) {
        if (!valid_field(value)) return false;
        if (value == word || !seen.insert(value).second) continue;
        if (++total > kMaxWordFollowers) return false;
        unique.push_back(value);
    }
    const std::string key(word);
    if (!old && !unique.empty() && word_count() >= kMaxWordFollowers) return false;
    index_group(key, unique);
    if (unique.empty() && !position(key)) by_word_.erase(key);
    else by_word_[key] = std::move(unique);
    count_ = total;
    return true;
}

bool WordFollowerTable::merge(const WordFollowerTable& other) {
    if (this == &other || !other.word_count()) return true;
    auto next = *this;
    if (!next.append(other)) return false;
    *this = std::move(next);
    return true;
}

bool WordFollowerTable::append(const WordFollowerTable& other) {
    if (this == &other) return true;
    // Use indices rather than views into a growing vector (including short strings).
    for (const auto& [word, values] : other.by_word_) {
        auto& list = by_word_[word];
        if (word_count() > kMaxWordFollowers) return false;
        if (const int pos = other.position(word)) positions_.try_emplace(word, pos);
        const auto initial = list.size();
        for (const auto& value : values) {
            if (initial && (initial < 64
                    ? std::find(list.begin(), list.begin() + initial, value) != list.begin() + initial
                    : contains(word, value))) continue;
            if (count_ == kMaxWordFollowers) return false;
            list.push_back(value);
            ++count_;
        }
        if (initial != list.size()) index_group(word, list);
    }
    return true;
}

std::shared_ptr<const WordFollowerTable> WordFollowerTable::shared() {
    const auto published = std::atomic_load(&g_shared);
    return published ? published->table : nullptr;
}

bool WordFollowerTable::shared_contains_value(std::string_view value) {
    const auto published = std::atomic_load(&g_shared);
    return published && published->values.count(value) != 0;
}

void WordFollowerTable::set_shared(std::shared_ptr<const WordFollowerTable> table) {
    const auto next = table ? std::make_shared<const PublishedFollowers>(std::move(table)) : nullptr;
    std::atomic_store(&g_shared, next);
}

std::string word_followers_path() { return user_data_path("phrases\\word_followers.txt"); }

// Keep the plain OpenCC representation where possible. A private line saves one whole
// group when it has an explicit position or needs literal spaces, including a leading '#'.
static constexpr std::string_view kGroupPrefix = "#@zhiyi-group-v1\t";

std::string serialize_word_followers(const WordFollowerTable& table) {
    std::string contents;
    for (const auto& [word, values] : table.groups()) {
        if (!contents.empty()) contents += '\n';
        const int pos = table.position(word);
        const bool special = pos || word.front() == '#' ||
            std::any_of(values.begin(), values.end(), [](const auto& v) { return v.find(' ') != v.npos; });
        if (special) {
            contents += kGroupPrefix;
            contents += std::to_string(pos);
            contents += '\t';
        }
        contents += word;
        char separator = '\t';
        for (const auto& value : values) {
            contents += separator;
            contents += value;
            if (!special) separator = ' ';
        }
    }
    return contents;
}

bool parse_saved_word_followers(std::string_view bytes, WordFollowerTable* table) {
    if (!table || bytes.size() > kMaxWordFollowerFileBytes) return false;
    WordFollowerTable next;
    std::string plain;
    if (bytes.find(kGroupPrefix) != bytes.npos) {
        while (!bytes.empty()) {
            auto line = take_until(bytes, '\n');
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            if (line.substr(0, kGroupPrefix.size()) != kGroupPrefix) {
                plain.append(line);
                plain += '\n';
                continue;
            }
            line.remove_prefix(kGroupPrefix.size());
            auto slot = take_until(line, '\t');
            int pos = slot == "10" ? 10 : slot.size() == 1 && slot[0] >= '0' && slot[0] <= '9'
                                                ? slot[0] - '0' : -1;
            const auto key = take_until(line, '\t');
            if (!valid_field(key) || next.lookup(key) || !next.set_position(key, pos)) return false;
            std::vector<std::string> values;
            while (!line.empty()) {
                auto value = take_until(line, '\t');
                if (!valid_field(value) || values.size() >= kMaxWordFollowers) return false;
                values.emplace_back(value);
            }
            if (!next.set_values(key, values) || !next.lookup(key) || next.lookup(key)->size() != values.size()) return false;
        }
        bytes = plain;
    }
    if (!bytes.empty()) {
        WordFollowerTable parsed;
        WordFollowerReport skips;
        if (!parse_word_followers(bytes, &parsed, &skips) || skips.bad_rows || skips.too_long || skips.over_limit)
            return false;
        if (!next.word_count()) next = std::move(parsed);
        else {
            for (const auto& group : parsed.groups()) if (next.lookup(group.first)) return false;
            if (!next.merge(parsed)) return false;
        }
    }
    *table = std::move(next);
    return true;
}

bool save_word_followers(const std::string& path, const WordFollowerTable& table) {
    const auto directory = utf8_fs_path(path).parent_path();
    std::error_code error;
    if (!directory.empty()) std::filesystem::create_directories(directory, error);
    if (error) return false;
    const auto contents = serialize_word_followers(table);
    return contents.size() <= kMaxWordFollowerFileBytes && write_user_data_file_atomically(path, contents);
}

bool load_word_followers(const std::string& path, WordFollowerTable* table, bool* read_error) {
    std::string contents;
    const bool read = table && read_user_data_file(path, kMaxWordFollowerFileBytes, &contents);
    if (read_error) *read_error = !read;
    return read && parse_saved_word_followers(contents, table);
}

}  // namespace cxxime
