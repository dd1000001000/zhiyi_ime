// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/fuzzy_pinyin.h>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <map>
#include <sstream>
#include <string_view>

#include <cxxime/pinyin_resource.h>
#include <cxxime/spellings_index.h>

#include "pinyin_path_filter.h"
#include "user_data_file.h"

namespace cxxime {

namespace {

// As in the settings (config.cc), in the order of the FuzzyGroup bits.
constexpr const char* kGroupNames[kFuzzyGroupCount] = {"z_zh",   "c_ch",   "s_sh", "n_l", "an_ang",
                                                       "en_eng", "in_ing", "l_r",  "f_h", "wang_huang"};

// One line of learning_fuzzy.txt, "<group> <fuzzy> <typed>"; false when it is not one (an unknown group,
// a count below 0 or too large, more fields).
bool parse_picks_line(const std::string& line, int* group, int* fuzzy, int* typed) {
    std::istringstream fields(line);
    std::string name;
    if (!(fields >> name >> *fuzzy >> *typed) || *fuzzy < 0 || *typed < 0 || !(fields >> std::ws).eof())
        return false;
    const auto found = std::find(std::begin(kGroupNames), std::end(kGroupNames), name);
    *group = static_cast<int>(found - std::begin(kGroupNames));
    return found != std::end(kGroupNames);
}

bool blank_line(const std::string& line) { return line.find_first_not_of(" \t\r") == std::string::npos; }

std::vector<std::string> split_syllables(const std::string& syllables) {
    std::vector<std::string> out;
    std::istringstream in(syllables);
    for (std::string s; std::getline(in, s, ':');) out.push_back(s);
    return out;
}

}  // namespace

bool FuzzyPicks::load(const std::string& path) {
    std::string contents;
    const bool read = read_user_data_file(path, &contents);
    std::lock_guard<std::mutex> lock(mu_);
    path_ = path;
    fuzzy_ = {};
    typed_ = {};
    std::istringstream in(contents);
    for (std::string line; std::getline(in, line);) {
        int g = 0, fuzzy = 0, typed = 0;
        if (!parse_picks_line(line, &g, &fuzzy, &typed)) continue;
        fuzzy_[g] = fuzzy;
        typed_[g] = typed;
    }
    ++version_;
    dirty_ = false;
    return read;
}

bool FuzzyPicks::save() {
    std::lock_guard<std::mutex> save_lock(save_mu_);  // one writer of the file at a time
    std::string path;
    std::string contents;
    uint64_t saved_version = 0;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!dirty_ || path_.empty()) return true;
        path = path_;
        for (int g = 0; g < kFuzzyGroupCount; ++g) {
            if (fuzzy_[g] == 0 && typed_[g] == 0) continue;
            contents += std::string(kGroupNames[g]) + ' ' + std::to_string(fuzzy_[g]) + ' ' + std::to_string(typed_[g]) + '\n';
        }
        saved_version = version_;
    }
    // Written without holding mu_: commits and queries go on meanwhile.
    if (!write_user_data_file_atomically(path, contents)) return false;
    std::lock_guard<std::mutex> lock(mu_);
    if (version_ == saved_version) dirty_ = false;  // else counts changed meanwhile: the next save writes them
    return true;
}

bool FuzzyPicks::validate_contents(const std::string& contents) {
    std::istringstream in(contents);
    for (std::string line; std::getline(in, line);) {
        int g = 0, fuzzy = 0, typed = 0;
        if (!blank_line(line) && !parse_picks_line(line, &g, &fuzzy, &typed)) return false;
    }
    return true;
}

bool FuzzyPicks::merge_contents_and_save(const std::string& contents, std::size_t* imported_count) {
    if (!validate_contents(contents)) return false;
    std::size_t imported = 0;
    {
        std::lock_guard<std::mutex> lock(mu_);
        std::istringstream in(contents);
        for (std::string line; std::getline(in, line);) {
            int g = 0, fuzzy = 0, typed = 0;
            if (!parse_picks_line(line, &g, &fuzzy, &typed) || (fuzzy == 0 && typed == 0)) continue;
            ++imported;
            if (fuzzy <= fuzzy_[g] && typed <= typed_[g]) continue;
            fuzzy_[g] = (std::max)(fuzzy_[g], fuzzy);
            typed_[g] = (std::max)(typed_[g], typed);
            ++version_;
            dirty_ = true;
        }
    }
    if (imported_count) *imported_count = imported;
    return save();
}

bool FuzzyPicks::clear_and_save() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        fuzzy_ = {};
        typed_ = {};
        ++version_;
        dirty_ = true;
    }
    return save();
}

void FuzzyPicks::add(uint16_t fuzzy_groups, uint16_t typed_groups) {
    if (fuzzy_groups == 0 && typed_groups == 0) return;
    std::lock_guard<std::mutex> lock(mu_);
    for (int g = 0; g < kFuzzyGroupCount; ++g) {
        if (fuzzy_groups & (1u << g)) ++fuzzy_[g];
        if (typed_groups & (1u << g)) ++typed_[g];
    }
    ++version_;
    dirty_ = true;
}

FuzzyGroupUnits FuzzyPicks::units() const {
    std::lock_guard<std::mutex> lock(mu_);
    const double ln10 = std::log(10.0);
    FuzzyGroupUnits out{};
    for (int g = 0; g < kFuzzyGroupCount; ++g) {
        const double p = (fuzzy_[g] + 1.0) / (fuzzy_[g] + typed_[g] + 10.0);
        out[g] = (std::clamp)(-std::log(p), 0.1, 2.0 * ln10) / ln10;
    }
    return out;
}

