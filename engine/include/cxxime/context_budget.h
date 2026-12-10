// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// F4: how much text before the caret each model role gets (dev/skin_model_plugin_design/v4/
// F4_context_per_role_design.md, docs/settings-guide.md). The settings hold one number per role,
// 0-1024 characters (Unicode code points; 0 = none): word choice (选词, also English word completion),
// composition (组句), next words (联想) and translation (翻译). A plugin gets exactly that many; the
// built-in model at most its own window (approx_builtin_cap here as a constant, the engine also by
// the loaded model), and then the model cuts by tokens. Pure functions: the TSF module, the server and
// Settings all link them.
#ifndef CXXIME_CONTEXT_BUDGET_H_
#define CXXIME_CONTEXT_BUDGET_H_

namespace cxxime {

struct Config;

enum class ContextRole { kRank = 0, kCompose = 1, kNext = 2, kTranslate = 3 };

// The most a setting can say (and the TSF module reads, in UTF-16 units).
constexpr int kMaxContextChars = 1024;

// The built-in translator's room for the text before the caret and the candidate together, in tokens: its
// server slot holds 512, 48 are predicted, the instruction and the chat template take at most 96.
// mt::kContextTokenBudget (machine_translation.h) is this number and fit_translation_context cuts by it,
// counting a byte as a token (a byte-level tokenizer never makes more tokens than bytes).
constexpr int kTranslateContextTokens = 512 - 48 - 96;
// What of it the text before the caret gets beside a two-character candidate, in Chinese characters
// (3 bytes each): (368 - 6) / 3 = 120. The translator's cap and what Settings tells, both from the number
// above, so the three cannot drift apart.
constexpr int kTranslateBuiltinChars = (kTranslateContextTokens - 2 * 3) / 3;

// The constant cap of the built-in model for a role: what the TSF module reads at most for it and what
// Settings tells. Word choice 512 (English 512), composition 640, next words 512, translation 120
// (kTranslateBuiltinChars).
int approx_builtin_cap(ContextRole role, bool english = false);
// About how many characters the built-in model really uses (its window in tokens, as characters), for
// Settings' line under a row: 170 / 200 / 170 / 120.
int approx_builtin_chars(ContextRole role);
// English word completion by the built-in model reads more characters for the same context:
// min(1024, n * 3 / 2) (128 -> 192). Plugins never get this factor.
int english_chars(int rank_chars);
// The user's number for the role, 0..1024: a plugin gets exactly this many characters.
int role_chars(const Config& config, ContextRole role);
// The built-in translator wants the text before the caret: it is on (a card chosen) and learning mode
// shows translations (the vertical candidate window with a target language). The server and the TSF
// module decide alike.
bool translation_wants_context(const Config& config);
// The TSF module should read the text before the caret at the start of a composition: the built-in model,
// a chosen plugin of any role, translation and voice too (external_plugin_chosen; even with every number 0:
// it must learn about a private box) or the translator.
bool context_wanted(const Config& config);
// How many UTF-16 units role `role` makes the TSF module read: 0 when nothing runs for it (a plugin chosen
// for it, or the built-in model with its switch on; next words of either only with laya.next_words), else a
// plugin its number (a translate plugin while learning mode shows translations), the built-in model
// min(number, approx_builtin_cap) (word choice: English completion's 1.5 times too while laya.english is on).
int role_read_units(const Config& config, ContextRole role);
// How many UTF-16 units the TSF module reads: the most any role uses (role_read_units), at most 1024. May
// be 0 while context_wanted is true.
int context_read_units(const Config& config);
// Clamps context.* to 0..1024 and fills the members derived from them for the built-in models
// (laya.context_chars, laya.compose_context_chars, laya.english_context_chars).
// Config's loading calls it; Settings after reading its controls.
void normalize_context(Config& config);

}  // namespace cxxime

#endif  // CXXIME_CONTEXT_BUDGET_H_
