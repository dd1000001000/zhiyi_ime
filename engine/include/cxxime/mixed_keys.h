// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 混输: what the typed line holds. Pinyin (全拼, 双拼), 注音 or 粵拼 syllables, English words, numbers, links and
// symbols, and the text the 0.5B model reads for them.
#ifndef CXXIME_MIXED_KEYS_H_
#define CXXIME_MIXED_KEYS_H_

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace cxxime {

class Dict;
class EnglishLexicon;
class PinyinResourceSet;
class ZhuyinTones;
struct ZhuyinLayout;  // engine/src/zhuyin_layout.h

enum class MixedScheme { kPinyin, kShuangpin, kZhuyin, kJyutping, kEnglish };  // kEnglish: no key is Chinese

struct MixedUnit {  // one syllable, English word, number, link or symbol
    enum class Kind { kSyllable, kInitial, kEnglish, kNumber, kRaw, kSymbol };  // kRaw: URL, path, e-mail ... kept whole
    Kind kind = Kind::kSymbol;
    std::size_t begin = 0, end = 0;  // bytes of the line
    std::size_t chunk = 0;           // the typed chunk (between spaces) it is in
    std::string reading;             // toneless syllable or the letters of an initial, ü as v; else the typed text
    std::uint8_t tone = 0;           // zhuyin: 1-5, kSpaceTone from a Space (zhuyin_input.h), 0 none
    std::string model;               // what the model reads: "ni", "su3" (大千 keys whatever the user's layout), "PM", "222"
    std::string engine;              // the engine's keys for it: "ni", "nk" (双拼), zhuyin's toneless pinyin
    // 模糊音 (mixed_fuzzy.h):
    std::vector<std::string> fuzzy;  // the other syllables it may stand for
    std::string standard;            // of these the one that makes likelier words; empty: it is right as typed
};

struct MixedDoubt {  // a chunk that could be Chinese or English
    std::size_t chunk = 0;
    double margin = 0;  // log10; over 0: read as Chinese; |margin| small = close
};

struct MixedReading {
    std::vector<MixedUnit> units;
    std::vector<MixedDoubt> doubts;  // 双拼 only, closest first
};

struct MixedOptions {  // playground.uni.mixed (Config::MixedConfig)
    double english_bias = -1.0;
    double unknown_english = -3.0;
    double unknown_english_letter = -1.2;
    double tie_band = 1.0;  // a chunk whose margin is smaller is a doubt
    bool code = true;       // f(x), my_list in 注音 and ln(x), dx = 1 in 双拼 are code (issue #104); false for a LoRA that did
                            // not learn it (uni_files.h kUniCanCode)
    std::uint16_t fuzzy_groups = 0;  // 模糊音: len is a syllable with en=eng
};

// Reads the lines of one method; cheap to keep, no state between calls but caches (one thread at a time).
class MixedKeyReader {
public:
    // `resources`: the method's spellings; `dict`: its words; `layout`, `tones`: zhuyin only. None is owned. Reads
    // data/mixed_english.tsv, when it is there.
    MixedKeyReader(MixedScheme scheme, const PinyinResourceSet* resources, Dict* dict, const EnglishLexicon* english,
                   const ZhuyinLayout* layout, const ZhuyinTones* tones, const MixedOptions& options);
    ~MixedKeyReader();
    MixedKeyReader(MixedKeyReader&&) noexcept;
    MixedKeyReader& operator=(MixedKeyReader&&) noexcept;

    // `number_pad`: the bytes of the line typed on the number pad (zhuyin: they are never symbols). `flipped`: chunks
    // to read the other way than the rule says (the tie-break of 双拼).
    MixedReading read(const std::string& line, const std::vector<bool>& number_pad = {},
                      const std::vector<std::size_t>& flipped = {}) const;

    // Zhuyin: the key line as shown, ㄅㄆㄇ for the Chinese chunks; others: the line itself. `*map` (may be null): the
    // place of each byte of the line in it, and of the line's end.
    std::string shown(const std::string& line, const std::vector<bool>& number_pad, std::vector<std::size_t>* map) const;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

// Some unit is a syllable or an initial. Without one the model was trained with the tag 英文 (uni_model.h).
bool has_chinese(const MixedReading& reading);
// All of it is one link, address, path ... (kRaw).
bool is_link(std::string_view text);

// What the model reads, as in its training: units joined by " ", chunks by "  ". 注音 and 粵拼 with Chinese in the reading:
// by " " where a syllable stands on either side.
std::string mixed_model_input(const MixedReading& reading, MixedScheme scheme);
// What the user's own model reads (a plugin, "convert" of docs/model-plugins.md): the same, but a syllable is its pinyin or
// jyutping in every method, with the tone typed behind it in 注音 (ni3 hao, 1-5): no 大千 keys.
std::string mixed_plugin_input(const MixedReading& reading, MixedScheme scheme);

// What was typed for units[first, last), with the spaces between them. The marks of code in 注音 are keys in it (my_list),
// though the line has them as Chinese punctuation (my——list).
std::string typed_text(const std::vector<MixedUnit>& units, std::size_t first, std::size_t last, const std::string& line,
                       MixedScheme scheme);

// The key that types a full-width punctuation mark (， → ,); any other character itself.
std::string mixed_punctuation_key(const std::string& character);

}  // namespace cxxime

#endif  // CXXIME_MIXED_KEYS_H_
