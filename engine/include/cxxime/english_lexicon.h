// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// English word list for word candidates and completion (data/english.words.tsv, built by
// data/tools/build_english_dictionary.py from the rime-ice English dictionaries).
#ifndef CXXIME_ENGLISH_LEXICON_H_
#define CXXIME_ENGLISH_LEXICON_H_

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace cxxime {

struct EnglishWord {
    std::string text;   // case preserved, e.g. "README.md", "Los Angeles"
    int score = 0;      // 100 * Zipf frequency
    bool exact = false; // the typed code equals the word's code
    // Spelling correction: weighted edit cost between the typed code and the word (0 for
    // dictionary prefix matches). Learned corrections lower it (negative = bonus).
    float cost = 0.0f;
    bool corrected = false;
};

// Weighted edit cost of typing `typed` for `word` (both lowercase letters): adjacent QWERTY
// keys and doubled letters are cheap, a wrong first letter is expensive. `prefix` compares
// against the cheapest prefix of `word` (a word still being typed). Exposed for tests.
float english_typing_cost(const std::string& typed, const std::string& word, bool prefix = false);

// Corrections are ranked by Zipf frequency minus this many Zipf units per unit of typing cost.
constexpr float kEnglishCostRankWeight = 3.0f;

// Largest correction cost allowed for a typed code of `length` letters (0 = no correction).
float english_correction_limit(std::size_t length);

class EnglishLexicon {
public:
    // Process-wide instance loaded once from data_path("english.words.tsv"), with the words of
    // the user's English word lists (set_extension). Returns nullptr when the file is missing
    // or empty.
    static std::shared_ptr<const EnglishLexicon> shared();
    // The words (text, score) of the user's enabled English word lists (word_list.h): they
    // complete as the list's own words do, but are never offered as spelling corrections.
    // Empty: the list alone. `listed` (F2 rev 7): the user's words the list has already (same text):
    // a sentence's word (sentence_word) takes the user's score, and so does a word too rare to be
    // shown otherwise (lookup's min_score).
    static void set_extension(std::vector<std::pair<std::string, int>> words,
                              std::vector<std::pair<std::string, int>> listed = {});
    // english.words.tsv alone (what an imported list is compared with).
    static std::shared_ptr<const EnglishLexicon> builtin();

    bool load(const std::string& path);
    std::size_t size() const { return entries_.size(); }

    // Words whose code starts with `code` (case-insensitive): exact matches first, then
    // completions by descending score. Completions below `min_score` are skipped; exact
    // matches are kept when `include_rare_exact` is true.
    std::vector<EnglishWord> lookup(const std::string& code, int limit, int min_score,
                                    bool include_rare_exact = true) const;

    // True when `code` (case-insensitive) is a word of the list / the start of one.
    bool contains(const std::string& code) const;
    bool has_prefix(const std::string& code) const;
    // Exactly this text is in an enabled word list of the user's.
    bool added_by_user(const std::string& text) const;

    // F2 中英混输: the word a sentence may hold for `key` (lowercase a-z): a user word's text with its spaces
    // removed (case kept), else a text spelling the key without a space; the best-scored of the user's, else of
    // the list's. False when the key has neither (a phrase written only with spaces, Wi-Fi, digits). A word the
    // user listed that the list has too (set_extension's `listed`) is a user word, scored with the higher of
    // the two scores. `keep_spaces` (engine.auto_space spacing the sentence): a user word keeps its spaces
    // (New York).
    bool sentence_word(const std::string& key, std::string* text, int* score, bool keep_spaces = false) const;

    // Spelling corrections for a misspelled code: plain words (no names or phrases) scoring at
    // least `min_score` whose spelling is within english_correction_limit() of the code, best
    // first (frequency minus a cost penalty). With `completions`, words whose beginning is
    // within the limit count too (beautf -> beautiful); otherwise only whole words.
    std::vector<EnglishWord> corrections(const std::string& code, int limit, int min_score,
                                         bool completions) const;

private:
    struct Entry {
        std::string key;   // lowercase code
        std::string text;
        int score = 0;
        bool imported = false;  // from a user word list (set_extension)
        // F2 rev 7: the user listed this very text too (set_extension's `listed`): a sentence reads it as
        // a user word, with the higher of `score` and `user_score`, and lookup shows it when it is rare.
        bool user_listed = false;
        int user_score = 0;
    };
    std::vector<Entry> entries_;  // sorted by key
};

}  // namespace cxxime

#endif  // CXXIME_ENGLISH_LEXICON_H_
