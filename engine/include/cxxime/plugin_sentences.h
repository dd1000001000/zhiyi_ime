// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Compose plugins in "generate" mode write whole sentences for the typed pinyin
// (docs/model-plugins.md). Nothing a plugin writes is trusted: every proposal must be readable as the
// typed code, character by character, under the dictionary's own single-character readings, or it is
// dropped and never shown. The same graph the translator reads (full pinyin, fuzzy pinyin, initials,
// the unfinished last syllable, shuangpin keys) decides what "readable" means.
#ifndef CXXIME_PLUGIN_SENTENCES_H_
#define CXXIME_PLUGIN_SENTENCES_H_

#include <functional>
#include <string>
#include <vector>

#include <cxxime/pinyin_resource.h>
#include <cxxime/plugin_rank.h>

namespace cxxime {

// A proposal that reads as the typed code: its text, the chosen syllables ("ni:hao", the composer's
// join_syllables format) and the plugin's score.
struct ReadSentence {
    std::string text;
    std::string syllables;
    double score = 0.0;
};

// Whether the character `utf8_char` (one code point) may be read as `syllable` ("hao"): the
// dictionary's single-character entries for that syllable.
using CharReads = std::function<bool(const std::string& utf8_char, const std::string& syllable)>;

// Keeps the plugin's order and drops what does not read: no valid UTF-8, no characters or more than
// kPluginMaxProposalChars or more characters than typed letters, a character that no reading of its
// span of the input allows, a repeat of an earlier proposal. Does NOT dedupe against the page (the
// engine does). `typed` is the typed code as typed: its apostrophes are the user's syllable splits (xi'an reads as 西安, not 先). Among the complete readings of a
// proposal the one with the lowest summed spelling type wins (full 0, fuzzy 1, abbreviation 2,
// unfinished last syllable 3; ties by the first found). A proposal ending in 儿 (not the only
// character) also reads as the erhua r typed after the previous syllable ("huar").
std::vector<ReadSentence> read_plugin_sentences(const PinyinResourceSet& resources,
                                                const PinyinQueryPolicy& policy, const CharReads& char_reads,
                                                const std::string& typed,
                                                const std::vector<PluginSentence>& proposals);

}  // namespace cxxime

#endif  // CXXIME_PLUGIN_SENTENCES_H_
