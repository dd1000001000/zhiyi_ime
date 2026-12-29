// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Which words of a code table's page the models may choose among: the built-in model, 高级选词 and a rank plugin
// (MethodTraits::typed_code_first).
//
// Who types by code knows where a word stands: jh is 早, whatever the sentence. A model that judges by the sentence
// alone put 早早 (a longer code) there. So it settles only what the table cannot: several words with one code, and an
// unfinished code no word has.
#pragma once

#include <string>
#include <vector>

#include <cxxime/candidate_selection.h>
#include <cxxime/translation_result.h>

namespace cxxime {

enum class TableChoice {
    kNone,       // the page stays as it is
    kTypedCode,  // one of the words with exactly the code typed goes first
    kAnyWord,    // no word has the code itself: one of the longer codes goes first
};

// `entries`: the page as the table orders it, the user's pinned words first (the models never touch those).
//   - The user picked one of the words before (Space on the first is a pick too), or added one with this code: kNone, it keeps the place that gave it.
//   - Two or more words have the code, besides the pinned ones, and one of them leads: kTypedCode.
//   - One word has it (pinned or not), or the table put a common longer code before rare characters (qdr 然后,
//     docs/wubi-candidate-ranking.md): kNone.
TableChoice table_choice(const std::vector<CandidateEntry>& entries, const std::string& code);

}  // namespace cxxime
