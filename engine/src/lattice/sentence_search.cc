// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "lattice/sentence_search.h"

#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace cxxime::lattice {

namespace {

constexpr double kLn10 = 2.302585092994046;
// The ways the text before the caret may split into words, and the beginnings kept with the same last two words: these
// go on alike, so a second one is only another reading of the same.
constexpr std::size_t kContextSplits = 4;
constexpr std::size_t kSameHistory = 2;
constexpr std::size_t kSameHistoryWithCodes = 8;  // the user looks through the characters that have the code

}  // namespace

SentenceSearch::SentenceSearch(std::shared_ptr<const LatticeTables> tables)
    : tables_(std::move(tables)), chart_(tables_) {
    set_context({});
}

void SentenceSearch::set_context(const std::string& context) {
    cut(0);
    sentences_.clear();
    kept_.clear();
    ends_.assign(2, {});
    marks_.assign(1, 0);
    std::vector<Sentence> starts(1);
    const laya::Ngram* ngram = tables_->ngram.get();
    if (ngram != nullptr) {
        const std::vector<laya::Ngram::State> states = ngram->context_states(
            tables_->forms ? tables_->forms->taiwan(context) : context, kContextSplits);
        starts.assign(states.size(), {});
        for (std::size_t i = 0; i < states.size(); ++i) {
            starts[i].u = static_cast<std::int32_t>(states[i].u);
            starts[i].v = static_cast<std::int32_t>(states[i].v);
            starts[i].language = static_cast<float>(kLn10 * (states[i].score - states[0].score));
        }
    }
    keep(0, starts);
}

void SentenceSearch::cut(std::size_t keys) {
    if (keys >= keys_.size()) return;
    kept_.resize(marks_[keys + 1]);
    marks_.resize(keys + 1);
    ends_.resize(2 * (keys + 1));
    keys_.resize(keys);
    chart_.cut(keys);
}

bool SentenceSearch::read(const std::vector<Key>& keys, bool closed, HasCode has_code, const std::atomic<bool>* cancel) {
    if (!has_code != !has_code_) cut(0);  // slips are read without codes only
    if (const bool inside = !tables_->initials_apart || !reads_whole_syllables(keys, closed); inside != initials_inside_) {
        cut(0);
        initials_inside_ = inside;
        chart_.set_initials_inside(inside);
    }
    has_code_ = has_code;
    chart_.set_codes(std::move(has_code));
    std::size_t same = 0;
    while (same < keys_.size() && same < keys.size() && keys_[same] == keys[same]) ++same;
    // The last key is always read anew: only there a syllable may be begun.
    if (same == keys.size() && same > 0) --same;
    cut(same);
    sentences_.clear();
    closed_ = closed;
    slips_ = keys.size() >= static_cast<std::size_t>(tables_->config.slip_keys);
    for (std::size_t i = same; i < keys.size(); ++i) {
        if (cancel != nullptr && cancel->load(std::memory_order_relaxed)) return false;
        add_key(keys[i], i + 1 == keys.size());
    }
    // Keys that nothing reads to the end: back to the longest input that something does read, as typed. A slip shows only
    // by the rest of the keys making sense with it.
    while (sentences_.empty() && keys_.size() > 1) {
        const std::size_t last = keys_.size() - 2;
        closed_ = keys[last + 1].wall;
        slips_ = false;
        cut(last);
        add_key(keys[last], true);
    }
    return true;
}

// Whether the keys are syllables typed in full, the last one maybe only begun.
bool SentenceSearch::reads_whole_syllables(const std::vector<Key>& keys, bool closed) const {
    const SpellingTable& spellings = *tables_->spellings;
    std::string typed;
    for (const Key& key : keys) typed += key.key;
    const auto whole = [&](const Spelling& way) {
        return is_in_full(way.read_as) && !way.inside && (way.mark == 0 || tables_->letters_before_initials);
    };
    const auto begun = [&](const Spelling& way) { return way.read_as == ReadAs::kOpen || whole(way); };
    std::vector<bool> reached(keys.size() + 1);
    reached[0] = true;
    for (std::size_t from = 0; from < keys.size(); ++from) {
        for (std::size_t to = from + 1; reached[from] && to <= (std::min)(keys.size(), from + spellings.most_keys()); ++to) {
            if (to > from + 1 && keys[to - 1].wall) break;
            const std::string_view part = std::string_view(typed).substr(from, to - from);
            const Run<Spelling> ways = spellings.anywhere(part);
            const Run<Spelling> last = to == keys.size() && !closed ? spellings.last_only(part) : Run<Spelling>{};
            if (std::any_of(ways.begin(), ways.end(), whole) || std::any_of(last.begin(), last.end(), begun)) reached[to] = true;
        }
    }
    return reached.back();
}

