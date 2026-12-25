// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/memory_finder.h>

#include <algorithm>
#include <cmath>
#include <mutex>
#include <unordered_set>
#include <utility>

#include <cxxime/dict.h>
#include <cxxime/hant_forms.h>
#include <cxxime/script_convert.h>
#include <cxxime/word_gap.h>

namespace cxxime {
namespace {

// The unit of a character without a reading. It keeps its neighbours apart, which a symbol does not. Nobody types it.
const std::string kUnknown(1, '\x01');

// The characters the experiment's index reads: no extensions, no compatibility forms.
bool is_note_han(char32_t c) { return c >= 0x3400 && c <= 0x9FFF; }

bool is_ascii_word(char32_t c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

std::u32string characters_of(std::string_view text) {
    std::u32string characters;
    for (std::size_t i = 0; i < text.size();) characters += utf8_code_point_at(text, &i);
    return characters;
}

// Letters and digits of `text`, each run of them one unit.
void add_words(std::string_view text, bool initial, std::vector<MemoryUnit>* units) {
    std::string word;
    for (const char c : text) {
        if (is_ascii_word(static_cast<unsigned char>(c))) {
            word += lower(c);
        } else if (!word.empty()) {
            units->push_back({std::exchange(word, {}), initial, true});
        }
    }
    if (!word.empty()) units->push_back({std::move(word), initial, true});
}

std::string pair_term(const MemoryUnit& a, const MemoryUnit& b) { return a.text + "/" + b.text; }

// First letters of three neighbours, for keys typed as initials.
std::string initials_term(const MemoryUnit* three) {
    return std::string("i:") + three[0].text[0] + "/" + three[1].text[0] + "/" + three[2].text[0];
}

struct KeptSyllables {
    std::uint64_t dictionary = 0;
    std::shared_ptr<const HantForms> forms;
    std::shared_ptr<const CharSyllables> syllables;
};
std::mutex g_kept_mutex;
std::vector<KeptSyllables> g_kept;  // the newest last

}  // namespace

std::shared_ptr<const CharSyllables> CharSyllables::made(const Dict& dict) {
    const std::uint64_t dictionary = dict.candidate_store().fingerprint;
    const std::shared_ptr<const HantForms> forms = dict.hant_forms();
    const std::lock_guard<std::mutex> lock(g_kept_mutex);
    for (const KeptSyllables& entry : g_kept) {
        if (entry.dictionary == dictionary && entry.forms == forms) return entry.syllables;
    }
    return nullptr;
}

std::shared_ptr<const CharSyllables> CharSyllables::of(const Dict& dict) {
    if (auto syllables = made(dict)) return syllables;
    static std::mutex making;  // two who need it at the same time make it once
    const std::lock_guard<std::mutex> one(making);
    if (auto syllables = made(dict)) return syllables;

    const CandidateStoreView store = dict.candidate_store();
    const std::shared_ptr<const HantForms> forms = dict.hant_forms();
    auto result = std::make_shared<CharSyllables>();
    std::unordered_map<char32_t, std::int32_t> frequencies;
    for (std::uint32_t i = 0; i < store.entry_count; ++i) {
        const CandidateStoreEntry& entry = store.entries[i];
        if (entry.text_len > 4 || !candidate_store_entry_valid(store, i)) continue;
        const std::string_view text(store.strings + entry.text_offset, entry.text_len);
        const std::string_view syllable(store.strings + entry.syllable_ids_offset, entry.syllable_ids_len);
        const auto add = [&](std::string_view shown) {
            std::size_t end = 0;
            const char32_t character = utf8_code_point_at(shown, &end);
            if (end != shown.size() || !is_note_han(character)) return;
            const auto [known, first] = frequencies.try_emplace(character, entry.frequency);
            if (!first && known->second >= entry.frequency) return;
            known->second = entry.frequency;
            result->syllables_[character] = std::string(syllable);
        };
        add(text);
        if (forms) add(forms->shown(text));
    }
    constexpr std::size_t kDictionaries = 4;
    const std::lock_guard<std::mutex> lock(g_kept_mutex);
    if (g_kept.size() >= kDictionaries) g_kept.erase(g_kept.begin());
    g_kept.push_back({store.fingerprint, forms, result});
    return result;
}

std::string_view CharSyllables::find(char32_t character) const {
    const auto found = syllables_.find(character);
    return found != syllables_.end() ? std::string_view(found->second) : std::string_view();
}

std::vector<MemoryUnit> note_units(std::string_view note, MemoryScheme scheme, const CharSyllables& syllables) {
    const std::u32string characters = characters_of(note);
    const auto converted = [&](ConvertDirection direction) {
        std::u32string text = characters_of(ScriptConverter::shared()->convert(note, direction));
        return text.size() == characters.size() ? text : characters;
    };
    // The dictionary's own script first: 里 and 裏 are read differently in Cantonese.
    const bool jyutping = scheme == MemoryScheme::kJyutping;
    const std::u32string own = converted(jyutping ? ConvertDirection::kToTraditional : ConvertDirection::kToSimplified);
    std::u32string other;  // rarely needed, and a conversion is most of the time this function takes

    std::vector<MemoryUnit> units;
    std::string word;
    const auto end_word = [&] {
        if (!word.empty()) units.push_back({std::exchange(word, {}), false, true});
    };
    for (std::size_t i = 0; i < characters.size(); ++i) {
        if (is_ascii_word(characters[i])) {
            word += lower(static_cast<char>(characters[i]));
            continue;
        }
        end_word();
        if (!is_note_han(characters[i])) continue;
        std::string_view reading = syllables.find(own[i]);
        if (reading.empty()) reading = syllables.find(characters[i]);
        if (reading.empty()) {
            if (other.empty()) other = converted(jyutping ? ConvertDirection::kToSimplified : ConvertDirection::kToTraditional);
            reading = syllables.find(other[i]);
        }
        units.push_back({reading.empty() ? kUnknown : std::string(reading)});
    }
    end_word();
    return units;
}

std::vector<MemoryUnit> typed_units(std::string_view syllables) {
    static const std::unordered_set<std::string_view> initials = {
        "b", "p", "m", "f", "d", "t", "n", "l", "g", "k", "h", "j", "q", "x", "r", "z", "c", "s", "y", "w",
        "zh", "ch", "sh", "ng", "gw", "kw"};
    std::vector<MemoryUnit> units;
    add_words(syllables, false, &units);
    for (MemoryUnit& unit : units) unit.initial = initials.count(unit.text) != 0;
    return units;
}

MemoryIndex::MemoryIndex(const std::vector<const std::vector<MemoryUnit>*>& notes, const Options& options)
    : note_count_(notes.size()) {
    std::vector<double> lengths;  // the initials do not count
    double total = 0;
    for (std::size_t note = 0; note < notes.size(); ++note) {
        const std::vector<MemoryUnit>& units = *notes[note];
        // First how often the note has the term; what that is worth is known when all are counted.
        const auto count = [&](const std::string& term) {
            std::vector<Weight>& in = terms_[term];
            if (in.empty() || in.back().note != note) in.push_back({note, 0});
            ++in.back().score;
        };
        std::size_t length = 0;
        for (std::size_t i = 0; i < units.size(); ++i) {
            if (i + 1 < units.size()) {
                count(pair_term(units[i], units[i + 1]));
                ++length;
            }
            if (units[i].word && units[i].text.size() > 1) {
                count(units[i].text);
                ++length;
            }
            if (i + 2 < units.size()) count(initials_term(&units[i]));
        }
        lengths.push_back(static_cast<double>(length));
        total += static_cast<double>(length);
    }
    const double average = notes.empty() ? 1.0 : (std::max)(1.0, total / static_cast<double>(notes.size()));
    const double all = (std::max)(static_cast<double>(notes.size()), static_cast<double>(options.min_count));
    for (auto& [term, in] : terms_) {
        const double with = static_cast<double>(in.size());
        const double rare = std::log(1 + (all - with + 0.5) / (with + 0.5));
        for (Weight& weight : in) {
            const double times = weight.score;
            const double longer = options.k1 * (1 - options.b + options.b * lengths[weight.note] / average);
            weight.score = rare * times * (options.k1 + 1) / (times + longer);
        }
    }
}

std::vector<MemoryIndex::Hit> MemoryIndex::find(const std::vector<MemoryUnit>& typed, MemoryScheme scheme,
                                                double min_score) const {
    std::vector<MemoryUnit> units;
    for (const MemoryUnit& unit : typed) add_words(unit.text, unit.initial, &units);
    // One key of 注音 can be a whole syllable, so it says nothing about the others.
    return search(units, scheme != MemoryScheme::kZhuyin, min_score);
}

std::vector<MemoryIndex::Hit> MemoryIndex::find_text(const std::vector<MemoryUnit>& text, double min_score) const {
    return search(text, false, min_score);
}

std::vector<MemoryIndex::Hit> MemoryIndex::search(const std::vector<MemoryUnit>& units, bool initials, double min_score) const {
    const auto pairs = [](const MemoryUnit& unit) { return !unit.initial && unit.text != kUnknown; };
    std::vector<double> scores(note_count_, 0.0);
    std::unordered_set<std::string> looked_up;
    const auto look_up = [&](std::string term) {
        const auto [at, first] = looked_up.insert(std::move(term));
        const auto found = first ? terms_.find(*at) : terms_.end();
        if (found == terms_.end()) return;
        for (const Weight& weight : found->second) scores[weight.note] += weight.score;
    };
    for (std::size_t i = 0; i < units.size(); ++i) {
        if (i + 1 < units.size() && pairs(units[i]) && pairs(units[i + 1])) look_up(pair_term(units[i], units[i + 1]));
        // Typed, a syllable may also be meant as a word ("can"); in a text it is known.
        if (units[i].word && units[i].text.size() > 1) look_up(units[i].text);
        if (initials && i + 2 < units.size() &&
            units[i].initial + units[i + 1].initial + units[i + 2].initial >= 2) {
            look_up(initials_term(&units[i]));
        }
    }

    std::vector<Hit> hits;
    for (std::size_t note = 0; note < scores.size(); ++note) {
        if (scores[note] > 0 && scores[note] >= min_score) hits.push_back({note, scores[note]});
    }
    std::stable_sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.score > b.score; });
    return hits;
}

}  // namespace cxxime
