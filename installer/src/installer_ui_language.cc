// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/installer_ui_language.h>

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <vector>

#include <json.hpp>

#include <cxxime/ui_language.h>

namespace cxxime {
namespace installer {

namespace {

constexpr char kAuto[] = "auto";

bool read_config(const std::wstring& path, nlohmann::json* config, bool* missing) {
    *missing = false;
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        const DWORD attributes = GetFileAttributesW(path.c_str());
        *missing = attributes == INVALID_FILE_ATTRIBUTES &&
                   (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND);
        if (*missing) *config = nlohmann::json::object();
        return *missing;
    }
    const std::string contents((std::istreambuf_iterator<char>(file)),
                               std::istreambuf_iterator<char>());
    if (contents.find_first_not_of(" \t\r\n") == std::string::npos) {
        *missing = true;
        *config = nlohmann::json::object();
        return true;
    }
    *config = nlohmann::json::parse(contents, nullptr, false);
    return !config->is_discarded() && config->is_object();
}

std::string language_of(const nlohmann::json& config) {
    if (config.contains("ui") && config["ui"].is_object() && config["ui"].contains("language") &&
        config["ui"]["language"].is_string()) {
        const std::string value = config["ui"]["language"].get<std::string>();
        return value.empty() ? kAuto : value;
    }
    return kAuto;
}

bool write_config(const std::wstring& path, const nlohmann::json& config) {
    // %USERPROFILE%\zhiyi may not exist yet on a first install.
    const size_t slash = path.find_last_of(L"\\/");
    if (slash != std::wstring::npos) CreateDirectoryW(path.substr(0, slash).c_str(), nullptr);
    const std::wstring temp = path + L".installer.tmp";
    {
        std::ofstream file(temp, std::ios::binary | std::ios::trunc);
        if (!file) return false;
        file << config.dump(4) << "\n";
        if (!file.flush()) {
            file.close();
            DeleteFileW(temp.c_str());
            return false;
        }
    }
    if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str());
        return false;
    }
    return true;
}

std::string narrow(const wchar_t* text) {
    std::string out;
    for (const wchar_t* p = text; p && *p; ++p) out += *p < 0x80 ? static_cast<char>(*p) : '?';
    return out;
}

}  // namespace

std::string ui_language_for_langid(unsigned short langid) {
    if (PRIMARYLANGID(langid) != LANG_CHINESE) return "en-US";
    switch (SUBLANGID(langid)) {
        case SUBLANG_CHINESE_TRADITIONAL:  // zh-TW 0x0404
        case SUBLANG_CHINESE_HONGKONG:     // zh-HK 0x0C04
        case SUBLANG_CHINESE_MACAU:        // zh-MO 0x1404
            return "zh-TW";
        default:
            return langid == 0x7C04 ? "zh-TW" : "zh-CN";  // 0x7C04: zh-Hant
    }
}

std::string installer_language(const std::string& ui_language, const std::string& system_code) {
    if (ui_language.rfind("en", 0) == 0) return "en-US";
    const std::string table = ui_table_for_locale(ui_language);  // as the settings app reads it
    return table == "zh-CN" || table == "zh-TW" ? table : system_code;
}

std::string read_ui_language(const std::wstring& user_config_path) {
    nlohmann::json config;
    bool missing = false;
    if (!read_config(user_config_path, &config, &missing)) return {};
    return language_of(config);
}

std::optional<bool> saved_hant_input(const std::wstring& user_config_path) {
    nlohmann::json config;
    bool missing = false;
    if (user_config_path.empty() || !read_config(user_config_path, &config, &missing) || missing)
        return std::nullopt;
    const auto languages = config.find("languages");
    if (languages == config.end()) return false;
    if (!languages->is_object()) return std::nullopt;
    const auto cycle = languages->find("cycle");
    if (cycle == languages->end()) return false;
    if (!cycle->is_array()) return std::nullopt;
    return std::find(cycle->begin(), cycle->end(), "zh_hant") != cycle->end();
}

bool write_ui_language(const std::wstring& user_config_path, const std::string& code,
                       const std::string& system_code) {
    nlohmann::json config;
    bool missing = false;
    if (!read_config(user_config_path, &config, &missing)) return false;
    const std::string current = language_of(config);
    if (current == code || (current == kAuto && code == system_code)) return true;
    if (!config.contains("ui") || !config["ui"].is_object()) config["ui"] = nlohmann::json::object();
    config["ui"]["language"] = code;
    return write_config(user_config_path, config);
}