uint64_t FuzzyPicks::version() const {
    std::lock_guard<std::mutex> lock(mu_);
    return version_;
}

FuzzyGroupUnits fuzzy_group_units(const PinyinQueryPolicy& policy, const FuzzyPicks& picks) {
    if (policy.fixed_fuzzy_units < 0.0) return picks.units();
    FuzzyGroupUnits units;
    units.fill(policy.fixed_fuzzy_units);
    return units;
}

FuzzyPinyin::FuzzyPinyin(const PinyinResourceSet& pinyin, uint16_t groups, const FuzzyGroupUnits& units)
    : pinyin_(pinyin), groups_(groups), units_(units) {}

double FuzzyPinyin::spelling_units(int type, uint16_t groups) const {
    if (type == kNormalSpelling) return 0.0;
    if (type != kFuzzySpelling || groups == 0) return 1.0;
    double units = 0.0;
    for (int g = 0; g < kFuzzyGroupCount; ++g)
        if (groups & (1u << g)) units += units_[g];
    return units;
}

double FuzzyPinyin::syllable_units(const std::string& typed, const std::string& syllable) const {
    const std::string letters = without_separators(typed);
    double units = 1.0;
    bool found = false;
    for (const SpellingMatch& m : pinyin_.prefix_search(letters, true, groups_)) {
        if (m.input_key_len != letters.size() || m.syllable != syllable) continue;
        const double u = spelling_units(m.type, m.fuzzy_groups);
        if (!found || u < units) units = u;
        found = true;
    }
    return units;
}

double FuzzyPinyin::reading_units(const std::string& typed, const std::string& syllables) const {
    const std::string letters = without_separators(typed);
    if (syllables.empty() || pinyin_.matches_without_fuzzy(letters, syllables)) return 0.0;
    double units = 0.0;
    for (const FuzzyReading& r : spell(letters, split_syllables(syllables))) units += r.units;
    return units > 0.0 ? units : 1.0;
}

std::vector<FuzzyReading> FuzzyPinyin::readings(const std::string& syllable) const {
    std::vector<FuzzyReading> out = {{syllable, 0, 0.0}};
    for (const SpellingMatch& m : pinyin_.prefix_search(syllable, true, groups_)) {
        if (m.type != kFuzzySpelling || m.input_key_len != syllable.size()) continue;
        if (std::any_of(out.begin(), out.end(), [&](const FuzzyReading& r) { return r.syllable == m.syllable; }))
            continue;
        out.push_back({m.syllable, m.fuzzy_groups, spelling_units(m.type, m.fuzzy_groups)});
    }
    return out;
}

std::vector<std::string> FuzzyPinyin::typed_syllables(const std::string& letters) const {
    SyllabifierOptions options;
    options.enable_fuzzy = false;
    options.fuzzy_groups = 0;
    options.collect_path_metadata = true;
    for (const SegmentedPath& path : pinyin_.segment(letters, nullptr, options).paths) {
        if (path.syllables.size() < 2 || path.spelling_types.size() != path.syllables.size()) continue;
        bool as_typed = true;
        std::string joined;
        for (size_t i = 0; i < path.syllables.size(); ++i) {
            as_typed = as_typed && path.spelling_types[i] == kNormalSpelling;
            joined += path.syllables[i];
        }
        if (as_typed && joined == letters) return path.syllables;
    }
    return {};
}

std::vector<FuzzyReading> FuzzyPinyin::spell(const std::string& letters,
                                             const std::vector<std::string>& syllables) const {
    // way[k]: input position after k syllables -> the cheapest way there (its units, where the k-th syllable
    // began, how it was read).
    struct Way {
        double units = 0.0;
        size_t from = 0;
        FuzzyReading reading;
    };
    std::vector<std::map<size_t, Way>> way(syllables.size() + 1);
    way[0][0] = {};
    for (size_t k = 0; k < syllables.size(); ++k) {
        for (const auto& [position, before] : way[k]) {
            const std::string_view rest = std::string_view(letters).substr(position);
            for (const SpellingMatch& m : pinyin_.prefix_search(rest, true, groups_)) {
                if (m.syllable != syllables[k] || (m.type != kNormalSpelling && m.type != kFuzzySpelling)) continue;
                const FuzzyReading reading{m.syllable, m.type == kFuzzySpelling ? m.fuzzy_groups : uint16_t{0},
                                           spelling_units(m.type, m.fuzzy_groups)};
                const double units = before.units + reading.units;
                auto [it, added] = way[k + 1].try_emplace(position + m.input_key_len);
                if (added || units < it->second.units) it->second = {units, position, reading};
            }
        }
    }
    if (!way.back().count(letters.size())) return {};
    std::vector<FuzzyReading> out(syllables.size());
    size_t position = letters.size();
    for (size_t k = syllables.size(); k > 0; --k) {
        const Way& w = way[k].at(position);
        out[k - 1] = w.reading;
        position = w.from;
    }
    return out;
}

bool FuzzyPinyin::count_commit(FuzzyPicks& picks, const std::string& typed, const std::string& syllables) const {
    const std::vector<FuzzyReading> spelled = spell(without_separators(typed), split_syllables(syllables));
    for (const FuzzyReading& r : spelled) {
        // Typed as read: a typed pick of each group that could have changed it.
        uint16_t typed_groups = 0;
        if (r.units == 0.0)
            for (const FuzzyReading& other : readings(r.syllable)) typed_groups |= other.groups;
        picks.add(r.groups, typed_groups);
    }
    return !spelled.empty();
}

}  // namespace cxxime
