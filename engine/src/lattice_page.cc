// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "lattice_page.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <map>
#include <utility>

#include "later_pages.h"
#include "lattice/lattice_tables.h"
#include "slot_aux.h"
#include "zhuyin_layout.h"

namespace cxxime {

using lattice::ReadAs;
using lattice::Reading;
using lattice::ReadSyllable;
using lattice::ReadWord;

namespace {

bool typed_in_full(const ReadSyllable& syllable) {
    return syllable.read_as != ReadAs::kInitial && syllable.read_as != ReadAs::kOpen &&
           syllable.read_as != ReadAs::kUnfinished;
}

// Whose word it is, as the translators say it (candidate.h).
void set_origin(Candidate& candidate, const Reading& reading, const LatticeWords& words, const Dict& dict) {
    if (is_sentence(reading)) {
        candidate.origin = CandidateOrigin::kComposed;
    } else {
        const ReadWord& word = reading.words.front();
        candidate.learned = word.layer == kLearnedLayer;
        candidate.frequency = candidate.source_frequency = words.frequency(word);
        if (words.is_sentence(word)) candidate.origin = CandidateOrigin::kComposed;
        else if (dict.has_user_entry(word.text)) candidate.origin = CandidateOrigin::kUser;
        else if (candidate.learned && candidate.frequency == 0) candidate.origin = CandidateOrigin::kLearned;
        else candidate.origin = CandidateOrigin::kSystem;
    }
    if (candidate.origin == CandidateOrigin::kComposed) {
        candidate.composed_score = (std::min)(std::int64_t{-1}, static_cast<std::int64_t>(std::llround(reading.score * 1000)));
    }
}

}  // namespace

bool is_rare(const Reading& reading, const LatticeWords& words) {
    // One the sentence model wrote has no words, and it writes no rare character.
    return !reading.longer && std::any_of(reading.words.begin(), reading.words.end(),
                                          [&](const ReadWord& word) { return words.is_rare_character(word); });
}

void set_rare_apart(LatticeFound& found, const LatticeWords& words) {
    const auto common = [&](const Reading& reading) { return !is_rare(reading, words); };
    for (std::vector<Reading>* readings : {&found.whole, &found.parts}) {
        const auto rare = std::stable_partition(readings->begin(), readings->end(), common);
        if (readings == &found.whole && rare == readings->begin()) continue;
        found.rare.insert(found.rare.end(), std::make_move_iterator(rare), std::make_move_iterator(readings->end()));
        readings->erase(rare, readings->end());
    }
}

std::string syllables_of(const Reading& reading) {
    std::string joined;
    for (const ReadSyllable& syllable : reading.syllables) joined += (joined.empty() ? "" : ":") + syllable.syllable;
    return joined;
}

std::string keys_meant(const Reading& reading, const std::string& input, const lattice::LatticeTables& tables) {
    std::string keys;
    std::size_t begin = 0;
    for (const ReadSyllable& syllable : reading.syllables) {
        keys += syllable.read_as == ReadAs::kSlip
                    ? tables.spellings->keys_of(tables.words[kDictionaryLayer]->syllables().id(syllable.syllable))
                    : input.substr(begin, syllable.end - begin);
        if (lattice::code_letter(syllable.mark) != 0) {  // of an aux code: no key of the syllable
            keys.erase(keys.find_last_not_of('\''));
        }
        begin = syllable.end;
    }
    keys.erase(std::remove(keys.begin(), keys.end(), '\''), keys.end());
    return keys;
}

std::string pinyin_meant(const Reading& reading) {
    std::string letters;
    for (const ReadSyllable& syllable : reading.syllables) {
        const std::string& name = syllable.syllable;
        letters += typed_in_full(syllable) ? name : name.substr(0, name.size() > 1 && name[1] == 'h' ? 2 : 1);
    }
    return letters;
}

std::string zhuyin_meant(const ReadSyllable& syllable) {
    const std::string symbols = pinyin_to_zhuyin(syllable.syllable);
    const std::string shown = typed_in_full(syllable) ? symbols : symbols.substr(0, 3);  // a symbol is three bytes
    return shown + std::string(zhuyin_tone_mark(syllable.mark));
}

std::string zhuyin_meant(const Reading& reading) {
    std::string text;
    for (const ReadSyllable& syllable : reading.syllables) text += (text.empty() ? "" : " ") + zhuyin_meant(syllable);
    return text;
}

void place_in_pinyin(std::vector<Reading>& readings, const std::vector<std::string>& keys, const std::string& input) {
    // Where each syllable ends: in the keys, and in the input with the separator behind it.
    std::size_t at = input.find_first_not_of('\'');
    std::vector<std::size_t> typed_ends{0}, ends{at};
    for (const std::string& syllable : keys) {
        typed_ends.push_back(typed_ends.back() + syllable.size());
        at = input.find_first_not_of('\'', (std::min)(input.find('\'', at), input.size()));
        ends.push_back((std::min)(at, input.size()));
    }
    const auto syllables_before = [&](std::size_t key) {
        return static_cast<std::size_t>(std::upper_bound(typed_ends.begin(), typed_ends.end(), key) - typed_ends.begin()) - 1;
    };
    const auto cut_inside = [&](const Reading& reading) { return typed_ends[syllables_before(reading.consumed)] != reading.consumed; };
    readings.erase(std::remove_if(readings.begin(), readings.end(), cut_inside), readings.end());
    for (Reading& reading : readings) {
        reading.consumed = ends[syllables_before(reading.consumed)];
        for (ReadSyllable& syllable : reading.syllables) syllable.end = ends[syllables_before(syllable.end)];
        for (std::size_t& key : reading.corrected_keys) key = ends[syllables_before(key)];
        reading.corrected_keys.erase(std::unique(reading.corrected_keys.begin(), reading.corrected_keys.end()),
                                     reading.corrected_keys.end());
    }
}

// What the characters of a text cost that do not take the tones typed.
static double tones_price(const std::string& text, const std::vector<ReadSyllable>& syllables,
                          const lattice::LatticeTables& tables) {
    const std::vector<std::string> characters = utf8_characters(text);
    if (!tables.mark_price || characters.size() != syllables.size()) return 0.0;
    double price = 0.0;
    for (std::size_t i = 0; i < characters.size(); ++i) {
        if (syllables[i].mark != 0) price += tables.mark_price(characters[i], syllables[i].syllable, syllables[i].mark);
    }
    return price;
}

std::string in_shown_forms(const std::string& written, const std::vector<ReadSyllable>& syllables,
                           const lattice::LatticeTables& tables) {
    const std::vector<std::string> characters = utf8_characters(written);
    if (!tables.forms || characters.size() != syllables.size()) return written;
    const lattice::WordIndex& dictionary = *tables.words.front();
    const lattice::WordIndex::Node root = lattice::WordIndex::kRoot;
    std::string text;
    for (std::size_t i = 0; i < characters.size(); ++i) {
        const auto best_of = [&](lattice::WordIndex::Node node) -> const lattice::IndexedWord* {
            for (const lattice::IndexedWord& word : dictionary.words(node)) {  // the best first
                if (tables.forms->taiwan(dictionary.text(word)) == characters[i]) return &word;
            }
            return nullptr;
        };
        const lattice::SyllableId id = dictionary.syllables().id(syllables[i].syllable);
        const auto node = id == lattice::kNoSyllable ? root : dictionary.next(root, id);
        const lattice::IndexedWord* best = node != root ? best_of(node) : nullptr;
        // Of an initial the model writes characters of its other syllables too (為 for the w read as wo).
        for (auto other = dictionary.first_child(root); !best && other < dictionary.first_child(root + 1); ++other) {
            const auto words = dictionary.words(other);
            if (!words.empty() && dictionary.syllables_of(*words.begin())[0] == syllables[i].syllable[0]) best = best_of(other);
        }
        text += best ? dictionary.text(*best) : std::string_view(characters[i]);
    }
    return tables.shown(text);
}

Reading written_as(const Reading& path, const std::string& text, double language, const lattice::LatticeTables& tables) {
    Reading written = path;
    written.text = text;
    written.words.clear();
    written.language = language;
    // Not the price of the path's own words after the first, but of one more: the model does not say where words end.
    written.price -= tables.config.word * (static_cast<double>(path.words.size()) - 2.0);
    written.price += tones_price(text, path.syllables, tables) - tones_price(path.text, path.syllables, tables);
    written.bonus = 0.0;
    written.longer = false;
    written.score = written.language - written.price;
    return written;
}

void sort_by_total(std::vector<Reading>& readings, const ModelScores& models, std::size_t own,
                   const LatticeConfig& config) {
    const auto by_score = [](const Reading& a, const Reading& b) { return a.score > b.score; };
    const std::size_t read = models.words.empty() ? (std::min)(readings.size(), models.sentences.size()) : models.words.size();
    if (!models.words.empty()) {
        for (std::size_t i = 0; i < read; ++i) {
            Reading& reading = readings[i];
            reading.score = config.word_model * models.words[i] + config.language * reading.language - reading.price + reading.bonus;
        }
    }
    const auto end = readings.begin() + static_cast<std::ptrdiff_t>(read);
    if (models.sentences.empty()) {
        std::stable_sort(readings.begin(), end, by_score);
        return;
    }
    const std::string shown_first =
        std::min_element(readings.begin(), readings.begin() + static_cast<std::ptrdiff_t>(own), by_score)->text;
    for (std::size_t i = 0; i < read; ++i) {
        const double below = models.sentences[i].value_or(-config.not_read);
        readings[i].score += config.sentence_model * (std::max)(below, -config.most_below);
    }
    std::stable_sort(readings.begin(), end, by_score);
    // The first candidate changes only for one clearly better.
    const auto shown = std::find_if(readings.begin(), end, [&](const Reading& r) { return r.text == shown_first; });
    if (readings.front().score <= shown->score + config.sentence_lead) std::rotate(readings.begin(), shown, shown + 1);
}

// The syllables but for those at the end of which only the beginning is typed.
std::size_t finished_syllables(const Reading& reading) {
    const auto last = std::find_if(reading.syllables.rbegin(), reading.syllables.rend(), typed_in_full);
    return static_cast<std::size_t>(reading.syllables.rend() - last);
}

bool shows_few_sentences(const Reading& first, const Config& config) {
    const std::size_t count = first.syllables.size();
    const std::size_t finished = finished_syllables(first);
    const bool is_long = config.long_input_syllables > 0 && count >= static_cast<std::size_t>(config.long_input_syllables);
    if (finished == 0 || finished + static_cast<std::size_t>(config.lattice.unfinished_syllables) < count || (finished == count && !is_long)) return false;
    return std::all_of(first.syllables.begin(), first.syllables.begin() + static_cast<std::ptrdiff_t>(finished), typed_in_full);
}

std::vector<Reading> take_extra_sentences(std::vector<Reading>& readings, bool few, const Config& config) {
    std::vector<Reading> extra;
    if (readings.empty()) return extra;
    const std::size_t most = few ? 2 : static_cast<std::size_t>(config.shown_sentences);
    std::vector<Reading> kept;
    std::map<std::string, int> of_reading;
    std::size_t sentences = 0;
    double first_score = 0.0;
    for (Reading& reading : readings) {
        bool shown = true;
        if (is_sentence(reading)) {
            if (sentences == 0) first_score = reading.score;
            const bool close = !few || sentences == 0 || reading.score >= first_score - config.lattice.second_sentence;
            shown = sentences < most && close && of_reading[syllables_of(reading)]++ < config.lattice.sentences_per_reading;
            if (shown) ++sentences;
        }
        (shown ? kept : extra).push_back(std::move(reading));
    }
    readings = std::move(kept);
    return extra;
}

std::optional<Reading> finished_part(const Reading& sentence) {
    const std::vector<std::string> characters = utf8_characters(sentence.text);
    const std::size_t finished = finished_syllables(sentence);
    if (finished < 2 || finished == sentence.syllables.size() || characters.size() != sentence.syllables.size()) return std::nullopt;
    Reading part = sentence;
    part.syllables.resize(finished);
    for (std::size_t i = finished; i < characters.size(); ++i) part.text.resize(part.text.size() - characters[i].size());
    part.words.clear();
    part.consumed = part.syllables.back().end;
    return part;
}

std::optional<Reading> without_last_word(const Reading& sentence) {
    if (sentence.words.size() < 3) return std::nullopt;  // of two words the first is a part of its own
    Reading part = sentence;
    const ReadWord& last = part.words.back();
    const std::size_t syllables = 1 + static_cast<std::size_t>(std::count(last.syllables.begin(), last.syllables.end(), ':'));
    part.text.resize(part.text.size() - last.text.size());
    part.syllables.resize(part.syllables.size() - syllables);
    part.words.pop_back();
    part.consumed = part.syllables.back().end;
    part.corrected_keys.erase(std::lower_bound(part.corrected_keys.begin(), part.corrected_keys.end(), part.consumed),
                              part.corrected_keys.end());
    return part;
}

CandidateEntry lattice_entry(const Reading& reading, const Reading* whole, const LatticeWords& words, const Dict& dict,
                             const std::string& input) {
    Candidate candidate;
    candidate.text = reading.text;
    candidate.source = CandidateSource::kPinyin;
    candidate.syllables = reading.longer ? reading.words.front().syllables : syllables_of(reading);
    candidate.code = candidate.syllables;
    candidate.code.erase(std::remove(candidate.code.begin(), candidate.code.end(), ':'), candidate.code.end());
    set_origin(candidate, reading, words, dict);
    const std::string letters = reading.code_letters();
    // What a pick is learned under, where it is not the keys: the letters a slip was for; of shuangpin the full pinyin.
    if (!words.pinyin_keys) {
        candidate.input_code = candidate.code;
    } else if (!reading.corrected_keys.empty() || !letters.empty()) {
        candidate.input_code = keys_meant(reading, input, *words.tables);
    }

    std::string hint;
    if (reading.has(ReadAs::kFuzzy) && words.shows_fuzzy) {  // what was read, for the candidate window
        hint = candidate.syllables;
        std::replace(hint.begin(), hint.end(), ':', ' ');
        candidate.comment = hint;
    }
    std::vector<std::size_t> cuts;
    std::vector<std::uint16_t> ends;
    for (const ReadSyllable& syllable : reading.syllables) {
        cuts.push_back(syllable.end);
        ends.push_back(static_cast<std::uint16_t>(letters_end(input, syllable.end)));
    }
    // The keys a part leaves are shown cut as in the best reading of them all.
    for (const ReadSyllable& syllable : whole ? whole->syllables : std::vector<ReadSyllable>()) {
        if (syllable.end > reading.consumed) cuts.push_back(syllable.end);
    }
    if (cuts.back() == input.size()) cuts.pop_back();
    const std::size_t characters = utf8_characters(reading.text).size();
    if (reading.longer && characters > ends.size()) ends.resize(characters, ends.back());  // past the keys typed
    if (characters == ends.size()) candidate.typed_ends = std::move(ends);

    CandidateEntry entry = make_text_candidate_entry(std::move(candidate), reading.consumed);
    entry.hint = letters.empty() ? std::move(hint) : aux_code_hint_with(hint, letters);  // 镇(j)
    entry.aux_reading = !letters.empty();
    entry.aux_longer = entry.aux_reading && reading.longer;
    auto& action = std::get<TextSelectionAction>(entry.selection);
    action.preedit_boundaries = std::move(cuts);
    action.corrected_keys = reading.corrected_keys;
    return entry;
}

LatticeListing::LatticeListing(const Reading* whole, const LatticeWords& words, const Dict& dict, const std::string& input)
    : whole_(whole), words_(words), dict_(dict), input_(input) {}

void LatticeListing::add(const Reading& reading) {
    if (texts_.insert(reading.text).second) entries.push_back(lattice_entry(reading, whole_, words_, dict_, input_));
}

void LatticeListing::add(const std::vector<Reading>& readings) {
    for (const Reading& reading : readings) add(reading);
}

void LatticeListing::add(CandidateEntry entry) {
    if (texts_.insert(entry.candidate.text).second) entries.push_back(std::move(entry));
}

void LatticeListing::go_on_behind(std::vector<CandidateEntry> listed) {
    entries = std::move(listed);
    for (const CandidateEntry& entry : entries) texts_.insert(entry.candidate.text);
}

std::vector<CandidateEntry> lattice_list(const LatticeFound& found, std::vector<Reading> first_words,
                                         const LatticeWords& words, const Dict& dict, const std::string& input) {
    std::vector<const Reading*> order;
    const auto add = [&order](const std::vector<Reading>& readings) {
        for (const Reading& reading : readings) order.push_back(&reading);
    };
    add(found.whole);
    add(found.parts);
    add(first_words);
    add(found.rare);
    const auto group = [&](const Reading& reading) {
        if (is_rare(reading, words)) return is_sentence(reading) ? 3 : 4;
        if (reading.longer) return 2;
        return reading.syllables.size() == 1 && reading.consumed == input.size() && reading.is_word_in_full() &&
                       reading.code_letters().empty()
                   ? 0
                   : 1;
    };
    std::stable_sort(order.begin(), order.end(), [&](const Reading* a, const Reading* b) {
        return group(*a) != group(*b) ? group(*a) < group(*b) : a->place() > b->place();
    });
    LatticeListing listing(found.whole.empty() ? nullptr : &found.whole.front(), words, dict, input);
    for (const Reading* reading : order) listing.add(*reading);
    return std::move(listing.entries);
}

void continue_lattice_pages(LatticePages pages, PagingAdmission& admission, PagingState& state) {
    const auto add = [&](std::vector<CandidateEntry>& entries, int begin, int end, bool block) {
        for (int i = begin; i < end; ++i) {
            CandidateEntry& entry = entries[static_cast<std::size_t>(i)];
            if (!admission.admit(entry)) continue;
            state.seq.push_back(std::move(entry));
            state.in_block.push_back(block ? 1 : 0);
        }
    };
    add(pages.left, 0, pages.left_block, true);
    add(pages.list, 0, pages.list_block, true);
    add(pages.left, pages.left_block, static_cast<int>(pages.left.size()), false);
    add(pages.list, pages.list_block, static_cast<int>(pages.list.size()), false);
    state.late_begin = state.seq.size();
}

void put_parts_first(LatticePages& pages, const PagingAdmission& shown, std::size_t caret, std::size_t page_size) {
    std::vector<CandidateEntry> list = std::move(pages.left);
    const std::size_t held_back = list.size();
    list.insert(list.end(), std::make_move_iterator(pages.list.begin()), std::make_move_iterator(pages.list.end()));
    pages = {};
    std::vector<bool> taken(list.size());
    const auto take = [&](std::size_t most, std::size_t end, const auto& wanted) {
        std::size_t count = 0;
        for (std::size_t i = 0; i < end && count < most; ++i) {
            if (taken[i] || !wanted(list[i])) continue;
            taken[i] = true;
            ++count;
            pages.list.push_back(std::move(list[i]));
        }
        return count;
    };
    const auto part = [&](const CandidateEntry& entry) { return reads_part(entry, shown.input_bytes()); };
    const auto whole = [&](const CandidateEntry& entry) { return !part(entry); };
    const auto character = [&](const CandidateEntry& entry) {
        return part(entry) && utf8_characters(entry.candidate.text).size() == 1;
    };
    std::unordered_set<std::string> texts;
    for (std::size_t i = 0; i < list.size(); ++i) {
        const auto* action = std::get_if<TextSelectionAction>(&list[i].selection);
        taken[i] = (part(list[i]) && action->consumed_input_bytes > caret) || shown.seen(list[i]) ||
                   !texts.insert(list[i].candidate.text).second;
    }
    const std::size_t sentences = take(kLaterPagesSentences, held_back, whole);
    // A page of parts.
    const std::size_t characters = static_cast<std::size_t>(later_pages_min_first_chars(static_cast<int>(page_size)));
    std::size_t room = page_size;
    room -= take(room - (std::min)(characters, room), list.size(),
                 [&](const CandidateEntry& entry) { return part(entry) && !character(entry); });
    room -= take(room, list.size(), character);
    take(room, list.size(), part);
    take(kLaterPagesSentences - sentences, list.size(), whole);
    take(list.size(), list.size(), [](const CandidateEntry&) { return true; });
}

}  // namespace cxxime
