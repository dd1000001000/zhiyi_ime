// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// F4: how much text before the caret each model role gets (dev/skin_model_plugin_design/v4/
// F4_context_per_role_design.md, docs/settings-guide.md). The settings hold one number per role,
// 0-1024 characters (Unicode code points; 0 = none): word choice (选词, also English word completion),
// composition (组句), next words (联想) and translation (翻译). They are for plugins; the built-in models always
// get the defaults. What is sent of them is cut by steady_text.h. Pure functions: the TSF module, the server
// and Settings all link them.
#ifndef CXXIME_CONTEXT_BUDGET_H_
#define CXXIME_CONTEXT_BUDGET_H_

namespace cxxime {

struct Config;
enum class AdvancedFunction;  // model_provider.h

enum class ContextRole { kRank = 0, kCompose = 1, kNext = 2, kTranslate = 3 };

// The most a setting can say (and the TSF module reads, in UTF-16 units).
constexpr int kMaxContextChars = 1024;
// What the settings offer, 0: nothing is sent.
constexpr int kContextSteps[] = {0, 32, 64, 128, 256, 512, kMaxContextChars};
// The largest of them that is not more than `chars` (a number of an older version, or written by hand).
int context_step(int chars);

// The built-in translator's room for the text before the caret and the candidate together, in tokens: its
// server slot holds 512, 48 are predicted, the instruction and the chat template take at most 96.
// mt::kContextTokenBudget (machine_translation.h) is this number and fit_translation_context cuts by it,
// counting a byte as a token (a byte-level tokenizer never makes more tokens than bytes).
constexpr int kTranslateContextTokens = 512 - 48 - 96;
// What of it the text before the caret gets beside a two-character candidate, in Chinese characters
// (3 bytes each): (368 - 6) / 3 = 120. The translator's cap and what Settings tells, both from the number
// above, so the three cannot drift apart.
constexpr int kTranslateBuiltinChars = (kTranslateContextTokens - 2 * 3) / 3;

// The most characters the built-in model for a role can use. Word choice 512 (English 512), composition 640, next
// words 512, translation 120 (kTranslateBuiltinChars).
int approx_builtin_cap(ContextRole role, bool english = false);
// English word completion by the built-in model reads more characters for the same context:
// min(1024, n * 3 / 2) (128 -> 192). Plugins never get this factor.
int english_chars(int rank_chars);
// The role's number: the user's while a plugin is chosen for it, else the default (Config::ContextConfig).
int role_chars(const Config& config, ContextRole role);
// The built-in translator wants the text before the caret: it is on (a card chosen) and learning mode
// shows translations (a target language, in either layout). The server and the TSF
// module decide alike.
bool translation_wants_context(const Config& config);
// How many UTF-16 units role `role` makes the TSF module read: 0 when nothing runs for it (its switch, laya.rank /
// laya.compose / laya.next_words, is off: it holds both the plugin chosen for it and the built-in model), else
// role_chars (translation: while learning mode shows some; the built-in word choice: English completion's 1.5 times
// while laya.english is on).
int role_read_units(const Config& config, ContextRole role);
// The characters around the caret 高级选词 (kRank) and 高级联想 (kNext) get: playground.uni.choice / predict, before the
// caret with the user's own model own_model.rank_chars / next_chars. None when that plugin is asked on the Models page
// already.
struct AroundCaret {
    int before = 0;
    int after = 0;
};
AroundCaret advanced_chars(const Config& config, AdvancedFunction function);
// And 混输, before the caret (after it: playground.uni.mixed.after_chars).
int convert_chars(const Config& config);
// What the TSF module reads for the two.
int uni_read_units(const Config& config);
// And of the text after the caret; 混输 has its own number.
int uni_after_units(const Config& config);
// How many UTF-16 units the TSF module reads: the most any role uses (role_read_units, uni_read_units), at most 1024.
// With 0 the box is still asked whether it is private.
int context_read_units(const Config& config);
// Puts context.* on a step (context_step) and fills the built-in models' numbers (laya.context_chars,
// laya.compose_context_chars, laya.english_context_chars) with the defaults.
// Config's loading calls it; Settings after reading its controls.
void normalize_context(Config& config);

}  // namespace cxxime

#endif  // CXXIME_CONTEXT_BUDGET_H_
