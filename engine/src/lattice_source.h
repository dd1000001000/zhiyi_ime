// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What the candidate search (lattice/lattice.h) reads, made from the dictionary, the settings and the user's words, and
// shared by all sessions of a runtime (EngineRuntimeState::lattice_source). The dictionary is indexed when the runtime is
// made (about 0.35 s); a runtime with other settings takes the same index. The word lists and the user's words are
// indexes beside it: the lists' is made by the thread that sets them (index_listed_words), the user's words' when they
// changed.
#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <cxxime/config.h>
#include <cxxime/dict.h>
#include <cxxime/pinyin_resource.h>

namespace cxxime {

class AuxCodeTable;
class ExtensionLexicon;
class ZhuyinTones;

namespace lattice {
struct LatticeTables;
struct ReadWord;
class SpellingTable;
class WordIndex;
}  // namespace lattice

struct IndexedDictionary;

// Indexes `lists` for every runtime whose candidates this dictionary gives, before it gets them (Dict::set_extension):
// for a long list that takes half a second, too long for a key.
void index_listed_words(const Dict& dictionary, const ExtensionLexicon& lists);

// Whose word it is, as lattice::ReadWord::layer.
enum LatticeLayer : std::uint8_t {
    kDictionaryLayer,
    kListedLayer,   // of a word list: as a dictionary word of its frequency
    kAddedLayer,    // the user added it: counts as picked twice
    kLearnedLayer,  // the user picked it
    kLatticeLayers,
};

// One state of the words. Never changed once made.
struct LatticeWords {
    std::shared_ptr<const lattice::LatticeTables> tables;
    std::shared_ptr<const std::vector<bool>> sentences;  // the learned layer's by entry: picked as a sentence
    std::shared_ptr<const ExtensionLexicon> lists;       // what the listed layer is of
    CandidateStoreView dictionary;
    bool shows_fuzzy = true;  // the pinyin of a candidate read by a fuzzy sound stands beside it
    bool pinyin_keys = true;  // the user types the letters of the pinyin (zhuyin's keys are written as pinyin only)

    int frequency(const lattice::ReadWord& word) const;  // in the dictionary, 0 for a word it does not have
    bool is_sentence(const lattice::ReadWord& word) const;
    // A character that is hardly ever used (candidate_tiers.h), from the dictionary or a list.
    bool is_rare_character(const lattice::ReadWord& word) const;
};

class LatticeSource {
public:
    // Null when the method's candidates come from the translators (engine.candidate_order, MethodTraits::lattice).
    static std::shared_ptr<LatticeSource> make(const Config& config, std::shared_ptr<Dict> dictionary,
                                               const PinyinResourceSet& pinyin, const PinyinQueryPolicy& policy);

    // Reads the keys of a zhuyin layout (ZhuyinComposition::Syllable::keys), not the pinyin written for them.
    bool reads_zhuyin() const { return zhuyin_; }

    // How the keys are read; the runtime owns it.
    const PinyinResourceSet& spellings() const { return pinyin_; }

    // The words as they are now. Only the indexes of words that changed since the last call are made again.
    std::shared_ptr<const LatticeWords> words();

private:
    LatticeSource(const Config& config, std::shared_ptr<Dict> dictionary, std::shared_ptr<const IndexedDictionary> index,
                  const PinyinResourceSet& pinyin, bool zhuyin);
    std::shared_ptr<const lattice::WordIndex> added_words() const;
    std::shared_ptr<const lattice::WordIndex> learned_words(std::vector<bool>* sentences) const;

    // Shuangpin's direct aux codes: the letters of `codes` after the syllables of `base`, or none without a table.
    void set_code_letters(const AuxCodeTable* codes, lattice::LatticeTables& tables) const;

    const bool learns_;
    const std::shared_ptr<Dict> dictionary_;
    const std::shared_ptr<const IndexedDictionary> index_;
    const PinyinResourceSet& pinyin_;
    const bool zhuyin_;
    std::mutex mutex_;
    // What `words_` was made from: Dict's versions.
    std::uint64_t added_version_ = 0;
    std::uint64_t learned_version_ = 0;
    std::uint64_t disabled_version_ = 0;
    std::shared_ptr<const ZhuyinTones> tones_;
    std::string aux_scheme_;       // whose letters may follow a syllable; empty: none
    bool letters_inside_ = false;  // any syllable, not only the last one
    std::shared_ptr<const lattice::SpellingTable> spellings_;  // without the letters
    std::shared_ptr<const AuxCodeTable> codes_;
    std::shared_ptr<const LatticeWords> words_;
};

}  // namespace cxxime
