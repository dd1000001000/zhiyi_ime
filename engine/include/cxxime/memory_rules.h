// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What 自动记忆 (playground.uni.memory.model_access) may do with the model's answer. The built-in model has to be sure of an
// edit (the user's own model does not say how sure it is). Beyond that there are only a few checks: no secrets and illnesses,
// nothing that was not typed, nothing twice, and a note the user wants to keep stays. The rest is up to the model.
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
    double sure_delete = -0.2;
    int note_chars = 256;
    // The model learned to delete what no longer holds, without a word for forgetting (uni_files.h kUniCanDelete).
    bool delete_unasked = false;
};

// Something about the user may be in it: "I", or a word that asks to remember or to forget.
bool worth_asking(std::string_view typed);
// The notes for the prompt, at most `most`: those most like the text first (BM25), which the model finds best there, then
// the others in the order of `notes`.
std::vector<std::size_t> notes_to_show(const std::vector<std::string>& notes, std::string_view typed, std::size_t most,
                                       const MemoryIndex::Options& options = {});
// The edits the built-in model wrote and is sure of, not checked yet. `shown`: how many notes the prompt had.
std::vector<MemoryEdit> sure_edits(const uni::Written& answer, std::size_t shown, const MemoryRules& rules);
// Those of `edits`, of whichever model, that pass every other check. `shown`: the notes the model was given; `all`: every
// note, for doubles.
std::vector<MemoryEdit> checked_edits(const std::vector<MemoryEdit>& edits, const std::vector<std::string>& shown,
                                      const std::vector<std::string>& all, std::string_view typed, const MemoryRules& rules);

}  // namespace cxxime

#endif  // CXXIME_MEMORY_RULES_H_
