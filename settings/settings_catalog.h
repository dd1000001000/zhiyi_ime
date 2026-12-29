// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// data/settings_catalog.json: the settings an AI app may list, and mostly change, through zhiyi-mcp, with
// their page, texts and possible values. It says what can be asked for; whether a value is good is
// decided by the settings tables (settings_tables.h), as in the Settings window. Every value is text
// here: "true", "7", "horizontal", "n_l,z_zh".

#ifndef CXXIME_SETTINGS_SETTINGS_CATALOG_H_
#define CXXIME_SETTINGS_SETTINGS_CATALOG_H_

#include <map>
#include <string>
#include <utility>
#include <vector>

#include <json.hpp>

#include <cxxime/config.h>

#include "settings_tables.h"

namespace cxxime {
namespace settings {

enum class CatalogValues {
    kBool, kChoices, kRange, kMark, kMethods, kShuangpinSchemes, kAuxSchemes, kUiLanguages, kFuzzyPairs,
    kKey, kLanguages, kMethodList, kPlugins, kDevice
};

struct CatalogEntry {
    std::string path;  // "methods.*.*.fuzzy_pinyin": a * is a language or a method
    std::string page;  // an id of settings_pages.h
    std::string group, title, description;  // ui.*.json keys; group and description may be empty
    CatalogValues values = CatalogValues::kBool;
    std::vector<std::pair<std::string, std::string>> choices;  // the value, its ui.*.json key
    int min = 0, max = 0;
    bool many = false;     // several of the values, with commas
    std::string blank;     // how an empty stored value reads: "off", "cpu"
    std::string custom;    // ui.*.json key of the value "custom"; empty: it has none or it is a choice
    std::string needs;     // what must be so before it can be changed; "{m}": methods.<language>.<method>
    std::string language;  // "zh_hans", "en", "zh_hant": the language it is about when the path does not say
    std::string method;    // the mcp method that changes it; empty: listed, but only the user changes it
    std::string note;      // for the AI: when it may change it
    std::string keywords;
};

// A setting of Settings that these methods do not change.
struct CatalogOther {
    std::string path;  // the last character may be a *: anything after it
    std::string page;
    std::string change_with;  // the mcp method that does change it, if any
};

struct SettingsCatalog {
    std::vector<CatalogEntry> entries;
    std::vector<CatalogOther> others;

    const CatalogOther* find_other(const std::string& path) const;  // the first that matches; nullptr: none
};
bool parse_settings_catalog(const std::string& json, SettingsCatalog* catalog, std::string* error);
bool load_settings_catalog(const std::string& path, SettingsCatalog* catalog, std::string* error);

// One setting of a config: an entry with its * filled in.
struct CatalogItem {
    const CatalogEntry* entry = nullptr;
    std::string path;
    std::string language;  // whose setting it is; "" for all
    std::string method;    // the input method it is kept for; "" for none
    std::string needs;     // entry->needs with {m} filled in
};

// "imported_" and six hexadecimal digits for a name the user made (an imported table or scheme, a skin's
// folder): the same each time, and the name cannot be read from it.
std::string imported_alias(const std::string& id);
// An input method's id as AI apps see it: an imported one's alias, else the id.
std::string public_method(const std::string& method);
// An input method's name in ui.*.json ("input.m_shuangpin").
std::string method_text_key(const std::string& language, const std::string& method);

// The catalogue's settings for this computer.
class CatalogView {
public:
    // `missing`: Traditional's input methods whose files are not installed; they are left out.
    CatalogView(const SettingsCatalog& catalog, const SettingsFacts& facts, std::vector<std::string> missing);

    std::vector<CatalogItem> items(const Config& config) const;
    // A path of the settings tables, in the catalogue or not.
    bool known(const Config& config, const std::string& path) const { return table_of(tables_, config, path) != nullptr; }
    std::string value(const Config& config, const CatalogItem& item) const;
    bool enabled(const Config& config, const CatalogItem& item) const;
    // It has a value only the user can make, which could not be put back: only the user changes it.
    bool users_own(const Config& config, const CatalogItem& item) const;
    // The values it takes now; empty when they are not a list (then format() says how to write one).
    std::vector<std::string> allowed(const Config& config, const CatalogItem& item) const;
    std::string format(const Config& config, const CatalogItem& item) const;
    // The ui.*.json key of a value, "" when the value has no text of its own.
    std::string value_text_key(const Config& config, const CatalogItem& item, const std::string& value) const;
    // Sets it through the settings table; the config is unchanged when that says no.
    general::SetError set(Config& config, const CatalogItem& item, const std::string& value) const;

private:
    std::vector<schemes::Choice> scheme_choices(const Config& config, const CatalogItem& item) const;
    std::vector<std::string> methods_offered(const Config& config, const CatalogItem& item) const;
    std::vector<std::string> listed_methods(const Config& config, const CatalogItem& item) const;
    nlohmann::json stored(const Config& config, const CatalogItem& item) const;
    nlohmann::json with_hidden_methods(const Config& config, const CatalogItem& item, const std::vector<std::string>& names) const;
    // The value of the settings table for a text; null: no such value.
    nlohmann::json parse(const Config& config, const CatalogItem& item, const std::string& text) const;

    const SettingsCatalog& catalog_;
    std::vector<SettingsTable> tables_;
    SettingsFacts facts_;
    std::vector<std::string> missing_;
};

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_SETTINGS_CATALOG_H_
