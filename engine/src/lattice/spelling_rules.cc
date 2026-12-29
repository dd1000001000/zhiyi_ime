// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "lattice/spelling_rules.h"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <cxxime/letter_units.h>

#include "lattice/keyboard.h"

namespace cxxime::lattice {

namespace {

bool one_bit(std::uint16_t bits) { return bits != 0 && (bits & (bits - 1)) == 0; }

Spelling read(SyllableId syllable, ReadAs read_as, double price) {
    Spelling spelling;
    spelling.syllable = syllable;
    spelling.read_as = read_as;
    spelling.price = static_cast<float>(price);
    return spelling;
}

// What the file says about one syllable.
struct Typed {
    std::vector<std::string> whole;
    std::vector<std::pair<std::string, std::uint16_t>> fuzzy;  // with the groups it needs
    std::set<std::string> initials;
    std::vector<std::pair<std::string, std::uint16_t>> fuzzy_initials;
};

// Where the first keys of a spelling end that stand for its initial: 2 for zhang when zh is one, else 1.
std::size_t initial_length(const std::string& keys, const std::set<std::string>& initials) {
    std::size_t length = 1;
    for (const std::string& initial : initials) {
        if (keys.compare(0, initial.size(), initial) == 0) length = (std::max)(length, initial.size());
    }
    return length;
}

// The first of the keys typed that is not as in the right spelling: the h of zhi for zi.
std::uint8_t first_difference(const std::string& typed, const std::string& right) {
    std::size_t at = 0;
    while (at + 1 < typed.size() && at < right.size() && typed[at] == right[at]) ++at;
    return static_cast<std::uint8_t>(at);
}

// The last syllable while it is being typed: its initial (open), then more of it (unfinished).
void add_beginnings(SpellingTable& table, const std::string& keys, SyllableId syllable,
                    const std::set<std::string>& initials, double more, const LatticeConfig& config) {
    const std::size_t initial = initial_length(keys, initials);
    for (std::size_t length = 1; length < keys.size(); ++length) {
        const bool open = length <= initial;
        table.add(keys.substr(0, length),
                  read(syllable, open ? ReadAs::kOpen : ReadAs::kUnfinished, (open ? config.open : config.unfinished) + more),
                  true);
    }
}

}  // namespace

void add_slips(SpellingTable& table, std::string_view spelled, const Spelling& right, std::string_view alphabet,
               const LatticeConfig& config) {
    const std::string keys(spelled);
    const auto add = [&](const std::string& typed, Slip slip, std::size_t wrong_key, bool first_key, double price) {
        if (typed.size() < 2) return;  // one key alone says nothing of a slip
        Spelling spelling = read(right.syllable, ReadAs::kSlip, right.price + price);
        spelling.mark = right.mark;
        spelling.slip = slip;
        spelling.wrong_key = static_cast<std::uint8_t>(wrong_key);
        spelling.first_key = first_key;
        table.add(typed, spelling);
    };
    const auto is_key = [&](char key) { return alphabet.find(key) != std::string_view::npos; };
    for (std::size_t at = 0; at < keys.size(); ++at) {
        if (at + 1 < keys.size() && keys[at] != keys[at + 1]) {
            std::string typed = keys;
            std::swap(typed[at], typed[at + 1]);
            add(typed, Slip::kSwapped, at, at == 0, config.slip);
        }
        const auto instead = [&](char key, Slip slip, double price) {
            std::string typed = keys;
            typed[at] = key;
            if (is_key(key)) add(typed, slip, at, at == 0, price);
        };
        const auto extra = [&](std::size_t place, char key) {
            if (is_key(key)) add(std::string(keys).insert(place, 1, key), Slip::kExtra, place, place == 0, config.slip);
        };
        for (const char key : keys_beside(keys[at])) {
            instead(key, Slip::kBeside, config.slip);
            extra(at + 1, key);
            if (at == 0) extra(0, key);
        }
        extra(at + 1, keys[at]);
        for (const char key : keys_above_and_below(keys[at])) instead(key, Slip::kDiagonal, config.slip_diagonal);
        // Two keys less one is an initial or another syllable, no sign of a slip.
        if (keys.size() > 2) add(std::string(keys).erase(at, 1), Slip::kMissing, at == 0 ? 0 : at - 1, at == 0, config.slip);
    }
}

std::shared_ptr<const SpellingTable> spelling_table_of(const SpellingsIndex& file, const Syllables& syllables,
                                                       const SpellingOptions& options, const LatticeConfig& config) {
    std::map<SyllableId, Typed> typed;
    auto table = std::make_shared<SpellingTable>();
    table->reads_swapped_joints = options.slips;
    std::set<char> keys_used;
    file.visit([&](std::string_view keys, const SpellingMatch& match) {
        const SyllableId syllable = syllables.id(match.syllable);
        if (syllable == kNoSyllable) return;
        if (is_letter_unit(match.syllable) && match.type != kNormalSpelling) {
            table->add(keys, read(syllable, ReadAs::kLetter, 0.0));  // the word pays: letter_word
        } else if (match.type == kNormalSpelling) {
            typed[syllable].whole.emplace_back(keys);
            keys_used.insert(keys.begin(), keys.end());
        } else if (match.type == kFuzzySpelling) {
            typed[syllable].fuzzy.emplace_back(keys, match.fuzzy_groups);
        } else if (match.type == kAbbreviation && match.fuzzy_groups == 0) {
            typed[syllable].initials.emplace(keys);
        } else if (match.type == kAbbreviation) {
            typed[syllable].fuzzy_initials.emplace_back(keys, match.fuzzy_groups);
        }
    });
    const std::string alphabet(keys_used.begin(), keys_used.end());
    for (auto& [syllable, ways] : typed) {
        // A pinyin file also spells syllables in other ways (lue, jv, agn): these are read, but parts and slips are
        // made of the usual way only, which is the syllable's own name. Shuangpin has no such name.
        std::vector<std::string> usual = ways.whole;
        const std::string& name = syllables.name(syllable);
        if (std::find(usual.begin(), usual.end(), name) != usual.end()) usual = {name};
        if (!usual.empty()) table->set_keys_of(syllable, usual.front());
        // Shuangpin files list no initials: there it is the first key.
        if (ways.initials.empty()) {
            for (const std::string& keys : usual) {
                if (keys.size() > 1) ways.initials.insert(keys.substr(0, 1));
            }
        }
        for (const std::string& keys : ways.whole) table->add(keys, read(syllable, ReadAs::kFull, 0.0));
        if (options.initials) {
            for (const std::string& keys : ways.initials) table->add(keys, read(syllable, ReadAs::kInitial, config.initial));
            for (const auto& [keys, groups] : ways.fuzzy_initials) {
                if ((groups & ~options.fuzzy_groups) != 0) continue;
                table->add(keys, read(syllable, ReadAs::kInitial, config.initial + config.fuzzy));
            }
        }
        for (const std::string& keys : usual) {
            add_beginnings(*table, keys, syllable, ways.initials, 0.0, config);
            if (options.slips) add_slips(*table, keys, read(syllable, ReadAs::kFull, 0.0), alphabet, config);
        }
        for (const auto& [keys, groups] : ways.fuzzy) {
            if ((groups & ~options.fuzzy_groups) == 0) {
                table->add(keys, read(syllable, ReadAs::kFuzzy, config.fuzzy));
                add_beginnings(*table, keys, syllable, ways.initials, config.fuzzy, config);
            } else if (options.slips && one_bit(groups) && (groups & options.sound_slips) != 0) {
                Spelling spelling = read(syllable, ReadAs::kSlip, config.slip);
                spelling.slip = Slip::kSound;
                spelling.wrong_key = first_difference(keys, usual.empty() ? keys : usual[0]);
                table->add(keys, spelling);
            }
        }
    }
    const SyllableId er = syllables.id("er");
    if (options.erhua_key != 0 && er != kNoSyllable) {
        Spelling erhua = read(er, ReadAs::kFull, 0.0);
        erhua.mark = kErhuaMark;
        erhua.inside = true;
        table->add(std::string(1, options.erhua_key), erhua);
    }
    return table;
}

}  // namespace cxxime::lattice
