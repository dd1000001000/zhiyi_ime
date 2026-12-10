// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// F3 phase 1 (dev/skin_model_plugin_design/v4/F3_translate_voice_plugins_design.md, 5.2): a page of the
// learning mode's missing translations as a translate plugin gets it, and its answer as the candidate
// window shows it. The plugin's text has been folded by the host (fold_plugin_text: no control character,
// line break or bidi control); here the model's own cleaning applies on top (cxxime::mt::clean_translation),
// each sense is cut to kMaxSenseBytes, and the senses that fit the candidate window's slot are joined.
#ifndef CXXIME_SERVER_PLUGIN_TRANSLATION_H_
#define CXXIME_SERVER_PLUGIN_TRANSLATION_H_

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include <cxxime/machine_translation.h>

#include "plugin_host.h"

namespace cxxime::plugin {

// One sense of a plugin's gloss at most this long (UTF-8, cut on a character boundary): three senses
// with their labels still fit the candidate window's 128-byte slot most of the time.
constexpr std::size_t kMaxSenseBytes = 96;

// The request for `items` (in order) after `context`.
TranslateRequest translate_request(const std::vector<cxxime::mt::Item>& items, const std::string& context);

// One entry per item: its senses, the plugin's main gloss first, then its alternatives (at most
// kMaxGlossSenses in all); empty = no translation (null, or nothing left after cleaning). `answers` is
// TranslateResult::translations of a kOk answer for the same items.
std::vector<std::vector<cxxime::mt::Translation>> translation_senses(
    const std::vector<cxxime::mt::Item>& items, const std::vector<std::optional<Translation>>& answers);

// The senses as the candidate window takes them (each with its part-of-speech label, as
// cxxime::mt::labelled_translation), joined by kGlossSenseSeparator: the first always, the others while
// the whole fits kCandidateGlossCapacity with its terminator. Empty without senses.
std::string joined_gloss(const std::vector<cxxime::mt::Translation>& senses, const cxxime::mt::PosLabels& labels);

}  // namespace cxxime::plugin

#endif  // CXXIME_SERVER_PLUGIN_TRANSLATION_H_
