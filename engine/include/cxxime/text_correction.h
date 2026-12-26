// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 改错's text rules: cutting a text for the model, and which changes of its answers may be shown. No model and
// no window here (server/src/correction_service.h). Offsets are UTF-16 units, "characters" are code points.
#ifndef CXXIME_TEXT_CORRECTION_H_
#define CXXIME_TEXT_CORRECTION_H_

#include <cstddef>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace cxxime {

struct CorrectionPiece {
    std::size_t start = 0, length = 0;  // without the line break
};
// Cut at every line break (the model stops writing at the first one; an embedded object counts as one), a line with a tab
// or two wide gaps into its cells too, then into
// pieces of at most `most` characters (twice as many without Chinese): after the last sentence end in reach, else the last comma, else outside links,
// numbers and words; never before a quarter of `most`. The blanks at both ends of a piece are not in it, and pieces with fewer
// than two letters or Chinese characters, or with one word again and again, are left out.
std::vector<CorrectionPiece> correction_pieces(std::wstring_view text, int most);

// Where the last sentence of `text`, the text before the caret, begins. The sentence's own end mark and the spaces at the
// end belong to it. text.size() when nothing is there: `text` is empty, blank, or ends with a line break.
std::size_t last_sentence(std::wstring_view text);

// `text` ends with a sentence mark (blanks and closing quotes may stand behind it), or its line ends there: `follows` is the
// text behind it. A . ! ? or ; counts only when a blank, a closing quote or nothing comes next.
bool ends_sentence(std::wstring_view text, std::wstring_view follows = {});

// What stands before a piece as the model gets it: at most the last `most` characters of `text`, from the first sentence
// that begins in them (from anywhere when none does), each line break as '\n', without embedded objects and spaces at the end.
std::wstring text_that_precedes(std::wstring_view text, int most);

// What stands behind it: the first `most` characters of `text`, without spaces at its beginning; line breaks (also a first
// one) and objects as above. Empty when only blanks are in them.
std::wstring text_that_follows(std::wstring_view text, int most);

struct CorrectionRules {
    int tidy_shorter = 2;
    int max_change_chars = 4;
    double max_changed_ratio = 0.3;                         // of the piece's words and characters; 0: not looked at
    std::function<bool(const std::string&)> known_english;  // lowercase
    std::function<bool(const std::string&)> user_word;      // the user added this word; may be empty
    std::wstring follows;                                   // text_that_follows: an answer may not write it again
};
struct CorrectionChange {
    std::size_t start = 0, length = 0;                      // of the piece
    std::wstring text;
};
// The changes of one answer that are allowed, in order. Taken back are: a new number, link, symbol or English word, the
// loss of one (整理 may cut out a filler, a repeat or what a correction phrase takes back), an English word turned into
// Chinese, spaces or width only, the blanks between columns, one side of a contrast that 整理 cut out (A，不是B), a rare
// character that 改错 replaced, a 不 or 没 that 改错 added or lost (不不 is a slip), and what touches a word of the user's. An English word may become a known one at most
// two letters away. `tidy`: the answer of the 整理 tag; 改错 may also change at most max_change_chars at a place, and
// loses all changes when they are too much of the piece.
std::vector<CorrectionChange> checked_changes(std::wstring_view piece, std::wstring_view answer, bool tidy,
                                              const CorrectionRules& rules);
// Every difference, without any of these checks: for the user's own model, whose answer is taken as it stands.
std::vector<CorrectionChange> all_changes(std::wstring_view piece, std::wstring_view answer);
// The piece gets at least tidy_shorter characters shorter, and a filler, something said twice or a correction phrase is
// among what goes: 整理 is used, and 改错 need not run on.
bool tidy_wins(std::wstring_view piece, const std::vector<CorrectionChange>& changes, const CorrectionRules& rules);

std::wstring apply_changes(std::wstring_view text, const std::vector<CorrectionChange>& changes);

// Its words are all of Latin letters. Such a text has the Simplified tags, as in the training.
bool reads_english(std::wstring_view text);

// Simplified or Traditional by the text itself; `session` when it reads the same in both.
bool reads_traditional(std::string_view text, bool session);

}  // namespace cxxime

#endif  // CXXIME_TEXT_CORRECTION_H_
