// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "input_view_model.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

#include <cxxime/mixed_shortcut.h>

#include "../engine/src/zhuyin_layout.h"
#include "aux_code_data.h"

namespace cxxime {
namespace settings {
namespace input {
namespace {

constexpr std::uint16_t kFuzzyMask = (1u << 10) - 1;  // the ten pairs (basic::kFuzzyGroupCount)

// The languages this page lists; 混输 is not one of them (its switch is on the page 高级模型).
const std::vector<Language> kAllLanguages = {Language::kHans, Language::kEnglish, Language::kHant};

constexpr char kMixedHans[] = "methods.mixed.hans";
constexpr char kMixedEn[] = "methods.mixed.en";
constexpr char kMixedHant[] = "methods.mixed.hant";
constexpr char kMixedSpace[] = "methods.mixed.space";
constexpr char kMixedExpand[] = "methods.mixed.expand_on_down";

// What kind of settings a method has.
enum class MethodKind { kNone, kPinyin, kShuangpin, kTable, kWords, kZhuyin, kJyutping };

MethodKind method_kind(Language language, const std::string& method) {
    if (language == Language::kEnglish) return method == "words" ? MethodKind::kWords : MethodKind::kNone;
    if (language == Language::kMixed) return MethodKind::kNone;
    if (method == "full") return MethodKind::kPinyin;
    if (method == "shuangpin") return MethodKind::kShuangpin;
    if (language == Language::kHant && method == "zhuyin") return MethodKind::kZhuyin;
    if (language == Language::kHant && method == "jyutping") return MethodKind::kJyutping;
    if (is_table_method(method)) return MethodKind::kTable;  // Wubi 86 or "table:<id>"
    return MethodKind::kNone;
}

// kName: a table's name (1-64 bytes); kCodeLength: 2-6; kKeys: custom select keys (1-10
// different printable ASCII keys); kMark: one ASCII punctuation key; kPairs: jyutping's lazy pairs
// (a list of different ones of JyutpingSettings' seven).
enum class FieldKind { kBool, kEnum, kMask, kScheme, kName, kCodeLength, kKeys, kMark, kPairs };

struct Field {
    const char* name;
    FieldKind kind;
    std::vector<std::string> choices;  // kEnum
};

// A pinyin method's fields; shuangpin has its scheme first.
const std::vector<Field>& pinyin_fields() {
    static const std::vector<Field> fields = {
        {"fuzzy_pinyin", FieldKind::kBool, {}},
        {"fuzzy_groups", FieldKind::kMask, {}},
        {"aux_code", FieldKind::kBool, {}},
        {"aux_code_scheme", FieldKind::kScheme, {}},
        {"aux_code_key", FieldKind::kEnum, {std::begin(aux_data::kKeyValues), std::end(aux_data::kKeyValues)}},
        {"aux_code_match", FieldKind::kEnum, {std::begin(aux_data::kMatchValues), std::end(aux_data::kMatchValues)}},
        {"aux_code_show", FieldKind::kBool, {}},
        {"mixed_in_chinese", FieldKind::kBool, {}},
        {"mixed_in_sentence", FieldKind::kBool, {}},
        {"mixed_space", FieldKind::kBool, {}},
        {"shift_letter", FieldKind::kEnum, {"english", "capital"}},  // PR #88
        {"tab_key", FieldKind::kEnum, {"cycle", "lock"}},            // issue #96
    };
    return fields;
}

const std::vector<Field>& fields_of(MethodKind kind) {
    static const std::vector<Field> none;
    static const std::vector<Field> shuangpin = [] {
        std::vector<Field> fields = {{"shuangpin_scheme", FieldKind::kScheme, {}}};
        fields.insert(fields.end(), pinyin_fields().begin(), pinyin_fields().end());
        // Issue #93: direct aux codes and the gather key (never the lead key: set_method_path).
        fields.push_back({"aux_direct", FieldKind::kBool, {}});
        fields.push_back({"aux_direct_first", FieldKind::kBool, {}});     // issue #116: before the usual first
        fields.push_back({"aux_direct_sentence", FieldKind::kBool, {}});  // issue #96: inside a sentence too
        fields.push_back({"aux_gather_key", FieldKind::kEnum, {std::begin(aux_data::kGatherKeyValues),
                                                                     std::end(aux_data::kGatherKeyValues)}});
        return fields;
    }();
    // Shared table settings, plus sentence_input only in Simplified Wubi 86 (see paths).
    static const std::vector<Field> table = {
        {"name", FieldKind::kName, {}},
        {"max_code_len", FieldKind::kCodeLength, {}},
        {"sentence_input", FieldKind::kBool, {}},
        {"auto_commit_unique", FieldKind::kBool, {}},
        {"commit_on_overflow", FieldKind::kBool, {}},
        {"commit_before_empty_code", FieldKind::kBool, {}},
        {"empty_code", FieldKind::kEnum, {"hint", "keep", "clear"}},
        {"select_keys", FieldKind::kEnum, {"digits", "space_digits", "custom"}},
        {"select_keys_custom", FieldKind::kKeys, {}},
        {"short_code_first", FieldKind::kBool, {}},
        {"words", FieldKind::kEnum, {"words", "chars"}},
        {"code_hint", FieldKind::kBool, {}},
        {"pinyin_lookup", FieldKind::kBool, {}},
        {"pinyin_lookup_key", FieldKind::kMark, {}},
    };
    static const std::vector<Field> words = {
        {"correction", FieldKind::kBool, {}},
        {"auto_space", FieldKind::kBool, {}},
    };
    // ZHUYIN_JYUTPING_DESIGN §7 and §11 (input_methods.h ZhuyinSettings / JyutpingSettings).
    static const std::vector<Field> zhuyin = {
        {"layout", FieldKind::kEnum, {"dachen", "eten", "eten26", "hsu", "ibm", "pinyin"}},
        {"mode", FieldKind::kEnum, {"sentence", "char"}},
        {"tone", FieldKind::kEnum, {"optional", "required"}},
        {"initials_only", FieldKind::kBool, {}},
        {"select_from", FieldKind::kEnum, {"before", "after"}},
        {"space", FieldKind::kEnum, {"select", "commit"}},
        {"esc", FieldKind::kEnum, {"clear", "close"}},
        {"tab_break", FieldKind::kBool, {}},
    };
    static const std::vector<Field> jyutping = {
        {"initials_only", FieldKind::kBool, {}},
        {"lazy", FieldKind::kBool, {}},
        {"lazy_pairs", FieldKind::kPairs, {}},
        {"colloquial_first", FieldKind::kBool, {}},
        {"shift_letter", FieldKind::kEnum, {"english", "capital"}},
        {"tab_key", FieldKind::kEnum, {"cycle", "lock"}},
    };
    switch (kind) {
    case MethodKind::kPinyin: return pinyin_fields();
    case MethodKind::kShuangpin: return shuangpin;
    case MethodKind::kTable: return table;
    case MethodKind::kWords: return words;
    case MethodKind::kZhuyin: return zhuyin;
    case MethodKind::kJyutping: return jyutping;
    case MethodKind::kNone: break;
    }
    return none;
}

const Field* find_field(MethodKind kind, const std::string& name) {
    for (const Field& field : fields_of(kind)) {
        if (name == field.name) return &field;
    }
    return nullptr;
}

bool contains(const std::vector<std::string>& list, const std::string& item) {
    return std::find(list.begin(), list.end(), item) != list.end();
}

std::string id(Language language) {
    return std::string(language_id(language));
}

LanguageList& list_of(InputMethodsConfig& m, Language language) {
    return language == Language::kEnglish ? m.en : language == Language::kHant ? m.hant : m.hans;
}
const LanguageList& list_of(const InputMethodsConfig& m, Language language) {
    return language == Language::kEnglish ? m.en : language == Language::kHant ? m.hant : m.hans;
}

// A pinyin method's settings; nullptr for any other method.
PinyinMethodSettings* pinyin_of(InputMethodsConfig& m, Language language, const std::string& method) {
    if (method != "full" && method != "shuangpin") return nullptr;
    if (language == Language::kHans) return &m.hans_pinyin[method];
    if (language == Language::kHant) return &m.hant_pinyin[method];
    return nullptr;
}

// The "shape_tables" entry of a language's imported table method; nullptr for any other method.
const ShapeTable* imported_table(const InputMethodsConfig& m, Language language, const std::string& method) {
    const std::string_view id = table_id_of(method);
    for (const ShapeTable& shape : m.shape_tables) {
        if (!id.empty() && shape.lang == language && shape.id == id) return &shape;
    }
    return nullptr;
}

// "methods.<l>.<m>.<field>" split; false for any other path.
bool split_method_path(const std::string& path, Language* language, std::string* method, std::string* field) {
    if (path.rfind("methods.", 0) != 0) return false;
    const std::size_t a = path.find('.', 8);
    const std::size_t b = a == std::string::npos ? a : path.find('.', a + 1);
    if (b == std::string::npos) return false;
    const auto parsed = parse_language_id(path.substr(8, a - 8));
    if (!parsed) return false;
    *language = *parsed;
    *method = path.substr(a + 1, b - a - 1);
    *field = path.substr(b + 1);
    return true;
}

// "languages.<l>.order" / ".methods": the language and which; false for any other path.
bool split_list_path(const std::string& path, Language* language, bool* ticked) {
    for (Language l : kAllLanguages) {
        const std::string prefix = "languages." + id(l) + ".";
        if (path == prefix + "order" || path == prefix + "methods") {
            *language = l;
            *ticked = path == prefix + "methods";
            return true;
        }
    }
    return false;
}

// One method's settings as {field: value} (fuzzy_groups as the bits, as basic:: shows them).
nlohmann::json method_values(const InputMethodsConfig& m, Language language, const std::string& method) {
    switch (method_kind(language, method)) {
    case MethodKind::kPinyin:
    case MethodKind::kShuangpin: {
        const auto& table = language == Language::kHant ? m.hant_pinyin : m.hans_pinyin;
        const auto it = table.find(method);
        const PinyinMethodSettings p = it != table.end() ? it->second : PinyinMethodSettings{};
        return {{"shuangpin_scheme", p.shuangpin_scheme},
                {"fuzzy_pinyin", p.fuzzy_pinyin},
                {"fuzzy_groups", static_cast<int>(p.fuzzy_groups & kFuzzyMask)},
                {"aux_code", p.aux_code},
                {"aux_code_scheme", p.aux_code_scheme},
                {"aux_code_key", aux_data::value_at(aux_data::kKeyValues,
                                                    aux_data::index_of(aux_data::kKeyValues, p.aux_code_key))},
                {"aux_code_match", aux_data::value_at(aux_data::kMatchValues,
                                                      aux_data::index_of(aux_data::kMatchValues, p.aux_code_match))},
                {"aux_code_show", p.aux_code_show},
                {"aux_direct", p.aux_direct},
                {"aux_direct_sentence", p.aux_direct_sentence},
                {"aux_direct_first", p.aux_direct_first},
                {"aux_gather_key", p.aux_gather_key},
                {"mixed_in_chinese", p.mixed_in_chinese},
                {"mixed_in_sentence", p.mixed_in_sentence},
                {"mixed_space", p.mixed_space},
                {"shift_letter", p.shift_letter},
                {"tab_key", p.tab_key}};
    }
    case MethodKind::kTable: {
        const TableOptions t = table_options(m, language, method);
        // An imported table's name is its "shape_tables" entry's; a built-in table's is its own ("").
        std::string name;
        if (const ShapeTable* shape = imported_table(m, language, method)) name = shape->name;
        return {{"name", name},
                {"max_code_len", t.max_code_len},
                {"sentence_input", t.sentence_input},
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
                {"pinyin_lookup_key", t.pinyin_lookup_key}};
    }
    case MethodKind::kWords:
        return {{"correction", m.en_words.correction}, {"auto_space", m.en_words.auto_space}};
    case MethodKind::kZhuyin: {
        const ZhuyinSettings& z = m.zhuyin;
        return {{"layout", z.layout}, {"mode", z.mode}, {"tone", z.tone}, {"initials_only", z.initials_only},
                {"select_from", z.select_from}, {"space", z.space}, {"esc", z.esc}, {"tab_break", z.tab_break}};
    }
    case MethodKind::kJyutping: {
        const JyutpingSettings& y = m.jyutping;
        return {{"initials_only", y.initials_only}, {"lazy", y.lazy}, {"lazy_pairs", y.lazy_pairs},
                {"colloquial_first", y.colloquial_first}, {"shift_letter", y.shift_letter},
                {"tab_key", y.tab_key}};
    }
    case MethodKind::kNone:
        break;
    }
    return nlohmann::json::object();
}

// Sets one field of a method (the value already checked against the field's kind).
void set_method_field(InputMethodsConfig& m, Language language, const std::string& method, const std::string& field,
                      const nlohmann::json& value) {
    if (PinyinMethodSettings* p = pinyin_of(m, language, method)) {
        if (field == "fuzzy_groups") {
            p->fuzzy_groups = static_cast<std::uint16_t>(value.get<int>());
        } else if (value.is_boolean()) {
            const bool on = value.get<bool>();
            if (field == "fuzzy_pinyin") p->fuzzy_pinyin = on;
            if (field == "aux_code") p->aux_code = on;
            if (field == "aux_code_show") p->aux_code_show = on;
            if (field == "aux_direct") p->aux_direct = on;
            if (field == "aux_direct_sentence") p->aux_direct_sentence = on;
            if (field == "aux_direct_first") p->aux_direct_first = on;
            if (field == "mixed_in_chinese") p->mixed_in_chinese = on;
            if (field == "mixed_in_sentence") p->mixed_in_sentence = on;
            if (field == "mixed_space") p->mixed_space = on;
        } else {
            const std::string text = value.get<std::string>();
            if (field == "shuangpin_scheme") p->shuangpin_scheme = text;
            if (field == "aux_code_scheme") p->aux_code_scheme = text;
            if (field == "aux_code_key") p->aux_code_key = text;
            if (field == "aux_gather_key") p->aux_gather_key = text;
            // Issue #93: a lead key the gather key had moves the gather key to the other key.
            normalize_aux_gather_key(p->aux_code_key, p->aux_gather_key);
            if (field == "aux_code_match") p->aux_code_match = text;
            if (field == "shift_letter") p->shift_letter = text;
            if (field == "tab_key") p->tab_key = text;
        }
        return;
    }
    if (method_kind(language, method) == MethodKind::kZhuyin) {
        ZhuyinSettings& z = m.zhuyin;
        if (field == "initials_only") z.initials_only = value.get<bool>();
        if (field == "tab_break") z.tab_break = value.get<bool>();
        if (value.is_string()) {
            const std::string text = value.get<std::string>();
            if (field == "layout") z.layout = text;
            if (field == "mode") z.mode = text;
            if (field == "tone") z.tone = text;
            if (field == "select_from") z.select_from = text;
            if (field == "space") z.space = text;
            if (field == "esc") z.esc = text;
        }
        return;
    }
    if (method_kind(language, method) == MethodKind::kJyutping) {
        JyutpingSettings& y = m.jyutping;
        if (field == "initials_only") y.initials_only = value.get<bool>();
        if (field == "lazy") y.lazy = value.get<bool>();
        if (field == "colloquial_first") y.colloquial_first = value.get<bool>();
        if (field == "shift_letter") y.shift_letter = value.get<std::string>();
        if (field == "tab_key") y.tab_key = value.get<std::string>();
        if (field == "lazy_pairs") {
            // Kept in the seven's own order, whatever order the page sent them in.
            y.lazy_pairs.clear();
            for (const std::string& pair : JyutpingSettings{}.lazy_pairs) {
                if (std::find(value.begin(), value.end(), pair) != value.end()) y.lazy_pairs.push_back(pair);
            }
        }
        return;
    }
    if (method_kind(language, method) == MethodKind::kTable) {
        if (field == "name") {
            for (ShapeTable& shape : m.shape_tables) {
                if (shape.lang == language && "table:" + shape.id == method) shape.name = value.get<std::string>();
            }
            return;
        }
        TableOptions& t = table_options_for_edit(m, language, method);
        if (field == "max_code_len") t.max_code_len = value.get<int>();
        if (value.is_boolean()) {
            const bool on = value.get<bool>();
            if (field == "sentence_input") t.sentence_input = on;
            if (field == "auto_commit_unique") t.auto_commit_unique = on;
            if (field == "commit_on_overflow") t.commit_on_overflow = on;
            if (field == "commit_before_empty_code") t.commit_before_empty_code = on;
            if (field == "short_code_first") t.short_code_first = on;
            if (field == "code_hint") t.code_hint = on;
            if (field == "pinyin_lookup") t.pinyin_lookup = on;
        } else if (value.is_string()) {
            const std::string text = value.get<std::string>();
            if (field == "empty_code") t.empty_code = text;
            if (field == "select_keys") t.select_keys = text;
            if (field == "select_keys_custom") t.select_keys_custom = text;
            if (field == "words") t.words = text;
            if (field == "pinyin_lookup_key") t.pinyin_lookup_key = text;
        }
        return;
    }
    if (field == "correction") m.en_words.correction = value.get<bool>();
    if (field == "auto_space") m.en_words.auto_space = value.get<bool>();
}

// A JSON array of distinct strings, each one of `known`.
bool read_ids(const nlohmann::json& value, const std::vector<std::string>& known, std::vector<std::string>* out,
              general::SetError* error) {
    if (!value.is_array()) {
        *error = general::SetError::kWrongType;
        return false;
    }
    out->clear();
    for (const auto& item : value) {
        if (!item.is_string()) {
            *error = general::SetError::kWrongType;
            return false;
        }
        const std::string text = item.get<std::string>();
        if (!contains(known, text) || contains(*out, text)) {
            *error = general::SetError::kBadValue;
            return false;
        }
        out->push_back(text);
    }
    return true;
}

std::vector<std::string> shown_ids(bool hant_ready) {
    std::vector<std::string> ids;
    for (Language language : shown_languages(hant_ready)) ids.push_back(id(language));
    return ids;
}

// The ticked items of `ticked` in the order of `order`.
std::vector<std::string> in_order(const std::vector<std::string>& order, const std::vector<std::string>& ticked) {
    std::vector<std::string> out;
    for (const std::string& item : order) {
        if (contains(ticked, item)) out.push_back(item);
    }
    return out;
}

void set_current_method(Config& config, Language language, const std::string& method) {
    if (language == Language::kHans) set_input_style(config, method);
    if (language == Language::kEnglish) config.english.word_mode = method == "words";
    if (language == Language::kHant) config.input_methods.hant_input_style = method;
}

// The rule "the method in use is ticked": after the ticks change, "in use" moves to the first.
void keep_current_ticked(Config& config, Language language) {
    const LanguageList& list = list_of(config.input_methods, language);
    if (!contains(list.methods, current_method(config, language))) {
        set_current_method(config, language, list.methods.front());
    }
}

// Sets one of the languages.* lists; the rules of the header.
general::SetError set_list(Config& config, const std::string& path, const nlohmann::json& value, bool hant_ready) {
    InputMethodsConfig& m = config.input_methods;
    general::SetError error = general::SetError::kNone;
    std::vector<std::string> ids;
    Language language = Language::kHans;
    bool ticked = false;
    if (path == "languages.order" || path == "languages.cycle") {
        const std::vector<std::string> shown = shown_ids(hant_ready);
        if (!read_ids(value, shown, &ids, &error)) return error;
        std::vector<std::string> order, cycle;
        for (Language l : m.language_order) order.push_back(id(l));
        for (Language l : m.language_cycle) cycle.push_back(id(l));
        if (path == "languages.order") {
            if (ids.size() != shown.size()) return general::SetError::kBadValue;
            // The shown languages take the shown places in the new order; a hidden one keeps its place.
            std::size_t next = 0;
            for (std::string& item : order) {
                if (contains(shown, item)) item = ids[next++];
            }
        } else {
            if (ids.empty()) return general::SetError::kBadValue;
            for (const std::string& item : cycle) {
                if (!contains(shown, item)) ids.push_back(item);  // a hidden language stays as it is
            }
            cycle = ids;
        }
        m.language_order.clear();
        for (const std::string& item : order) m.language_order.push_back(*parse_language_id(item));
        m.language_cycle.clear();
        for (const std::string& item : in_order(order, cycle)) m.language_cycle.push_back(*parse_language_id(item));
        return general::SetError::kNone;
    }
    if (!split_list_path(path, &language, &ticked)) return general::SetError::kUnknownPath;
    const std::vector<std::string> known = methods_of(config, language);
    if (!read_ids(value, known, &ids, &error)) return error;
    LanguageList& list = list_of(m, language);
    if (ticked) {
        if (ids.empty()) return general::SetError::kBadValue;
        list.methods = in_order(list.order, ids);
        keep_current_ticked(config, language);
    } else {
        if (ids.size() != known.size()) return general::SetError::kBadValue;
        list.order = ids;
        list.methods = in_order(list.order, list.methods);
    }
    return general::SetError::kNone;
}

// Sets the method a language uses now; an unticked one is ticked.
general::SetError set_current(Config& config, Language language, const std::string& method) {
    if (!contains(methods_of(config, language), method)) return general::SetError::kBadValue;
    // engine.input_style has no value for an imported table yet (zhiyi-server's tables, S5).
    if (language == Language::kHans && !table_id_of(method).empty()) return general::SetError::kBadValue;
    LanguageList& list = list_of(config.input_methods, language);
    if (!contains(list.methods, method)) {
        list.methods.push_back(method);
        list.methods = in_order(list.order, list.methods);
    }
    set_current_method(config, language, method);
    return general::SetError::kNone;
}

general::SetError set_mixed(MixedSettings& mixed, const std::string& path, const nlohmann::json& value) {
    if (path == kMixedEn || path == kMixedSpace || path == kMixedExpand) {
        if (!value.is_boolean()) return general::SetError::kWrongType;
        (path == kMixedEn ? mixed.en : path == kMixedSpace ? mixed.space : mixed.expand_on_down) = value.get<bool>();
        return general::SetError::kNone;
    }
    if (!value.is_string()) return general::SetError::kWrongType;
    const std::string method = value.get<std::string>();
    const bool hans = path == kMixedHans;
    const std::vector<std::string> methods = hans ? std::vector<std::string>{"full", "shuangpin"}
                                                  : std::vector<std::string>{"full", "zhuyin", "jyutping"};
    if (!contains(methods, method)) return general::SetError::kBadValue;
    (hans ? mixed.hans : mixed.hant) = method;
    return general::SetError::kNone;
}

general::SetError set_method_path(Config& config, Language language, const std::string& method,
                                  const std::string& name, const nlohmann::json& value, const SetContext& context) {
    const Field* field = find_field(method_kind(language, method), name);
    if (!field) return general::SetError::kUnknownPath;
    const std::string path = "methods." + id(language) + "." + method + "." + name;
    if (!enabled(config, path)) return general::SetError::kDisabled;
    switch (field->kind) {
    case FieldKind::kBool:
        if (!value.is_boolean()) return general::SetError::kWrongType;
        break;
    case FieldKind::kMask: {
        if (!value.is_number_integer()) return general::SetError::kWrongType;
        const auto mask = value.get<long long>();
        if (mask <= 0 || mask > kFuzzyMask) return general::SetError::kBadValue;  // as engine.fuzzy_groups
        break;
    }
    case FieldKind::kEnum:
        if (!value.is_string()) return general::SetError::kWrongType;
        if (!contains(field->choices, value.get<std::string>())) return general::SetError::kBadValue;
        break;
    case FieldKind::kName: {
        if (!value.is_string()) return general::SetError::kWrongType;
        const std::string text = value.get<std::string>();
        if (text.empty() || text.size() > kMaxTableNameBytes || text.find_first_of("\r\n\t") != std::string::npos) {
            return general::SetError::kBadValue;
        }
        break;
    }
    case FieldKind::kCodeLength: {
        if (!value.is_number_integer()) return general::SetError::kWrongType;
        const auto length = value.get<long long>();
        if (length < 2 || length > 6) return general::SetError::kBadValue;
        break;
    }
    case FieldKind::kKeys:
    case FieldKind::kMark: {
        if (!value.is_string()) return general::SetError::kWrongType;
        const std::string text = value.get<std::string>();
        TableOptions check;
        if (field->kind == FieldKind::kKeys) {
            check.select_keys = "custom";
            check.select_keys_custom = text;
        } else {
            check.pinyin_lookup_key = text;
        }
        normalize_table_options(check);
        // Kept as given only when it is good: no repeats, at most 10, one mark.
        const std::string kept = field->kind == FieldKind::kKeys ? check.select_keys_custom : check.pinyin_lookup_key;
        if (text.empty() || kept != text) return general::SetError::kBadValue;
        break;
    }
    case FieldKind::kPairs: {
        general::SetError error = general::SetError::kNone;
        std::vector<std::string> pairs;
        if (!read_ids(value, JyutpingSettings{}.lazy_pairs, &pairs, &error)) return error;
        break;
    }
    case FieldKind::kScheme: {
        if (!value.is_string()) return general::SetError::kWrongType;
        const SchemeKind kind = name == "shuangpin_scheme" ? SchemeKind::kShuangpin : SchemeKind::kAuxCode;
        const std::string text = value.get<std::string>();
        const std::string configured = method_values(config.input_methods, language, method)[name].get<std::string>();
        if (text.empty() || !context.scheme_ok || !context.scheme_ok(kind, text, configured)) {
            return general::SetError::kBadValue;
        }
        break;
    }
    }
    if (name == "aux_gather_key" && value == method_values(config.input_methods, language, method)["aux_code_key"]) {
        return general::SetError::kBadValue;  // issue #93: never the lead key
    }
    if (name == "select_keys" && value == "custom" &&
        table_options(config.input_methods, language, method).select_keys_custom.empty()) {
        return general::SetError::kBadValue;  // the keys first (select_keys_custom)
    }
    set_method_field(config.input_methods, language, method, name, value);
    return general::SetError::kNone;
}

}  // namespace

const std::vector<std::string>& known_methods(Language language) {
    return cxxime::builtin_methods(language);
}

std::vector<Language> shown_languages(bool hant_ready) {
    std::vector<Language> out = {Language::kHans, Language::kEnglish};
    if (hant_ready) out.push_back(Language::kHant);
    return out;
}

std::vector<std::string> methods_of(const Config& config, Language language) {
    return list_of(config.input_methods, language).order;
}

std::vector<std::string> paths(bool hant_ready) {
    return paths(Config{}, hant_ready);
}

std::vector<std::string> paths(const Config& config, bool hant_ready) {
    std::vector<std::string> out = {"languages.order", "languages.cycle", "languages.memory_scope"};
    for (Language language : shown_languages(hant_ready)) {
        out.push_back("languages." + id(language) + ".order");
        out.push_back("languages." + id(language) + ".methods");
    }
    out.push_back("engine.input_style");
    out.push_back("english.word_mode");
    if (hant_ready) {
        out.push_back("languages.zh_hant.input_style");
        out.push_back("languages.zh_hant.variant");
    }
    for (Language language : shown_languages(hant_ready)) {
        for (const std::string& method : methods_of(config, language)) {
            for (const Field& field : fields_of(method_kind(language, method))) {
                if (std::string_view(field.name) == "sentence_input" &&
                    (language != Language::kHans || method != "wubi")) continue;
                out.push_back("methods." + id(language) + "." + method + "." + field.name);
            }
        }
    }
    out.push_back(kMixedHans);
    out.push_back(kMixedEn);
    if (hant_ready) out.push_back(kMixedHant);
    out.push_back(kMixedSpace);
    out.push_back(kMixedExpand);
    return out;
}

nlohmann::json value(const Config& config, const std::string& path, bool hant_ready) {
    const std::vector<std::string> all = paths(config, hant_ready);
    if (!contains(all, path)) return nullptr;
    const InputMethodsConfig& m = config.input_methods;
    const std::vector<std::string> shown = shown_ids(hant_ready);
    if (path == "languages.order" || path == "languages.cycle") {
        nlohmann::json ids = nlohmann::json::array();
        for (Language l : path == "languages.order" ? m.language_order : m.language_cycle) {
            if (contains(shown, id(l))) ids.push_back(id(l));
        }
        // Only a hidden language ticked: the IME types the first usable one, so the page shows that.
        if (ids.empty()) {
            for (Language l : usable_cycle(config, hant_ready)) ids.push_back(id(l));
        }
        return ids;
    }
    Language language = Language::kHans;
    bool ticked = false;
    if (split_list_path(path, &language, &ticked)) {
        const LanguageList& list = list_of(m, language);
        return ticked ? list.methods : list.order;
    }
    if (path == "engine.input_style") return current_method(config, Language::kHans);
    if (path == "english.word_mode") return config.english.word_mode;
    if (path == "languages.memory_scope") return m.memory_scope;
    if (path == "languages.zh_hant.input_style") return m.hant_input_style;
    if (path == "languages.zh_hant.variant") return m.hant_variant;
    std::string method, field;
    if (path == kMixedHans) return m.mixed_settings.hans;
    if (path == kMixedEn) return m.mixed_settings.en;
    if (path == kMixedHant) return m.mixed_settings.hant;
    if (path == kMixedSpace) return m.mixed_settings.space;
    if (path == kMixedExpand) return m.mixed_settings.expand_on_down;
    if (split_method_path(path, &language, &method, &field)) return method_values(m, language, method)[field];
    return nullptr;
}

bool enabled(const Config& config, const std::string& path) {
    Language language = Language::kHans;
    std::string method, field;
    // As style.expand_on_down: the vertical layout has no panel.
    if (path == kMixedExpand) return config.layout == "horizontal";
    if (!split_method_path(path, &language, &method, &field)) return true;
    const nlohmann::json values = method_values(config.input_methods, language, method);
    if (field == "fuzzy_groups") return values.value("fuzzy_pinyin", false);
    if (method_kind(language, method) == MethodKind::kTable) {
        // Built-in tables keep their name; Wubi 86's length and order are its own (shown only).
        if (field == "name") return imported_table(config.input_methods, language, method) != nullptr;
        if (field == "max_code_len" || field == "short_code_first") return method != "wubi";
        if (field == "auto_commit_unique" || field == "commit_on_overflow" ||
            field == "commit_before_empty_code" || field == "empty_code") {
            return !values.value("sentence_input", false);
        }
        if (field == "pinyin_lookup_key") return values.value("pinyin_lookup", false);
        return true;
    }
    // Zhuyin's initials alone end no syllable while the tone must be typed (DESIGN §3).
    if (method_kind(language, method) == MethodKind::kZhuyin) {
        return field != "initials_only" || values.value("tone", std::string()) == "optional";
    }
    if (field == "lazy_pairs") return values.value("lazy", false);
    if (field == "aux_gather_key" || field == "aux_direct_sentence" || field == "aux_direct_first") {
        return values.value("aux_code", false) && values.value("aux_direct", false);
    }
    if (field == "aux_direct") return values.value("aux_code", false);
    if (field.rfind("aux_code_", 0) == 0) return values.value("aux_code", false);
    return true;
}

general::SetError set(Config& config, const std::string& path, const nlohmann::json& value,
                      const SetContext& context) {
    if (!contains(paths(config, context.hant_ready), path)) return general::SetError::kUnknownPath;
    Config changed = config;
    general::SetError error = general::SetError::kNone;
    Language language = Language::kHans;
    std::string method, field;
    bool ticked = false;
    if (path == "engine.input_style" || path == "languages.zh_hant.input_style") {
        if (!value.is_string()) return general::SetError::kWrongType;
        error = set_current(changed, path == "engine.input_style" ? Language::kHans : Language::kHant,
                            value.get<std::string>());
    } else if (path == "english.word_mode") {
        if (!value.is_boolean()) return general::SetError::kWrongType;
        error = set_current(changed, Language::kEnglish, value.get<bool>() ? "words" : "letters");
    } else if (path == "languages.memory_scope") {
        if (!value.is_string()) return general::SetError::kWrongType;
        if (value != "global" && value != "app") return general::SetError::kBadValue;
        changed.input_methods.memory_scope = value.get<std::string>();
    } else if (path == "languages.zh_hant.variant") {
        // Traditional's punctuation is its own table since #62 (punctuation.zh_hant.*, web_api_basic.cc).
        if (!value.is_string()) return general::SetError::kWrongType;
        const std::string text = value.get<std::string>();
        // "auto" is what a new user has; the page only shows it, an AI app can put it back.
        if (!contains(std::vector<std::string>{"auto", "generic", "tw", "hk"}, text)) return general::SetError::kBadValue;
        changed.input_methods.hant_variant = text;
    } else if (path == "languages.order" || path == "languages.cycle" ||
               split_list_path(path, &language, &ticked)) {
        error = set_list(changed, path, value, context.hant_ready);
    } else if (path == kMixedHans || path == kMixedEn || path == kMixedHant || path == kMixedSpace || path == kMixedExpand) {
        if (!enabled(config, path)) return general::SetError::kDisabled;
        error = set_mixed(changed.input_methods.mixed_settings, path, value);
    } else if (split_method_path(path, &language, &method, &field)) {
        error = set_method_path(changed, language, method, field, value, context);
    } else {
        error = general::SetError::kUnknownPath;
    }
    if (error != general::SetError::kNone) return error;
    // Only a change of the lists or the methods' settings puts them in the user file: choosing the
    // method in use alone is the old key (engine.input_style, english.word_mode) as before.
    if (!same_input_methods(changed.input_methods, config.input_methods)) {
        changed.input_methods.in_user_file = true;
        flat_from_input_methods(changed);
    }
    config = std::move(changed);
    return general::SetError::kNone;
}

bool mixed_ticked(const Config& config) { return mixed_wanted(config); }

void tick_mixed(Config& config, bool on) {
    if (mixed_ticked(config) == on) return;
    InputMethodsConfig& m = config.input_methods;
    if (on) {
        m.language_cycle.push_back(Language::kMixed);  // legacy on-disk flag, outside the switch key's cycle
    } else {
        m.language_cycle.erase(std::remove(m.language_cycle.begin(), m.language_cycle.end(), Language::kMixed),
                               m.language_cycle.end());
        if (m.language_cycle.empty()) m.language_cycle.push_back(Language::kHans);
    }
    m.in_user_file = true;
    flat_from_input_methods(config);
}

std::string current_method(const Config& config, Language language) {
    if (language == Language::kEnglish) return config.english.word_mode ? "words" : "letters";
    if (language == Language::kHant) return config.input_methods.hant_input_style;
    return input_style_of(config);
}

bool copy_from(Config& config, Language language, const std::string& method, Language from_language,
               const std::string& from_method) {
    if (language == from_language && method == from_method) return false;
    InputMethodsConfig& m = config.input_methods;
    if (method_kind(language, method) == MethodKind::kTable) {
        // Between tables: not the name, the language or the longest code (DESIGN §3.4.8); Wubi 86
        // keeps its own order too.
        if (method_kind(from_language, from_method) != MethodKind::kTable ||
            !contains(methods_of(config, language), method) || !contains(methods_of(config, from_language), from_method)) {
            return false;
        }
        TableOptions& to = table_options_for_edit(m, language, method);
        const TableOptions kept = to;
        to = table_options(m, from_language, from_method);
        to.name = kept.name;
        to.max_code_len = kept.max_code_len;
        to.sentence_input = kept.sentence_input;
        if (method == "wubi") to.short_code_first = kept.short_code_first;
        m.in_user_file = true;
        flat_from_input_methods(config);
        return true;
    }
    PinyinMethodSettings* to = pinyin_of(m, language, method);
    const PinyinMethodSettings* from = pinyin_of(m, from_language, from_method);
    if (!to || !from) return false;  // only pinyin methods share their kind of settings
    const PinyinMethodSettings kept = *to;
    *to = *from;
    if (method != "shuangpin" || from_method != "shuangpin") {
        // Shuangpin's own settings stay (issue #93: direct aux codes too); the gather key never the lead key.
        to->shuangpin_scheme = kept.shuangpin_scheme;
        to->aux_direct = kept.aux_direct;
        to->aux_direct_sentence = kept.aux_direct_sentence;
        to->aux_direct_first = kept.aux_direct_first;
        to->aux_gather_key = kept.aux_gather_key;
        normalize_aux_gather_key(to->aux_code_key, to->aux_gather_key);
    }
    m.in_user_file = true;
    flat_from_input_methods(config);
    return true;
}

bool reset(Config& config, Language language, const std::string& method, const Config& defaults) {
    InputMethodsConfig& m = config.input_methods;
    InputMethodsConfig fresh = defaults.input_methods;
    switch (method_kind(language, method)) {
    case MethodKind::kPinyin:
    case MethodKind::kShuangpin: {
        PinyinMethodSettings* to = pinyin_of(m, language, method);
        const std::string scheme = to->shuangpin_scheme;
        *to = *pinyin_of(fresh, language, method);
        to->shuangpin_scheme = scheme;
        break;
    }
    case MethodKind::kTable:
        if (!contains(methods_of(config, language), method)) return false;
        // Wubi 86 (either language): data\default.json's; an imported table: reset_table.
        if (!table_id_of(method).empty()) return false;
        table_options_for_edit(m, language, method) = table_options(fresh, Language::kHans, "wubi");
        if (language != Language::kHans) m.hant_tables["wubi"].sentence_input = false;
        break;
    case MethodKind::kWords:
        m.en_words = fresh.en_words;
        break;
    case MethodKind::kZhuyin:
        m.zhuyin = fresh.zhuyin;
        break;
    case MethodKind::kJyutping:
        m.jyutping = fresh.jyutping;
        break;
    case MethodKind::kNone:
        return false;
    }
    m.in_user_file = true;
    flat_from_input_methods(config);
    return true;
}

bool reset_table(Config& config, Language language, const std::string& method, const TableOptions& from_file) {
    if (method_kind(language, method) != MethodKind::kTable || table_id_of(method).empty() ||
        !contains(methods_of(config, language), method)) {
        return false;
    }
    TableOptions options = from_file;
    options.name.clear();  // the name stays the "shape_tables" entry's
    options.sentence_input = false;
    normalize_table_options(options);
    table_options_for_edit(config.input_methods, language, method) = options;
    config.input_methods.in_user_file = true;
    flat_from_input_methods(config);
    return true;
}

void keep_method_in_use_ticked(Config& config, Language language) {
    keep_current_ticked(config, language);
}

std::vector<std::string> scheme_refs(const Config& config, SchemeKind kind) {
    const bool shuangpin = kind == SchemeKind::kShuangpin;
    std::vector<std::string> refs = {shuangpin ? config.shuangpin_scheme : config.advanced.aux_code_scheme};
    if (!config.input_methods.in_user_file) return refs;
    for (Language language : {Language::kHans, Language::kHant}) {
        for (const char* method : {"full", "shuangpin"}) {
            if (shuangpin && std::string(method) != "shuangpin") continue;
            const nlohmann::json values = method_values(config.input_methods, language, method);
            const std::string ref = values[shuangpin ? "shuangpin_scheme" : "aux_code_scheme"].get<std::string>();
            if (!contains(refs, ref)) refs.push_back(ref);
        }
    }
    return refs;
}

void replace_scheme(Config& config, SchemeKind kind, const std::string& from, const std::string& to) {
    const bool shuangpin = kind == SchemeKind::kShuangpin;
    std::string& old_key = shuangpin ? config.shuangpin_scheme : config.advanced.aux_code_scheme;
    if (old_key == from) old_key = to;
    for (Language language : {Language::kHans, Language::kHant}) {
        for (const char* method : {"full", "shuangpin"}) {
            PinyinMethodSettings* p = pinyin_of(config.input_methods, language, method);
            std::string& ref = shuangpin ? p->shuangpin_scheme : p->aux_code_scheme;
            if (ref == from) ref = to;
        }
    }
}

nlohmann::json scheme_patch(const Config& saved, SchemeKind kind, const std::string& from, const std::string& to) {
    const bool shuangpin = kind == SchemeKind::kShuangpin;
    nlohmann::json patch = nlohmann::json::object();
    if ((shuangpin ? saved.shuangpin_scheme : saved.advanced.aux_code_scheme) == from) {
        if (shuangpin) patch["engine"]["shuangpin_scheme"] = to;
        else patch["advanced"]["aux_code_scheme"] = to;
    }
    if (!saved.input_methods.in_user_file) return patch;  // the file has no "methods" to patch
    const char* field = shuangpin ? "shuangpin_scheme" : "aux_code_scheme";
    for (Language language : {Language::kHans, Language::kHant}) {
        for (const char* method : {"full", "shuangpin"}) {
            if (shuangpin && std::string(method) != "shuangpin") continue;
            if (method_values(saved.input_methods, language, method)[field] == from) {
                patch["methods"][id(language)][method][field] = to;
            }
        }
    }
    return patch;
}

nlohmann::json now_json(const Config& saved, const nlohmann::json& state, bool hant_ready, bool mixed_ready) {
    const std::vector<Language> cycle = usable_cycle(saved, hant_ready);
    Language language = cycle.front();
    std::optional<Language> stored;
    if (saved.input_methods.memory_scope == "app") {
        stored = cycle.front();  // a new app starts on the first ordinary language
    } else if (state.is_object() && state.contains("language") && state["language"].is_string()) {
        stored = parse_language_id(state["language"].get<std::string>());
    } else if (state.is_object() && state.contains("chinese_mode") && state["chinese_mode"].is_boolean()) {
        stored = state["chinese_mode"].get<bool>() ? Language::kHans : Language::kEnglish;
    }
    // A settings preview supplies the readiness of its draft, which may differ from the saved switch.
    const bool mixed = stored == Language::kMixed && active_mixed_shortcut(saved, mixed_ready).enabled();
    if (stored == Language::kMixed && state.contains("mixed_return")) {
        // Mirror the server's return target if the key, model or language is no longer usable.
        const auto& back = state.at("mixed_return");
        if (back.is_object() && back.contains("language") && back.at("language").is_string() &&
            back.contains("full_shape") && back.at("full_shape").is_boolean() &&
            back.contains("chinese_punct") && back.at("chinese_punct").is_boolean()) {
            stored = parse_language_id(back.at("language").get<std::string>());
        }
    }
    if (stored && std::find(cycle.begin(), cycle.end(), *stored) != cycle.end()) language = *stored;
    std::string method = current_method(saved, language);
    const LanguageList& list = list_of(saved.input_methods, language);
    if (!contains(list.methods, method)) method = list.methods.front();  // as zhiyi-server types
    return {{"language", id(language)}, {"method", method}, {"mixed", mixed}};
}

nlohmann::json zhuyin_keyboard(const std::string& layouts_json, const std::string& layout) {
    nlohmann::json keys = nlohmann::json::object();
    std::vector<ZhuyinLayout> layouts;
    std::string error;
    const ZhuyinLayout* found =
        parse_zhuyin_layouts(layouts_json, &layouts, &error) ? find_zhuyin_layout(layouts, layout) : nullptr;
    if (!found) return {{"keys", keys}};
    const auto key_of = [&keys](char key) -> nlohmann::json& {
        nlohmann::json& k = keys[std::string(1, key)];
        if (k.is_null()) k = {{"initials", nlohmann::json::array()}, {"finals", nlohmann::json::array()},
                              {"tones", nlohmann::json::array()}};
        return k;
    };
    // A symbol into the key's initials (ㄅ … ㄙ) or finals, once.
    const auto add = [&key_of](char key, const std::string& symbol) {
        const bool initial = symbol >= "\xE3\x84\x85" && symbol <= "\xE3\x84\x99";
        nlohmann::json& list = key_of(key)[initial ? "initials" : "finals"];
        if (std::find(list.begin(), list.end(), symbol) == list.end()) list.push_back(symbol);
    };
    for (const ZhuyinLayout::Key& key : found->keys) {
        add(key.key, key.first);
        if (!key.second.empty()) add(key.key, key.second);
        // 26-key: what the key's initial becomes by the layout's rules (许氏 j: ㄓ and ㄐ, l: ㄌ ㄥ ㄦ),
        // as the layout tables of ZHUYIN_JYUTPING_DESIGN §1 show them.
        for (const auto* changes : {&found->before_u_or_rime, &found->before_i_yu, &found->after_i_yu,
                                    &found->alone_at_tone}) {
            for (const ZhuyinLayout::Change& change : *changes) {
                if (change.from == key.first) add(key.key, change.to);
            }
        }
    }
    for (const auto& [key, tone] : found->tones) {
        const std::string_view mark = zhuyin_tone_mark(tone);
        key_of(key)["tones"].push_back(mark.empty() ? std::string("\xCB\x89") : std::string(mark));  // tone 1: ˉ
    }
    return {{"keys", keys}};
}

}  // namespace input
}  // namespace settings
}  // namespace cxxime
