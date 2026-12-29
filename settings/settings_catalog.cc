// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "settings_catalog.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <set>
#include <sstream>

#include <cxxime/input_methods.h>
#include <cxxime/utf8_path.h>

#include "basic_view_model.h"
#include "input_view_model.h"
#include "models_settings.h"

namespace cxxime {
namespace settings {
namespace {

constexpr char kNone[] = "none";  // no fuzzy pair
constexpr char kCustom[] = "custom";
constexpr int kMostListed = 20;  // of a range; a longer one is told as "from ... to ..."

const std::map<std::string, CatalogValues>& computed_values() {
    static const std::map<std::string, CatalogValues> names = {
        {"bool", CatalogValues::kBool},
        {"@mark", CatalogValues::kMark},
        {"@methods", CatalogValues::kMethods},
        {"@shuangpin_schemes", CatalogValues::kShuangpinSchemes},
        {"@aux_schemes", CatalogValues::kAuxSchemes},
        {"@ui_languages", CatalogValues::kUiLanguages},
        {"@fuzzy_pairs", CatalogValues::kFuzzyPairs},
        {"@key", CatalogValues::kKey},
        {"@languages", CatalogValues::kLanguages},
        {"@method_list", CatalogValues::kMethodList},
        {"@plugins", CatalogValues::kPlugins},
        {"@device", CatalogValues::kDevice},
    };
    return names;
}

CatalogEntry read_entry(const nlohmann::json& j, const nlohmann::json& notes) {
    CatalogEntry entry;
    entry.path = j.at("path").get<std::string>();
    entry.page = j.at("page").get<std::string>();
    entry.title = j.at("title").get<std::string>();
    entry.method = j.value("ai", "");
    if (j.contains("note")) entry.note = notes.at(j["note"].get<std::string>()).get<std::string>();
    entry.group = j.value("group", "");
    entry.description = j.value("description", "");
    entry.blank = j.value("blank", "");
    entry.custom = j.value("custom", "");
    entry.needs = j.value("needs", "");
    entry.language = j.value("language", "");
    entry.keywords = j.value("keywords", "");
    entry.many = j.value("many", false);
    const auto read_choices = [&](const nlohmann::json& choices) {
        for (const auto& choice : choices) {
            entry.choices.emplace_back(choice.at(0).get<std::string>(), choice.at(1).get<std::string>());
        }
    };
    const nlohmann::json& values = j.at("values");
    if (values.is_string()) {
        entry.values = computed_values().at(values.get<std::string>());
        if (j.contains("choices")) read_choices(j["choices"]);
    } else if (values.is_object()) {
        entry.values = CatalogValues::kRange;
        entry.min = values.at("min").get<int>();
        entry.max = values.at("max").get<int>();
    } else {
        read_choices(values);
        entry.values = CatalogValues::kChoices;
    }
    return entry;
}

std::vector<std::string> split(const std::string& text, char separator) {
    std::vector<std::string> parts;
    std::istringstream stream(text);
    for (std::string part; std::getline(stream, part, separator);) parts.push_back(part);
    return parts;
}

std::string join(const std::vector<std::string>& parts) {
    std::string text;
    for (const std::string& part : parts) text += (text.empty() ? "" : ",") + part;
    return text;
}

std::string replace_all(std::string text, const std::string& from, const std::string& to) {
    for (std::size_t at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size()) {
        text.replace(at, from.size(), to);
    }
    return text;
}

bool contains(const std::vector<std::string>& list, const std::string& item) {
    return std::find(list.begin(), list.end(), item) != list.end();
}

// "table:*" or "*" against "table:quick3".
bool matches(const std::string& pattern, const std::string& text) {
    if (pattern.empty() || pattern.back() != '*') return pattern == text;
    return text.compare(0, pattern.size() - 1, pattern, 0, pattern.size() - 1) == 0;
}

bool imported_table_method(const std::string& method) {
    const std::string_view id = table_id_of(method);
    return !id.empty() && !is_builtin_table_id(id);
}

std::vector<std::string> all_fuzzy_pairs() {
    return fuzzy_group_names(0xFFFF).get<std::vector<std::string>>();
}

// A scheme's value as AI apps see it.
std::string public_scheme(const schemes::Choice& choice) {
    return choice.imported || choice.missing ? imported_alias(choice.ref) : choice.ref;
}

}  // namespace

const CatalogOther* SettingsCatalog::find_other(const std::string& path) const {
    for (const CatalogOther& other : others) {
        if (matches(other.path, path)) return &other;
    }
    return nullptr;
}

bool parse_settings_catalog(const std::string& json, SettingsCatalog* catalog, std::string* error) {
    try {
        const nlohmann::json root = nlohmann::json::parse(json);
        SettingsCatalog read;
        const nlohmann::json notes = root.value("notes", nlohmann::json::object());
        for (const auto& item : root.at("settings")) read.entries.push_back(read_entry(item, notes));
        for (const auto& item : root.at("others")) {
            read.others.push_back({item.at("path").get<std::string>(), item.at("page").get<std::string>(),
                                   item.value("change_with", "")});
        }
        *catalog = std::move(read);
        return true;
    } catch (const std::exception& e) {
        *error = e.what();
        return false;
    }
}

bool load_settings_catalog(const std::string& path, SettingsCatalog* catalog, std::string* error) {
    std::string text;
    if (!read_text_file_utf8(path, &text)) {
        *error = "cannot read it";
        return false;
    }
    return parse_settings_catalog(text, catalog, error);
}

std::string imported_alias(const std::string& id) {
    std::uint32_t hash = 2166136261u;  // FNV-1a
    for (const unsigned char c : id) hash = (hash ^ c) * 16777619u;
    char text[32] = {};
    std::snprintf(text, sizeof(text), "imported_%06x", static_cast<unsigned int>((hash >> 24 ^ hash) & 0xFFFFFFu));
    return text;
}

std::string public_method(const std::string& method) {
    return imported_table_method(method) ? imported_alias(method) : method;
}

std::string method_text_key(const std::string& language, const std::string& method) {
    static const std::map<std::string, std::string> tables = {{"table:cangjie5", "input.m_cangjie5"},
                                                              {"table:cangjie3", "input.m_cangjie3"},
                                                              {"table:quick3", "input.m_quick3"},
                                                              {"table:array30", "input.m_array30"}};
    if (imported_table_method(method)) return "mcp.imported_table";
    const auto table = tables.find(method);
    if (table != tables.end()) return table->second;
    if (language == "zh_hant" && method == "full") return "input.m_pinyin";
    if (language == "zh_hant" && method == "wubi") return "input.m_wubi_hant";
    return "input.m_" + method;
}

CatalogView::CatalogView(const SettingsCatalog& catalog, const SettingsFacts& facts, std::vector<std::string> missing)
    : catalog_(catalog), tables_(settings_tables(facts)), facts_(facts), missing_(std::move(missing)) {}

std::vector<CatalogItem> CatalogView::items(const Config& config) const {
    std::set<std::string> known;
    for (const SettingsTable& table : tables_) {
        for (std::string& path : table.paths_of(config)) known.insert(std::move(path));
    }
    std::vector<CatalogItem> out;
    std::vector<const CatalogEntry*> per_method;
    for (const CatalogEntry& entry : catalog_.entries) {
        if (entry.path.find('*') != std::string::npos) {
            per_method.push_back(&entry);
        } else if (known.count(entry.path)) {
            out.push_back({&entry, entry.path, entry.language, "", entry.needs});
        }
    }
    for (const Language language : input::shown_languages(facts_.hant_ready)) {
        const std::string l(language_id(language));
        for (const std::string& method : input::methods_of(config, language)) {
            if (imported_table_method(method) || (language == Language::kHant && contains(missing_, method))) continue;
            const std::string prefix = "methods." + l + "." + method;
            for (const CatalogEntry* entry : per_method) {
                const std::vector<std::string> parts = split(entry->path, '.');  // methods, language, method, field
                const std::string path = prefix + "." + parts[3];
                if (matches(parts[2], method) && known.count(path)) {
                    out.push_back({entry, path, l, method, replace_all(entry->needs, "{m}", prefix)});
                }
            }
        }
    }
    return out;
}

nlohmann::json CatalogView::stored(const Config& config, const CatalogItem& item) const {
    const SettingsTable* table = table_of(tables_, config, item.path);
    return table ? table->value(config, item.path) : nlohmann::json();
}

bool CatalogView::enabled(const Config& config, const CatalogItem& item) const {
    const SettingsTable* table = table_of(tables_, config, item.path);
    return table && table->enabled_in(config, item.path);
}

bool CatalogView::users_own(const Config& config, const CatalogItem& item) const {
    return !item.entry->custom.empty() && value(config, item) == kCustom;
}

std::vector<schemes::Choice> CatalogView::scheme_choices(const Config& config, const CatalogItem& item) const {
    const SchemeKind kind =
        item.entry->values == CatalogValues::kShuangpinSchemes ? SchemeKind::kShuangpin : SchemeKind::kAuxCode;
    return facts_.scheme_choices(kind, stored(config, item).get<std::string>());
}

// The methods the language can use, by their own ids.
std::vector<std::string> CatalogView::methods_offered(const Config& config, const CatalogItem& item) const {
    const Language language = *parse_language_id(item.language);
    std::vector<std::string> methods;
    for (const std::string& method : input::methods_of(config, language)) {
        // Simplified cannot use an imported table (input_view_model.cc set_current).
        if (language == Language::kHans && imported_table_method(method)) continue;
        if (language == Language::kHant && contains(missing_, method)) continue;
        methods.push_back(method);
    }
    return methods;
}

// The methods in the lists of the language's input methods, by their own ids: those the user sees.
std::vector<std::string> CatalogView::listed_methods(const Config& config, const CatalogItem& item) const {
    const Language language = *parse_language_id(item.language);
    std::vector<std::string> methods = input::methods_of(config, language);
    if (language == Language::kHant) {
        methods.erase(std::remove_if(methods.begin(), methods.end(), [&](const std::string& m) { return contains(missing_, m); }),
                      methods.end());
    }
    return methods;
}

std::string CatalogView::value(const Config& config, const CatalogItem& item) const {
    const nlohmann::json value = stored(config, item);
    switch (item.entry->values) {
    case CatalogValues::kKey:
        return key_choice_name(keys::choice_of(config, keys::slot_of(item.path)));
    case CatalogValues::kMethodList: {
        const std::vector<std::string> listed = listed_methods(config, item);
        std::vector<std::string> methods;
        for (const auto& method : value) {
            if (contains(listed, method)) methods.push_back(public_method(method));
        }
        return methods.empty() ? kNone : join(methods);
    }
    case CatalogValues::kFuzzyPairs: {
        const std::string names = join(
            fuzzy_group_names(static_cast<std::uint16_t>(value.get<int>())).get<std::vector<std::string>>());
        return names.empty() ? kNone : names;
    }
    case CatalogValues::kMethods:
        return public_method(value.get<std::string>());
    case CatalogValues::kShuangpinSchemes:
    case CatalogValues::kAuxSchemes:
        for (const schemes::Choice& choice : scheme_choices(config, item)) {
            if (value == choice.ref) return public_scheme(choice);
        }
        return imported_alias(value.get<std::string>());
    default:
        break;
    }
    if (value.is_array()) {
        const std::string list = join(value.get<std::vector<std::string>>());
        return list.empty() ? kNone : list;
    }
    if (value == "") return item.entry->blank;
    return value.is_string() ? value.get<std::string>() : value.dump();
}

std::vector<std::string> CatalogView::allowed(const Config& config, const CatalogItem& item) const {
    const CatalogEntry& entry = *item.entry;
    std::vector<std::string> out;
    if (entry.many) return out;
    switch (entry.values) {
    case CatalogValues::kBool:
        return {"true", "false"};
    case CatalogValues::kChoices: {
        const std::string now = value(config, item);
        for (const auto& [choice, text_key] : entry.choices) {
            // Left out when it cannot be chosen now: the selection keys "custom" before the user has
            // set any, the gather key the lead key has.
            Config copy = config;
            if (choice == now || set(copy, item, choice) != general::SetError::kBadValue) out.push_back(choice);
        }
        return out;
    }
    case CatalogValues::kRange:
        if (entry.max - entry.min >= kMostListed) return out;
        for (int i = entry.min; i <= entry.max; ++i) out.push_back(std::to_string(i));
        return out;
    case CatalogValues::kMethods:
        for (const std::string& method : methods_offered(config, item)) out.push_back(public_method(method));
        return out;
    case CatalogValues::kShuangpinSchemes:
    case CatalogValues::kAuxSchemes:
        for (const schemes::Choice& choice : scheme_choices(config, item)) {
            if (!choice.missing) out.push_back(public_scheme(choice));
        }
        return out;
    case CatalogValues::kUiLanguages:
        out = facts_.ui_languages();
        out.insert(out.begin(), "auto");
        return out;
    case CatalogValues::kPlugins: {
        const models_page::ModelFacts& facts = facts_.models();
        const int row = models_page::row_of(item.path);
        for (const auto& [choice, text_key] : entry.choices) {
            if (models_page::value_usable(facts, row, choice == entry.blank ? "" : choice)) out.push_back(choice);
        }
        for (const models_page::PluginInfo& plugin : facts.plugins) {
            const bool confirmed = plugin.confirmed && (row != models::kVoiceRow || plugin.voice_confirmed);
            if (confirmed && models_page::plugin_offers(facts, row, plugin.id)) out.push_back(plugin.id);
        }
        return out;
    }
    case CatalogValues::kDevice:
        out = item.path == "voice.device" ? models_page::voice_devices(facts_.models())
                                          : models_page::translator_devices(facts_.models());
        std::replace(out.begin(), out.end(), std::string(), entry.blank);
        return out;
    case CatalogValues::kMark:
    case CatalogValues::kFuzzyPairs:
    case CatalogValues::kKey:
    case CatalogValues::kLanguages:
    case CatalogValues::kMethodList:
        break;
    }
    return out;
}

std::string CatalogView::format(const Config& config, const CatalogItem& item) const {
    const CatalogEntry& entry = *item.entry;
    const std::string some = "one or more of these, with commas between them: ";
    std::vector<std::string> values;
    switch (entry.values) {
    case CatalogValues::kMark:
        return "one ASCII punctuation mark, e.g. ` or ;";
    case CatalogValues::kRange:
        return "a whole number from " + std::to_string(entry.min) + " to " + std::to_string(entry.max);
    case CatalogValues::kKey:
        return "keys pressed together: Ctrl or Alt or both, Shift too if wanted, with a letter, a digit, Space or one of "
               "` - = [ ] \\ ; ' , . /, e.g. Ctrl+Shift+P; or Shift+Space; or F1 to F11, with or without Ctrl, Alt and Shift "
               "(not F12: Windows keeps it for debuggers); or one pressed alone: Shift, Ctrl or Alt, or only one side of it, "
               "e.g. Left Shift or Right Alt; or none";
    case CatalogValues::kFuzzyPairs:
        return some + join(all_fuzzy_pairs()) + "; none only while fuzzy_pinyin is false";
    case CatalogValues::kLanguages:
        for (const Language language : input::shown_languages(facts_.hant_ready)) values.emplace_back(language_id(language));
        break;
    case CatalogValues::kMethodList:
        for (const std::string& method : listed_methods(config, item)) values.push_back(public_method(method));
        break;
    default:
        if (!entry.many) return {};
        for (const auto& [value, text_key] : entry.choices) values.push_back(value);
        return some + join(values) + "; or none";
    }
    const bool order = item.path.size() > 6 && item.path.compare(item.path.size() - 6, 6, ".order") == 0;
    return (order ? "all of these in the order wanted, with commas between them: " : some) + join(values);
}

std::string CatalogView::value_text_key(const Config& config, const CatalogItem& item, const std::string& value) const {
    for (const auto& [choice, text_key] : item.entry->choices) {
        if (choice == value) return text_key;
    }
    if (value == kNone) return "mcp.none";
    if (value == kCustom) return item.entry->custom;
    switch (item.entry->values) {
    case CatalogValues::kBool:
        return value == "true" ? "mcp.on" : "mcp.off";
    case CatalogValues::kMethods:
        for (const std::string& method : methods_offered(config, item)) {
            if (public_method(method) == value) return method_text_key(item.language, method);
        }
        return value.rfind("imported_", 0) == 0 ? "mcp.imported_table" : "";
    case CatalogValues::kShuangpinSchemes:
    case CatalogValues::kAuxSchemes:
        for (const schemes::Choice& choice : scheme_choices(config, item)) {
            if (public_scheme(choice) == value && !choice.label_key.empty()) return choice.label_key;
        }
        return value.rfind("imported_", 0) == 0 ? "mcp.imported_scheme" : "";
    case CatalogValues::kMethodList:
        for (const std::string& method : listed_methods(config, item)) {
            if (public_method(method) == value) return method_text_key(item.language, method);
        }
        return value.rfind("imported_", 0) == 0 ? "mcp.imported_table" : "";
    case CatalogValues::kLanguages:
        return "input.lang_" + value;
    case CatalogValues::kUiLanguages:
        return value == "auto" ? "general.follow_system" : "";
    default:
        return {};
    }
}

// The list asked for, by the methods' own ids; the ones the user does not see keep their places. null: a
// method that is not there.
nlohmann::json CatalogView::with_hidden_methods(const Config& config, const CatalogItem& item,
                                                const std::vector<std::string>& names) const {
    const std::vector<std::string> listed = listed_methods(config, item);
    std::vector<std::string> methods;
    for (const std::string& name : names) {
        const auto found = std::find_if(listed.begin(), listed.end(), [&](const std::string& m) { return public_method(m) == name; });
        if (found == listed.end()) return nullptr;
        methods.push_back(*found);
    }
    if (methods.empty()) return nullptr;
    const nlohmann::json now = stored(config, item);
    for (std::size_t i = 0; i < now.size(); ++i) {
        const std::string method = now[i].get<std::string>();
        if (!contains(listed, method)) methods.insert(methods.begin() + std::min(i, methods.size()), method);
    }
    return methods;
}

nlohmann::json CatalogView::parse(const Config& config, const CatalogItem& item, const std::string& text) const {
    switch (item.entry->values) {
    case CatalogValues::kMethods:
        for (const std::string& method : methods_offered(config, item)) {
            if (public_method(method) == text) return method;
        }
        return nullptr;
    case CatalogValues::kShuangpinSchemes:
    case CatalogValues::kAuxSchemes:
        for (const schemes::Choice& choice : scheme_choices(config, item)) {
            if (public_scheme(choice) == text) return choice.ref;
        }
        return nullptr;
    default:
        break;
    }
    if (!item.entry->blank.empty()) {
        if (text == item.entry->blank) return "";
        if (text.empty()) return nullptr;
    }
    std::vector<std::string> list;
    if (item.entry->many && text != kNone) {
        for (std::string part : split(text, ',')) {
            part.erase(0, part.find_first_not_of(' '));
            part.erase(part.find_last_not_of(' ') + 1);
            if (item.entry->values == CatalogValues::kFuzzyPairs && !contains(all_fuzzy_pairs(), part)) return nullptr;
            list.push_back(part);
        }
        if (list.empty()) return nullptr;
    }
    if (item.entry->values == CatalogValues::kFuzzyPairs) return static_cast<int>(fuzzy_groups_of(list));
    if (item.entry->values == CatalogValues::kMethodList) return with_hidden_methods(config, item, list);
    if (item.entry->many) return list;
    // As the setting is stored.
    const nlohmann::json now = stored(config, item);
    if (now.is_string()) return text;
    if (now.is_boolean()) return text == "true" ? nlohmann::json(true) : text == "false" ? nlohmann::json(false) : nlohmann::json();
    const bool number = !text.empty() && text.size() <= 6 && text.find_first_not_of("0123456789") == std::string::npos;
    return number && std::to_string(std::stoi(text)) == text ? nlohmann::json(std::stoi(text)) : nlohmann::json();
}

general::SetError CatalogView::set(Config& config, const CatalogItem& item, const std::string& value) const {
    const SettingsTable* table = table_of(tables_, config, item.path);
    if (!table) return general::SetError::kUnknownPath;
    if (item.entry->values == CatalogValues::kKey) {
        KeyChoice choice;
        if (!parse_key_choice(value, &choice)) return general::SetError::kBadValue;
        const keys::KeysProblem problem = keys::set_choices(config, {{keys::slot_of(item.path), choice}});
        return problem.kind == keys::KeysProblem::Kind::kNone ? general::SetError::kNone : general::SetError::kBadValue;
    }
    const nlohmann::json parsed = parse(config, item, value);
    if (parsed.is_null()) return general::SetError::kBadValue;
    if (item.entry->values == CatalogValues::kFuzzyPairs && parsed == 0) {
        // Settings never writes an empty list. It is only an old value put back, with fuzzy pinyin off.
        if (enabled(config, item)) return general::SetError::kBadValue;
        InputMethodsConfig& methods = config.input_methods;
        (item.language == "zh_hant" ? methods.hant_pinyin : methods.hans_pinyin)[item.method].fuzzy_groups = 0;
        methods.in_user_file = true;
        flat_from_input_methods(config);
        return general::SetError::kNone;
    }
    return table->set(config, item.path, parsed);
}

}  // namespace settings
}  // namespace cxxime