void SentenceSearch::add_key(const Key& key, bool last) {
    marks_.push_back(kept_.size());
    keys_.push_back(key);
    chart_.add_key(key);
    const std::size_t count = keys_.size();
    ends_.resize(2 * (count + 1));

    std::vector<Sentence> here, across, whole;
    std::vector<FoundWord> words, across_words, last_words;
    const bool begun = last && !closed_;
    for (Place from = 0; from < place_after(count); ++from) {
        if (ends_[from].empty()) continue;
        chart_.find(from, &words, &across_words, begun ? &last_words : nullptr);
        if (!initials_inside_ && from == 0) {
            const auto only_a_part = [](const FoundWord& word) { return word.initials && !word.by_initials; };
            words.erase(std::remove_if(words.begin(), words.end(), only_a_part), words.end());
            last_words.erase(std::remove_if(last_words.begin(), last_words.end(), only_a_part), last_words.end());
        }
        extend(from, words, &here);
        extend(from, across_words, &across);
        if (begun) extend(from, last_words, &whole);
    }
    if (last) {
        whole.insert(whole.end(), here.begin(), here.end());
        if (!slips_) {
            whole.erase(std::remove_if(whole.begin(), whole.end(), [](const Sentence& s) { return s.slips > 0; }), whole.end());
        }
        count_whole_bonus(&whole);
        // No gap here: a rare word is still wanted when a word picked often leads by far.
        sentences_ = best_of(std::move(whole), tables_->config.list, std::numeric_limits<double>::infinity());
    }
    const int limit = tables_->config.sentences;
    keep(place_after(count), best_of(std::move(here), limit, tables_->config.gap));
    keep(place_after(count, true), best_of(std::move(across), (limit + 1) / 2, tables_->config.gap));
}

void SentenceSearch::extend(Place from, const std::vector<FoundWord>& words, std::vector<Sentence>* sentences) const {
    const LatticeConfig& config = tables_->config;
    const laya::Ngram* ngram = tables_->ngram.get();
    for (const std::int32_t index : ends_[from]) {
        const Sentence& before = kept_[index];
        for (const FoundWord& found : words) {
            if (before.words > 0 && chart_.left_out_key_is(before.found.last_step, chart_.first_syllable_end(found))) continue;
            const int slips = before.slips + found.slip;
            const bool initials = before.initials || found.initials;
            const bool by_initials = before.by_initials && found.by_initials;
            if (!initials_inside_ && before.words > 0 && initials && !by_initials) continue;
            // The one key of a letter would shift the syllables behind its word (D级升高 for dan chu g c).
            if (!initials_inside_ && before.letters) continue;
            const bool letters = before.letters || found.letter;
            // Not both, as in one word. Nor a slip beside a word with letters, which is for keys that spell just that.
            if (slips > config.sentence_slips || (slips > 0 && (initials || letters))) continue;
            const bool coded = before.coded || found.coded;
            if (coded && (slips > 0 || initials)) continue;
            const IndexedWord& word = *found.word;
            const float bonus = static_cast<float>(tables_->words[found.layer]->bonus(word));
            double language = word.score - bonus;
            Sentence next;
            if (ngram != nullptr && word.ngram >= 0) {
                // The word's own part of the score (a character's share of its readings) stays, its chance is the one
                // after the words before it.
                language += kLn10 * (ngram->log10_p_after(before.history, before.v, word.ngram) - ngram->log10_p(-1, word.ngram));
                next.u = before.v;
                next.v = word.ngram;
            }
            double price = found.price;
            if (before.words > 0) price += config.word;
            if (found.initials && !before.initials) price += config.initial_once;
            next.before = index;
            next.found = found;
            next.words = static_cast<std::uint16_t>(before.words + 1);
            next.slips = static_cast<std::uint8_t>(slips);
            next.initials = initials;
            next.by_initials = by_initials;
            next.letters = letters;
            next.coded = coded;
            next.language = before.language + static_cast<float>(language);
            next.price = before.price + static_cast<float>(price);
            next.bonus = before.bonus + bonus * static_cast<float>(config.learn_inside);
            sentences->push_back(next);
        }
    }
}

