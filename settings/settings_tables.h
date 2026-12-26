// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The settings of each page group as a table of JSON paths: the value, whether it can be changed now, and
// the checked set. The Settings window (web_api.h) and zhiyi-server use the same tables, so a value is
// checked in one place. What the rules need to know about this computer comes in as SettingsFacts; a
// table touches no window and starts no work.

#ifndef CXXIME_SETTINGS_SETTINGS_TABLES_H_
#define CXXIME_SETTINGS_SETTINGS_TABLES_H_

#include <functional>
#include <string>
#include <vector>

#include <json.hpp>

#include <cxxime/config.h>
#include <cxxime/punct_types.h>
#include <cxxime/scheme_package.h>

#include "learning_settings.h"
#include "models_settings.h"
#include "scheme_choices.h"
#include "settings_view_model.h"

namespace cxxime {
namespace settings {

// One page group's settings in config.view and config.set. A path belongs to one table.
struct SettingsTable {
    std::vector<std::string> paths;
    // When set, the paths for a config (the draft's), for paths that come and go with the settings
    // (issue #76: an imported table's); `paths` is then not used.
    std::function<std::vector<std::string>(const Config&)> paths_for;
    std::vector<std::string> paths_of(const Config& config) const { return paths_for ? paths_for(config) : paths; }
    std::function<nlohmann::json(const Config&, const std::string&)> value;
    std::function<bool(const Config&, const std::string&)> enabled;  // empty: always enabled
    bool enabled_in(const Config& config, const std::string& path) const { return !enabled || enabled(config, path); }
    // Sets the config when the value is good; else leaves it and says why.
    std::function<general::SetError(Config&, const std::string&, const nlohmann::json&)> set;
};

struct SettingsFacts {
    bool hant_ready = false;  // Traditional's data is installed (hant_ready of the dictionary manifest)
    std::function<std::vector<std::string>()> ui_languages;  // the codes of the data/ui.<code>.json files
    std::function<std::vector<schemes::Choice>(SchemeKind kind, const std::string& configured)> scheme_choices;
    std::function<const PunctMapping&()> punctuation_defaults;  // data/punctuation.json
    std::function<const models_page::ModelFacts&()> models = []() -> const models_page::ModelFacts& {
        static const models_page::ModelFacts nothing;
        return nothing;
    };
    learning::Offers translations;
};

SettingsTable general_table(const SettingsFacts& facts);      // general::paths()
SettingsTable basic_table();                                  // basic::paths()
SettingsTable punctuation_table(const SettingsFacts& facts);  // each language's punctuation, Traditional's preset
SettingsTable lists_table();                                  // lists::paths()
SettingsTable dictionary_table();                             // dictionary::paths()
SettingsTable input_table(const SettingsFacts& facts);        // input::paths()
SettingsTable switch_keys_table();                            // keys::paths()
SettingsTable learning_table(const SettingsFacts& facts);     // learning::paths()
SettingsTable model_rows_table(const SettingsFacts& facts);   // models_page::kRows, the Models page's
SettingsTable context_table();                                // models_page::kContexts
SettingsTable model_options_table(const SettingsFacts& facts);  // models_page::option_paths()
SettingsTable model_switches_table(const SettingsFacts& facts);  // models_page::switch_paths()

// All of the above.
std::vector<SettingsTable> settings_tables(const SettingsFacts& facts);
// The table that has `path` for `config`; nullptr: none.
const SettingsTable* table_of(const std::vector<SettingsTable>& tables, const Config& config, const std::string& path);

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_SETTINGS_TABLES_H_
