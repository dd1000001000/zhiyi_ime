// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#ifndef CXXIME_PHRASE_TEMPLATE_H_
#define CXXIME_PHRASE_TEMPLATE_H_

#include <cstddef>
#include <ctime>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace cxxime {

// #151. Only for explicitly versioned templates, never for ordinary phrases.ini text.
// Byte limits include all definitions and outputs on input, and apply per result on output.
inline constexpr std::size_t kMaxPhraseTemplateOutputs = 8;
inline constexpr std::size_t kMaxPhraseTemplateSourceBytes = 32768;
inline constexpr std::size_t kMaxPhraseTemplateOutputBytes = 8192;

struct PhraseTemplateError {
    std::string key;  // Localized by the settings UI.
    std::size_t output = 0; // 0 for shared definitions, otherwise 1-based
    std::size_t line = 1;
    std::size_t column = 1; // Unicode scalar values
};

struct PhraseTemplateProgram;
using CompiledPhraseTemplate = std::shared_ptr<const PhraseTemplateProgram>;

// Each output may also begin with its own definition lines. A failed compile returns nullptr.
// Programs own their data and can be shared among input sessions.
CompiledPhraseTemplate compile_phrase_template(std::string_view definitions,
                                               const std::vector<std::string>& outputs,
                                               PhraseTemplateError* error = nullptr);

// Pass a single local civil time snapshot. Result indices match the original outputs, with
// empty strings for failed outputs. The first error describes where to fix the template.
std::vector<std::string> evaluate_phrase_template(const CompiledPhraseTemplate& program,
                                                  const std::tm& now,
                                                  PhraseTemplateError* error = nullptr);

// Exact full lowercase Pinyin. Optional apostrophes must fall on syllable boundaries.
// Uses the same Monday-based arithmetic as weekday(week, day).
std::string relative_date_phrase(std::string_view full_pinyin, const std::tm& now);

} // namespace cxxime

#endif // CXXIME_PHRASE_TEMPLATE_H_
