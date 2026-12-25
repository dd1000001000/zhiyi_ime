// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 记忆 (playground.uni.memory): which of the user's notes fit what is being typed. BM25 over readings, no model.
// Gives what the experiment's find_memories.py gives with a threshold of 5.0 (memory_finder_test).
#ifndef CXXIME_MEMORY_FINDER_H_
#define CXXIME_MEMORY_FINDER_H_

#include <cstddef>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace cxxime {

class Dict;

enum class MemoryScheme { kPinyin, kZhuyin, kJyutping };  // 全拼, 双拼 and 繁體拼音 are all kPinyin

struct MemoryUnit {         // one syllable, English word or number, in order
    std::string text;       // toneless reading, ü as v (注音: as pinyin); or the word as typed
    bool initial = false;   // only the initial was typed ("zh")
    bool word = false;      // of a note: an English word or number, not the reading of a character
};

struct MemoryQuery {
    MemoryScheme scheme = MemoryScheme::kPinyin;
    const Dict* dict = nullptr;           // the method's dictionary, for reading the notes; null: global notes only
    std::vector<MemoryUnit> units;        // what is typed (混输, 高级选词)
    std::string text;                     // or a text, asked by its readings: 改错 the piece, 高级联想 the end of the text
                                          // before the caret. All three of these empty: global notes only
    double text_min_score = 0;            // a note under it does not fit the text; for keys: memory.min_score
    std::vector<std::string> containing;  // 高级选词: candidate words; notes with one of them come after those found by keys
    std::size_t most_chars = std::numeric_limits<std::size_t>::max();  // of the found notes together, within prompt_chars
    bool wait = true;                     // false on the thread of a key: only what MemoryStore::prepare has made ready
};

struct FoundMemories {                    // go into uni::Prompt::pinned and ::recalled unchanged
    std::vector<std::string> pinned;
    std::vector<std::string> recalled;    // best first
};

// Toneless reading of each character: its most frequent one in the dictionary.
class CharSyllables {
public:
    // Made once for each dictionary (one pass over it, about 0.1 s) and kept.
    static std::shared_ptr<const CharSyllables> of(const Dict& dict);
    static std::shared_ptr<const CharSyllables> made(const Dict& dict);  // null when it is not made yet; does not wait
    std::string_view find(char32_t character) const;  // "" when unknown

private:
    std::unordered_map<char32_t, std::string> syllables_;
};

std::vector<MemoryUnit> note_units(std::string_view note, MemoryScheme scheme, const CharSyllables& syllables);
// Typed syllables with spaces between ("zhou zi x"), as 高级选词 has them.
std::vector<MemoryUnit> typed_units(std::string_view syllables);
// The words of notes, as they are written there, which 高级联想 adds to the words it chooses from: those of the dictionary
// of 2 to 4 characters, also inside longer ones, 2 to 4 single characters in a row (names), English words. None twice, the
// rarest in the dictionary first, at most `most`. The first call for a dictionary goes through all of it: not on the
// thread of a key.
std::vector<std::string> note_words(const std::vector<std::string>& notes, const Dict& dict, std::size_t most);

class MemoryIndex {  // immutable; find() may be called from any thread
public:
    struct Options {
        double k1 = 1.2;
        double b = 0.75;
        int min_count = 1000;  // fewer notes count as this many, so that a word is not common because the list is short
    };
    struct Hit {
        std::size_t note = 0;
        double score = 0;
    };
    MemoryIndex(const std::vector<const std::vector<MemoryUnit>*>& notes, const Options& options);
    // Best first, none under `min_score`; equal scores in the order of the notes.
    std::vector<Hit> find(const std::vector<MemoryUnit>& typed, MemoryScheme scheme, double min_score) const;
    // The same for a text read by note_units.
    std::vector<Hit> find_text(const std::vector<MemoryUnit>& text, double min_score) const;

private:
    struct Weight {
        std::size_t note = 0;
        double score = 0;  // what the term adds to the note
    };
    std::vector<Hit> search(const std::vector<MemoryUnit>& units, bool initials, double min_score) const;

    std::unordered_map<std::string, std::vector<Weight>> terms_;
    std::size_t note_count_ = 0;
};

}  // namespace cxxime

#endif  // CXXIME_MEMORY_FINDER_H_
