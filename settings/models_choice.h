// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// F3 (dev/skin_model_plugin_design/v4/F3_translate_voice_plugins_design.md 11.2, 11.3): what the other
// cards of Settings need to know about the Models page's translation and voice rows, as the page stands
// (chosen but not applied yet included): the offline translator card and the voice model card are grayed
// with "provided by the plugin ...", and the Learning page's target languages follow the translation
// plugin's manifest. Implemented in editor_models_panel.cc.
#ifndef CXXIME_SETTINGS_MODELS_CHOICE_H_
#define CXXIME_SETTINGS_MODELS_CHOICE_H_

#include <string>
#include <vector>

#include <cxxime/config.h>

namespace cxxime {
namespace settings {

// The plugin id the page shows for row `row` (models::kTranslateRow, models::kVoiceRow); "" = no plugin (a
// built-in model or "not used"). Before the page is made: what `config` holds (models::shown_plugins).
std::string models_page_choice(const Config& config, int row);

// 2026-12-08: what the row shows (models::kRowOff, a built-in model's value or a plugin id); before the page is
// made, what `config` holds (models::translate_row_value / voice_row_value).
std::string models_page_row(const Config& config, int row);

// Which built-in voice model the voice row stands for: 1 = Qwen3-ASR, 0 = SenseVoice-Small; the one chosen, else
// the one chosen last (voice.model), which the downloads and the state are about while the row says "not used"
// or names a plugin.
int models_voice_builtin_qwen(const Config& config);

// "Translation comes from the plugin ..." / "Speech recognition comes from the plugin ... (mode)" for the
// row's plugin; "" when the built-in model serves it.
std::wstring models_provides_text(const Config& config, int row);

// The chosen translation plugin's targets (translate.targets) for source language `source` ("zh", "en");
// false (and nothing) without one, or when its translate.sources lack `source`. While translation is switched
// off, the plugin kept in plugins.translate_paused counts (2026-12-10).
bool models_translate_targets(const Config& config, const std::string& source, std::vector<std::string>* targets);

// The chosen voice plugin's manifest: whether it reads "itn", its longest recording (seconds). False
// without a voice plugin (or with a manifest that cannot be read).
bool models_voice_plugin(const Config& config, bool* itn, int* max_seconds);

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_MODELS_CHOICE_H_
