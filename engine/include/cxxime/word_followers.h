// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

// Issue #135. Follow a word with literal alternatives from a local OpenCC text dictionary.
#ifndef CXXIME_WORD_FOLLOWERS_H_
#define CXXIME_WORD_FOLLOWERS_H_

#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace cxxime {

inline constexpr std::size_t kMaxWordFollowerFileBytes = 64 * 1024 * 1024;
inline constexpr std::size_t kMaxWordFollowers = 100000;

// One-based line numbers, zero when absent. No imported text in diagnostics.
struct WordFollowerReport {
    std::size_t bad_rows = 0;
    std::size_t duplicates = 0;
    std::size_t too_long = 0;
    std::size_t over_limit = 0;
    std::size_t first_bad_line = 0;
    std::size_t first_duplicate_line = 0;
    std::size_t first_long_line = 0;
    std::size_t first_over_limit_line = 0;
};

class WordFollowerTable {
public:
    // Keep the snapshot alive while using the result. No conversion of the key or the values.
    const std::vector<std::string>* lookup(std::string_view word) const;
    bool contains(std::string_view word, std::string_view value) const;
    // Zero follows the normal order. Only a group with an explicit position may be empty.
    int position(std::string_view word) const;
    bool set_position(std::string_view word, int pos);
    bool set_values(std::string_view word, const std::vector<std::string>& values);
    const auto& groups() const { return by_word_; }
    std::size_t position_count() const { return positions_.size(); }
    std::size_t size() const { return count_; }
    std::size_t word_count() const { return by_word_.size(); }
    // Append new alternatives in their original order. On overflow nothing is changed.
    bool merge(const WordFollowerTable& other);
    // For building a new snapshot. Discard the snapshot on failure.
    bool append(const WordFollowerTable& other);

    static std::shared_ptr<const WordFollowerTable> shared();
    // Shortcut privacy must not depend on whether the user has paged to a word yet.
    static bool shared_contains_value(std::string_view value);
    static void set_shared(std::shared_ptr<const WordFollowerTable> table);

private:
    std::map<std::string, std::vector<std::string>, std::less<>> by_word_;
    std::map<std::string, int, std::less<>> positions_;
    // Sorted indices only for long groups, to check shortcut collisions without scanning the list.
    std::map<std::string, std::vector<std::size_t>, std::less<>> indices_;
    void index_group(const std::string& word, const std::vector<std::string>& values);
    std::size_t count_ = 0;

    friend bool parse_word_followers(std::string_view, WordFollowerTable*, WordFollowerReport*);
    friend bool save_word_followers(const std::string&, const WordFollowerTable&);
};

// UTF-8 with an optional BOM. One word, Tab, then alternatives separated by ASCII spaces,
// or one mixed text + emoji candidate per line (开心😄 implies 开心<Tab>开心😄).
// False leaves the table untouched (wrong encoding, file too large, or no usable alternatives).
bool parse_word_followers(std::string_view bytes, WordFollowerTable* table, WordFollowerReport* report = nullptr);

// The private representation also carries positions and literal multi-word values.
// Source imports must always use parse_word_followers, which ignores all private directives.
std::string serialize_word_followers(const WordFollowerTable& table);
bool parse_saved_word_followers(std::string_view bytes, WordFollowerTable* table);
// Legacy merged file, read only for migration.
std::string word_followers_path();
bool save_word_followers(const std::string& path, const WordFollowerTable& table);
// A missing or empty local file means cleared. A read or format error keeps the previous table.
// read_error distinguishes a failed file read from a missing file or invalid contents.
bool load_word_followers(const std::string& path, WordFollowerTable* table, bool* read_error = nullptr);

}  // namespace cxxime

#endif  // CXXIME_WORD_FOLLOWERS_H_
