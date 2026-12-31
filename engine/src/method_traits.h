// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
//
// What differs per input method on a candidate page: one row of data per method.
//
// Every Chinese input method shares one page frame (Engine::translate_composition and the later pages):
// the learned words and manual pins, the model and the plugins, the candidates at fixed places (custom
// phrases, the built-in date, an English word, emoji; candidate_placement.h), a full first page, each text
// once across the pages, a typo correction never first, the paging pool (later_pages.h). Per method only
// two things differ:
//   - where its candidates come from and how its keys match a dictionary reading: the translators
//     (pinyin_translator.cc; shuangpin_source.cc and shuangpin_bridge.cc; wubi_translator.cc) and
//     TypedReadingMatcher (reading_match.h);
//   - the switches below.
// The page frame asks these traits, never which method is on (test/data/page_layer_method_check_test.py).
// Initials (简拼) are a way of reading pinyin keys, not a method: the translators read them.
#pragma once

#include <cxxime/candidate_selection.h>

namespace cxxime {

enum class InputMethod {
    kNone,  // no dictionary page: symbols, U / V mode, inline ASCII
    kFullPinyin,
    kShuangpin,
    kWubi,       // Simplified's code tables: Wubi 86 and the imported ones
    kHantTable,  // Traditional's: Wubi 86, 倉頡, 速成, 行列, imported ones
    // Issue #62 Z4: zhuyin, typed as Traditional full pinyin underneath (cxxime/zhuyin_input.h).
    kZhuyin,
    // Issue #62 J2: Cantonese jyutping, its own scheme (PinyinSchemeKind::kJyutping) and dictionary.
    kJyutping,
};

// An English word among the Chinese candidates (Engine::english_candidate).
enum class EnglishWords {
    kNever,
    kAlways,
    // Only where no candidate reads the whole input: shuangpin reads nearly any letters as syllables.
    kWhereKeysReadNoPinyin,
};

// What the model and the plugins read beside the candidates.
enum class ModelReading {
    kNothing,    // no pinyin (Wubi: the candidates of a code judged by the context alone)
    kKeys,       // the keys typed: they are the pinyin letters
    kSyllables,  // the full pinyin of the candidates' readings ("ni'hao" for xiaohe "nihc")
};

struct MethodTraits {
    // The shared page frame: the first page ranked and placed, the later pages from the paging pool.
    bool page_frame = false;
    // The candidates are read by pinyin syllables: the composer writes sentences (and a compose plugin
    // may order them), the model reads syllable slots, laya.exact_pinyin_first applies, the translator
    // lists its extension words and rare characters last, long input's later pages go by segment, the
    // typed text is offered when nothing reads, F2 (中英混输) adds its English lane.
    bool pinyin_readings = false;
    ModelReading model_reading = ModelReading::kNothing;
    // The candidate search reads it when engine.candidate_order says so (Engine::reads_by_lattice).
    bool lattice = false;
    // In the search: the first words typed by initials stay on the page (lattice.initials_on_page). Shuangpin's keys may be
    // whole syllables or initials, and the whole ones are always cheaper.
    bool initials_kept = false;
    // The scheme name a rank plugin is told (plugin protocol).
    const char* plugin_scheme = "";
    // The keys are the pinyin letters themselves: fuzzy pinyin's cost of a reading is counted on them,
    // a word learns under them, and U / V start their modes without Shift (no syllable starts with u
    // or v). In shuangpin each key pair is a syllable: learning keys are the syllables' full pinyin.
    bool keys_spell_pinyin = false;
    // Custom phrases are every method's; the built-in 日期 / 时间 / 星期 (rq, sj, xq) read pinyin letters.
    // Shuangpin keeps them (user 2026-12-12, D2): the same keys as in full pinyin.
    bool builtin_dates = false;
    EnglishWords english_words = EnglishWords::kNever;
    // Emoji follow their words (issue #59).
    bool emoji_followers = false;
    // A letter word spelled in full leads (U盘 for "upan"); shuangpin reads letter words by its own
    // keys and the full-pinyin bridge (shuangpin_bridge.cc) instead.
    bool letter_words_lead = false;
    // Two keys: a candidate of the syllable they spell keeps first place (user 2026-12-10: vg 正, then
    // 中国 by the bridge).
    bool two_keys_spelled_first = false;
    // Keys typed alone are also read through the full-pinyin translator (shuangpin_bridge.cc); what the
    // model and the plugins add learns by its syllables.
    bool full_pinyin_bridge = false;
    // The same syllable sequence can contain both inline and gathered auxiliary codes.
    bool mixed_aux_gather = false;
    // The words with exactly the code typed stay before the longer codes, in the table's order: the models choose
    // among those words only, or among the longer codes where no word has the code (table_choice.h).
    bool typed_code_first = false;
    // A sequence of exact four-key lookups can already form a complete sentence.
    // Preserve its order instead of passing the concatenated codes to either model.
    bool supports_sentence_groups = false;
    // The paging pool grows a page at a time (Wubi's snapshot); pinyin's is the whole list at once.
    bool paging_pool_grows = false;
    // U/V modes use lowercase in full pinyin (including Wubi's temporary
    // pinyin), Shift in shuangpin and other tables. Disabled in Zhuyin and Jyutping.
    bool uv_modes = true;
    // The erhua key (F8 §6.5) reads r after a syllable as 儿化. Zhuyin writes an initial ㄖ typed alone
    // as r: never erhua.
    bool erhua = true;
    // A pinyin page that reads nothing offers the keys as typed (an English word, typed_text_due).
    // Zhuyin's keys are pinyin it wrote: it shows its symbols and offers nothing.
    bool typed_text = true;
    // The built-in model and the model plugins judge the candidates.
    bool models = true;
    // ... and the plugins too: they are told Mandarin pinyin (PluginRankQuery::pinyin); jyutping goes with the
    // built-in model only (it reads jyutping's units since issue #62 package M).
    bool model_plugins = true;
};

// The method a composition in `scheme` is typed with (`shuangpin`: pinyin mode reads the keys as
// shuangpin; `zhuyin`: they are zhuyin's pinyin; `jyutping`: they are jyutping; `hant`: Traditional).
InputMethod input_method(CompositionScheme scheme, bool shuangpin, bool zhuyin = false, bool jyutping = false,
                         bool hant = false);
const MethodTraits& method_traits(InputMethod method);

}  // namespace cxxime
