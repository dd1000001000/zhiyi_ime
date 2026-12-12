// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Letter words (U盘, B站, 卡拉OK; data/pinyin_letter_words.tsv, docs/candidate-ordering.md §1.7):
// each Latin letter of such a word is a unit of its own, named by the letter in lowercase
// (U盘 = u:pan, 卡拉OK = ka:la:o:k). a, e and o are pinyin syllables already and stay syllables.
//
// THE RULE (one rule, 2026-12-12): a letter word is offered only for keys that spell it in full:
// every letter by its own key, every Chinese syllable typed whole (a fuzzy spelling the user
// turned on counts, as for any word), nothing left out and nothing after it. Never for an
// abbreviation (wssb: 维生素B), a completion or longer word (u, up, us, hi, tv: U盘, USB接口, 换IP,
// TV版), a syllable still being typed (upa) or a typo's reading (wi, zivl). A letter unit is no
// reading anywhere else: not an initial, not a syllable of a sentence other than as part of such a
// word (我用U盘 for "woyongupan" is fine: U盘 is spelled in full there).
// Unlike a normal word's last syllable, a letter word's is not offered while still being typed:
// that is how u / up / us / upa keep their own lists, and it keeps the rule one check.
//
// Where it is kept (each place says so):
// - Syllabifier::segment: a reading with a letter unit has every unit typed in full
//   (spelling_types_unit_in_full, spellings_index.h); no letter with an initial or a completion. When
//   letters read farther than the syllables alone, the readings without letters are kept too, ending
//   where they end.
// - keep_letter_word_readings (pinyin_path_filter.h), on every segmentation the dictionary is looked up
//   with: a reading keeps a letter unit only inside a letter word of the dictionary (U盘 in
//   wo:yong:u:pan); the others go, and so the input reads as it did before letter words ("leu" 了,
//   "wi" 我, "gi" 个, "tv" 他, "zhuhi" 珠海: no le:u, w:i, g:i, t:v, zhu:h:i).
// - Dict::lookup_by_ids: a letter word only as an exact match of the syllables, never a longer word.
// - The key indexes (scripts/build_pinyin_topn.py, ExtensionLexicon, UserLexicon's learned words):
//   a letter word only under its full key.
// - The typo corrector (pinyin_typo.cc): letter units read nothing, and no correction reads as a
//   letter word.
// - Shuangpin sentences: a letter takes one key, so it is a key alone, read by the bridge after the
//   initials that key stands for (shuangpin_bridge_readings: 股市收盘, then 股市U盘, for xiaohe "guuiupj");
//   the scheme's own sentences have whole syllables only (is_complete_normal_path).
//
// A letter's spelling is the letter key alone, listed as an abbreviation (kAbbreviation) of ln 0.5:
// among the readings that keep the rule a letter ranks like an initial, so B站 competes with 本站
// for "bzhan" by frequency. The places that ask whether a unit was typed in full count it as typed
// in full (spelling_types_unit_in_full).
//
// The same rule is data/tools/letter_units.py (keep the two alike). Only inline functions, no
// other header: engine/src/laya uses it too.
#ifndef CXXIME_LETTER_UNITS_H_
#define CXXIME_LETTER_UNITS_H_

#include <string_view>

namespace cxxime {

// Whether a syllable name is a letter unit: one lowercase letter that is not a, e or o.
inline bool is_letter_unit(std::string_view unit) {
    return unit.size() == 1 && unit[0] >= 'a' && unit[0] <= 'z' && unit[0] != 'a' && unit[0] != 'e' &&
           unit[0] != 'o';
}

// Whether a word's syllables ("u:pan") have a letter unit.
inline bool has_letter_unit(std::string_view syllables) {
    while (!syllables.empty()) {
        const std::size_t colon = syllables.find(':');
        if (is_letter_unit(syllables.substr(0, colon))) return true;
        if (colon == std::string_view::npos) break;
        syllables.remove_prefix(colon + 1);
    }
    return false;
}

}  // namespace cxxime

#endif  // CXXIME_LETTER_UNITS_H_
