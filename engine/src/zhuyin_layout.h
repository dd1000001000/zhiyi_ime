// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
//
// Zhuyin (Bopomofo) keyboard layouts and syllables (issue #62).
//
// A layout is data (data/zhuyin_layouts.json): which symbol each key types and which keys are tones. One
// parser reads every layout the way libchewing v0.11.0 does, key by key (test/data/zhuyin_layout_golden.jsonl
// is libchewing's own output). The Zhuyin input method turns each finished syllable into pinyin
// (zhuyin_to_pinyin) and reuses the Traditional pinyin dictionary.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cxxime {

enum class ZhuyinLayoutKind {
    kDirect,  // one symbol per key (大千, 倚天, IBM)
    k26Key,   // letters only: a key may carry two symbols, tone keys are letters in an empty syllable (许氏, 倚天 26)
    kPinyin,  // Hanyu pinyin letters, turned into Zhuyin at the tone key
};

struct ZhuyinLayout {
    struct Key {
        char key = 0;
        std::string first;   // one Zhuyin symbol
        std::string second;  // 26-key: typed once the syllable has a symbol of first's kind or a medial
    };
    struct Change {  // an initial that becomes another symbol
        std::string from;
        std::string to;
    };

    std::string id;
    ZhuyinLayoutKind kind = ZhuyinLayoutKind::kDirect;
    std::vector<Key> keys;
    std::vector<std::pair<char, int>> tones;  // key -> tone 2..5 (pinyin: 1..5); space is always tone 1
    // 26-key rules (data/zhuyin_layouts.json explains each).
    std::vector<Change> before_u_or_rime;
    std::vector<Change> before_i_yu;
    std::vector<Change> after_i_yu;
    std::vector<Change> alone_at_tone;
};

// The syllable being typed: each slot holds one symbol or is empty.
struct ZhuyinSyllable {
    std::string initial;  // ㄅ … ㄙ
    std::string medial;   // ㄧ ㄨ ㄩ
    std::string rime;     // ㄚ … ㄦ
    int tone = 0;         // 0 = not typed yet, 1 = first tone (space), 2..5 = ˊ ˇ ˋ ˙
    std::string letters;  // pinyin layout: the letters typed so far

    bool empty() const { return initial.empty() && medial.empty() && rime.empty() && letters.empty(); }
    std::string symbols() const { return initial + medial + rime; }
    // What the composition shows: the letters while typing pinyin, else the symbols and the tone mark.
    std::string text() const;
};

// Reads data/zhuyin_layouts.json; false (and *error) on malformed data.
bool parse_zhuyin_layouts(std::string_view json, std::vector<ZhuyinLayout>* layouts, std::string* error);
bool load_zhuyin_layouts(const std::string& path, std::vector<ZhuyinLayout>* layouts, std::string* error);
const ZhuyinLayout* find_zhuyin_layout(const std::vector<ZhuyinLayout>& layouts, std::string_view id);

// One key (unshifted, as on a US keyboard; space = first tone) into the syllable being typed. Returns false
// when the key is not this layout's (or not possible now: a tone with nothing typed, a pinyin spelling
// that is no syllable): `now` is unchanged. *finished = true when the key ended the syllable (tone key or
// space): `now` then holds the whole syllable and the caller starts a new one. A key for a filled slot
// replaces that slot's symbol (ㄋㄧ + ㄉ = ㄉㄧ), as in libchewing.
bool zhuyin_feed(const ZhuyinLayout& layout, char key, ZhuyinSyllable& now, bool* finished);

// One Zhuyin syllable (tone marks anywhere) -> toneless pinyin with ü written v ("ㄌㄩˋ" -> "lv"); nullopt
// when it is no syllable. Same as data/tools/dict_builder/zhuyin_pinyin.py to_pinyin.
std::optional<std::string> zhuyin_to_pinyin(std::string_view zhuyin);
// The other way, toneless ("lv" -> "ㄌㄩ", "zhi" -> "ㄓ"); also lue / nue and jv / qv / xv (as libchewing);
// empty when the letters are no syllable.
std::string pinyin_to_zhuyin(std::string_view pinyin);
// "ˊ" "ˇ" "ˋ" "˙" for tones 2..5, empty otherwise.
std::string_view zhuyin_tone_mark(int tone);

}  // namespace cxxime
