// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "method_traits.h"

namespace cxxime {

namespace {

MethodTraits no_page() { return {}; }

MethodTraits full_pinyin() {
    MethodTraits traits;
    traits.page_frame = true;
    traits.pinyin_readings = true;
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
    traits.model_reading = ModelReading::kSyllables;
    traits.plugin_scheme = "pinyin";
    traits.builtin_dates = true;
    traits.english_words = EnglishWords::kWhereKeysReadNoPinyin;
    traits.emoji_followers = true;
    traits.two_keys_spelled_first = true;
    traits.full_pinyin_bridge = true;
    return traits;
}

MethodTraits wubi() {
    MethodTraits traits;
    traits.page_frame = true;
    traits.plugin_scheme = "wubi";
    traits.paging_pool_grows = true;
    return traits;
}

}  // namespace

InputMethod input_method(CompositionScheme scheme, bool shuangpin) {
    switch (scheme) {
    case CompositionScheme::kPinyin:
        return shuangpin ? InputMethod::kShuangpin : InputMethod::kFullPinyin;
    case CompositionScheme::kWubi:
        return InputMethod::kWubi;
    default:
        return InputMethod::kNone;
    }
}

const MethodTraits& method_traits(InputMethod method) {
    static const MethodTraits kNone = no_page();
    static const MethodTraits kFullPinyin = full_pinyin();
    static const MethodTraits kShuangpin = shuangpin();
    static const MethodTraits kWubi = wubi();
    switch (method) {
    case InputMethod::kFullPinyin:
        return kFullPinyin;
    case InputMethod::kShuangpin:
        return kShuangpin;
    case InputMethod::kWubi:
        return kWubi;
    case InputMethod::kNone:
        break;
    }
    return kNone;
}

}  // namespace cxxime