namespace {

std::string privacy_answer(const nlohmann::json& config, const char* key) {
    if (config.contains("privacy") && config["privacy"].is_object() &&
        config["privacy"].contains(key) && config["privacy"][key].is_boolean()) {
        return config["privacy"][key].get<bool>() ? "on" : "off";
    }
    return "unset";
}

}  // namespace

PrivacyAnswers read_privacy(const std::wstring& user_config_path) {
    nlohmann::json config;
    bool missing = false;
    if (!read_config(user_config_path, &config, &missing)) return {};
    return {privacy_answer(config, "experience_program"), privacy_answer(config, "collect_input")};
}

bool write_privacy(const std::wstring& user_config_path, bool join, bool collect_input) {
    nlohmann::json config;
    bool missing = false;
    if (!read_config(user_config_path, &config, &missing)) return false;
    collect_input = collect_input && join;
    bool changed = false;
    for (const auto& [key, value] : {std::pair{"experience_program", join},
                                     std::pair{"collect_input", collect_input}}) {
        const std::string current = privacy_answer(config, key);
        if (current == (value ? "on" : "off") || (!value && current == "unset")) continue;
        if (!config.contains("privacy") || !config["privacy"].is_object()) {
            config["privacy"] = nlohmann::json::object();
        }
        config["privacy"][key] = value;
        changed = true;
    }
    return !changed || write_config(user_config_path, config);
}

int get_privacy_command(const wchar_t* user_config_path) {
    const PrivacyAnswers answers = read_privacy(user_config_path);
    if (answers.experience_program.empty()) return 1;
    std::fputs((answers.experience_program + " " + answers.collect_input).c_str(), stdout);
    return 0;
}

int set_privacy_command(const wchar_t* user_config_path, const wchar_t* join,
                        const wchar_t* collect_input) {
    const std::string program = narrow(join);
    const std::string input = narrow(collect_input);
    for (const std::string& answer : {program, input}) {
        if (answer != "on" && answer != "off") return 64;
    }
    return write_privacy(user_config_path, program == "on", input == "on") ? 0 : 1;
}

std::string read_profile_stats(const std::wstring& user_config_path) {
    nlohmann::json config;
    bool missing = false;
    if (!read_config(user_config_path, &config, &missing)) return {};
    if (config.contains("profile") && config["profile"].is_object() &&
        config["profile"].contains("enabled") && config["profile"]["enabled"].is_boolean()) {
        return config["profile"]["enabled"].get<bool>() ? "on" : "off";
    }
    return "unset";
}

bool write_profile_stats(const std::wstring& user_config_path, bool on) {
    const std::string current = read_profile_stats(user_config_path);
    if (current.empty()) return false;
    if (current == (on ? "on" : "off") || (on && current == "unset")) return true;
    nlohmann::json config;
    bool missing = false;
    if (!read_config(user_config_path, &config, &missing)) return false;
    if (!config.contains("profile") || !config["profile"].is_object()) {
        config["profile"] = nlohmann::json::object();
    }
    config["profile"]["enabled"] = on;
    return write_config(user_config_path, config);
}

int get_profile_command(const wchar_t* user_config_path) {
    const std::string answer = read_profile_stats(user_config_path);
    if (answer.empty()) return 1;
    std::fputs(answer.c_str(), stdout);
    return 0;
}

int set_profile_command(const wchar_t* user_config_path, const wchar_t* on) {
    const std::string answer = narrow(on);
    if (answer != "on" && answer != "off") return 64;
    return write_profile_stats(user_config_path, answer == "on") ? 0 : 1;
}

int get_installer_language_command(const wchar_t* user_config_path) {
    const std::string system = ui_language_for_langid(GetUserDefaultUILanguage());
    std::fputs(installer_language(read_ui_language(user_config_path), system).c_str(), stdout);
    return 0;
}

int set_ui_language_command(const wchar_t* user_config_path, const wchar_t* code) {
    const std::string language = narrow(code);
    if (language != "zh-CN" && language != "zh-TW" && language != "en-US") return 64;
    const std::string system = ui_language_for_langid(GetUserDefaultUILanguage());
    return write_ui_language(user_config_path, language, system) ? 0 : 1;
}

