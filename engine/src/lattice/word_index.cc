// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "lattice/word_index.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <unordered_map>
#include <utility>

#include <cxxime/freed_aside.h>
#include <cxxime/hant_forms.h>

#include "laya/ngram.h"

namespace cxxime::lattice {

namespace {

constexpr double kLn10 = 2.302585092994046;

std::string_view entry_text(const CandidateStoreView& store, std::uint32_t entry) {
    return {store.strings + store.entries[entry].text_offset, store.entries[entry].text_len};
}

std::string_view entry_syllables(const CandidateStoreView& store, std::uint32_t entry) {
    return {store.strings + store.entries[entry].syllable_ids_offset, store.entries[entry].syllable_ids_len};
}

// ln P of a word alone: the language model's, or by its frequency when the model does not know it. Without a model by
// the frequency among all words, `total`.
double score_alone(const laya::Ngram* ngram, std::int32_t id, double frequency, double total, const LatticeConfig& config) {
    if (ngram == nullptr) return std::log((frequency + 1) / (total + 1));
    if (id >= 0) return kLn10 * ngram->log10_p(-1, id);
    return (std::min)(config.unknown_word_most, config.unknown_word + config.unknown_word_use * std::log(frequency + 1));
}

// The language model's words in a table, to look up a whole dictionary without a binary search for each word
// (Ngram::word). Three of four words are not in the model; a bit for each hash tells most of them without the table.
class KnownWords {
public:
    explicit KnownWords(const laya::Ngram* ngram) : bits_(kBits) {
        if (ngram == nullptr) return;
        ids_.reserve(ngram->word_count());
        for (std::size_t id = 0; id < ngram->word_count(); ++id) {
            ids_.emplace(ngram->text(id), static_cast<std::int32_t>(id));
            bits_[hash(ngram->text(id))] = true;
        }
    }
    std::int32_t find(std::string_view text) const {  // -1: none
        if (!bits_[hash(text)]) return -1;
        const auto found = ids_.find(text);
        return found == ids_.end() ? -1 : found->second;
    }

private:
    static constexpr std::size_t kBits = std::size_t{1} << 22;
    static std::size_t hash(std::string_view text) { return std::hash<std::string_view>()(text) % kBits; }
    std::vector<bool> bits_;
    std::unordered_map<std::string_view, std::int32_t> ids_;
};

}  // namespace

// Splits the syllables of all entries. The file is sorted by them, so an entry mostly begins like the one before it:
// only the rest is looked at.
std::shared_ptr<const Syllables> WordIndex::split_entries(const CandidateStoreView& store, Rows* rows) {
    std::vector<std::string> names;
    std::unordered_map<std::string_view, SyllableId> numbers;  // as they come; put in alphabetical order at the end
    std::string_view before;
    std::vector<std::size_t> ends;  // of the syllables in `before`
    std::vector<SyllableId> ids;
    rows->ends.reserve(store.entry_count);
    rows->syllables.reserve(std::size_t{4} * store.entry_count);
    for (std::uint32_t i = 0; i < store.entry_count; ++i) {
        const std::string_view text = entry_syllables(store, i);
        std::size_t same = 0;
        while (same < text.size() && same < before.size() && text[same] == before[same]) ++same;
        while (!ends.empty() && (ends.back() > same || (ends.back() < text.size() && text[ends.back()] != ':'))) {
            ends.pop_back();
        }
        ids.resize(ends.size());
        for (std::size_t begin = ends.empty() ? 0 : ends.back() + 1; begin < text.size();) {
            const std::size_t end = (std::min)(text.find(':', begin), text.size());
            const std::string_view name = text.substr(begin, end - begin);
            const auto [found, added] = numbers.emplace(name, static_cast<SyllableId>(names.size()));
            if (added) names.emplace_back(name);
            ids.push_back(found->second);
            ends.push_back(end);
            begin = end + 1;
        }
        before = text;
        rows->syllables.insert(rows->syllables.end(), ids.begin(), ids.end());
        rows->ends.push_back(static_cast<std::uint32_t>(rows->syllables.size()));
    }
    const auto syllables = std::make_shared<Syllables>(names);
    std::vector<SyllableId> in_order(names.size());
    for (std::size_t i = 0; i < names.size(); ++i) in_order[i] = syllables->id(names[i]);
    for (SyllableId& id : rows->syllables) id = in_order[id];
    return syllables;
}

std::shared_ptr<const WordIndex> WordIndex::of_dictionary(const CandidateStoreView& store, const laya::Ngram* ngram,
                                                          const HantForms* forms, const LatticeConfig& config) {
    auto index = std::shared_ptr<WordIndex>(new WordIndex);
    index->store_ = store;
    Rows rows;
    index->syllables_ = split_entries(store, &rows);

    std::vector<double> frequencies(store.entry_count);
    // A character with several readings (了 le, liao) or, under Traditional, several forms (爲, 為) has one score in the
    // language model: they share it by their frequency.
    std::unordered_map<std::string, double> sharing;
    const auto in_model = [&](std::string_view text) { return forms != nullptr ? forms->taiwan(text) : std::string(text); };
    for (std::uint32_t i = 0; i < store.entry_count; ++i) {
        const std::string_view syllables = entry_syllables(store, i);
        int frequency = store.entries[i].frequency;
        if (forms != nullptr) frequency = (std::max)(frequency, forms->weight(entry_text(store, i), syllables));
        frequencies[i] = (std::max)(0, frequency);
        index->total_frequency_ += frequencies[i];
        if (syllables.find(':') == std::string_view::npos) sharing[in_model(entry_text(store, i))] += frequencies[i];
    }
    const KnownWords known(ngram);

    rows.words.reserve(store.entry_count);
    for (std::uint32_t i = 0; i < store.entry_count; ++i) {
        const std::string text = in_model(entry_text(store, i));
        IndexedWord word{i, known.find(text), 0.0f};
        double score = score_alone(ngram, word.ngram, frequencies[i], index->total_frequency_, config);
        if (ngram != nullptr && rows.of(i).size() == 1) score += std::log((frequencies[i] + 1) / (sharing[text] + 1));
        word.score = static_cast<float>(score);
        rows.words.push_back(word);
    }
    index->build(std::move(rows));
    return index;
}

std::shared_ptr<const WordIndex> WordIndex::of_user_words(std::vector<UserWord> words, const WordIndex& dictionary,
                                                          const laya::Ngram* ngram, const HantForms* forms,
                                                          const LatticeConfig& config) {
    const auto index = freed_aside(std::unique_ptr<WordIndex>(new WordIndex));  // may be of a long word list
    index->syllables_ = dictionary.syllables_;
    index->store_ = dictionary.store_;
    index->user_ = std::move(words);
    index->in_dictionary_.assign(index->user_.size(), kNoEntry);
    Rows rows;
    for (std::size_t i = 0; i < index->user_.size(); ++i) {
        const UserWord& user = index->user_[i];
        if (user.text.empty() || !index->syllables_->split(user.syllables, &rows.syllables)) continue;
        rows.ends.push_back(static_cast<std::uint32_t>(rows.syllables.size()));
        IndexedWord word{static_cast<std::uint32_t>(i), -1, 0.0f};
        double score;
        if (const IndexedWord* same = dictionary.find(rows.of(rows.words.size()), user.text, forms)) {
            index->in_dictionary_[i] = same->entry;
            word.ngram = same->ngram;
            score = same->score;
        } else {
            if (ngram != nullptr) {
                word.ngram = static_cast<std::int32_t>(ngram->word(forms != nullptr ? forms->taiwan(user.text) : user.text));
            }
            score = score_alone(ngram, word.ngram, (std::max)(0, user.frequency), dictionary.total_frequency_, config);
        }
        word.score = static_cast<float>(score + user.bonus);
        rows.words.push_back(word);
    }
    index->build(std::move(rows));
    return index;
}

void WordIndex::build(Rows rows) {
    const std::size_t count = rows.words.size();
    const auto before = [&](std::size_t a, std::size_t b) {
        const Run<SyllableId> x = rows.of(a), y = rows.of(b);
        return std::lexicographical_compare(x.begin(), x.end(), y.begin(), y.end());
    };
    std::vector<std::uint32_t> order(count);
    std::iota(order.begin(), order.end(), 0u);
    if (!std::is_sorted(order.begin(), order.end(), before)) std::stable_sort(order.begin(), order.end(), before);

    // Level by level: the rows of a node are one stretch of the sorted rows, its children parts of that stretch.
    struct Stretch {
        std::size_t begin, end;
    };
    std::vector<Stretch> stretches{{0, count}};
    nodes_.push_back({});
    node_syllables_.push_back(kNoSyllable);
    words_.reserve(count);
    std::size_t depth = 0;
    for (std::size_t node = 0, level_end = 1; node < nodes_.size(); ++node) {
        if (node == level_end) {
            level_end = nodes_.size();
            ++depth;
        }
        std::size_t row = stretches[node].begin;
        const std::size_t end = stretches[node].end;
        nodes_[node].word = static_cast<std::uint32_t>(words_.size());
        for (; row < end && rows.of(order[row]).size() == depth; ++row) words_.push_back(rows.words[order[row]]);
        std::stable_sort(words_.begin() + nodes_[node].word, words_.end(),
                         [](const IndexedWord& a, const IndexedWord& b) { return a.score > b.score; });
        nodes_[node].child = static_cast<std::uint32_t>(nodes_.size());
        while (row < end) {
            const SyllableId syllable = rows.of(order[row]).begin()[depth];
            Stretch child{row, row};
            float best = rows.words[order[row]].score;
            for (; row < end && rows.of(order[row]).begin()[depth] == syllable; ++row) {
                best = (std::max)(best, rows.words[order[row]].score);
            }
            child.end = row;
            stretches.push_back(child);
            nodes_.push_back({0, 0, best});
            node_syllables_.push_back(syllable);
        }
    }
    nodes_.push_back({static_cast<std::uint32_t>(nodes_.size()), static_cast<std::uint32_t>(words_.size()), 0.0f});
    nodes_.shrink_to_fit();
    node_syllables_.shrink_to_fit();
}

WordIndex::Node WordIndex::next(Node node, SyllableId syllable) const {
    const SyllableId* begin = node_syllables_.data() + nodes_[node].child;
    const SyllableId* end = node_syllables_.data() + nodes_[node + 1].child;
    const SyllableId* found = std::lower_bound(begin, end, syllable);
    return found != end && *found == syllable ? static_cast<Node>(found - node_syllables_.data()) : kRoot;
}

// Under Traditional the word as written, else one that is the same in another region's forms: the user's words are kept
// as they were shown.
const IndexedWord* WordIndex::find(Run<SyllableId> syllables, std::string_view text, const HantForms* forms) const {
    Node node = kRoot;
    for (const SyllableId syllable : syllables) {
        node = next(node, syllable);
        if (node == kRoot) return nullptr;
    }
    const Run<IndexedWord> here = words(node);
    const IndexedWord* found =
        std::find_if(here.begin(), here.end(), [&](const IndexedWord& word) { return this->text(word) == text; });
    if (found == here.end() && forms != nullptr) {
        const std::string same = forms->taiwan(text);
        found = std::find_if(here.begin(), here.end(),
                             [&](const IndexedWord& word) { return forms->taiwan(this->text(word)) == same; });
    }
    return found == here.end() ? nullptr : found;
}

std::string_view WordIndex::text(const IndexedWord& word) const {
    return user_.empty() ? entry_text(store_, word.entry) : std::string_view(user_[word.entry].text);
}

std::string_view WordIndex::syllables_of(const IndexedWord& word) const {
    return user_.empty() ? entry_syllables(store_, word.entry) : std::string_view(user_[word.entry].syllables);
}

std::string_view WordIndex::dictionary_text(const IndexedWord& word) const {
    const std::uint32_t entry = dictionary_entry(word);
    return entry == kNoEntry ? text(word) : entry_text(store_, entry);
}

std::size_t WordIndex::bytes() const {
    return nodes_.capacity() * sizeof(NodeData) + node_syllables_.capacity() * sizeof(SyllableId) +
           words_.capacity() * sizeof(IndexedWord);
}

}  // namespace cxxime::lattice
