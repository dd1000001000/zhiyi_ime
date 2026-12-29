// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The settings of the Learning page's "Candidate translation" card as JSON paths with their checks, and
// the target lists: a language without an installed pack is grayed out unless the chosen translation
// plugin offers it, or the built-in translator translates everything (learning.translator_only). The page's preview and packs: learning_page.h.

#ifndef CXXIME_SETTINGS_LEARNING_SETTINGS_H_
#define CXXIME_SETTINGS_LEARNING_SETTINGS_H_

#include <functional>
#include <string>
#include <vector>

#include <json.hpp>

#include <cxxime/config.h>

#include "settings_view_model.h"

namespace cxxime {
namespace settings {
namespace learning {

// learning.chinese_target, learning.english_target, learning.digits_type_translation, learning.translator_only.
const std::vector<std::string>& paths();

// What a target list needs to know about the computer.
struct Offers {
    // The pack <source>-<target> is installed.
    std::function<bool(const std::string& source, const std::string& target)> installed;
    // The chosen translation plugin's targets for `source` (DataServices::translate_targets); false without one.
    std::function<bool(const Config&, const std::string& source, std::vector<std::string>* targets)> plugin_targets;
    // The built-in translator is downloaded.
    std::function<bool()> translator_installed;
};

// A target can be chosen: its pack is installed, the translation plugin offers it, or the built-in translator
// needs no pack (learning.translator_only; it knows every target).
bool offered(const Config& config, const std::string& source, const std::string& target, const Offers& offers);
// The target in the config, which the server translates into, offered or not; "" for another path.
std::string stored_target(const Config& config, const std::string& path);
// The target the page shows for "zh" / "en": the configured one when it can be chosen, else "" (Off), as the
// Win32 list showed it.
std::string shown_target(const Config& config, const std::string& source, const Offers& offers);

nlohmann::json value(const Config& config, const std::string& path, const Offers& offers);
// The number-keys switch needs a translation to type: grayed while both lists say Off. learning.translator_only
// needs translation on, by a model or plugin that is there.
bool enabled(const Config& config, const std::string& path, const Offers& offers);
// A target must be "" or one of glossary_targets(source) that can be chosen (kBadValue: not downloaded).
// learning.translator_only off drops the targets without a pack.
// Both lists Off turns the number keys back to the candidates. The layout stays: the vertical window
// shows the translations on the right, the horizontal one under the candidates.
general::SetError set(Config& config, const std::string& path, const nlohmann::json& value, const Offers& offers);
// [{v: "", off: true}, {v: "ja", offered, installed, byPlugin, translateOff}, ...] for view.options[path].
nlohmann::json target_options(const Config& config, const std::string& source, const Offers& offers);

// After a pack was removed: a list showing a target that cannot be chosen any more says Off (Win32:
// populate_learning() then read_learning()). True when `config` changed. zhiyi-server: after an AI app chose
// another translation plugin or the built-in translator.
bool drop_unoffered_targets(Config& config, const Offers& offers);

}  // namespace learning
}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_LEARNING_SETTINGS_H_
