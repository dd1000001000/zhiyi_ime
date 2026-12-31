// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/input_methods.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <system_error>

#include <cxxime/config.h>
#include <cxxime/dictionary_manifest.h>
#include <cxxime/utf8_path.h>
#include <cxxime/pinyin_scheme.h>

namespace cxxime {

namespace {

// Each language's methods in their default order; the imported tables ("table:<id>") follow.
const std::vector<std::string> kHansMethods = {"full", "wubi", "shuangpin"};
const std::vector<std::string> kEnglishMethods = {"words", "letters"};
// Traditional's Wubi 86 and built-in tables (issue #76 S11) are in its list too, not ticked; where
// their files are not installed nothing offers them (hant_method_installed).
const std::vector<std::string> kHantMethods = {"full", "shuangpin", "zhuyin", "jyutping", "wubi",
                                               "table:cangjie5", "table:cangjie3", "table:quick3",
                                               "table:array30"};
const std::vector<std::string> kMixedMethods = {"zh_hans", "zh_hant"};  // 混输's scripts
const std::vector<std::string> kLazyPairs = {"n_l", "ng_zero", "gw_g", "kw_k", "ng_n", "k_t", "ng_m"};
// The built-in Traditional tables' ids (S11): an imported table never gets one of them.
const std::vector<std::string> kBuiltinTableIds = {"cangjie5", "cangjie3", "quick3", "array30"};
constexpr std::string_view kTablePrefix = "table:";
constexpr size_t kMaxTableIdLength = 64;

const nlohmann::json* object_at(const nlohmann::json& j, const char* key) {
    if (!j.is_object()) return nullptr;
    const auto it = j.find(key);
    return it != j.end() && it->is_object() ? &*it : nullptr;
}

void read_bool(const nlohmann::json& j, const char* key, bool& value) {
    const auto it = j.find(key);
    if (it != j.end() && it->is_boolean()) value = it->get<bool>();
}

void read_string(const nlohmann::json& j, const char* key, std::string& value) {
    const auto it = j.find(key);
    if (it != j.end() && it->is_string()) value = it->get<std::string>();
}

void read_strings(const nlohmann::json& j, const char* key, std::vector<std::string>& value) {
    const auto it = j.find(key);
    if (it == j.end() || !it->is_array()) return;
    value.clear();
    for (const auto& item : *it) {
        if (item.is_string()) value.push_back(item.get<std::string>());
    }
}

void read_languages(const nlohmann::json& j, const char* key, std::vector<Language>& value) {
    const auto it = j.find(key);
    if (it == j.end() || !it->is_array()) return;
    value.clear();
    for (const auto& item : *it) {
        if (!item.is_string()) continue;
        if (const auto language = parse_language_id(item.get<std::string>())) value.push_back(*language);
    }
}

void read_int(const nlohmann::json& j, const char* key, int& value) {
    const auto it = j.find(key);
    if (it != j.end() && it->is_number_integer()) value = it->get<int>();
}

nlohmann::json language_ids(const std::vector<Language>& languages) {
    nlohmann::json ids = nlohmann::json::array();
    for (Language language : languages) ids.push_back(std::string(language_id(language)));
    return ids;
}

void keep_if_one_of(std::string& value, std::initializer_list<const char*> allowed);

void read_pinyin(const nlohmann::json& j, PinyinMethodSettings& p) {
    read_bool(j, "fuzzy_pinyin", p.fuzzy_pinyin);
    const auto groups = j.find("fuzzy_groups");
    if (groups != j.end() && groups->is_array()) p.fuzzy_groups = fuzzy_groups_of(*groups);
    read_bool(j, "aux_code", p.aux_code);
    read_string(j, "aux_code_scheme", p.aux_code_scheme);
    read_string(j, "aux_code_key", p.aux_code_key);
    read_string(j, "aux_code_match", p.aux_code_match);
    read_bool(j, "aux_code_show", p.aux_code_show);
    read_bool(j, "aux_direct", p.aux_direct);
    read_string(j, "aux_gather_key", p.aux_gather_key);
    read_bool(j, "aux_direct_sentence", p.aux_direct_sentence);
    read_bool(j, "aux_direct_first", p.aux_direct_first);
    normalize_aux_code_values(p.aux_code_scheme, p.aux_code_key, p.aux_code_match);
    normalize_aux_gather_key(p.aux_code_key, p.aux_gather_key);
    read_bool(j, "mixed_in_chinese", p.mixed_in_chinese);
    read_bool(j, "mixed_in_sentence", p.mixed_in_sentence);
    read_bool(j, "mixed_space", p.mixed_space);
    read_string(j, "shuangpin_scheme", p.shuangpin_scheme);
    p.shuangpin_scheme = normalize_shuangpin_scheme_ref(p.shuangpin_scheme);
    read_string(j, "shift_letter", p.shift_letter);
    keep_if_one_of(p.shift_letter, {"english", "capital"});
    read_string(j, "tab_key", p.tab_key);
    keep_if_one_of(p.tab_key, {"cycle", "lock"});
}

nlohmann::json pinyin_json(const PinyinMethodSettings& p, bool shuangpin) {
    nlohmann::json j = {
        {"fuzzy_pinyin", p.fuzzy_pinyin},
        {"fuzzy_groups", fuzzy_group_names(p.fuzzy_groups)},
        {"aux_code", p.aux_code},
        {"aux_code_scheme", p.aux_code_scheme},
        {"aux_code_key", p.aux_code_key},
        {"aux_code_match", p.aux_code_match},
        {"aux_code_show", p.aux_code_show},
        {"mixed_in_chinese", p.mixed_in_chinese},
        {"mixed_in_sentence", p.mixed_in_sentence},
        {"mixed_space", p.mixed_space},
        {"shift_letter", p.shift_letter},
        {"tab_key", p.tab_key},
    };
    if (shuangpin) {
        j["shuangpin_scheme"] = normalize_shuangpin_scheme_ref(p.shuangpin_scheme);
        j["aux_direct"] = p.aux_direct;  // issue #93: shuangpin only
        j["aux_gather_key"] = p.aux_gather_key;
        j["aux_direct_sentence"] = p.aux_direct_sentence;
        j["aux_direct_first"] = p.aux_direct_first;
    }
    return j;
}

void read_zhuyin(const nlohmann::json& j, ZhuyinSettings& z) {
    read_string(j, "layout", z.layout);
    read_string(j, "mode", z.mode);
    read_string(j, "tone", z.tone);
    read_bool(j, "initials_only", z.initials_only);
    read_string(j, "select_from", z.select_from);
    read_string(j, "space", z.space);
    read_string(j, "esc", z.esc);
    read_bool(j, "tab_break", z.tab_break);
    normalize_zhuyin(z);
}

nlohmann::json zhuyin_json(const ZhuyinSettings& z) {
    return {{"layout", z.layout},           {"mode", z.mode},   {"tone", z.tone},
            {"initials_only", z.initials_only}, {"select_from", z.select_from},
            {"space", z.space},             {"esc", z.esc},     {"tab_break", z.tab_break}};
}

void read_jyutping(const nlohmann::json& j, JyutpingSettings& y) {
    read_bool(j, "initials_only", y.initials_only);
    read_bool(j, "lazy", y.lazy);
    read_strings(j, "lazy_pairs", y.lazy_pairs);
    read_bool(j, "colloquial_first", y.colloquial_first);
    read_string(j, "shift_letter", y.shift_letter);
    read_string(j, "tab_key", y.tab_key);
    normalize_jyutping(y);
}

nlohmann::json jyutping_json(const JyutpingSettings& y) {
    return {{"initials_only", y.initials_only},
            {"lazy", y.lazy},
            {"lazy_pairs", y.lazy_pairs},
            {"colloquial_first", y.colloquial_first},
            {"shift_letter", y.shift_letter},
            {"tab_key", y.tab_key}};
}

void read_table(const nlohmann::json& j, TableOptions& t) {
    read_string(j, "name", t.name);
    read_int(j, "max_code_len", t.max_code_len);
    read_bool(j, "auto_commit_unique", t.auto_commit_unique);
    read_bool(j, "commit_on_overflow", t.commit_on_overflow);
    read_bool(j, "commit_before_empty_code", t.commit_before_empty_code);
    read_string(j, "empty_code", t.empty_code);
    read_string(j, "select_keys", t.select_keys);
    read_string(j, "select_keys_custom", t.select_keys_custom);
    read_bool(j, "short_code_first", t.short_code_first);
    read_string(j, "words", t.words);
    read_bool(j, "code_hint", t.code_hint);
    read_bool(j, "pinyin_lookup", t.pinyin_lookup);
    read_string(j, "pinyin_lookup_key", t.pinyin_lookup_key);
    read_bool(j, "mix_pinyin", t.mix_pinyin);
    normalize_table_options(t);
}

nlohmann::json table_json(const TableOptions& t) {
    nlohmann::json j = {
        {"max_code_len", t.max_code_len},
        {"auto_commit_unique", t.auto_commit_unique},
        {"commit_on_overflow", t.commit_on_overflow},
        {"commit_before_empty_code", t.commit_before_empty_code},
        {"empty_code", t.empty_code},
        {"select_keys", t.select_keys},
        {"select_keys_custom", t.select_keys_custom},
        {"short_code_first", t.short_code_first},
        {"words", t.words},
        {"code_hint", t.code_hint},
        {"pinyin_lookup", t.pinyin_lookup},
        {"pinyin_lookup_key", t.pinyin_lookup_key},
        {"mix_pinyin", t.mix_pinyin},
    };
    if (!t.name.empty()) j["name"] = t.name;
    return j;
}

// The "table:<id>" objects of one language's "methods" over `tables` (and "wubi" when with_wubi).
void read_table_methods(const nlohmann::json& language, std::map<std::string, TableOptions>& tables,
                        bool with_wubi) {
    for (const auto& [key, value] : language.items()) {
        if (!value.is_object()) continue;
        if ((with_wubi && key == "wubi") || !table_id_of(key).empty()) read_table(value, tables[key]);
    }
}

void read_shape_tables(const nlohmann::json& j, std::vector<ShapeTable>& tables) {
    tables.clear();
    for (const auto& item : j) {
        if (!item.is_object()) continue;
        ShapeTable t;
        read_string(item, "id", t.id);
        read_string(item, "name", t.name);
        std::string lang;
        read_string(item, "lang", lang);
        const auto language = parse_language_id(lang);
        if (language != Language::kHans && language != Language::kHant) continue;  // a Chinese language's only
        t.lang = *language;
        read_string(item, "file", t.file);
        read_string(item, "schema", t.schema);
        const auto entries = item.find("entries");
        if (entries != item.end() && entries->is_number_integer()) t.entries = entries->get<int64_t>();
        read_string(item, "sha256", t.sha256);
        tables.push_back(std::move(t));
    }
}

nlohmann::json shape_tables_json(const std::vector<ShapeTable>& tables) {
    nlohmann::json out = nlohmann::json::array();
    for (const ShapeTable& t : tables) {
        out.push_back({{"id", t.id},
                       {"name", t.name},
                       {"lang", std::string(language_id(t.lang))},
                       {"file", t.file},
                       {"schema", t.schema},
                       {"entries", t.entries},
                       {"sha256", t.sha256}});
    }
    return out;
}

bool has_engine_key(const nlohmann::json& layer, const char* key) {
    const nlohmann::json* engine = object_at(layer, "engine");
    return engine && engine->contains(key);
}

// "full" / "shuangpin" objects of one language's "methods" over `table`.
void read_pinyin_methods(const nlohmann::json& language,
                         std::map<std::string, PinyinMethodSettings>& table) {
    for (const char* method : {"full", "shuangpin"}) {
        if (const nlohmann::json* settings = object_at(language, method)) read_pinyin(*settings, table[method]);
    }
}

void read_list(const nlohmann::json& languages, Language language, LanguageList& list) {
    const nlohmann::json* j = object_at(languages, std::string(language_id(language)).c_str());
    if (!j) return;
    read_strings(*j, "order", list.order);
    read_strings(*j, "methods", list.methods);
}

nlohmann::json list_json(const LanguageList& list) {
    return {{"order", list.order}, {"methods", list.methods}};
}

// The migration: every method from the flat fields (the old keys) as read so far.
void copy_from_flat(Config& config) {
    InputMethodsConfig& m = config.input_methods;
    PinyinMethodSettings p;
    p.fuzzy_pinyin = config.fuzzy_pinyin;
    p.fuzzy_groups = config.fuzzy_groups;
    p.aux_code = config.advanced.aux_code;
    p.aux_code_scheme = config.advanced.aux_code_scheme;
    p.aux_code_key = config.advanced.aux_code_key;
    p.aux_code_match = config.advanced.aux_code_match;
    p.aux_code_show = config.advanced.aux_code_show;
    p.aux_direct = config.advanced.aux_direct;
    p.aux_gather_key = config.advanced.aux_gather_key;
    p.aux_direct_sentence = config.advanced.aux_direct_sentence;
    p.aux_direct_first = config.advanced.aux_direct_first;
    p.mixed_in_chinese = config.english.mixed_in_chinese;
    p.mixed_in_sentence = config.english.mixed_in_sentence;
    p.mixed_space = config.auto_space;  // engine.auto_space did both before 1.9
    p.shuangpin_scheme = config.shuangpin_scheme;
    m.hans_pinyin["full"] = p;
    m.hans_pinyin["shuangpin"] = p;
    // Wubi 86: five settings had old keys; the rest are as Wubi 86 worked (TableOptions' defaults).
    m.hans_wubi = TableOptions{};
    m.hans_wubi.auto_commit_unique = config.wubi_auto_commit;
    m.hans_wubi.commit_on_overflow = config.wubi_commit_first_on_fifth_key;
    m.hans_wubi.empty_code = config.wubi_restart_on_fifth_after_miss ? "hint" : "keep";
    m.hans_wubi.code_hint = config.wubi_code_hint;
    m.hans_wubi.pinyin_lookup = config.wubi_pinyin_lookup;
    m.en_words.correction = config.english.correction;
    m.en_words.auto_space = config.auto_space;
}

// A pinyin method's settings on the flat fields (the shuangpin scheme apart).
void apply_pinyin(Config& c, const PinyinMethodSettings& p) {
    c.fuzzy_pinyin = p.fuzzy_pinyin;
    c.fuzzy_groups = p.fuzzy_groups;
    c.advanced.aux_code = p.aux_code;
    c.advanced.aux_code_scheme = p.aux_code_scheme;
    c.advanced.aux_code_key = p.aux_code_key;
    c.advanced.aux_code_match = p.aux_code_match;
    c.advanced.aux_code_show = p.aux_code_show;
    c.advanced.aux_direct = p.aux_direct;
    c.advanced.aux_gather_key = p.aux_gather_key;
    c.advanced.aux_direct_sentence = p.aux_direct_sentence;
    c.advanced.aux_direct_first = p.aux_direct_first;
    c.english.mixed_in_chinese = p.mixed_in_chinese;
    c.english.mixed_in_sentence = p.mixed_in_sentence;
    c.mixed_space = p.mixed_space;
    c.shift_letter = p.shift_letter;
    c.tab_key = p.tab_key;
}

// A table method's settings on config.table and, for the code that reads them, the wubi_* fields
// ("clear" restarts as "hint" does). table_traits: Wubi 86's, method set; the server fills the rest.
void apply_table(Config& c, const TableOptions& t, const std::string& method) {
    c.table = t;
    c.table_traits = TableTraits{};
    c.table_traits.method = method;
    c.wubi_auto_commit = t.auto_commit_unique;
    c.wubi_commit_first_on_fifth_key = t.commit_on_overflow;
    c.wubi_restart_on_fifth_after_miss = t.empty_code != "keep";
    c.wubi_code_hint = t.code_hint;
    c.wubi_pinyin_lookup = t.pinyin_lookup;
}

void apply_english(Config& c, const EnglishWordsSettings& e) {
    c.english.correction = e.correction;
    c.auto_space = e.auto_space;
}

// The ids of `known` in `ids` once each, in the order found.
std::vector<std::string> known_ids(const std::vector<std::string>& ids, const std::vector<std::string>& known) {
    std::vector<std::string> out;
    for (const std::string& id : ids) {
        if (std::find(known.begin(), known.end(), id) != known.end() &&
            std::find(out.begin(), out.end(), id) == out.end()) {
            out.push_back(id);
        }
    }
    return out;
}

// A language's methods: the built-in ones, then its imported tables in "shape_tables" order.
std::vector<std::string> known_methods(const std::vector<std::string>& builtin,
                                       const std::vector<ShapeTable>& tables, Language language) {
    std::vector<std::string> known = builtin;
    for (const ShapeTable& t : tables) {
        if (t.lang == language) known.push_back(std::string(kTablePrefix) + t.id);
    }
    return known;
}

// Settings of tables that are not (or no longer) this language's go.
void drop_unknown_tables(std::map<std::string, TableOptions>& tables, const std::vector<std::string>& known) {
    for (auto it = tables.begin(); it != tables.end();) {
        if (std::find(known.begin(), known.end(), it->first) == known.end()) {
            it = tables.erase(it);
        } else {
            normalize_table_options(it->second);
            ++it;
        }
    }
}

void normalize_list(LanguageList& list, const std::vector<std::string>& known) {
    list.order = known_ids(list.order, known);
    for (const std::string& id : known) {
        if (std::find(list.order.begin(), list.order.end(), id) == list.order.end()) list.order.push_back(id);
    }
    const std::vector<std::string> ticked = known_ids(list.methods, known);
    list.methods.clear();
    for (const std::string& id : list.order) {
        if (std::find(ticked.begin(), ticked.end(), id) != ticked.end()) list.methods.push_back(id);
    }
    if (list.methods.empty()) list.methods.push_back(list.order.front());
}

void keep_if_one_of(std::string& value, std::initializer_list<const char*> allowed) {
    for (const char* id : allowed) {
        if (value == id) return;
    }
    value = *allowed.begin();
}

}  // namespace

std::string_view language_id(Language language) {
    switch (language) {
    case Language::kEnglish: return "en";
    case Language::kHant: return "zh_hant";
    case Language::kMixed: return "mixed";
    case Language::kHans: break;
    }
    return "zh_hans";
}

std::optional<Language> parse_language_id(std::string_view id) {
    for (Language language : {Language::kHans, Language::kEnglish, Language::kHant, Language::kMixed}) {
        if (id == language_id(language)) return language;
    }
    return std::nullopt;
}

bool InputMethodsConfig::any_tab_locks() const {
    const auto locks = [](const auto& method) { return method.second.tab_key == "lock"; };
    return std::any_of(hans_pinyin.begin(), hans_pinyin.end(), locks) ||
           std::any_of(hant_pinyin.begin(), hant_pinyin.end(), locks) || jyutping.tab_key == "lock";
}

void load_input_methods(const nlohmann::json& layer, Config& config) {
    InputMethodsConfig& m = config.input_methods;
    const nlohmann::json* languages = object_at(layer, "languages");
    const nlohmann::json* methods = object_at(layer, "methods");
    const auto shape_tables = layer.is_object() ? layer.find("shape_tables") : layer.end();
    const bool has_shape_tables = layer.is_object() && shape_tables != layer.end() && shape_tables->is_array();
    // Wubi 86's temporary pinyin: a file after the package's with the old Wubi keys (every whole
    // settings file had engine.wubi_auto_commit) but not engine.wubi_pinyin_lookup was written
    // before 1.9 (the package and the installer's copy of it for a new user have both), so ` keeps
    // typing · for that user. A layer without them (no user file, or the server's patch over none,
    // such as {"engine": {"input_style": ...}}) changes nothing.
    if (m.layers_read > 0 && has_engine_key(layer, "wubi_auto_commit") &&
        !has_engine_key(layer, "wubi_pinyin_lookup")) {
        config.wubi_pinyin_lookup = false;
    }
    if (has_shape_tables) read_shape_tables(*shape_tables, m.shape_tables);
    if (languages) {
        read_languages(*languages, "order", m.language_order);
        read_languages(*languages, "cycle", m.language_cycle);
        if (languages->contains("memory_scope")) {
            m.memory_scope = (*languages)["memory_scope"] == "app" ? "app" : "global";
        }
        read_list(*languages, Language::kHans, m.hans);
        read_list(*languages, Language::kEnglish, m.en);
        read_list(*languages, Language::kHant, m.hant);
        if (const nlohmann::json* hant = object_at(*languages, "zh_hant")) {
            read_string(*hant, "input_style", m.hant_input_style);
            read_string(*hant, "variant", m.hant_variant);
            read_string(*hant, "auto_variant", m.hant_auto_variant);
        }
        if (const nlohmann::json* mixed = object_at(*languages, "mixed")) {
            read_string(*mixed, "input_style", m.mixed_input_style);
        }
    }
    if (methods) {
        if (const nlohmann::json* hans = object_at(*methods, "zh_hans")) {
            read_pinyin_methods(*hans, m.hans_pinyin);
            if (const nlohmann::json* wubi = object_at(*hans, "wubi")) {
                read_table(*wubi, m.hans_wubi);
                read_bool(*wubi, "sentence_input", m.hans_wubi.sentence_input);
            }
            read_table_methods(*hans, m.hans_tables, false);
        }
        if (const nlohmann::json* en = object_at(*methods, "en")) {
            if (const nlohmann::json* words = object_at(*en, "words")) {
                read_bool(*words, "correction", m.en_words.correction);
                read_bool(*words, "auto_space", m.en_words.auto_space);
            }
        }
        if (const nlohmann::json* mixed = object_at(*methods, "mixed")) {
            read_string(*mixed, "hans", m.mixed_settings.hans);
            read_string(*mixed, "hant", m.mixed_settings.hant);
            read_bool(*mixed, "space", m.mixed_settings.space);
            read_bool(*mixed, "expand_on_down", m.mixed_settings.expand_on_down);
            read_bool(*mixed, "en", m.mixed_settings.en);
        }
        m.methods_loaded = true;
    } else if (!m.methods_loaded) {
        copy_from_flat(config);
    }
    if (const nlohmann::json* hant = methods ? object_at(*methods, "zh_hant") : nullptr) {
        read_pinyin_methods(*hant, m.hant_pinyin);
        if (const nlohmann::json* zhuyin = object_at(*hant, "zhuyin")) read_zhuyin(*zhuyin, m.zhuyin);
        if (const nlohmann::json* jyutping = object_at(*hant, "jyutping")) read_jyutping(*jyutping, m.jyutping);
        read_table_methods(*hant, m.hant_tables, true);
        m.hant_methods_loaded = true;
    } else if (!m.hant_methods_loaded) {
        m.hant_pinyin = m.hans_pinyin;
        m.hant_tables["wubi"] = m.hans_wubi;
        m.hant_tables["wubi"].sentence_input = false;
    }
    if (languages || methods || has_shape_tables) m.in_user_file = true;
    ++m.layers_read;
    normalize_languages(m);

    // The flat fields: Simplified full pinyin's settings (with no "methods" anywhere: the old keys
    // as they were, and mixed_space = engine.auto_space).
    apply_pinyin(config, m.hans_pinyin["full"]);
    config.shuangpin_scheme = m.hans_pinyin["shuangpin"].shuangpin_scheme;
    apply_table(config, m.hans_wubi, "wubi");
    apply_english(config, m.en_words);
}

void write_input_methods(const Config& config, nlohmann::json& j) {
    const InputMethodsConfig& m = config.input_methods;
    if (!m.in_user_file) return;
    nlohmann::json hant_list = list_json(m.hant);
    hant_list["input_style"] = m.hant_input_style;
    hant_list["variant"] = m.hant_variant;
    hant_list["auto_variant"] = m.hant_auto_variant;
    j["languages"] = {
        {"order", language_ids(m.language_order)},
        {"cycle", language_ids(m.language_cycle)},
        {"memory_scope", m.memory_scope},
        {"zh_hans", list_json(m.hans)},
        {"en", list_json(m.en)},
        {"zh_hant", hant_list},
        {"mixed", {{"input_style", m.mixed_input_style}}},
    };
    const auto pinyin = [](const std::map<std::string, PinyinMethodSettings>& table, const char* method) {
        const auto it = table.find(method);
        return pinyin_json(it != table.end() ? it->second : PinyinMethodSettings{},
                           std::string_view(method) == "shuangpin");
    };
    nlohmann::json hans = {{"full", pinyin(m.hans_pinyin, "full")},
                           {"shuangpin", pinyin(m.hans_pinyin, "shuangpin")},
                           {"wubi", table_json(m.hans_wubi)}};
    hans["wubi"]["sentence_input"] = m.hans_wubi.sentence_input;
    for (const auto& [method, options] : m.hans_tables) hans[method] = table_json(options);
    nlohmann::json hant = {{"full", pinyin(m.hant_pinyin, "full")},
                           {"shuangpin", pinyin(m.hant_pinyin, "shuangpin")},
                           {"zhuyin", zhuyin_json(m.zhuyin)},
                           {"jyutping", jyutping_json(m.jyutping)}};
    for (const auto& [method, options] : m.hant_tables) hant[method] = table_json(options);
    j["methods"] = {
        {"zh_hans", hans},
        {"en", {{"words", {{"correction", m.en_words.correction}, {"auto_space", m.en_words.auto_space}}}}},
        {"zh_hant", hant},
        {"mixed", {{"hans", m.mixed_settings.hans}, {"hant", m.mixed_settings.hant}, {"space", m.mixed_settings.space},
                   {"expand_on_down", m.mixed_settings.expand_on_down}, {"en", m.mixed_settings.en}}},
    };
    j["shape_tables"] = shape_tables_json(m.shape_tables);
}

void normalize_languages(InputMethodsConfig& m) {
    const std::vector<Language> all = {Language::kHans, Language::kEnglish, Language::kHant, Language::kMixed};
    std::vector<Language> order;
    for (Language language : m.language_order) {
        if (std::find(order.begin(), order.end(), language) == order.end()) order.push_back(language);
    }
    for (Language language : all) {
        if (std::find(order.begin(), order.end(), language) == order.end()) order.push_back(language);
    }
    // Keep the old storage order. 混输 is enabled here but no longer part of the switch key's round.
    order.erase(std::remove(order.begin(), order.end(), Language::kMixed), order.end());
    order.push_back(Language::kMixed);
    std::vector<Language> cycle;
    for (Language language : order) {
        if (std::find(m.language_cycle.begin(), m.language_cycle.end(), language) != m.language_cycle.end()) {
            cycle.push_back(language);
        }
    }
    if (cycle.empty()) cycle.push_back(Language::kHans);
    // Older settings could select 混输 alone. Its shortcut must still have a language to return to.
    if (cycle.size() == 1 && cycle.front() == Language::kMixed) cycle.insert(cycle.begin(), Language::kHans);
    m.language_order = std::move(order);
    m.language_cycle = std::move(cycle);

    // Imported tables: a valid id once each (a table of an unknown language is not read).
    std::vector<ShapeTable> tables;
    for (ShapeTable& t : m.shape_tables) {
        const bool repeated = std::any_of(tables.begin(), tables.end(),
                                          [&](const ShapeTable& seen) { return seen.id == t.id; });
        if (valid_table_id(t.id) && !repeated) tables.push_back(std::move(t));
    }
    m.shape_tables = std::move(tables);
    const std::vector<std::string> hans_known = known_methods(kHansMethods, m.shape_tables, Language::kHans);
    const std::vector<std::string> hant_known = known_methods(kHantMethods, m.shape_tables, Language::kHant);
    drop_unknown_tables(m.hans_tables, hans_known);
    drop_unknown_tables(m.hant_tables, hant_known);
    normalize_table_options(m.hans_wubi);
    m.hans_wubi.name.clear();  // a built-in table keeps its own name
    m.hant_tables["wubi"].name.clear();

    normalize_list(m.hans, hans_known);
    normalize_list(m.en, kEnglishMethods);
    normalize_list(m.hant, hant_known);
    if (!is_table_method(m.hans_table_style) ||
        std::find(hans_known.begin(), hans_known.end(), m.hans_table_style) == hans_known.end()) {
        m.hans_table_style = "wubi";
    }
    if (std::find(hant_known.begin(), hant_known.end(), m.hant_input_style) == hant_known.end()) {
        m.hant_input_style = hant_known.front();
    }
    keep_if_one_of(m.mixed_input_style, {"zh_hans", "en", "zh_hant"});
    keep_if_one_of(m.mixed_settings.hans, {"full", "shuangpin"});
    keep_if_one_of(m.mixed_settings.hant, {"zhuyin", "full", "jyutping"});
    keep_if_one_of(m.hant_variant, {"auto", "generic", "tw", "hk"});
    keep_if_one_of(m.hant_auto_variant, {"generic", "tw", "hk"});
    normalize_zhuyin(m.zhuyin);
    normalize_jyutping(m.jyutping);
}

void normalize_zhuyin(ZhuyinSettings& z) {
    keep_if_one_of(z.layout, {"dachen", "eten", "eten26", "hsu", "ibm", "pinyin"});
    keep_if_one_of(z.mode, {"sentence", "char"});
    keep_if_one_of(z.tone, {"optional", "required"});
    keep_if_one_of(z.select_from, {"before", "after"});
    keep_if_one_of(z.space, {"select", "commit"});
    keep_if_one_of(z.esc, {"clear", "close"});
}

void normalize_jyutping(JyutpingSettings& y) {
    y.lazy_pairs = known_ids(y.lazy_pairs, kLazyPairs);
    keep_if_one_of(y.shift_letter, {"english", "capital"});
    keep_if_one_of(y.tab_key, {"cycle", "lock"});
}

uint16_t jyutping_lazy_groups(const JyutpingSettings& y) {
    if (!y.lazy) return 0;
    uint16_t groups = 0;
    for (std::size_t i = 0; i < kLazyPairs.size(); ++i) {
        if (std::find(y.lazy_pairs.begin(), y.lazy_pairs.end(), kLazyPairs[i]) != y.lazy_pairs.end()) {
            groups |= static_cast<uint16_t>(1u << i);
        }
    }
    return groups;
}

std::string hant_variant_for(const InputMethodsConfig& m, std::string_view method) {
    if (m.hant_variant != "auto") return m.hant_variant;
    if (method == "zhuyin") return "tw";
    if (method == "jyutping") return "hk";
    return m.hant_auto_variant;
}

std::vector<Language> usable_cycle(const Config& config, bool hant_ready) {
    std::vector<Language> usable;
    for (Language language : config.input_methods.language_cycle) {
        if (language == Language::kHant && !hant_ready) continue;
        if (language == Language::kMixed) continue;
        usable.push_back(language);
    }
    if (usable.empty()) usable.push_back(Language::kHans);
    return usable;
}

std::vector<Language> mixed_scripts(const Config& config, bool hant_ready) {
    std::vector<Language> scripts;
    for (Language language : config.input_methods.language_cycle) {
        if (language == Language::kHans || (language == Language::kHant && hant_ready)) scripts.push_back(language);
    }
    if (scripts.empty()) scripts.push_back(Language::kHans);
    if (config.input_methods.mixed_settings.en) scripts.insert(scripts.begin() + 1, Language::kEnglish);
    return scripts;
}

std::string mixed_method(const Config& config, Language script) {
    if (script == Language::kEnglish) return "full";
    const MixedSettings& mixed = config.input_methods.mixed_settings;
    return script == Language::kHant ? mixed.hant : mixed.hans;
}

namespace {

bool ticked(const Config& config, Language language) {
    const std::vector<Language>& cycle = config.input_methods.language_cycle;
    return std::find(cycle.begin(), cycle.end(), language) != cycle.end();
}

}  // namespace

bool hant_wanted(const Config& config) { return ticked(config, Language::kHant); }

bool mixed_wanted(const Config& config) { return ticked(config, Language::kMixed); }

bool hant_method_wanted(const Config& config, std::string_view method) {
    const InputMethodsConfig& m = config.input_methods;
    return hant_wanted(config) &&
           (std::find(m.hant.methods.begin(), m.hant.methods.end(), method) != m.hant.methods.end() ||
            (mixed_wanted(config) && m.mixed_settings.hant == method));
}

Language next_language(const std::vector<Language>& cycle, Language now) {
    if (cycle.empty()) return now;
    const auto it = std::find(cycle.begin(), cycle.end(), now);
    if (it == cycle.end() || it + 1 == cycle.end()) return cycle.front();
    return *(it + 1);
}

Config method_config(const Config& base, Language chinese, const std::string& method) {
    Config c = base;
    const InputMethodsConfig& m = base.input_methods;
    c.script = chinese == Language::kHant ? Language::kHant : Language::kHans;
    if (is_table_method(method)) {
        apply_table(c, table_options(m, c.script, method), method);
        c.input_mode = 1;
        c.shift_letter = "english";  // as before 1.9
        c.tab_key = "cycle";
        c.method = method;
    } else if (c.script == Language::kHant && (method == "zhuyin" || method == "jyutping")) {
        // Pinyin underneath (the Traditional pinyin dictionary for zhuyin; jyutping's own scheme, J2),
        // without fuzzy pinyin, aux codes or mixed English (ZHUYIN_JYUTPING_DESIGN §6).
        PinyinMethodSettings settings;
        settings.fuzzy_pinyin = false;
        if (method == "jyutping") {
            // The lazy pairs ticked are the scheme's fuzzy groups: bit i = kLazyPairs[i]
            // (data/jyutping.schema.json); 只打聲母 is the runtime's (EngineRuntimeState).
            settings.fuzzy_groups = jyutping_lazy_groups(m.jyutping);
            settings.fuzzy_pinyin = settings.fuzzy_groups != 0;
        }
        settings.aux_code = false;
        settings.mixed_in_chinese = false;
        settings.mixed_in_sentence = false;
        settings.shift_letter = method == "zhuyin" ? "capital" : m.jyutping.shift_letter;
        if (method == "jyutping") settings.tab_key = m.jyutping.tab_key;
        apply_pinyin(c, settings);
        c.input_mode = 0;
        c.pinyin_style = PinyinStyle::kFull;
        c.method = method;
        if (method == "jyutping") c.pinyin_scheme = "jyutping";
        // Zhuyin picks with 1-9 only: at most nine on a page (ZHUYIN_JYUTPING_DESIGN §5).
        if (method == "zhuyin") c.page_size = (std::min)(c.page_size, 9);
    } else {
        const auto& table = c.script == Language::kHant ? m.hant_pinyin : m.hans_pinyin;
        const bool shuangpin = method == "shuangpin";
        const auto it = table.find(shuangpin ? "shuangpin" : "full");
        const PinyinMethodSettings settings = it != table.end() ? it->second : PinyinMethodSettings{};
        apply_pinyin(c, settings);
        if (shuangpin) c.shuangpin_scheme = settings.shuangpin_scheme;
        c.input_mode = 0;
        c.pinyin_style = shuangpin ? PinyinStyle::kShuangpin : PinyinStyle::kFull;
        c.method = shuangpin ? "shuangpin" : "full";
    }
    apply_english(c, m.en_words);
    return c;
}

std::string_view table_id_of(std::string_view method) {
    if (method.size() <= kTablePrefix.size() || method.substr(0, kTablePrefix.size()) != kTablePrefix) return {};
    return method.substr(kTablePrefix.size());
}

bool is_table_method(std::string_view method) {
    return method == "wubi" || !table_id_of(method).empty();
}

bool is_builtin_table_id(std::string_view id) {
    return std::find(kBuiltinTableIds.begin(), kBuiltinTableIds.end(), id) != kBuiltinTableIds.end();
}

bool valid_table_id(std::string_view id) {
    if (id.empty() || id.size() > kMaxTableIdLength || is_builtin_table_id(id)) return false;
    return std::all_of(id.begin(), id.end(), [](char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_';
    });
}

std::string make_table_id(std::string_view file_name, const std::vector<std::string>& taken) {
    const size_t slash = file_name.find_last_of("/\\");
    if (slash != std::string_view::npos) file_name.remove_prefix(slash + 1);
    file_name = file_name.substr(0, file_name.find('.'));  // tiger.dict.yaml -> tiger
    std::string base;
    for (char ch : file_name) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        const bool kept = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9');
        if (kept) {
            base.push_back(ch);
        } else if (!base.empty() && base.back() != '_') {
            base.push_back('_');  // a run of other characters (a space, UTF-8 bytes) is one _
        }
    }
    base.resize(std::min(base.size(), kMaxTableIdLength - 8));  // room for "_<number>"
    while (!base.empty() && base.back() == '_') base.pop_back();
    if (base.empty()) base = "table";
    const auto free = [&](const std::string& id) {
        return valid_table_id(id) && std::find(taken.begin(), taken.end(), id) == taken.end();
    };
    std::string id = base;
    for (int n = 2; !free(id); ++n) id = base + "_" + std::to_string(n);
    return id;
}