std::string auto_variant_for(const std::string& region, unsigned short langid) {
    if (region == "TW") return "tw";
    if (region == "HK" || region == "MO") return "hk";
    if (langid == 0x0404) return "tw";
    if (langid == 0x0C04 || langid == 0x1404) return "hk";
    return "generic";
}

std::string language_defaults(const std::string& installer_language, const std::string& region,
                              unsigned short langid) {
    return std::string(installer_language == "zh-TW" ? "hant " : "hans ") +
           auto_variant_for(region, langid);
}

namespace {

// The user's Windows region as an ISO 3166 code ("TW"), empty when unknown.
std::string windows_region() {
    const GEOID geo = GetUserGeoID(GEOCLASS_NATION);
    if (geo == GEOID_NOT_AVAILABLE) return {};
    wchar_t code[8] = {};
    if (GetGeoInfoW(geo, GEO_ISO2, code, 8, 0) <= 0) return {};
    return narrow(code);
}

}  // namespace

int get_language_defaults_command(const wchar_t* installer_language) {
    const std::string defaults =
        language_defaults(narrow(installer_language), windows_region(), GetUserDefaultUILanguage());
    std::fputs(defaults.c_str(), stdout);
    return 0;
}

namespace {

// The orders of the settings' lists (engine/include/cxxime/input_methods.h): Simplified's is
// today's Ctrl+Space order. Traditional's built-in tables are not on the page (issue #76 S11).
const std::vector<std::string> kLanguageOrder = {"zh_hans", "en", "zh_hant"};
const std::vector<std::string> kHansMethods = {"full", "wubi", "shuangpin"};
const std::vector<std::string> kEnMethods = {"words", "letters"};
const std::vector<std::string> kHantMethods = {"full", "shuangpin", "zhuyin", "jyutping"};
// The built-in shuangpin schemes (data/schemes/shuangpin/); the first is the default.
const std::vector<std::string> kShuangpinSchemes = {
    "xiaohe_shuangpin", "microsoft_shuangpin", "ziranma_shuangpin",
    "sogou_shuangpin",  "shoudao_shuangpin",   "abc_shuangpin"};
const std::vector<std::string> kVariants = {"generic", "tw", "hk"};
const std::vector<std::string> kZhuyinLayouts = {"dachen", "eten", "eten26", "hsu", "ibm", "pinyin"};

// Fuzzy pair groups as settings/fuzzy_regions.h builds them.
const std::vector<std::string> kRetroflexPairs = {"z_zh", "c_ch", "s_sh"};
const std::vector<std::string> kNasalPairs = {"en_eng", "in_ing"};

bool contains(const std::vector<std::string>& ids, const std::string& id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

// "a,b" -> {a, b}; "-" -> {}. False for an unknown or repeated id.
bool parse_ids(const std::string& list, const std::vector<std::string>& known,
               std::vector<std::string>* ids) {
    ids->clear();
    if (list == "-") return true;
    size_t start = 0;
    while (true) {
        const size_t comma = list.find(',', start);
        const std::string id = list.substr(start, comma == std::string::npos ? comma : comma - start);
        if (!contains(known, id) || contains(*ids, id)) return false;
        ids->push_back(id);
        if (comma == std::string::npos) return true;
        start = comma + 1;
    }
}

// The ticked ones in the list's order.
nlohmann::json ticked_in_order(const std::vector<std::string>& order,
                               const std::vector<std::string>& ticked) {
    nlohmann::json ids = nlohmann::json::array();
    for (const std::string& id : order) {
        if (contains(ticked, id)) ids.push_back(id);
    }
    return ids;
}

nlohmann::json method_list(const std::vector<std::string>& order,
                           const std::vector<std::string>& ticked) {
    return {{"order", order}, {"methods", ticked_in_order(order, ticked)}};
}

nlohmann::json& object_member(nlohmann::json& parent, const char* key) {
    if (!parent.contains(key) || !parent[key].is_object()) parent[key] = nlohmann::json::object();
    return parent[key];
}

nlohmann::json& method_settings(nlohmann::json& config, const char* language, const char* method) {
    return object_member(object_member(object_member(config, "methods"), language), method);
}

// Traditional's "curly" preset (engine apply_hant_punctuation_preset): Simplified's values of
// " ' [ ] { } over Traditional's 「」『』, half width and full width.
nlohmann::json curly_hant_punctuation() {
    return nlohmann::json::array({
        {{"key", "\""}, {"half", {"\xE2\x80\x9C", "\xE2\x80\x9D"}}, {"full", "\xEF\xBC\x82"}},  // “ ” ＂
        {{"key", "'"}, {"half", {"\xE2\x80\x98", "\xE2\x80\x99"}}, {"full", "\xEF\xBC\x87"}},   // ‘ ’ ＇
        {{"key", "["}, {"half", "\xE3\x80\x90"}, {"full", "\xEF\xBC\xBB"}},                     // 【 ［
        {{"key", "]"}, {"half", "\xE3\x80\x91"}, {"full", "\xEF\xBC\xBD"}},                     // 】 ］
        {{"key", "{"}, {"half", "{"}, {"full", "\xEF\xBD\x9B"}},                                 // { ｛
        {{"key", "}"}, {"half", "}"}, {"full", "\xEF\xBD\x9D"}},                                 // } ｝
    });
}

// The languages and methods the command was given.
struct LanguageChoice {
    std::vector<std::string> cycle;
    std::vector<std::string> hans;
    std::vector<std::string> en;
    std::vector<std::string> hant;
    bool has_hant = false;  // the Traditional methods argument was given

    bool ticked(const char* language, const char* method) const {
        if (!contains(cycle, language)) return false;
        const std::string lang = language;
        const auto& methods = lang == "zh_hans" ? hans : lang == "en" ? en : hant;
        return method == nullptr || contains(methods, method);
    }
};

// One key=value argument: checked against `choice` and applied to `config`. False for an unknown
// key or value, or a language or method not ticked.
bool apply_setting(const LanguageChoice& choice, const std::string& key, const std::string& value,
                   nlohmann::json& config) {
    const bool on = value == "on";
    const bool on_off = on || value == "off";
    if (key == "order") {
        std::vector<std::string> order;
        if (!parse_ids(value, kLanguageOrder, &order) || order.size() != kLanguageOrder.size()) return false;
        config["languages"]["order"] = order;
        config["languages"]["cycle"] = ticked_in_order(order, choice.cycle);
    } else if (key == "hant.auto_variant") {
        if (!contains(kVariants, value)) return false;
        object_member(config["languages"], "zh_hant")["auto_variant"] = value;
    } else if (key == "hans.sp" || key == "hant.sp") {
        const char* language = key == "hans.sp" ? "zh_hans" : "zh_hant";
        if (!contains(kShuangpinSchemes, value) || !choice.ticked(language, "shuangpin")) return false;
        if (value != kShuangpinSchemes.front()) {
            method_settings(config, language, "shuangpin")["shuangpin_scheme"] = value;
        }
    } else if (key == "hans.fuzzy") {
        const std::vector<std::string> pairs = fuzzy_region_pairs(value);
        const bool full = choice.ticked("zh_hans", "full");
        const bool shuangpin = choice.ticked("zh_hans", "shuangpin");
        if (pairs.empty() || (!full && !shuangpin)) return false;
        for (const char* method : {"full", "shuangpin"}) {
            if (!choice.ticked("zh_hans", method)) continue;
            nlohmann::json& settings = method_settings(config, "zh_hans", method);
            settings["fuzzy_pinyin"] = true;
            settings["fuzzy_groups"] = pairs;
        }
    } else if (key == "hant.variant") {
        if (!contains(kVariants, value) || !choice.ticked("zh_hant", nullptr)) return false;
        object_member(config["languages"], "zh_hant")["variant"] = value;
    } else if (key == "hant.punct") {
        if ((value != "corner" && value != "curly") || !choice.ticked("zh_hant", nullptr)) return false;
        if (value == "curly") {
            object_member(object_member(config, "punctuation"), "zh_hant")["keys"] = curly_hant_punctuation();
        }
    } else if (key == "zhuyin.layout") {
        if (!contains(kZhuyinLayouts, value) || !choice.ticked("zh_hant", "zhuyin")) return false;
        if (value != kZhuyinLayouts.front()) method_settings(config, "zh_hant", "zhuyin")["layout"] = value;
    } else if (key == "jyutping.colloquial") {
        if (!on_off || !choice.ticked("zh_hant", "jyutping")) return false;
        if (on) method_settings(config, "zh_hant", "jyutping")["colloquial_first"] = true;
    } else if (key == "en.correction" || key == "en.auto_space") {
        if (!on_off || !choice.ticked("en", "words")) return false;
        if (!on) method_settings(config, "en", "words")[key.substr(3)] = false;
    } else {
        return false;
    }
    return true;
}

}  // namespace

std::vector<std::string> fuzzy_region_pairs(const std::string& region) {
    std::vector<std::string> pairs;
    const auto add = [&](const std::vector<std::string>& more) {
        pairs.insert(pairs.end(), more.begin(), more.end());
    };
    if (region == "southwest") {
        add(kRetroflexPairs);
        add({"n_l", "f_h"});
        add(kNasalPairs);
    } else if (region == "huguang") {
        add({"n_l", "f_h"});
        add(kNasalPairs);
    } else if (region == "east") {
        add(kRetroflexPairs);
        add({"an_ang"});
        add(kNasalPairs);
    } else if (region == "mintai") {
        add(kRetroflexPairs);
        add({"f_h"});
        add(kNasalPairs);
    } else if (region == "guangdong") {
        add(kRetroflexPairs);
        add({"n_l"});
        add(kNasalPairs);
    }
    return pairs;
}

int set_languages_command(const wchar_t* user_config_path, const std::vector<std::wstring>& args) {
    if (args.size() < 3) return 64;
    LanguageChoice choice;
    size_t next = 3;
    choice.has_hant = args.size() > 3 && args[3].find(L'=') == std::wstring::npos;
    if (choice.has_hant) next = 4;
    if (!parse_ids(narrow(args[0].c_str()), kLanguageOrder, &choice.cycle) || choice.cycle.empty() ||
        !parse_ids(narrow(args[1].c_str()), kHansMethods, &choice.hans) ||
        !parse_ids(narrow(args[2].c_str()), kEnMethods, &choice.en) ||
        (choice.has_hant && !parse_ids(narrow(args[3].c_str()), kHantMethods, &choice.hant))) {
        return 64;
    }
    for (const auto& [language, methods] : {std::pair{"zh_hans", &choice.hans},
                                            std::pair{"en", &choice.en},
                                            std::pair{"zh_hant", &choice.hant}}) {
        if (contains(choice.cycle, language) && methods->empty()) return 64;
    }

    // The list keeps the page's order; the cycle is the ticked ones in it.
    nlohmann::json written = nlohmann::json::object();
    written["languages"] = {{"order", kLanguageOrder},
                            {"cycle", ticked_in_order(kLanguageOrder, choice.cycle)},
                            {"zh_hans", method_list(kHansMethods, choice.hans)},
                            {"en", method_list(kEnMethods, choice.en)}};
    if (choice.has_hant) {
        nlohmann::json hant = method_list(kHantMethods, choice.hant);
        if (!choice.hant.empty()) hant["input_style"] = hant["methods"][0];
        written["languages"]["zh_hant"] = hant;
    }
    std::vector<std::string> keys;
    for (size_t i = next; i < args.size(); ++i) {
        const std::string arg = narrow(args[i].c_str());
        const size_t equals = arg.find('=');
        if (equals == std::string::npos) return 64;
        const std::string key = arg.substr(0, equals);
        if (contains(keys, key)) return 64;
        keys.push_back(key);
        if (!apply_setting(choice, key, arg.substr(equals + 1), written)) return 64;
    }

    nlohmann::json config;
    bool missing = false;
    if (!read_config(user_config_path, &config, &missing)) return 1;
    // The pages are for a first install; the languages set in Settings stay as they are.
    if (config.contains("languages")) return 0;

    config.merge_patch(written);  // other keys of "methods" and "punctuation" stay
    // Each language's current method is a ticked one (only shuangpin ticked: shuangpin at once).
    for (const std::string& id : kHansMethods) {
        if (contains(choice.hans, id)) {
            object_member(config, "engine")["input_style"] = id;
            break;
        }
    }
    if (!choice.en.empty()) object_member(config, "english")["word_mode"] = contains(choice.en, "words");
    return write_config(user_config_path, config) ? 0 : 1;
}

}  // namespace installer
}  // namespace cxxime
