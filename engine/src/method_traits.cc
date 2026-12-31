// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "method_traits.h"

namespace cxxime {

namespace {

MethodTraits no_page() { return {}; }

MethodTraits full_pinyin() {
    MethodTraits traits;
    traits.page_frame = true;
    traits.pinyin_readings = true;
    traits.lattice = true;
    traits.model_reading = ModelReading::kKeys;
    traits.plugin_scheme = "pinyin";
    traits.keys_spell_pinyin = true;
    traits.builtin_dates = true;
    traits.english_words = EnglishWords::kAlways;
    traits.emoji_followers = true;
    traits.letter_words_lead = true;
    return traits;
}

MethodTraits shuangpin() {
    MethodTraits traits;
    traits.page_frame = true;
    traits.pinyin_readings = true;
    traits.lattice = true;
    traits.initials_kept = true;
    traits.model_reading = ModelReading::kSyllables;
    traits.plugin_scheme = "pinyin";
    traits.builtin_dates = true;
    traits.english_words = EnglishWords::kWhereKeysReadNoPinyin;
    traits.emoji_followers = true;
    traits.two_keys_spelled_first = true;
    traits.full_pinyin_bridge = true;
    traits.mixed_aux_gather = true;
    return traits;
}

// Traditional full pinyin's reading of the keys (the same dictionary and user words), without what reads
// pinyin letters (dates, English words, letter words), U / V mode or erhua (ZHUYIN_JYUTPING_DESIGN §6).
MethodTraits zhuyin() {
    MethodTraits traits;
    traits.page_frame = true;
    traits.pinyin_readings = true;
    traits.model_reading = ModelReading::kKeys;
    traits.plugin_scheme = "pinyin";
    traits.keys_spell_pinyin = true;
    traits.emoji_followers = true;
    traits.uv_modes = false;
    traits.erhua = false;
    traits.typed_text = false;
    traits.lattice = true;
    return traits;
}

// Cantonese jyutping (issue #62 J2): typed as full pinyin is (whole syllables, initials, the lazy pairs as
// fuzzy groups), without any Mandarin pinyin rule: no 日期 / 时间 / 星期 keys, English words, letter words,
// erhua or U / V mode (u starts syllables: 屋 uk). The built-in model reads its keys as jyutping units (package
// M, LayaTyped); the model plugins are told Mandarin pinyin and stay off.
MethodTraits jyutping() {
    MethodTraits traits;
    traits.page_frame = true;
    traits.pinyin_readings = true;
    traits.model_reading = ModelReading::kKeys;
    traits.plugin_scheme = "jyutping";
    traits.keys_spell_pinyin = true;
    traits.emoji_followers = true;
    traits.uv_modes = false;
    traits.erhua = false;
    traits.model_plugins = false;
    traits.lattice = true;
    return traits;
}

// Traditional's tables, in the table's order. The built-in model serves Quick alone (Engine::stage_active).
MethodTraits hant_table() {
    MethodTraits traits;
    traits.page_frame = true;
    traits.plugin_scheme = "wubi";
    traits.paging_pool_grows = true;
    return traits;
}

// Simplified's: the built-in model serves them all, within the code typed.
MethodTraits wubi() {
    MethodTraits traits = hant_table();
    traits.typed_code_first = true;
    traits.supports_sentence_groups = true;
    return traits;
}

}  // namespace

InputMethod input_method(CompositionScheme scheme, bool shuangpin, bool zhuyin, bool jyutping, bool hant) {
    switch (scheme) {
    case CompositionScheme::kPinyin:
        if (zhuyin) return InputMethod::kZhuyin;
        if (jyutping) return InputMethod::kJyutping;
        return shuangpin ? InputMethod::kShuangpin : InputMethod::kFullPinyin;
    case CompositionScheme::kWubi:
        return hant ? InputMethod::kHantTable : InputMethod::kWubi;
    case CompositionScheme::kTablePinyin:
        // A table's temporary pinyin is a lookup, as U mode: its own plain list (no model, no
        // phrases, emoji or English word, nothing learned; Engine::table_pinyin_entries).
        return InputMethod::kNone;
    default:
        return InputMethod::kNone;
    }
}

const MethodTraits& method_traits(InputMethod method) {
    static const MethodTraits kNone = no_page();
    static const MethodTraits kFullPinyin = full_pinyin();
    static const MethodTraits kShuangpin = shuangpin();
    static const MethodTraits kWubi = wubi();
    static const MethodTraits kHantTable = hant_table();
    static const MethodTraits kZhuyin = zhuyin();
    static const MethodTraits kJyutping = jyutping();
    switch (method) {
    case InputMethod::kFullPinyin:
        return kFullPinyin;
    case InputMethod::kShuangpin:
        return kShuangpin;
    case InputMethod::kWubi:
        return kWubi;
    case InputMethod::kHantTable:
        return kHantTable;
    case InputMethod::kZhuyin:
        return kZhuyin;
    case InputMethod::kJyutping:
        return kJyutping;
    case InputMethod::kNone:
        break;
    }
    return kNone;
}

}  // namespace cxxime
