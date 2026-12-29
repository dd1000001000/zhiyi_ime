// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Words by their syllables, as a tree: the node of ni:hao holds 你好 and the ways on to ni:hao:ma. Every node knows the
// best word at or below it, so the search can drop a hopeless place early. The words' texts stay where they are, in the
// mapped dictionary file.
// The dictionary is one index, the user's own and learned words are small ones beside it (LatticeTables::words), built
// again when they change.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <cxxime/candidate_store.h>
#include <cxxime/lattice_config.h>

#include "lattice/syllables.h"

namespace laya {
class Ngram;
}

namespace cxxime {
class HantForms;
}

namespace cxxime::lattice {

// A run of elements in a vector.
template <typename T>
struct Run {
    const T* first = nullptr;
    const T* last = nullptr;
    const T* begin() const { return first; }
    const T* end() const { return last; }
    std::size_t size() const { return static_cast<std::size_t>(last - first); }
    bool empty() const { return first == last; }
};

// A word the user added or picked.
struct UserWord {
    std::string text;
    std::string syllables;  // "ni:hao"
    int frequency = 0;      // as a dictionary word's
    double bonus = 0.0;     // learning_bonus
};

struct IndexedWord {
    std::uint32_t entry;  // in the dictionary file, or in the user words given
    std::int32_t ngram;   // the language model's number of the word; -1: not in it
    float score;          // ln P of the word alone, a user word's bonus included
};

class WordIndex {
public:
    using Node = std::uint32_t;
    static constexpr Node kRoot = 0;
    static constexpr std::uint32_t kNoEntry = UINT32_MAX;

    // The dictionary. `store` must live as long as the index; `ngram` and `forms` (Traditional's regional frequencies,
    // and the forms its n-gram is written in) may be null and are used here only.
    static std::shared_ptr<const WordIndex> of_dictionary(const CandidateStoreView& store,
                                                          const laya::Ngram* ngram, const HantForms* forms,
                                                          const LatticeConfig& config);
    // User words beside `dictionary`. A word that the dictionary has scores as there, plus its bonus. A word with a
    // syllable that no dictionary word has cannot be typed and is left out.
    static std::shared_ptr<const WordIndex> of_user_words(std::vector<UserWord> words, const WordIndex& dictionary,
                                                          const laya::Ngram* ngram, const HantForms* forms,
                                                          const LatticeConfig& config);

    const Syllables& syllables() const { return *syllables_; }
    // The node one syllable further; kRoot when no word goes there.
    Node next(Node node, SyllableId syllable) const;
    // The nodes one syllable further: [first_child(node), first_child(node + 1)).
    Node first_child(Node node) const { return nodes_[node].child; }
    // The words that end at the node, best first.
    Run<IndexedWord> words(Node node) const { return {words_.data() + nodes_[node].word, words_.data() + nodes_[node + 1].word}; }
    // The score of the best word at the node or below it.
    float best(Node node) const { return nodes_[node].best; }

    std::string_view text(const IndexedWord& word) const;
    std::string_view syllables_of(const IndexedWord& word) const;  // "ni:hao"
    // The text as the dictionary writes it, when it has the word: the same for its copy and the user's.
    std::string_view dictionary_text(const IndexedWord& word) const;
    // What a user word gained; 0 in the dictionary.
    double bonus(const IndexedWord& word) const { return user_.empty() ? 0.0 : user_[word.entry].bonus; }
    // The same word's entry in the dictionary: itself, for a user word the one of_user_words found (or kNoEntry).
    std::uint32_t dictionary_entry(const IndexedWord& word) const {
        return user_.empty() ? word.entry : in_dictionary_[word.entry];
    }

    std::size_t node_count() const { return nodes_.size() - 1; }
    std::size_t word_count() const { return words_.size(); }
    std::size_t bytes() const;  // what it keeps in memory, without the texts

private:
    struct NodeData {
        std::uint32_t child = 0;  // its children are [child, the next node's child); so are its words
        std::uint32_t word = 0;
        float best = 0.0f;
    };
    // The words to put into the tree: the syllables of all, one after another, and where each word's end.
    struct Rows {
        std::vector<SyllableId> syllables;
        std::vector<std::uint32_t> ends;
        std::vector<IndexedWord> words;
        Run<SyllableId> of(std::size_t row) const {
            return {syllables.data() + (row == 0 ? 0 : ends[row - 1]), syllables.data() + ends[row]};
        }
    };
    static std::shared_ptr<const Syllables> split_entries(const CandidateStoreView& store, Rows* rows);
    void build(Rows rows);
    const IndexedWord* find(Run<SyllableId> syllables, std::string_view text, const HantForms* forms) const;

    std::shared_ptr<const Syllables> syllables_;
    std::vector<NodeData> nodes_;  // level by level, a node's children side by side; one more at the end
    std::vector<SyllableId> node_syllables_;
    std::vector<IndexedWord> words_;
    CandidateStoreView store_;  // the dictionary's, in an index of user words too
    double total_frequency_ = 0.0;  // of the dictionary's words
    std::vector<UserWord> user_;
    std::vector<std::uint32_t> in_dictionary_;  // by user word
};

}  // namespace cxxime::lattice
