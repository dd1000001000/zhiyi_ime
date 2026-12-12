// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/typo_suppressions.h>

#include <algorithm>
#include <sstream>

#include "user_data_file.h"

namespace cxxime {

namespace {

constexpr std::size_t kMaxInputLetters = 64;  // as a pinyin code (manual candidate order)

bool blank_line(const std::string& line) { return line.find_first_not_of(" \t\r") == std::string::npos; }

std::string without_cr(std::string line) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    return line;
}

// "<kind> <text>": the kind (lowercase letters) and the text; false when the line is not so.
bool parse_line(const std::string& raw, std::string* kind, std::string* text) {
    const std::string line = without_cr(raw);
    const std::size_t space = line.find(' ');
    if (space == std::string::npos || space == 0 || space + 1 >= line.size()) return false;
    *kind = line.substr(0, space);
    *text = line.substr(space + 1);
    return std::all_of(kind->begin(), kind->end(), [](char c) { return c >= 'a' && c <= 'z'; });
}

// An "s" line's input: 1 to kMaxInputLetters lowercase letters.
bool valid_input(const std::string& text) {
    return !text.empty() && text.size() <= kMaxInputLetters &&
           std::all_of(text.begin(), text.end(), [](char c) { return c >= 'a' && c <= 'z'; });
}

// The inputs of the "s" lines of `contents`, in order; other kinds skipped.
template <typename Fn>
void for_each_input(const std::string& contents, Fn&& fn) {
    std::istringstream in(contents);
    for (std::string line; std::getline(in, line);) {
        std::string kind;
        std::string text;
        if (parse_line(line, &kind, &text) && kind == "s" && valid_input(text)) fn(text);
    }
}

}  // namespace

bool TypoSuppressions::load(const std::string& path) {
    std::string contents;
    const bool read = read_user_data_file(path, &contents);
    std::lock_guard<std::mutex> lock(mu_);
    path_ = path;
    inputs_.clear();
    listed_.clear();
    for_each_input(contents, [&](const std::string& input) { add_locked(input); });
    dirty_ = false;
    return read;
}

bool TypoSuppressions::save() {
    std::lock_guard<std::mutex> save_lock(save_mu_);  // one writer of the file at a time
    std::string path;
    std::string contents;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!dirty_ || path_.empty()) return true;
        path = path_;
        for (const std::string& input : inputs_) contents += "s " + input + '\n';
        dirty_ = false;  // a change from now on is written by the next save
    }
    // Written without holding mu_: commits and queries go on meanwhile.
    if (write_user_data_file_atomically(path, contents)) return true;
    std::lock_guard<std::mutex> lock(mu_);
    dirty_ = true;
    return false;
}

bool TypoSuppressions::validate_contents(const std::string& contents) {
    std::istringstream in(contents);
    for (std::string line; std::getline(in, line);) {
        if (blank_line(line)) continue;
        std::string kind;
        std::string text;
        if (!parse_line(line, &kind, &text) || (kind == "s" && !valid_input(text))) return false;
    }
    return true;
}

bool TypoSuppressions::merge_contents_and_save(const std::string& contents, std::size_t* imported_count) {
    if (!validate_contents(contents)) return false;
    std::size_t imported = 0;
    {
        std::lock_guard<std::mutex> lock(mu_);
        for_each_input(contents, [&](const std::string& input) {
            ++imported;
            if (listed_.count(input) != 0) return;
            add_locked(input);
            dirty_ = true;
        });
    }
    if (imported_count) *imported_count = imported;
    return save();
}

bool TypoSuppressions::clear_and_save() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        inputs_.clear();
        listed_.clear();
        dirty_ = true;
    }
    return save();
}

bool TypoSuppressions::add(const std::string& input) {
    if (!valid_input(input)) return false;
    std::lock_guard<std::mutex> lock(mu_);
    if (listed_.count(input) != 0) return false;
    add_locked(input);
    dirty_ = true;
    return true;
}

void TypoSuppressions::remove(const std::string& input) {
    std::lock_guard<std::mutex> lock(mu_);
    if (listed_.erase(input) == 0) return;
    inputs_.erase(std::find(inputs_.begin(), inputs_.end(), input));
    dirty_ = true;
}

bool TypoSuppressions::contains(const std::string& input) const {
    std::lock_guard<std::mutex> lock(mu_);
    return listed_.count(input) != 0;
}

void TypoSuppressions::add_locked(const std::string& input) {
    if (!listed_.insert(input).second) return;
    inputs_.push_back(input);
    if (inputs_.size() > kTypoSuppressionLines) {
        listed_.erase(inputs_.front());
        inputs_.pop_front();
    }
}

}  // namespace cxxime