// For sentences that start at the same key. A word that stands alone is what the user picked: its bonus counts in
// full. But it is for coming before others that the keys spell as well, so not when the keys spell another word much
// more plainly: 是 by a slip does not come before 四 for "si", nor 可爱 by an initial before 开 for "kai". The line is
// what an initial costs; a fuzzy spelling lies below it.
void SentenceSearch::count_whole_bonus(std::vector<Sentence>* sentences) const {
    float plainest = std::numeric_limits<float>::infinity();
    for (const Sentence& sentence : *sentences) {
        if (sentence.words == 1) plainest = (std::min)(plainest, sentence.price);
    }
    for (Sentence& sentence : *sentences) {
        if (sentence.words != 1 || sentence.price > plainest + tables_->config.initial) continue;
        sentence.bonus = static_cast<float>(tables_->words[sentence.found.layer]->bonus(*sentence.found.word));
    }
}

std::string_view SentenceSearch::text_of(const FoundWord& found) const {
    return tables_->words[found.layer]->dictionary_text(*found.word);
}

std::vector<Sentence> SentenceSearch::best_of(std::vector<Sentence> sentences, int limit, double gap) const {
    // Equal scores keep the order they were found in, so the same keys always give the same list.
    std::stable_sort(sentences.begin(), sentences.end(),
                     [](const Sentence& a, const Sentence& b) { return a.score() > b.score(); });
    std::vector<Sentence> best;
    std::set<std::pair<std::int32_t, std::string_view>> seen;             // the beginning before and the word
    std::map<std::pair<std::int32_t, std::int32_t>, std::size_t> alike;  // how many have the same last two words
    const std::size_t same_history = has_code_ ? kSameHistoryWithCodes : kSameHistory;
    for (const Sentence& sentence : sentences) {
        if (best.size() >= static_cast<std::size_t>(limit) || sentence.score() < sentences.front().score() - gap) break;
        // The same word after the same beginning: read in another way, or both the dictionary's and the user's.
        if (!seen.emplace(sentence.before, text_of(sentence.found)).second) continue;
        if (sentence.v >= 0 && ++alike[{sentence.u, sentence.v}] > same_history) continue;
        best.push_back(sentence);
    }
    return best;
}

void SentenceSearch::keep(Place place, const std::vector<Sentence>& sentences) {
    std::vector<std::int32_t>& ends = ends_[place];
    for (const Sentence& sentence : sentences) {
        ends.push_back(static_cast<std::int32_t>(kept_.size()));
        kept_.push_back(sentence);
        if (tables_->ngram) kept_.back().history = tables_->ngram->history(sentence.u, sentence.v);
    }
}

// A word is at least as likely as the shorter words of the same text, as for the whole input (readings_of): 我的 as 我
// and 的.
void SentenceSearch::count_as_split(std::size_t keys, std::size_t first, std::vector<Sentence>* words) const {
    if (2 * keys >= ends_.size()) return;
    std::unordered_map<std::string, const Sentence*> split;  // best first
    for (const std::int32_t end : ends_[place_after(keys)]) {
        if (kept_[end].words < 2) continue;
        std::string text;
        for (std::int32_t i = end; kept_[i].words > 0; i = kept_[i].before) text.insert(0, text_of(kept_[i].found));
        split.emplace(std::move(text), &kept_[end]);
    }
    for (std::size_t i = first; i < words->size() && !split.empty(); ++i) {
        Sentence& word = (*words)[i];
        const auto same = split.find(std::string(text_of(word.found)));
        if (same == split.end() || word.price > same->second->price) continue;
        word.language = (std::max)(word.language, same->second->language);
    }
}

