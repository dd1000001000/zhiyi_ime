// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What a search reads: the words, the spellings, the language model and the prices. Never changed once made, so every
// session and thread shares it. After a pick or a new word list: a copy with the new part (the parts are pointers, a
// copy costs nothing), given to Lattice::set_tables. The parts hold prices and forms of their own, so another `config`,
// `ngram` or `forms` means making `words` and `spellings` anew with it.
#pragma once

#include <functional>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <cxxime/hant_forms.h>
#include <cxxime/lattice_config.h>

#include "laya/ngram.h"
#include "lattice/spelling_table.h"
#include "lattice/word_index.h"

namespace cxxime::lattice {

struct LatticeTables {
    LatticeConfig config;
    // The dictionary first, then the word lists, then the user's words. Each index has its own places in the counted limits, so the user's
    // words never push out the dictionary's or the other way round.
    std::vector<std::shared_ptr<const WordIndex>> words;
    std::shared_ptr<const SpellingTable> spellings;
    std::shared_ptr<const laya::Ngram> ngram;  // may be null: words then count by their frequency alone
    // The words the user deleted, as shown. Only the first `dictionaries` of `words` are asked: the dictionary and the
    // lists, not the user's own.
    std::size_t dictionaries = 1;
    std::shared_ptr<const std::set<std::string, std::less<>>> hidden;
    std::shared_ptr<const HantForms> forms;  // Traditional: the region's forms, for the texts given out, and the n-gram's
    // What a character costs that does not take the tone or code typed with its syllable (Spelling::mark), 0 for one that
    // does and infinity where it cannot be meant. Empty: no such keys.
    std::function<double(std::string_view character, std::string_view syllable, std::uint16_t mark)> mark_price;
    // Shuangpin: where the keys are whole syllables, but for an initial at the very end, no other syllable is typed by its
    // initial. Only a word of all the keys may be typed by initials alone (wuv: 卫生纸).
    bool initials_apart = false;
    bool letters_before_initials = false;  // keys with letters of aux codes among them are whole syllables too
    char separator = '\'';  // no syllable reaches over it (xi'an); 0: the method uses every key itself
    std::shared_ptr<const void> dictionary;  // whatever owns the file that words[0] points into

    // A dictionary text as it is shown.
    std::string shown(std::string_view text) const { return forms ? forms->shown(text) : std::string(text); }
    // ln P of each text after the context by the language model, which holds Taiwan's forms of Traditional.
    std::vector<double> language_of(const std::string& context, std::vector<std::string> texts) const {
        if (!forms) return ngram->score(context, texts);
        for (std::string& text : texts) text = forms->taiwan(text);
        return ngram->score(forms->taiwan(context), texts);
    }
    bool is_hidden(std::size_t layer, std::string_view text) const {
        return layer < dictionaries && hidden && !hidden->empty() && hidden->count(forms ? shown(text) : std::string(text)) != 0;
    }
};

}  // namespace cxxime::lattice
