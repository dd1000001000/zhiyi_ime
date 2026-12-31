// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "lattice/readings.h"

#include <algorithm>
#include <unordered_map>
#include <utility>

namespace cxxime::lattice {

namespace {

// The typed keys of a syllable that a slip read as others.
void add_corrected(const Step& step, const TypedKeys& typed, std::vector<std::size_t>* corrected) {
    const std::size_t first = keys_before(step.from);
    switch (step.how.slip) {
    case Slip::kNone:
        return;
    case Slip::kAcross:
        corrected->push_back(typed.bytes[keys_before(step.to) - 2]);
        corrected->push_back(typed.bytes[keys_before(step.to) - 1]);
        return;
    case Slip::kSwapped:
        corrected->push_back(typed.bytes[first + step.how.wrong_key + 1]);
        break;
    default:
        break;
    }
    corrected->push_back(typed.bytes[first + step.how.wrong_key]);
}

Reading reading_of(const Sentence& sentence, const SentenceSearch& search, const WordChart& chart,
                   const TypedKeys& typed) {
    const LatticeTables& tables = search.tables();
    Reading reading;
    reading.score = sentence.score();
    reading.language = sentence.language;
    reading.price = sentence.price;
    reading.bonus = sentence.bonus;
    reading.left_over = sentence.left_over;
    reading.longer = sentence.found.longer;
    Place end = 0;
    // From the last word back to the first; turned round at the end.
    const WordChart* steps = &chart;
    for (const Sentence* at = &sentence; at->words > 0; at = &search.at(at->before), steps = &search.chart()) {
        const WordIndex& index = *tables.words[at->found.layer];
        ReadWord word;
        word.text = tables.shown(index.text(*at->found.word));
        word.layer = at->found.layer;
        word.entry = at->found.word->entry;
        word.dictionary_entry = index.dictionary_entry(*at->found.word);
        for (std::int32_t i = at->found.last_step; i >= 0; i = steps->step(i).before) {
            const Step& step = steps->step(i);
            const std::string& name = index.syllables().name(step.how.syllable);
            end = (std::max)(end, step.to);
            reading.syllables.push_back({name, typed.end_of(keys_before(step.to)), step.how.read_as, step.how.slip,
                                         step.how.mark});
            if (step.how.read_as == ReadAs::kFull) reading.in_full += step.how.price;
            word.syllables = word.syllables.empty() ? name : name + ':' + word.syllables;
            add_corrected(step, typed, &reading.corrected_keys);
        }
        if (at->found.longer) word.syllables = index.syllables_of(*at->found.word);
        reading.words.push_back(std::move(word));
    }
    std::reverse(reading.words.begin(), reading.words.end());
    std::reverse(reading.syllables.begin(), reading.syllables.end());
    std::sort(reading.corrected_keys.begin(), reading.corrected_keys.end());
    for (const ReadWord& word : reading.words) reading.text += word.text;
    reading.consumed = typed.end_of(keys_before(end));
    return reading;
}

}  // namespace

bool Reading::has(ReadAs read_as) const {
    return std::any_of(syllables.begin(), syllables.end(),
                       [read_as](const ReadSyllable& syllable) { return syllable.read_as == read_as; });
}

std::string Reading::code_letters() const {
    std::string letters;
    for (const ReadSyllable& syllable : syllables) {
        if (const char letter = code_letter(syllable.mark)) letters += letter;
    }
    return letters;
}

bool Reading::is_word_by_initials() const {
    return words.size() == 1 && syllables.size() > 1 && !longer &&
           std::all_of(syllables.begin(), syllables.end(),
                       [](const ReadSyllable& syllable) { return is_initial(syllable.read_as); });
}

TypedKeys typed_keys(std::string_view input, char separator, const std::vector<TypedCode>& codes) {
    TypedKeys typed;
    typed.input_size = input.size();
    for (std::size_t i = 0; i < input.size(); ++i) {
        if (separator != 0 && input[i] == separator) {
            typed.closed = true;
            continue;
        }
        const bool after_code = !typed.keys.empty() && !typed.keys.back().codes.empty();
        typed.keys.push_back({input[i], after_code || (typed.closed && !typed.keys.empty()), {}});
        typed.bytes.push_back(i);
        typed.closed = false;
        for (const TypedCode& code : codes) {
            if (code.at == i + 1) typed.keys.back().codes.push_back(code.code);
        }
    }
    return typed;
}

std::vector<Reading> readings_of(const std::vector<Sentence>& sentences, const SentenceSearch& search,
                                 const WordChart& chart, const TypedKeys& typed) {
    std::vector<Reading> readings;
    std::unordered_map<std::string, std::size_t> places;
    for (const Sentence& sentence : sentences) {
        Reading reading = reading_of(sentence, search, chart, typed);
        // A deleted word does not come back made of its characters.
        const auto& hidden = search.tables().hidden;
        if (hidden && reading.words.size() > 1 && hidden->count(reading.text) != 0) continue;
        const auto [place, added] = places.emplace(reading.text, readings.size());
        if (added) {
            readings.push_back(std::move(reading));
            continue;
        }
        // The language model may know a word only as two (你 好): it is as likely as those, and pays for one word.
        Reading& same = readings[place->second];
        const bool found_split = same.words.size() > 1;
        const Reading& word = found_split ? reading : same;
        const Reading& split = found_split ? same : reading;
        if (word.words.size() > 1 || split.words.size() == 1 || word.price > split.price) continue;
        const double language = (std::max)(word.language, split.language);
        if (found_split) same = std::move(reading);
        same.language = language;
        same.score = same.language - same.price + same.bonus;
    }
    std::stable_sort(readings.begin(), readings.end(), [](const Reading& a, const Reading& b) { return a.place() > b.place(); });
    return readings;
}

}  // namespace cxxime::lattice