// By the number of keys before them: whether the keys after can be read to the end as typed. Without that a word is no
// part to pick: 所 for "shi" would leave "hi". All of them when the keys cannot be read as typed from the first one.
std::vector<bool> SentenceSearch::readable_rests() const {
    const SpellingTable& spellings = *tables_->spellings;
    std::string typed;
    for (const Key& key : keys_) typed += key.key;
    const auto as_typed = [this](Run<Spelling> ways, std::size_t to) {
        return std::any_of(ways.begin(), ways.end(), [&](const Spelling& way) {
            return way.read_as != ReadAs::kSlip && way.read_as != ReadAs::kLetter && !way.inside &&
                   chart_.takes_codes(way, to);
        });
    };
    std::vector<bool> readable(keys_.size() + 1);
    readable.back() = true;
    for (std::size_t from = keys_.size(); from-- > 0;) {
        const std::size_t most = (std::min)(keys_.size(), from + spellings.most_keys());
        for (std::size_t to = from + 1; to <= most && !readable[from]; ++to) {
            if (to > from + 1 && keys_[to - 1].wall) break;
            const std::string_view keys = std::string_view(typed).substr(from, to - from);
            const bool begun = to == keys_.size() && !closed_;
            readable[from] = readable[to] && (as_typed(spellings.anywhere(keys), to) || (begun && as_typed(spellings.last_only(keys), to)));
        }
    }
    if (!readable[0]) readable.assign(readable.size(), true);
    return readable;
}

// `found`: the words from the first key, by where they end. After the likeliest split of the text before the caret.
std::vector<Sentence> SentenceSearch::sorted_first_words(const std::vector<std::vector<FoundWord>>& found) const {
    std::vector<Sentence> words;
    const std::vector<bool> readable = readable_rests();
    // The first word of the best sentence takes the same keys as there: 因为 of "yinweoni" is not the one of "yinw".
    const Sentence* lead = sentences_.empty() ? nullptr : &sentences_.front();
    while (lead != nullptr && lead->words > 1) lead = &kept_[lead->before];
    const Place lead_end = lead == nullptr ? 0 : chart_.step(lead->found.last_step).to;
    for (std::size_t keys = 1; keys < found.size(); ++keys) {
        if (!readable[keys]) continue;
        const std::size_t first = words.size();
        extend(0, found[keys], &words);
        words.erase(std::remove_if(words.begin() + static_cast<std::ptrdiff_t>(first), words.end(), [&](const Sentence& word) {
            const bool elsewhere = lead != nullptr && place_after(keys) != lead_end && text_of(word.found) == text_of(lead->found);
            return elsewhere || (word.slips > 0 && !slips_);
        }), words.end());
        count_as_split(keys, first, &words);
        const double left_over = tables_->config.left_over * static_cast<double>(keys_.size() - keys);
        for (std::size_t i = first; i < words.size(); ++i) words[i].left_over = static_cast<float>(left_over);
    }
    count_whole_bonus(&words);
    std::vector<std::pair<double, std::size_t>> order;
    for (std::size_t i = 0; i < words.size(); ++i) order.emplace_back(words[i].left_over - words[i].score(), i);
    std::sort(order.begin(), order.end());
    std::vector<Sentence> sorted;
    std::unordered_set<std::string_view> texts;
    for (const auto& [_, i] : order) {
        if (texts.insert(text_of(words[i].found)).second) sorted.push_back(words[i]);
    }
    return sorted;
}

std::vector<Sentence> SentenceSearch::first_words() const {
    std::vector<std::vector<FoundWord>> found(keys_.size());
    for (std::size_t keys = 1; keys < keys_.size(); ++keys) found[keys] = chart_.found(keys);
    return sorted_first_words(found);
}

std::vector<Sentence> SentenceSearch::all_first_words(WordChart* chart) const {
    std::vector<std::vector<FoundWord>> found(keys_.size() + 1);
    chart->set_codes(has_code_);
    for (std::size_t keys = 1; keys <= keys_.size(); ++keys) {
        chart->add_key(keys_[keys - 1]);
        std::vector<FoundWord> last;
        const bool begun = keys == keys_.size() && !closed_;
        chart->find(0, &found[keys], nullptr, begun ? &last : nullptr);
        found[keys].insert(found[keys].end(), last.begin(), last.end());
    }
    std::vector<Sentence> words = sorted_first_words(found);
    std::vector<std::vector<FoundWord>> longer(keys_.size() + 1);
    if (!keys_.empty()) longer.back() = chart->longer_words(static_cast<std::size_t>(tables_->config.longer_words));
    for (const Sentence& word : sorted_first_words(longer)) words.push_back(word);
    return words;
}

}  // namespace cxxime::lattice
