// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "settings_tables.h"

#include <algorithm>
#include <utility>

#include <cxxime/input_methods.h>
#include <cxxime/punctuation.h>

#include "basic_view_model.h"
#include "dictionary_settings.h"
#include "input_view_model.h"
#include "lists_view_model.h"
#include "punctuation_table.h"

namespace cxxime {
namespace settings {
namespace {

constexpr char kHantPreset[] = "punctuation.zh_hant.preset";

// Each language's punctuation table (#62): its path, the language of a path.
std::string punctuation_path(Language language) {
    return language == Language::kHans ? "punctuation.keys" : "punctuation." + std::string(language_id(language)) + ".keys";
}

std::vector<std::string> punctuation_paths(bool hant) {
    std::vector<std::string> paths = {punctuation_path(Language::kHans), punctuation_path(Language::kEnglish)};
    if (hant) {
        paths.push_back(punctuation_path(Language::kHant));
        paths.push_back(kHantPreset);
    }
    return paths;
}

Language punctuation_language(const std::string& path) {
    if (path == punctuation_path(Language::kEnglish)) return Language::kEnglish;
    if (path == punctuation_path(Language::kHant)) return Language::kHant;
    return Language::kHans;
}

general::SetError punctuation_set(Config& config, Language language, const nlohmann::json& value) {
    punct::Keys keys;
    if (!punct::keys_from_json(value, &keys)) return general::SetError::kBadValue;
    punctuation_keys_for_edit(config, language) = std::move(keys);
    return general::SetError::kNone;
}

}  // namespace

SettingsTable general_table(const SettingsFacts& facts) {
    general::SetContext context;
    context.language_ok = [languages = facts.ui_languages](const std::string& code) {
        const std::vector<std::string> codes = languages();
        return std::find(codes.begin(), codes.end(), code) != codes.end();
    };
    SettingsTable table;
    table.paths = general::paths();
    table.value = [](const Config& config, const std::string& path) { return general::value(config, path); };
    table.enabled = [](const Config& config, const std::string& path) { return general::enabled(config, path); };
    table.set = [context](Config& config, const std::string& path, const nlohmann::json& value) {
        return general::set(config, path, value, context);
    };
    return table;
}

SettingsTable basic_table() {
    SettingsTable table;
    table.paths = basic::paths();
    table.value = [](const Config& config, const std::string& path) { return basic::value(config, path); };
    table.enabled = [](const Config& config, const std::string& path) { return basic::enabled(config, path); };
    table.set = [](Config& config, const std::string& path, const nlohmann::json& value) {
        return basic::set(config, path, value);
    };
    return table;
}

SettingsTable punctuation_table(const SettingsFacts& facts) {
    SettingsTable table;
    table.paths = punctuation_paths(facts.hant_ready);
    table.value = [defaults = facts.punctuation_defaults](const Config& config, const std::string& path) -> nlohmann::json {
        if (path == kHantPreset) return punct::hant_preset(defaults(), config.punctuation_hant);
        return punct::keys_json(punctuation_keys(config, punctuation_language(path)));
    };
    table.set = [defaults = facts.punctuation_defaults](Config& config, const std::string& path,
                                                        const nlohmann::json& value) {
        if (path != kHantPreset) return punctuation_set(config, punctuation_language(path), value);
        if (!value.is_string()) return general::SetError::kWrongType;
        punct::Keys keys = config.punctuation_hant;
        if (!punct::apply_hant_preset(defaults(), value.get<std::string>(), keys)) return general::SetError::kBadValue;
        config.punctuation_hant = std::move(keys);
        return general::SetError::kNone;
    };
    return table;
}

SettingsTable lists_table() {
    SettingsTable table;
    table.paths = lists::paths();
    table.value = [](const Config& config, const std::string& path) { return lists::value(config, path); };
    table.enabled = [](const Config& config, const std::string& path) { return lists::enabled(config, path); };
    table.set = [](Config& config, const std::string& path, const nlohmann::json& value) {
        return lists::set(config, path, value);
    };
    return table;
}

SettingsTable dictionary_table() {
    SettingsTable table;
    table.paths = dictionary::paths();
    table.value = [](const Config& config, const std::string& path) { return dictionary::value(config, path); };
    table.set = [](Config& config, const std::string& path, const nlohmann::json& value) {
        return dictionary::set(config, path, value);
    };
    return table;
}

SettingsTable input_table(const SettingsFacts& facts) {
    const bool hant = facts.hant_ready;
    input::SetContext context;
    context.hant_ready = hant;
    context.scheme_ok = [choices = facts.scheme_choices](SchemeKind kind, const std::string& value,
                                                         const std::string& configured) {
        return schemes::index_of(choices(kind, configured), value) >= 0;
    };
    SettingsTable table;
    table.paths_for = [hant](const Config& config) { return input::paths(config, hant); };
    table.value = [hant](const Config& config, const std::string& path) { return input::value(config, path, hant); };
    table.enabled = [](const Config& config, const std::string& path) { return input::enabled(config, path); };
    table.set = [context](Config& config, const std::string& path, const nlohmann::json& value) {
        return input::set(config, path, value, context);
    };
    return table;
}

SettingsTable switch_keys_table() {
    SettingsTable table;
    table.paths = keys::paths();
    table.value = [](const Config& config, const std::string& path) { return keys::value(config, path); };
    table.set = [](Config& config, const std::string& path, const nlohmann::json& value) {
        KeyChoice choice;
        if (!keys::choice_from_json(value, &choice)) return general::SetError::kBadValue;
        const int slot = keys::slot_of(path);
        if (keys::choose(config, slot, choice).outcome != keys::Outcome::kSet) return general::SetError::kBadValue;
        keys::set_choice(config, slot, choice);
        return general::SetError::kNone;
    };
    return table;
}

SettingsTable learning_table(const SettingsFacts& facts) {
    const learning::Offers& offers = facts.translations;
    SettingsTable table;
    table.paths = learning::paths();
    table.value = [offers](const Config& config, const std::string& path) { return learning::value(config, path, offers); };
    table.enabled = [offers](const Config& config, const std::string& path) { return learning::enabled(config, path, offers); };
    table.set = [offers](Config& config, const std::string& path, const nlohmann::json& value) {
        return learning::set(config, path, value, offers);
    };
    return table;
}

SettingsTable model_rows_table(const SettingsFacts& facts) {
    SettingsTable table;
    // Not 高级模型's rows: an AI app cannot choose those (web_api_models.cc has them for the window).
    for (int row = 0; row < models::kScenarioRows; ++row) table.paths.push_back(models_page::kRows[row].path);
    table.value = [](const Config& config, const std::string& path) -> nlohmann::json {
        const int row = models_page::row_of(path);
        return row < 0 ? nlohmann::json() : nlohmann::json(models_page::row_value(config, row));
    };
    table.set = [models = facts.models](Config& config, const std::string& path, const nlohmann::json& value) {
        const int row = models_page::row_of(path);
        if (row < 0) return general::SetError::kUnknownPath;
        if (!value.is_string()) return general::SetError::kWrongType;
        const std::string text = value.get<std::string>();
        if (!models_page::value_usable(models(), row, text)) return general::SetError::kBadValue;
        models_page::write_row(models(), config, row, text);
        return general::SetError::kNone;
    };
    return table;
}

SettingsTable context_table() {
    SettingsTable table;
    for (const models_page::ContextDef& context : models_page::kContexts) table.paths.push_back(context.path);
    table.value = [](const Config& config, const std::string& path) -> nlohmann::json {
        const models_page::ContextDef* context = models_page::find_context(path);
        return context ? nlohmann::json(models_page::context_value(config, *context)) : nlohmann::json();
    };
    table.enabled = &models_page::context_enabled;
    table.set = &models_page::set_context;
    return table;
}

SettingsTable model_options_table(const SettingsFacts& facts) {
    SettingsTable table;
    table.paths = models_page::option_paths();
    table.value = [models = facts.models](const Config& config, const std::string& path) {
        return models_page::option_value(models(), config, path);
    };
    table.enabled = [models = facts.models](const Config& config, const std::string& path) {
        return models_page::option_enabled(models(), config, path);
    };
    table.set = [models = facts.models](Config& config, const std::string& path, const nlohmann::json& value) {
        return models_page::set_option(models(), config, path, value);
    };
    return table;
}

SettingsTable model_switches_table(const SettingsFacts& facts) {
    SettingsTable table;
    table.paths = models_page::switch_paths();
    table.value = [](const Config& config, const std::string& path) -> nlohmann::json {
        return models::feature_on(config, models_page::feature_of(models_page::row_of_switch(path)));
    };
    table.enabled = [models = facts.models](const Config& config, const std::string& path) {
        return models_page::switch_enabled(models(), config, path);
    };
    table.set = [models = facts.models](Config& config, const std::string& path, const nlohmann::json& value) {
        return models_page::set_switch(models(), config, path, value);
    };
    return table;
}

std::vector<SettingsTable> settings_tables(const SettingsFacts& facts) {
    return {general_table(facts),    basic_table(),    punctuation_table(facts),   lists_table(),
            dictionary_table(),      input_table(facts), switch_keys_table(),      learning_table(facts),
            model_rows_table(facts), context_table(),  model_options_table(facts), model_switches_table(facts)};
}

const SettingsTable* table_of(const std::vector<SettingsTable>& tables, const Config& config, const std::string& path) {
    for (const SettingsTable& table : tables) {
        const std::vector<std::string> paths = table.paths_of(config);
        if (std::find(paths.begin(), paths.end(), path) != paths.end()) return &table;
    }
    return nullptr;
}

}  // namespace settings
}  // namespace cxxime
