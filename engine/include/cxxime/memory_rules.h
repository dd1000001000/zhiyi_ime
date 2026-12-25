// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What 自动记忆 (playground.uni.memory.model_access) may do with the model's answer: a port of the experiment's
// memory_guard.py. An edit is dropped unless the model is sure of it and what was typed supports it: a missed note
// is better than a wrong one.
#ifndef CXXIME_MEMORY_RULES_H_
#define CXXIME_MEMORY_RULES_H_

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include <cxxime/memory_finder.h>
#include <cxxime/uni_model.h>

namespace cxxime {

struct MemoryEdit {
    enum class Kind { kAdd, kChange, kDelete };
    Kind kind = Kind::kAdd;
    std::size_t note = 0;  // index into the shown notes (kChange, kDelete)
    std::string text;      // kAdd, kChange
};

struct MemoryRules {  // from Config::UniConfig::Memory
    // The lowest ln probability a token of the line may have.
    double sure_add = -1.0;
    double sure_change = -0.7;
    double sure_delete = -1.0;
    int note_chars = 256;
};

// Something about the user may be in it: "I", or a word that asks to remember or to forget.
bool worth_asking(std::string_view typed);
// The notes for the prompt, at most `most`: those most like the text first (BM25), which the model finds best there, then
// the others in the order of `notes`.
std::vector<std::size_t> notes_to_show(const std::vector<std::string>& notes, std::string_view typed, std::size_t most,
                                       const MemoryIndex::Options& options = {});
// The edits of an answer that pass every check. `shown`: the notes of the prompt; `all`: every note, for doubles.
std::vector<MemoryEdit> accepted_edits(const uni::Written& answer, const std::vector<std::string>& shown,
                                       const std::vector<std::string>& all, std::string_view typed, const MemoryRules& rules);
// How alike two texts are, 0..1 (Python's difflib.SequenceMatcher.ratio without its junk rule).
double text_likeness(std::string_view a, std::string_view b);

}  // namespace cxxime

#endif  // CXXIME_MEMORY_RULES_H_
