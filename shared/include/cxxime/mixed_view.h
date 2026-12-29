// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 混输: what the candidate window shows of the line being typed. zhiyi-server makes it and hands it to its window beside
// the page of candidates (the words of a group); a client that draws the window itself gets it with the answer
// (view_wire.h).
#ifndef CXXIME_MIXED_VIEW_H_
#define CXXIME_MIXED_VIEW_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace cxxime {

struct MixedView {
    struct Span {  // bytes
        std::size_t begin = 0, end = 0;
    };
    enum class Hint { kNone, kConvert, kConverted, kCorrecting };
    enum class Notice { kNone, kLoading, kNotUsed, kStarting };

    bool open = false;
    bool private_box = false;  // the window does not take the line as its name, which any program can read
    // The session's candidate revision when the view was made: the window draws it with the client's snapshot of that
    // revision (as ExpandedCandidateView).
    std::uint64_t candidate_revision = 0;
    std::string keys;           // the upper grey line; "" while nothing is converted
    Span focused_keys;          // light highlight in `keys`
    std::size_t keys_caret = std::string::npos;  // in `keys`, while they are corrected; npos: none
    std::string text;           // the main line: the letters, the sentence, or the sentence and new letters
    std::size_t caret = 0;      // in `text`; npos: none (a converted group has the focus)
    Span focus;                 // the pill in `text`; empty: none
    std::vector<std::size_t> groups;  // where a group begins in `text`: long lines break there first
    std::vector<Span> unsure;   // dotted line
    std::vector<Span> fixed;    // solid line
    std::vector<Span> changed;  // brief wash
    Hint hint = Hint::kNone;    // kNone while the word list is open
    Notice notice = Notice::kNone;
    std::string trouble;        // the user's own model does not work: shown in the notice's place, unless it is asked
};

inline bool operator==(const MixedView::Span& a, const MixedView::Span& b) { return a.begin == b.begin && a.end == b.end; }

inline bool operator==(const MixedView& a, const MixedView& b) {
    return a.open == b.open && a.private_box == b.private_box && a.candidate_revision == b.candidate_revision && a.keys == b.keys &&
           a.focused_keys == b.focused_keys && a.keys_caret == b.keys_caret && a.text == b.text && a.caret == b.caret && a.focus == b.focus &&
           a.groups == b.groups && a.unsure == b.unsure && a.fixed == b.fixed && a.changed == b.changed && a.hint == b.hint &&
           a.notice == b.notice && a.trouble == b.trouble;
}

// The words of the hint row in the UI language (data/ui.*.json, "mixed.*"); English when a table lacks one.
struct MixedTexts {
    std::wstring convert = L"Convert";
    std::wstring commit = L"Insert";
    std::wstring change = L"Change word";
    std::wstring correct = L"Fix letters";
    std::wstring letters = L"Back to letters";
    std::wstring done = L"Done";
    std::wstring cancel = L"Cancel";
    std::wstring loading = L"Waiting for the advanced model";
    std::wstring not_used = L"Advanced model not used this time";
    std::wstring starting = L"The plugin is still starting";
};

}  // namespace cxxime

#endif  // CXXIME_MIXED_VIEW_H_