void read_table_options(const nlohmann::json& j, TableOptions& options) {
    if (j.is_object()) read_table(j, options);
}

TableOptions table_options(const InputMethodsConfig& m, Language chinese, const std::string& method) {
    if (chinese == Language::kHans && method == "wubi") return m.hans_wubi;
    const auto& tables = chinese == Language::kHant ? m.hant_tables : m.hans_tables;
    const auto it = tables.find(method);
    return it != tables.end() ? it->second : TableOptions{};
}

TableOptions& table_options_for_edit(InputMethodsConfig& m, Language chinese, const std::string& method) {
    if (chinese == Language::kHans && method == "wubi") return m.hans_wubi;
    return (chinese == Language::kHant ? m.hant_tables : m.hans_tables)[method];
}

void normalize_table_options(TableOptions& t) {
    const TableOptions defaults;
    t.max_code_len = std::clamp(t.max_code_len, 2, 6);
    keep_if_one_of(t.empty_code, {"hint", "clear", "keep"});
    keep_if_one_of(t.select_keys, {"digits", "space_digits", "custom"});
    keep_if_one_of(t.words, {"words", "chars"});
    // Custom select keys: printable ASCII other than space, each once, at most 10.
    std::string keys;
    for (char ch : t.select_keys_custom) {
        if (ch > ' ' && ch < 0x7f && keys.find(ch) == std::string::npos && keys.size() < 10) keys.push_back(ch);
    }
    t.select_keys_custom = keys;
    if (t.select_keys == "custom" && keys.empty()) t.select_keys = defaults.select_keys;
    // The temporary pinyin key: one ASCII punctuation key.
    const bool one_mark = t.pinyin_lookup_key.size() == 1 && std::ispunct(static_cast<unsigned char>(t.pinyin_lookup_key[0]));
    if (!one_mark) t.pinyin_lookup_key = defaults.pinyin_lookup_key;
}

