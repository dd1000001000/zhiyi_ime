// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
//
// The punctuation table (data/punctuation.json) and Settings' custom punctuation (issue #43,
// docs/punctuation.md): what each printable symbol key types with Chinese punctuation on, at
// half and full width, and whether an English value joins the code during a composition.

#ifndef CXXIME_PUNCTUATION_H_
#define CXXIME_PUNCTUATION_H_

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <cxxime/input_methods.h>
#include <cxxime/punct_types.h>

namespace cxxime {

struct Config;

// The keys Settings can change: every printable ASCII symbol but /, which opens the symbol menu.
inline constexpr std::string_view kCustomPunctuationKeys = "`~!@#$%^&*()-_=+[]{}\\|;:'\",.<>?";

bool is_custom_punctuation_key(char key);

// A value Settings accepts: 1 to 8 characters of valid UTF-8, no control characters.
bool valid_punctuation_text(const std::string& text);
// COMMIT with a valid text, or PAIR with two.
bool valid_punctuation_entry(const PunctEntry& entry);

bool is_ascii_text(std::string_view text);

// The table in data/punctuation.json: "half_shape" entries, "join_code" (the keys whose English
// value joins the code), and the full-width form of every printable symbol where "full_shape"
// leaves it out (full-shape mode's literal full-width symbols).
std::optional<PunctMapping> parse_punctuation_json(const std::string& json_text);
std::shared_ptr<PunctMapping> load_punctuation_file(const std::string& path);

// Issue #62 (owner 2026-12-18): one table per language, each its default table with the user's
// keys over it. The defaults from data/punctuation.json (`file_table`): Simplified the file's
// table; Traditional the same with the file's "zh_hant" keys (「」『』, half and full width); English every
// key itself (half width; full width its full-width form, as before 1.9). English punctuation
// (Ctrl+.) uses none of them.
PunctMapping default_punctuation(const PunctMapping& file_table, Language language);
const std::vector<PunctuationKeyConfig>& punctuation_keys(const Config& config, Language language);
std::vector<PunctuationKeyConfig>& punctuation_keys_for_edit(Config& config, Language language);
// default_punctuation with the language's keys from `config` applied.
PunctMapping language_punctuation(const PunctMapping& file_table, const Config& config, Language language);
// The keys a preset of Traditional's language panel sets: " ' [ ] { } (both columns).
inline constexpr std::string_view kHantPresetKeys = "\"'[]{}";
// Traditional's two presets (one click in its language panel): "corner" (「」『』, the default) takes
// the user's values off those keys; "curly" sets them to Simplified's (half width “” ‘’ 【】 { }, full
// width Simplified's full-width column). Other keys stay. False for an unknown preset.
bool apply_hant_punctuation_preset(const PunctMapping& file_table, std::string_view preset,
                                   std::vector<PunctuationKeyConfig>& hant_keys);

// The table with Settings' keys applied.
PunctMapping apply_punctuation_config(PunctMapping table,
                                      const std::vector<PunctuationKeyConfig>& keys);

// The text an entry types first (a pair's left half), for showing it.
std::string punctuation_entry_text(const PunctEntry& entry);

// Voice input's text with Chinese punctuation on (server/src/voice_service.cc): each Chinese
// mark the model writes becomes what its key types in the half- or full-width table, an English
// sentence mark followed by a space as with English punctuation (none doubled, none at the end).
std::string voice_punctuation(const std::string& text, const PunctMapping& table, bool full_shape);
// The table voice input uses in English (issue #62): the sentence marks ASCII (、 a comma), the
// others (quotes, brackets, …… ——) left as the model writes them, as before 1.9; then the keys
// the user changed in English's table.
PunctMapping voice_english_punctuation(const Config& config);

}  // namespace cxxime

#endif  // CXXIME_PUNCTUATION_H_
