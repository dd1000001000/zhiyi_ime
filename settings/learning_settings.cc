// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "learning_settings.h"

#include <algorithm>

#include <cxxime/glossary.h>

#include "models_util.h"

namespace cxxime {
namespace settings {
namespace learning {
namespace {

const char* const kSources[] = {"zh", "en"};

std::string source_of(const std::string& path) {
    if (path == "learning.chinese_target") return "zh";
    if (path == "learning.english_target") return "en";
    return {};
}

std::string& target_member(Config& config, const std::string& source) {
    return source == "zh" ? config.chinese_gloss_target : config.english_gloss_target;
}
const std::string& target_member(const Config& config, const std::string& source) {
    return source == "zh" ? config.chinese_gloss_target : config.english_gloss_target;
}

bool known_target(const std::string& source, const std::string& target) {
    const std::vector<std::string>& targets = glossary_targets(source);
    return std::find(targets.begin(), targets.end(), target) != targets.end();
}

bool installed(const Offers& offers, const std::string& source, const std::string& target) {
    return offers.installed && offers.installed(source, target);
}

// The translation plugin chosen (its use paused while translation is off) translates `source` into `target`.
bool plugin_offers(const Config& config, const std::string& source, const std::string& target, const Offers& offers) {
    std::vector<std::string> targets;
    const bool plugin = offers.plugin_targets && offers.plugin_targets(config, source, &targets);
    return models::target_offered(false, plugin, targets, target);
}

// learning.translator_only with the built-in translator, which knows every target. The choice stays while
// translation is off, as a paused plugin's does.
bool translator_offers(const Config& config, const Offers& offers) {
    return config.mt_only && offers.translator_installed && offers.translator_installed() &&
           models::translate_choice_value(config) == models::kRowTranslator;
}

// Translation is on, by a plugin or model that is there.
bool translator_usable(const Config& config, const Offers& offers) {
    if (!models::feature_on(config, models::Feature::kTranslate)) return false;
    if (models::translate_choice_value(config) == models::kRowTranslator) {
        return offers.translator_installed && offers.translator_installed();
    }
    return std::any_of(std::begin(kSources), std::end(kSources), [&](const char* source) {
        return offers.plugin_targets && offers.plugin_targets(config, source, nullptr);
    });
}

}  // namespace

const std::vector<std::string>& paths() {
    static const std::vector<std::string> list = {"learning.chinese_target", "learning.english_target",
                                                  "learning.digits_type_translation", "learning.translator_only"};
    return list;
}

bool offered(const Config& config, const std::string& source, const std::string& target, const Offers& offers) {
    if (!known_target(source, target)) return false;
    return installed(offers, source, target) || plugin_offers(config, source, target, offers) ||
           translator_offers(config, offers);
}

std::string stored_target(const Config& config, const std::string& path) {
    const std::string source = source_of(path);
    return source.empty() ? std::string() : target_member(config, source);
}

std::string shown_target(const Config& config, const std::string& source, const Offers& offers) {
    const std::string& target = target_member(config, source);
    return !target.empty() && offered(config, source, target, offers) ? target : std::string();
}

nlohmann::json value(const Config& config, const std::string& path, const Offers& offers) {
    const std::string source = source_of(path);
    if (!source.empty()) return shown_target(config, source, offers);
    if (path == "learning.digits_type_translation") return config.digits_type_translation;
    if (path == "learning.translator_only") {  // kept while translation is off, but then it does nothing
        return config.mt_only && models::feature_on(config, models::Feature::kTranslate);
    }
    return nullptr;
}

bool enabled(const Config& config, const std::string& path, const Offers& offers) {
    if (path == "learning.digits_type_translation") {
        return !shown_target(config, "zh", offers).empty() || !shown_target(config, "en", offers).empty();
    }
    if (path == "learning.translator_only") return value(config, path, offers) == true || translator_usable(config, offers);
    return true;
}

general::SetError set(Config& config, const std::string& path, const nlohmann::json& value, const Offers& offers) {
    const std::string source = source_of(path);
    if (!source.empty()) {
        if (!value.is_string()) return general::SetError::kWrongType;
        const std::string target = value.get<std::string>();
        if (!target.empty() && !offered(config, source, target, offers)) return general::SetError::kBadValue;
        target_member(config, source) = target;
        // Neither Chinese nor English candidates translated: the number keys have nothing to type.
        if (shown_target(config, "zh", offers).empty() && shown_target(config, "en", offers).empty()) {
            config.digits_type_translation = false;
        }
        return general::SetError::kNone;
    }
    if (path == "learning.digits_type_translation") {
        if (!value.is_boolean()) return general::SetError::kWrongType;
        if (value.get<bool>() && !enabled(config, path, offers)) return general::SetError::kDisabled;
        config.digits_type_translation = value.get<bool>();
        return general::SetError::kNone;
    }
    if (path == "learning.translator_only") {
        if (!value.is_boolean()) return general::SetError::kWrongType;
        if (value.get<bool>() && !enabled(config, path, offers)) return general::SetError::kDisabled;
        config.mt_only = value.get<bool>();
        if (!config.mt_only) drop_unoffered_targets(config, offers);
        return general::SetError::kNone;
    }
    return general::SetError::kUnknownPath;
}

nlohmann::json target_options(const Config& config, const std::string& source, const Offers& offers) {
    nlohmann::json out = nlohmann::json::array();
    out.push_back({{"v", ""}, {"off", true}, {"offered", true}});
    for (const std::string& target : glossary_targets(source)) {
        const bool pack = installed(offers, source, target);
        const bool usable = offered(config, source, target, offers);
        // 2026-12-10: a paused translation plugin still offers its languages (the choice stays), marked
        // "(translation off)" while the switch on the Learning page is off; the built-in translator's
        // (learning.translator_only) the same.
        out.push_back({{"v", target},
                       {"installed", pack},
                       {"offered", usable},
                       {"byPlugin", !pack && plugin_offers(config, source, target, offers)},
                       {"translateOff", usable && !pack && !models::feature_on(config, models::Feature::kTranslate)}});
    }
    return out;
}

bool drop_unoffered_targets(Config& config, const Offers& offers) {
    bool changed = false;
    for (const char* source : kSources) {
        std::string& target = target_member(config, source);
        if (!target.empty() && !offered(config, source, target, offers)) {
            target.clear();
            changed = true;
        }
    }
    if (changed && shown_target(config, "zh", offers).empty() && shown_target(config, "en", offers).empty()) {
        config.digits_type_translation = false;
    }
    return changed;
}

}  // namespace learning
}  // namespace settings
}  // namespace cxxime
