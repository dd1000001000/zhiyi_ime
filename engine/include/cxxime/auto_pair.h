// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Paired symbols (issue #63, docs/punctuation.md): with punctuation.auto_pair on, an opening
// symbol is typed with its closing one and the caret goes between them; a closing symbol typed
// right before the same one steps over it. Only where the client read the characters around the
// caret (cxxime::CaretText); elsewhere symbols are typed as before.

#ifndef CXXIME_AUTO_PAIR_H_
#define CXXIME_AUTO_PAIR_H_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace cxxime {

// What a key types with pairing on: `open` before the caret and `close` after it, the caret then
// moving `caret_shift` UTF-16 units (-length of `close`). Stepping over the closer after the caret:
// both empty, caret_shift 1.
struct AutoPair {
    std::string open;
    std::string close;
    int caret_shift = 0;
};

// The closing half of an opening symbol: “” ‘’ 《》 〈〉 （） 【】 「」 『』 〔〕 〖〗 ｛｝ ［］ () [] {}
// "" ''. Empty for anything else (< is not paired).
std::string_view closing_symbol(std::string_view open);

// A letter or digit of any script, or a CJK, kana or hangul character (one UTF-16 unit; a
// surrogate counts as one): a word the symbol would stick to.
bool is_word_unit(uint32_t unit);

// The length of UTF-8 `text` in UTF-16 units.
int utf16_length(std::string_view text);

// What to type for `value` (what the key types now: its punctuation, or the key itself).
// `entry_close`: for a key whose punctuation is a pair (the quote keys, left and right in turn),
// its right half; empty otherwise. `word_before`: a word is right before the caret (a composition
// is committed first, or is_word_unit of the character there). `after`: the character after the
// caret (0: the end of the text).
//   - The closer this key types (the value, or the entry's right half) is right after the caret:
//     step over it.
//   - An opening symbol (for a pair entry: its left half, when it is that half's turn) before a
//     space, a symbol or the end: the pair. Before a word: only the value (bracketing text that is
//     already there). A symmetric quote (" ') after a word: only the value (an apostrophe as in
//     don't, or the quote closing).
//   - Anything else: nullopt, typed as before.
std::optional<AutoPair> auto_pair(std::string_view value, std::string_view entry_close, bool word_before,
                                  uint32_t after);

}  // namespace cxxime

#endif  // CXXIME_AUTO_PAIR_H_