namespace {

// Every role of `roles` is listed in the manifest with a path.
bool roles_listed(const DictionaryManifest& manifest, std::initializer_list<std::string> roles) {
    return std::all_of(roles.begin(), roles.end(), [&](const std::string& role) {
        const DictionaryManifestFile* file = manifest.find_role(role);
        return file && !file->absolute_path.empty();
    });
}

}  // namespace

bool hant_data_installed(const DictionaryManifest& manifest) {
    // A split pack was checked as a unit when the manifest was loaded.
    if (manifest.hant_pack != HantPackStatus::kBundled) return manifest.hant_pack == HantPackStatus::kReady;
    for (const char* role : {"pinyin_hant_dict", "pinyin_hant_idx", "pinyin_hant_topn"}) {
        const DictionaryManifestFile* file = manifest.find_role(role);
        std::error_code error;
        if (!file || file->absolute_path.empty() ||
            std::filesystem::file_size(utf8_to_wide_path(file->absolute_path), error) != file->size || error) {
            return false;
        }
    }
    return true;
}

// Issue #62 P20: Traditional is offered wherever its data is installed.
bool hant_ready(const DictionaryManifest& manifest) { return hant_data_installed(manifest); }

bool jyutping_data_installed(const DictionaryManifest& manifest) {
    return roles_listed(manifest, {"jyutping_dict", "jyutping_idx", "jyutping_spellings"});
}

bool hant_method_installed(const DictionaryManifest& manifest, std::string_view method) {
    if (method == "jyutping") return jyutping_data_installed(manifest);
    if (method == "wubi") return roles_listed(manifest, {"wubi_hant_dict", "wubi_hant_prefix_index"});
    const std::string id(table_id_of(method));
    if (is_builtin_table_id(id)) {
        return roles_listed(manifest, {"table_" + id + "_dict", "table_" + id + "_index", "table_" + id + "_meta"});
    }
    return true;  // pinyin, shuangpin, zhuyin (Traditional's own data) and imported tables
}

const std::vector<std::string>& builtin_methods(Language language) {
    switch (language) {
    case Language::kEnglish: return kEnglishMethods;
    case Language::kHant: return kHantMethods;
    case Language::kMixed: return kMixedMethods;
    case Language::kHans: break;
    }
    return kHansMethods;
}

std::vector<std::string> hant_methods_not_installed(const DictionaryManifest& manifest) {
    std::vector<std::string> missing;
    for (const std::string& method : kHantMethods) {
        if (!hant_method_installed(manifest, method)) missing.push_back(method);
    }
    return missing;
}

} // namespace cxxime
