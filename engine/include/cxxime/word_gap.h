// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
//
// engine.auto_space in Chinese input (user 2026-12-11, docs/settings-guide.md): one space between an English
// word and the word character next to it (a Chinese character or another Latin letter): 我用 python 写代码,
// python java. Never next to a digit, a symbol or a space already there, and never where a side is unknown
// (the character before the caret could not be read). A candidate's own text is never changed (New York, B站).
// One rule (word_gap); every place that joins text asks it: the composition's segments and what is committed
// (CompositionState), F2's sentences (english_sentence_lane.cc), the next words (session_manager.cc).

#ifndef CXXIME_WORD_GAP_H_
#define CXXIME_WORD_GAP_H_

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace cxxime {

struct Candidate;

// One end of a piece of text.
struct TextEdge {
    char32_t ch = 0;       // the character at that end (0: none, or unknown)
    bool english = false;  // a letter of an English word (only ever with an ASCII letter)
};

// Chinese characters (CJK unified ideographs, the extensions, the compatibility ones, and 〇).
bool is_han(char32_t c);
// The code point of UTF-8 `text` at `*i` (advanced past it); U+FFFD and one byte for broken UTF-8.
char32_t utf8_code_point_at(std::string_view text, std::size_t* i);

// The first / last character of `text`; `english`: the text there is an English word (kept only for a Latin
// letter).
TextEdge first_edge(std::string_view text, bool english);
TextEdge last_edge(std::string_view text, bool english);
// The character just before the caret (0: the start of the text, or unknown). A Latin letter there counts as
// English: how it got there is not known.
TextEdge caret_edge(char32_t ch);

// The rule: a space between `left` and `right`.
bool word_gap(TextEdge left, TextEdge right);

// A candidate whose text counts as English words at both ends (TextSelectionAction::english_start / _end):
// an English candidate (the word list, the typed letters offered as they are) or uppercase letters typed in a
// sentence (Candidate::literal_letters). F2's sentences say it for each end themselves.
bool english_candidate_text(const Candidate& candidate);

// What a commit needs (Context::word_spacing): whether the rule is on (the method's mixed_space, from
// engine.auto_space, with English among learning.space_languages, not English mode) and the character before the composition.
struct WordSpacing {
    bool on = false;
    TextEdge left;
};

// Joins pieces of text, a space before a piece where word_gap asks for one (only when `spaced`). `left`: the
// character before the first piece (the caret's), never part of the text.
class SpacedText {
public:
    explicit SpacedText(bool spaced, TextEdge left = {}) : spaced_(spaced), last_(left) {}
    void append(std::string_view piece, bool english_start, bool english_end);
    // Keys committed as typed (Enter): no part in the rule, no space before them or after them.
    void append_as_typed(std::string_view piece);
    const std::string& text() const { return text_; }
    std::string take() { return std::move(text_); }

private:
    bool spaced_;
    TextEdge last_;
    std::string text_;
};

} // namespace cxxime

#endif // CXXIME_WORD_GAP_H_
