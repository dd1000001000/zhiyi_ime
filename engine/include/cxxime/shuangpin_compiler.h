// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The shuangpin compiler (F8 §2.4, §3.4, §4.3): a scheme pack's `shuangpin` table and the
// engine's syllables in, the bytes of a .spellings.bin out (the Patricia trie SpellingsIndex
// reads, format v3), byte for byte the files data/tools/generate_pinyin_spellings.py made from
// the old schema files (data/schemas/pinyin.<x>-shuangpin.schema.json, removed 2026-12-08).
//
// What the old files carried and every scheme shared is the engine's now: the syllables ignored
// (0, 1) and the ten fuzzy pairs (the bits of FuzzyGroup in spellings_index.h). The letter units
// of letter words (U盘's u, letter_units.h) are typed by their own key in every scheme (xiaohe
// "upj" is U盘): one abbreviation spelling each, outside the scheme's codes and its coverage.
//
// Built-in packs are strict (every syllable typed, collisions only between two spellings of one
// reading); imported ones get warnings: missing zero-initial syllables filled in by the
// double_first rule (only in a scheme with finals; one of syllables alone must list them all),
// a default ü spelling that collides dropped, other collisions listed (more than 20 groups,
// under 95% of the syllables typed, or more than 8 syllables on one code is still an error).
// The file holds at most 255 spellings a code: more is an error (scheme.err_too_big), never a
// file with the count cut.
#ifndef CXXIME_SHUANGPIN_COMPILER_H_
#define CXXIME_SHUANGPIN_COMPILER_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <cxxime/scheme_package.h>

namespace cxxime {

// Goes into logs, import reports and the key of a compiled scheme kept in memory.
// 2: letter units by name (2026-12-11), was the passthrough list f g i l n r u v.
inline constexpr int kShuangpinCompilerVersion = 2;

// The order of the spellings that share a code, which is all that differs between the two
// kinds of file: the dictionary bundle keeps the order they were made in (real syllables by
// spelling, then the fuzzy ones group by group); the test fixtures sort them by syllable.
// Both are made by zhiyi-scheme compile (tools/zhiyi_scheme, --order bundle|by-syllable).
enum class SpellingOrder : std::uint8_t {
    kBundle,      // scripts/prepare_dictionary_bundle.py (dist/data, the installed files)
    kBySyllable,  // the test fixtures (build/test/generated)
};

struct ShuangpinCompileOptions {
    SchemeOrigin origin = SchemeOrigin::kImported;
    SpellingOrder order = SpellingOrder::kBundle;
};

struct ShuangpinCompiled {
    std::vector<std::uint8_t> bytes;  // the .spellings.bin

    // Derived (§2.4), for the engine and Settings.
    bool uses_semicolon = false;                // ';' is a key (F2 mixed input)
    std::vector<std::string> single_key_codes;  // codes of one key (Microsoft, Sogou: "o")
    char erhua_key = 0;                         // the r initial's key; 0: no erhua

    SchemeCodeMap codes;        // every syllable's codes (filled-in ones included)
    SchemeCodeMap alias_codes;  // the codes of the fuzzy spellings that are not syllables
    std::size_t spelling_count = 0;          // records in the trie
    std::vector<std::string> filled;         // syllables given a code by the default rule
    std::vector<std::string> dropped_aliases;  // "j:u>v": default ü spellings left out
};

// Compiles `spec` over `syllabary` (the full pinyin table's syllables, read_spellings_syllables).
// False when there is an error; warnings do not fail. Never throws.
bool compile_shuangpin(const ShuangpinSpec& spec, const std::vector<std::string>& syllabary,
                       const ShuangpinCompileOptions& options, ShuangpinCompiled* out, SchemeReport* report);

// The syllables a .spellings.bin (v3) maps to: sorted, each once. False when the bytes are not
// such a file. (The full pinyin table: 415 syllables in the dictionary shipped in 1.7.)
bool read_spellings_syllables(const std::uint8_t* data, std::size_t size, std::vector<std::string>* out);

// ---- The engine's constants ----

const std::vector<std::string>& shuangpin_ignored_syllables();      // 0 1

// What the fuzzy pairs make of one spelling, one rule at a time, in the engine's order:
// (spelling, FuzzyGroup bit). "hua" -> ("fua", 256).
std::vector<std::pair<std::string, std::uint16_t>> fuzzy_aliases_of(std::string_view syllable);
// The spellings the fuzzy pairs make from `syllabary` that are not in it ("fua", "zuang"...),
// sorted: the spellings a scheme may give codes besides the syllables (§2.4 rule 7).
std::vector<std::string> fuzzy_only_spellings(const std::vector<std::string>& syllabary);

// ---- The file ----

struct SpellingRecord {
    std::string input;      // the code typed
    std::string syllable;
    int type = 0;           // SpellingType
    std::uint16_t fuzzy_groups = 0;
    float credibility = 0.0f;
};
// The Patricia trie of the records, in their order within a code, byte for byte as
// dict_builder/pinyin_spellings.py's PatriciaTrie.serialize(). Empty when the records do not
// fit the format: more than 255 spellings of one code or 255 children of one node (the counts
// are a byte each), a type outside int8, or strings past 32-bit offsets.
std::vector<std::uint8_t> serialize_spellings_trie(const std::vector<SpellingRecord>& records);

}  // namespace cxxime

#endif  // CXXIME_SHUANGPIN_COMPILER_H_
