// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "lattice/word_chart.h"

#include <algorithm>
#include <queue>
#include <tuple>
#include <utility>

#include "laya/text_util.h"

namespace cxxime::lattice {

namespace {

constexpr std::size_t kNoLimit = (std::numeric_limits<std::size_t>::max)();
// With codes so many times the places are kept: most of the words found at them go.
constexpr std::size_t kCodedPlaces = 8;

template <typename T, typename Better>
void keep_top(std::vector<T>& items, std::size_t begin, std::size_t limit, Better better) {
    if (items.size() - begin <= limit) return;
    std::nth_element(items.begin() + begin, items.begin() + begin + limit, items.end(), better);
    items.resize(begin + limit);
}

}  // namespace

WordChart::WordChart(std::shared_ptr<const LatticeTables> tables, bool complete)
    : tables_(std::move(tables)), complete_(complete) {
    for (std::size_t layer = 0; layer < tables_->words.size(); ++layer) {
        Token root;
        root.layer = static_cast<std::uint8_t>(layer);
        roots_.push_back(root);
    }
    walls_.push_back(0);
    codes_.emplace_back();
    in_full_.push_back(true);
    cells_.resize(2);
    marks_.push_back({});
}

void WordChart::cut(std::size_t keys) {
    if (keys >= keys_.size()) return;
    tokens_.resize(marks_[keys + 1].tokens);
    steps_.resize(marks_[keys + 1].steps);
    marks_.resize(keys + 1);
    walls_.resize(keys + 1);
    codes_.resize(keys + 1);
    in_full_.resize(keys + 1);
    cells_.resize(2 * (keys + 1));
    keys_.resize(keys);
}

// The keys still to be read from a place: with the swapped one first after a joint.
std::string WordChart::keys_from(Place place) const {
    const std::size_t at = keys_before(place);
    return is_across(place) ? keys_[at - 2] + keys_.substr(at) : keys_.substr(at);
}

void WordChart::add_key(const Key& key) {
    keys_ += key.key;
    const std::size_t count = keys_.size();
    walls_.push_back(key.wall ? count - 1 : walls_.back());
    codes_.push_back(key.codes);
    cells_.resize(2 * (count + 1));
    cells_[place_after(count)].assign(place_after(count, true), {});
    cells_[place_after(count, true)].assign(place_after(count, true), {});
    marks_.push_back({tokens_.size(), steps_.size()});

    // The spellings that end at this key, by where they begin. None reaches over a wall.
    endings_.clear();
    endings_across_.clear();
    endings_last_.clear();
    const bool joints = reads_slips() && tables_->spellings->reads_swapped_joints;
    const std::size_t most = tables_->spellings->most_keys();
    const std::size_t first = count > most + 1 ? count - most - 1 : 0;  // 1 more: a key swapped over the joint
    for (Place from = place_after((std::max)(first, walls_.back())); from < place_after(count); ++from) {
        if (is_across(from) && (!joints || keys_before(from) < walls_.back() + 2)) continue;
        const std::string keys = keys_from(from);
        const auto add = [from](std::vector<Ending>& endings, Run<Spelling> spellings) {
            if (!spellings.empty()) endings.push_back({from, spellings});
        };
        add(endings_, tables_->spellings->anywhere(keys));
        add(endings_last_, tables_->spellings->last_only(keys));
        // Two keys swapped over the joint: without the last but one, which belongs to the next syllable.
        const std::size_t length = keys.size();
        if (!joints || is_across(from) || length < 3 || keys[length - 2] == keys[length - 1]) continue;
        add(endings_across_, tables_->spellings->anywhere(keys.substr(0, length - 2) + keys.back()));
    }
    in_full_.push_back(std::any_of(endings_.begin(), endings_.end(), [&](const Ending& ending) {
        const std::size_t from = keys_before(ending.from);
        return !is_across(ending.from) && (from == walls_.back() || in_full_[from]) &&
               std::any_of(ending.spellings.begin(), ending.spellings.end(),
                           [](const Spelling& way) { return is_in_full(way.read_as) && code_letter(way.mark) == 0; });
    }));
}

bool WordChart::left_out_key_is(std::int32_t last_step, Place next_end) const {
    if (last_step < 0) return false;
    const Step& step = steps_[last_step];
    const std::size_t end = keys_before(step.to);
    if (step.how.slip != Slip::kMissing || is_across(step.from) || is_across(next_end) || keys_before(next_end) != end + 1 ||
        walls_[end + 1] == end) {
        return false;
    }
    const std::size_t begin = keys_before(step.from);
    const Run<Spelling> with_next = tables_->spellings->anywhere(std::string_view(keys_).substr(begin, end + 1 - begin));
    return std::any_of(with_next.begin(), with_next.end(), [&](const Spelling& way) {
        return way.syllable == step.how.syllable && is_in_full(way.read_as);
    });
}

Place WordChart::first_syllable_end(const FoundWord& word) const {
    std::int32_t first = word.last_step;
    while (steps_[first].before >= 0) first = steps_[first].before;
    return steps_[first].to;
}

void WordChart::read_syllable(const Token& token, const Ending& ending, bool across) {
    const LatticeConfig& config = tables_->config;
    const Place to = place_after(keys_.size(), across);
    if (left_out_key_is(token.last_step, to)) return;
    for (const Spelling& spelling : ending.spellings) {
        Spelling how = spelling;
        const char code = code_letter(spelling.mark);
        if (across) {
            if (spelling.read_as != ReadAs::kFull || code != 0) continue;
            how.read_as = ReadAs::kSlip;
            how.slip = Slip::kAcross;
            how.price += static_cast<float>(config.slip);
        }
        if (how.inside && token.node == WordIndex::kRoot) continue;
        const bool slip = how.read_as == ReadAs::kSlip;
        // One slip in a word, and none right after two keys swapped over a joint.
        if (slip && (token.slip || !reads_slips() || is_across(ending.from))) continue;
        // Nor one beside a syllable of which only the initial is typed: such keys spell nothing to tell a slip from
        // (你好好 for "nihao": h and ao for hao).
        const bool initial = how.read_as == ReadAs::kInitial;
        if ((slip && token.initials) || (initial && token.slip)) continue;
        if (initial && !initials_inside_ && start_ > 0 && !token.by_initials) continue;
        // Nor a letter of an aux code beside either: such keys may be anything.
        if (code != 0 ? token.slip || token.initials : token.codes != 0 && (slip || initial)) continue;
        // A letter word is only read when all of it is typed in full (letter_units.h).
        const bool letter = how.read_as == ReadAs::kLetter;
        const bool whole = letter || is_in_full(how.read_as);
        if ((letter && !token.whole) || (token.letter && !whole)) continue;
        const WordIndex::Node node = tables_->words[token.layer]->next(token.node, how.syllable);
        if (node == WordIndex::kRoot) continue;

        NewToken next{token, {token.last_step, ending.from, to, how}};
        next.token.node = node;
        next.token.price += how.price;
        if (initial && token.initials) next.token.price += static_cast<float>(config.initial_next - config.initial);
        if (code != 0 && token.codes != 0) next.token.price -= static_cast<float>(config.aux_letter);  // once a word
        if (how.first_key && ending.from == 0) {
            next.token.price += static_cast<float>(config.slip_first_key);
        }
        if (letter && !token.letter) next.token.price += static_cast<float>(config.letter_word);
        next.token.slip |= slip;
        next.token.whole &= whole;
        next.token.letter |= letter;
        next.token.initials |= initial;
        next.token.by_initials &= is_initial(how.read_as);
        next.token.codes = next.token.codes * 27 + (code == 0 ? 0 : static_cast<std::uint64_t>(code - 'a' + 1));
        next.token.marked |= how.mark != 0;
        new_tokens_.push_back(next);
    }
}

WordChart::TokenRange WordChart::read(Place start, const std::vector<Ending>& endings, bool across, std::size_t limit) {
    new_tokens_.clear();
    start_ = start;
    for (const Ending& ending : endings) {
        if (ending.from < start) continue;
        if (ending.from == start) {
            for (const Token& root : roots_) read_syllable(root, ending, across);
        } else {
            const TokenRange range = cells_[ending.from][start];
            for (std::uint32_t i = range.begin; i < range.end; ++i) read_syllable(tokens_[i], ending, across);
        }
    }
    return keep_best(limit);
}

// Of the tokens at one place in a tree the cheapest, and of those the ones that lead to the best words.
WordChart::TokenRange WordChart::keep_best(std::size_t limit) {
    const auto key = [](const NewToken& t) { return std::make_tuple(t.token.layer, t.token.node, t.token.codes); };
    std::sort(new_tokens_.begin(), new_tokens_.end(), [&](const NewToken& a, const NewToken& b) {
        return key(a) != key(b) ? key(a) < key(b) : a.token.price < b.token.price;
    });
    new_tokens_.erase(std::unique(new_tokens_.begin(), new_tokens_.end(),
                                  [&](const NewToken& a, const NewToken& b) { return key(a) == key(b); }),
                      new_tokens_.end());
    TokenRange range{static_cast<std::uint32_t>(tokens_.size()), 0};
    for (std::size_t begin = 0; begin < new_tokens_.size();) {
        const std::uint8_t layer = new_tokens_[begin].token.layer;
        const WordIndex& index = *tables_->words[layer];
        std::size_t end = begin;
        while (end < new_tokens_.size() && new_tokens_[end].token.layer == layer) ++end;
        const auto first = new_tokens_.begin() + begin;
        const std::size_t count = (std::min)(limit, end - begin);
        if (count < end - begin) {
            std::nth_element(first, first + count, new_tokens_.begin() + end, [&](const NewToken& a, const NewToken& b) {
                return index.best(a.token.node) - a.token.price > index.best(b.token.node) - b.token.price;
            });
        }
        for (auto kept = first; kept != first + count; ++kept) {
            kept->token.last_step = static_cast<std::int32_t>(steps_.size());
            steps_.push_back(kept->step);
            tokens_.push_back(kept->token);
        }
        begin = end;
    }
    range.end = static_cast<std::uint32_t>(tokens_.size());
    return range;
}

std::vector<const Step*> WordChart::steps_of(const Token& token) const {
    std::vector<const Step*> steps;
    for (std::int32_t i = token.last_step; i >= 0; i = steps_[i].before) steps.push_back(&steps_[i]);
    std::reverse(steps.begin(), steps.end());
    return steps;
}

// What the characters lose that do not take the tone typed for them.
float WordChart::mark_price(const Token& token, std::string_view text, bool longer) const {
    const std::vector<const Step*> steps = steps_of(token);
    const std::vector<std::string> characters = laya::utf8_chars(std::string(text));
    // A word with a letter or 儿 inside a syllable.
    if (longer ? characters.size() < steps.size() : characters.size() != steps.size()) {
        return token.codes != 0 ? std::numeric_limits<float>::infinity() : 0.0f;
    }
    double price = 0.0;
    for (std::size_t i = 0; i < steps.size(); ++i) {
        const Spelling& how = steps[i]->how;
        if (how.mark == kErhuaMark) {
            if (characters[i] != "儿" && characters[i] != "兒") price += tables_->config.mark;
        } else if (how.mark != 0 && tables_->mark_price) {
            const std::string& syllable = tables_->words[token.layer]->syllables().name(how.syllable);
            price += tables_->mark_price(characters[i], syllable, how.mark);
        }
    }
    return static_cast<float>(price);
}

bool WordChart::takes_codes(const Spelling& how, std::size_t keys) const {
    const std::vector<std::string>& codes = codes_[keys];
    if (codes.empty()) return true;
    if (!is_in_full(how.read_as) && in_full_[keys]) return false;
    return std::any_of(tables_->words.begin(), tables_->words.end(), [&](const auto& index) {
        const Run<IndexedWord> characters = index->words(index->next(WordIndex::kRoot, how.syllable));
        return std::any_of(characters.begin(), characters.end(), [&](const IndexedWord& character) {
            const std::string_view text = index->text(character);
            return std::all_of(codes.begin(), codes.end(), [&](const std::string& code) { return has_code_(text, code); });
        });
    });
}

// Whether the characters have the codes typed after their syllables.
bool WordChart::has_codes(const Token& token, std::string_view text) const {
    const std::vector<const Step*> steps = steps_of(token);
    const auto codes_after = [&](const Step* step) -> const std::vector<std::string>& { return codes_[keys_before(step->to)]; };
    if (std::all_of(steps.begin(), steps.end(), [&](const Step* step) { return codes_after(step).empty(); })) return true;
    const std::vector<std::string> characters = laya::utf8_chars(std::string(text));
    if (characters.size() < steps.size()) return false;
    for (std::size_t i = 0; i < steps.size(); ++i) {
        if (!codes_after(steps[i]).empty() && !is_in_full(steps[i]->how.read_as) && in_full_[keys_before(steps[i]->to)]) return false;
        for (const std::string& code : codes_after(steps[i])) {
            if (!has_code_(characters[i], code)) return false;
        }
    }
    return true;
}

std::size_t WordChart::word_limit(Place start) const {
    if (complete_) return kNoLimit;
    return static_cast<std::size_t>(start == 0 ? tables_->config.first_words : tables_->config.words);
}

std::vector<FoundWord> WordChart::words_of(TokenRange tokens, std::size_t limit) const {
    std::vector<FoundWord> found;
    std::size_t layer_begin = 0;
    const auto better = [](const FoundWord& a, const FoundWord& b) {
        return a.word->score - a.price > b.word->score - b.price;
    };
    for (std::uint32_t i = tokens.begin; i < tokens.end; ++i) {
        const Token& token = tokens_[i];
        const WordIndex& index = *tables_->words[token.layer];
        if (i > tokens.begin && token.layer != tokens_[i - 1].layer) {
            keep_top(found, layer_begin, limit, better);
            layer_begin = found.size();
        }
        std::size_t taken = 0;
        for (const IndexedWord& word : index.words(token.node)) {
            if (tables_->is_hidden(token.layer, index.text(word))) continue;
            if (has_code_ && !has_codes(token, index.text(word))) continue;
            const float more = token.marked ? mark_price(token, index.text(word)) : 0.0f;
            if (more == std::numeric_limits<float>::infinity()) continue;
            found.push_back({&word, token.layer, token.slip, token.initials, token.letter, false, token.price + more,
                             token.last_step, token.by_initials, token.codes != 0});
            // The node's words come best first: behind so many that take their marks none is better.
            if (more == 0.0f && ++taken >= limit) break;
        }
    }
    keep_top(found, layer_begin, limit, better);
    return found;
}

void WordChart::find(Place start, std::vector<FoundWord>* words, std::vector<FoundWord>* across,
                     std::vector<FoundWord>* last) {
    const std::size_t places = static_cast<std::size_t>(tables_->config.nodes) * (has_code_ ? kCodedPlaces : 1);
    const std::size_t limit = complete_ ? kNoLimit : places;
    const TokenRange here = read(start, endings_, false, limit);
    cells_[place_after(keys_.size())][start] = here;
    *words = words_of(here, word_limit(start));
    if (across != nullptr) {
        const TokenRange swapped = read(start, endings_across_, true, (limit + 1) / 2);
        cells_[place_after(keys_.size(), true)][start] = swapped;
        *across = words_of(swapped, static_cast<std::size_t>((tables_->config.words + 1) / 2));
    }
    TokenRange begun;
    if (last != nullptr) {
        begun = read(start, endings_last_, false, limit);
        *last = words_of(begun, word_limit(start));
    }
    if (start == 0) begun_ = begun;
}

std::vector<FoundWord> WordChart::found(std::size_t keys) const {
    return words_of(cells_[place_after(keys)][0], word_limit(0));
}

// Best first down the tree: a place is opened when nothing found is as good as the best word below it.
std::vector<FoundWord> WordChart::longer_words(std::size_t limit) const {
    struct Open {
        float score;
        const Token* token;
        WordIndex::Node node;     // of a place
        const IndexedWord* word;  // null: a place
        bool operator<(const Open& other) const { return score < other.score; }
    };
    std::priority_queue<Open> open;
    const auto open_children = [&](const Token& token, WordIndex::Node node) {
        const WordIndex& index = *tables_->words[token.layer];
        for (WordIndex::Node child = index.first_child(node); child < index.first_child(node + 1); ++child) {
            open.push({index.best(child) - token.price, &token, child, nullptr});
        }
    };
    for (const TokenRange& range : {cells_[place_after(keys_.size())][0], begun_}) {
        for (std::uint32_t i = range.begin; i < range.end; ++i) {
            if (!tokens_[i].slip && !tokens_[i].letter) open_children(tokens_[i], tokens_[i].node);
        }
    }
    std::vector<FoundWord> found;
    while (!open.empty() && found.size() < limit) {
        const Open best = open.top();
        open.pop();
        const Token& token = *best.token;
        const WordIndex& index = *tables_->words[token.layer];
        if (best.word != nullptr) {
            found.push_back({best.word, token.layer, false, token.initials, false, true, token.price, token.last_step,
                             false, token.codes != 0});
            continue;
        }
        open_children(token, best.node);
        for (const IndexedWord& word : index.words(best.node)) {
            const std::string_view text = index.text(word);
            // A word with letters is read only when all of it is typed.
            const bool letters = std::any_of(text.begin(), text.end(), [](char c) { return (c & 0x80) == 0; });
            if (letters || tables_->is_hidden(token.layer, text) || (has_code_ && !has_codes(token, text))) continue;
            if (token.marked && mark_price(token, text, true) > 0.0f) continue;  // a tone typed ends its syllable
            open.push({word.score - token.price, &token, 0, &word});
        }
    }
    return found;
}

}  // namespace cxxime::lattice
