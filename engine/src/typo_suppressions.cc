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

using Kind = TypoSuppressions::Kind;

std::string line_of(Kind kind, const std::string& input) { return std::string{static_cast<char>(kind), ' '} + input; }

bool known_kind(const std::string& kind) { return kind == "s" || kind == "a" || kind == "u"; }

// The keys of a line of a known kind: 1 to kMaxInputLetters lowercase letters; ';' is a final in some shuangpin schemes.
bool valid_input(char kind, const std::string& text) {
    const bool shuangpin = kind != static_cast<char>(Kind::kAsTyped);
    return !text.empty() && text.size() <= kMaxInputLetters && std::all_of(text.begin(), text.end(), [&](char c) {
        return (c >= 'a' && c <= 'z') || (shuangpin && c == ';');
    });
}

// The lines of `contents` of a known kind, in order; others skipped.
template <typename Fn>
void for_each_line(const std::string& contents, Fn&& fn) {
    std::istringstream in(contents);
    for (std::string line; std::getline(in, line);) {
        std::string kind;
        std::string text;
        if (parse_line(line, &kind, &text) && known_kind(kind) && valid_input(kind[0], text)) fn(kind + ' ' + text);
    }
}

}  // namespace

bool TypoSuppressions::load(const std::string& path) {
    std::string contents;
    const bool read = read_user_data_file(path, &contents);
    std::lock_guard<std::mutex> lock(mu_);
    path_ = path;
    lines_.clear();
    listed_.clear();
    for_each_line(contents, [&](const std::string& line) { add_locked(line); });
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
        for (const std::string& line : lines_) contents += line + '\n';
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
        if (!parse_line(line, &kind, &text) || (known_kind(kind) && !valid_input(kind[0], text))) return false;
    }
    return true;
}

bool TypoSuppressions::merge_contents_and_save(const std::string& contents, std::size_t* imported_count) {
    if (!validate_contents(contents)) return false;
    std::size_t imported = 0;
    {
        std::lock_guard<std::mutex> lock(mu_);
        for_each_line(contents, [&](const std::string& line) {
            ++imported;
            if (listed_.count(line) != 0) return;
            add_locked(line);
            dirty_ = true;
        });
    }
    if (imported_count) *imported_count = imported;
    return save();
}

bool TypoSuppressions::clear_and_save() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        lines_.clear();
        listed_.clear();
        dirty_ = true;
    }
    return save();
}

bool TypoSuppressions::set(const std::string& input, Kind kind, bool listed) {
    if (!valid_input(static_cast<char>(kind), input)) return false;
    const std::string line = line_of(kind, input);
    std::lock_guard<std::mutex> lock(mu_);
    if ((listed_.count(line) != 0) == listed) return false;
    if (listed) {
        add_locked(line);
    } else {
        listed_.erase(line);
        lines_.erase(std::find(lines_.begin(), lines_.end(), line));
    }
    dirty_ = true;
    return true;
}

bool TypoSuppressions::contains(const std::string& input, Kind kind) const {
    std::lock_guard<std::mutex> lock(mu_);
    return listed_.count(line_of(kind, input)) != 0;
}

void TypoSuppressions::add_locked(const std::string& line) {
    if (!listed_.insert(line).second) return;
    lines_.push_back(line);
    if (lines_.size() > kTypoSuppressionLines) {
        listed_.erase(lines_.front());
        lines_.pop_front();
    }
}

}  // namespace cxxime
