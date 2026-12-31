// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/config.h>
#include <cxxime/context_budget.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <thread>
#include <utility>

#include <json.hpp>

#include <cxxime/input_limits.h>
#include <cxxime/logging.h>
#include <cxxime/model_provider.h>
#include <cxxime/pinyin_scheme.h>
#include <cxxime/punctuation.h>
#include <cxxime/scheme_package.h>
#include <cxxime/utf8_path.h>

namespace cxxime {

// A number outside the range of int (3000000000, 1e30) saturates at INT_MIN / INT_MAX instead of
// being converted undefined; a fraction is cut (64.9 gives 64), as get<int> did.
template <typename Json>
static void load_int(Json& obj, const char* key, int& val) {
    if (!obj.contains(key) || !obj[key].is_number()) return;
    const double number = obj[key].template get<double>();
    if (number >= 2147483647.0) {
        val = (std::numeric_limits<int>::max)();
    } else if (number <= -2147483648.0) {
        val = (std::numeric_limits<int>::min)();
    } else {
        val = static_cast<int>(number);
    }
}

template <typename Json>
static void load_string(Json& obj, const char* key, std::string& val) {
    if (obj.contains(key) && obj[key].is_string()) val = obj[key].get<std::string>();
}

template <typename Json>
static void load_bool(Json& obj, const char* key, bool& val) {
    if (obj.contains(key) && obj[key].is_boolean()) val = obj[key].get<bool>();
}

template <typename Json>
static void load_double(Json& obj, const char* key, double& val) {
    if (obj.contains(key) && obj[key].is_number()) val = obj[key].template get<double>();
}

// False when the key is present but not a valid shortcut (the value is then disabled).
template <typename Json>
static bool load_keyboard_shortcut(Json& obj, const char* key, KeyboardShortcut& value,
                                   bool (*validator)(const KeyboardShortcut&)) {
    if (!obj.contains(key)) {
        return true;
    }
    KeyboardShortcut parsed;
    if (obj[key].is_string() &&
        parse_keyboard_shortcut(obj[key].template get<std::string>(), &parsed) &&
        validator(parsed)) {
        value = parsed;
        return true;
    }
    value = {};
    return false;
}

// One value of the custom punctuation ("punctuation" in config.json): a string types it, a
// [left, right] array is a pair; anything else (or a value Settings would not accept) is unset.
static std::optional<PunctEntry> load_punctuation_value(const nlohmann::json& value) {
    PunctEntry entry{};
    if (value.is_string()) {
        entry.type = PunctType::COMMIT;
        entry.commit = value.get<std::string>();
    } else if (value.is_array() && value.size() == 2 && value[0].is_string() &&
               value[1].is_string()) {
        entry.type = PunctType::PAIR;
        entry.pair = {value[0].get<std::string>(), value[1].get<std::string>()};
    } else {
        return std::nullopt;
    }
    if (!valid_punctuation_entry(entry)) return std::nullopt;
    return entry;
}

static nlohmann::json punctuation_value_json(const PunctEntry& entry) {
    if (entry.type == PunctType::PAIR && entry.pair.size() == 2) {
        return nlohmann::json::array({entry.pair[0], entry.pair[1]});
    }
    return entry.commit;
}

static nlohmann::json punctuation_keys_json(const std::vector<PunctuationKeyConfig>& keys) {
    nlohmann::json list = nlohmann::json::array();
    for (const PunctuationKeyConfig& custom : keys) {
        nlohmann::json item;
        item["key"] = std::string(1, custom.key);
        if (custom.half_shape) item["half"] = punctuation_value_json(*custom.half_shape);
        if (custom.full_shape) item["full"] = punctuation_value_json(*custom.full_shape);
        if (custom.join_code) item["join_code"] = *custom.join_code;
        list.push_back(std::move(item));
    }
    return list;
}

// The custom punctuation keys; the list in the file replaces the one before (the package's).
static void load_punctuation(const nlohmann::json& list, std::vector<PunctuationKeyConfig>& keys) {
    keys.clear();
    for (const auto& item : list) {
        if (!item.is_object() || !item.contains("key") || !item["key"].is_string()) continue;
        const std::string key = item["key"].get<std::string>();
        if (key.size() != 1 || !is_custom_punctuation_key(key[0])) continue;
        PunctuationKeyConfig custom;
        custom.key = key[0];
        if (item.contains("half")) custom.half_shape = load_punctuation_value(item["half"]);
        if (item.contains("full")) custom.full_shape = load_punctuation_value(item["full"]);
        if (item.contains("join_code") && item["join_code"].is_boolean()) {
            custom.join_code = item["join_code"].get<bool>();
        }
        if (!custom.half_shape && !custom.full_shape && !custom.join_code) continue;
        const auto same_key = [&](const PunctuationKeyConfig& k) { return k.key == custom.key; };
        keys.erase(std::remove_if(keys.begin(), keys.end(), same_key), keys.end());
        keys.push_back(std::move(custom));
    }
}

// A page key (shortcuts.page_up / page_down) is one of `allowed` or "" for none; anything else
// in the file is none.
template <typename Json>
static void load_page_key(Json& obj, const char* key, const char* allowed, char& value) {
    if (!obj.contains(key)) {
        return;
    }
    const std::string text = obj[key].is_string() ? obj[key].template get<std::string>() : "?";
    value = 0;
    if (text.size() == 1 && text[0] != '\0' && std::strchr(allowed, text[0])) {
        value = text[0];
    } else if (!text.empty()) {
        CXXIME_LOG(L"Config: shortcuts.%S is not one of %S, no page key", key, allowed);
    }
}

// Fuzzy pinyin pairs in the config file ("fuzzy_groups": ["z_zh", ...]).
bool switch_keys_valid(const Config& config) {
    const KeyboardShortcut* keys[] = {&config.ascii_toggle_shortcut,
                                      &config.english_style_shortcut,
                                      &config.punct_toggle_shortcut,
                                      &config.shape_toggle_shortcut,
                                      &config.voice_input_shortcut};
    for (size_t i = 0; i < std::size(keys); ++i) {
        if (!keys[i]->enabled()) continue;
        if (!is_valid_input_mode_shortcut(*keys[i]) || *keys[i] == config.activate_ime_shortcut) {
            return false;
        }
        for (size_t j = 0; j < i; ++j) {
            if (*keys[i] == *keys[j]) return false;
        }
    }
    return true;
}

void drop_taken_correct_shortcut(Config& config) {
    KeyboardShortcut& mine = config.correct_shortcut;
    bool taken = !is_valid_input_mode_shortcut(mine);
    for (const KeyboardShortcut* other : {&config.ascii_toggle_shortcut, &config.english_style_shortcut, &config.punct_toggle_shortcut,
                                          &config.shape_toggle_shortcut, &config.voice_input_shortcut, &config.activate_ime_shortcut}) {
        taken = taken || mine == *other;
    }
    if (taken) mine = {};
}

bool is_reserved_mixed_shortcut(const KeyboardShortcut& key) {
    return key.modifiers == kKeyModifierControl && key.virtual_key >= '0' && key.virtual_key <= '9';
}

KeyboardShortcut usable_mixed_shortcut(const Config& config) {
    const auto& key = config.mixed_shortcut;
    if (!key.enabled() || !is_valid_input_mode_shortcut(key) || is_reserved_mixed_shortcut(key)) return {};
    for (const auto& other : {config.ascii_toggle_shortcut, config.english_style_shortcut, config.punct_toggle_shortcut,
                              config.shape_toggle_shortcut, config.voice_input_shortcut, config.activate_ime_shortcut,
                              config.correct_shortcut}) {
        if (key == other) return {};
    }
    return key;
}

void reset_switch_keys(Config& config) {
    const Config defaults;
    config.ascii_toggle_shortcut = {};
    config.english_style_shortcut = defaults.english_style_shortcut;
    config.mixed_shortcut = defaults.mixed_shortcut;
    config.punct_toggle_shortcut = {};
    config.shape_toggle_shortcut = {};
    config.voice_input_shortcut = {};
    // "code": the letters typed so far are committed, then the mode switches.
    config.ascii_switch_key["Shift_L"] = "code";
    config.ascii_switch_key["Shift_R"] = "code";
    config.ascii_switch_key["Control_L"] = "noop";
    config.ascii_switch_key["Control_R"] = "noop";
    config.ascii_switch_key["Alt_L"] = "noop";
    config.ascii_switch_key["Alt_R"] = "noop";
    if (config.english_style_shortcut == config.activate_ime_shortcut) config.english_style_shortcut = {};
}

// Before 1.9.5 Ctrl+. and Shift+Space were the defaults for punctuation and full/half width, and a user file had
// no such keys until Settings saved it. New installs have none, and their file says so ("disabled"): it is a copy
// of the package's data/default.json, or written by the server (ConfigStore::initialize). So a user file without
// the keys is an earlier user's, and is read over the old ones. The file itself is never changed for this.
static void start_from_old_switch_keys(Config& config) {
    config.punct_toggle_shortcut = {kKeyModifierControl, 0xBE /* VK_OEM_PERIOD */};
    config.shape_toggle_shortcut = {kKeyModifierShift, 0x20 /* VK_SPACE */};
}

static const std::pair<uint16_t, const char*> kFuzzyGroupNames[] = {
    {0x01, "z_zh"}, {0x02, "c_ch"}, {0x04, "s_sh"}, {0x08, "n_l"},
    {0x10, "an_ang"}, {0x20, "en_eng"}, {0x40, "in_ing"}, {0x80, "l_r"},
    {0x100, "f_h"}, {0x200, "wang_huang"},
};

// Section "lattice" (lattice_config.h).
static const std::pair<const char*, double LatticeConfig::*> kLatticePrices[] = {
    {"initial", &LatticeConfig::initial}, {"initial_shuangpin", &LatticeConfig::initial_shuangpin},
    {"initial_next_shuangpin", &LatticeConfig::initial_next_shuangpin},
    {"initial_zhuyin", &LatticeConfig::initial_zhuyin}, {"no_tone", &LatticeConfig::no_tone},
    {"any_order", &LatticeConfig::any_order}, {"alike", &LatticeConfig::alike}, {"space_tone", &LatticeConfig::space_tone},
    {"initial_once", &LatticeConfig::initial_once},
    {"open", &LatticeConfig::open}, {"unfinished", &LatticeConfig::unfinished}, {"fuzzy", &LatticeConfig::fuzzy},
    {"slip", &LatticeConfig::slip}, {"slip_diagonal", &LatticeConfig::slip_diagonal},
    {"slip_first_key", &LatticeConfig::slip_first_key}, {"word", &LatticeConfig::word}, {"mark", &LatticeConfig::mark},
    {"aux_letter", &LatticeConfig::aux_letter}, {"aux_letter_first", &LatticeConfig::aux_letter_first},
    {"letter_word", &LatticeConfig::letter_word},
    {"left_over", &LatticeConfig::left_over},
    {"unknown_word", &LatticeConfig::unknown_word}, {"unknown_word_use", &LatticeConfig::unknown_word_use},
    {"unknown_word_most", &LatticeConfig::unknown_word_most}, {"learn_once", &LatticeConfig::learn_once},
    {"learn_twice", &LatticeConfig::learn_twice}, {"learn_most", &LatticeConfig::learn_most},
    {"learn_inside", &LatticeConfig::learn_inside}, {"gap", &LatticeConfig::gap},
    {"word_model", &LatticeConfig::word_model}, {"language", &LatticeConfig::language},
    {"word_model_jyutping", &LatticeConfig::word_model_jyutping},
    {"language_jyutping", &LatticeConfig::language_jyutping}, {"sentence_model", &LatticeConfig::sentence_model},
    {"sentence_lead", &LatticeConfig::sentence_lead},
    {"sentence_lead_hant", &LatticeConfig::sentence_lead_hant}, {"second_sentence", &LatticeConfig::second_sentence},
    {"most_below", &LatticeConfig::most_below}, {"not_read", &LatticeConfig::not_read},
};
static const std::pair<const char*, int LatticeConfig::*> kLatticeLimits[] = {
    {"nodes", &LatticeConfig::nodes}, {"words", &LatticeConfig::words}, {"first_words", &LatticeConfig::first_words},
    {"sentences", &LatticeConfig::sentences}, {"sentence_slips", &LatticeConfig::sentence_slips},
    {"slip_keys", &LatticeConfig::slip_keys}, {"longer_words", &LatticeConfig::longer_words},
    {"list", &LatticeConfig::list}, {"page_by_score", &LatticeConfig::page_by_score},
    {"initials_on_page", &LatticeConfig::initials_on_page}, {"model_list", &LatticeConfig::model_list}, {"model_readings", &LatticeConfig::model_readings},
    {"unfinished_syllables", &LatticeConfig::unfinished_syllables},
    {"sentences_per_reading", &LatticeConfig::sentences_per_reading},
    {"part_syllables", &LatticeConfig::part_syllables}, {"written_sentences", &LatticeConfig::written_sentences},
    {"scored_texts", &LatticeConfig::scored_texts},
};

static uint16_t fuzzy_group_bit(const std::string& name) {
    for (const auto& [bit, group_name] : kFuzzyGroupNames) {
        if (name == group_name) {
            return bit;
        }
    }
    return 0;
}

// ["z_zh", "n_l", ...] <-> FuzzyGroup bits; unknown names are skipped.
uint16_t fuzzy_groups_of(const nlohmann::json& names) {
    uint16_t groups = 0;
    for (const auto& name : names) {
        if (name.is_string()) groups |= fuzzy_group_bit(name.get<std::string>());
    }
    return groups;
}

nlohmann::json fuzzy_group_names(uint16_t groups) {
    nlohmann::json names = nlohmann::json::array();
    for (const auto& [bit, name] : kFuzzyGroupNames) {
        if (groups & bit) names.push_back(name);
    }
    return names;
}

void normalize_aux_code_values(std::string& scheme, std::string& key, std::string& match) {
    // Any other value is the default (the lead key is never ; ' or \).
    const Config::AdvancedConfig defaults;
    // Built-in ids early builds of this branch wrote (wubi2: the first design's two-key Wubi), read as
    // today's; saved so from then on (user 2026-12-08). An imported pack's id ("custom:...") is its own.
    static constexpr std::pair<const char*, const char*> kRenamedAuxSchemes[] = {
        {"wubi86", "wubi"}, {"wubi2", "wubi"}, {"stroke", "strokes"}};
    for (const auto& [old_id, id] : kRenamedAuxSchemes) {
        if (scheme == old_id) {
            CXXIME_LOG(L"Config: aux_code_scheme %S read as %S", old_id, id);
            scheme = id;
        }
    }
    // A built-in scheme, "user", an imported one ("custom:<id>"), or a bare id this version
    // does not know: kept as written (F8 §4.6; the server treats a missing one as no data and
    // Settings shows a "not found" row). Only a value that is not an id is the default.
    SchemeRef aux_ref;
    if (!parse_scheme_ref(scheme, &aux_ref)) scheme = defaults.aux_code_scheme;
    if (key != "`" && key != "/") key = defaults.aux_code_key;
    if (match != "last" && match != "any") match = defaults.aux_code_match;
}

void normalize_aux_gather_key(const std::string& key, std::string& gather) {
    if (gather != "`" && gather != "/" && gather != ",") gather = Config::AdvancedConfig{}.aux_gather_key;
    if (gather == key) gather = key == "/" ? "`" : "/";
}

std::string fuzzy_preset_name(const std::string& text) {
    // Spaces, tabs, line breaks and the ideographic space U+3000 (as JavaScript's trim()).
    const std::string space = "\xE3\x80\x80";
    std::string name = text;
    auto ascii_space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    auto ends_with_space = [&] {
        return name.size() >= space.size() &&
               name.compare(name.size() - space.size(), space.size(), space) == 0;
    };
    while (!name.empty() && (ascii_space(name.front()) || name.rfind(space, 0) == 0)) {
        name.erase(0, ascii_space(name.front()) ? 1 : space.size());
    }
    while (!name.empty() && (ascii_space(name.back()) || ends_with_space())) {
        name.erase(name.size() - (ascii_space(name.back()) ? 1 : space.size()));
    }
    if (name.empty()) return {};
    // Characters, not bytes: count the bytes that start a UTF-8 character.
    const auto starts_char = [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; };
    const auto chars = std::count_if(name.begin(), name.end(), starts_char);
    return static_cast<size_t>(chars) <= kMaxFuzzyPresetNameChars ? name : std::string();
}

bool add_fuzzy_preset(std::vector<FuzzyPreset>& presets, const std::string& name, uint16_t groups) {
    const std::string trimmed = fuzzy_preset_name(name);
    groups &= 0x3FF;  // the ten pairs
    if (trimmed.empty() || groups == 0 || presets.size() >= kMaxFuzzyPresets) return false;
    for (const FuzzyPreset& preset : presets) {
        if (preset.name == trimmed) return false;
    }
    presets.push_back({trimmed, groups});
    return true;
}

static int muted_text_color(int foreground, int background) {
    constexpr int foreground_weight = 3;
    constexpr int background_weight = 2;
    constexpr int weight_sum = foreground_weight + background_weight;
    auto blend_channel = [&](int shift) {
        int foreground_channel = (foreground >> shift) & 0xff;
        int background_channel = (background >> shift) & 0xff;
        return (foreground_channel * foreground_weight + background_channel * background_weight) /
                weight_sum;
    };
    return (foreground & 0xff000000) | blend_channel(0) | (blend_channel(8) << 8) |
            (blend_channel(16) << 16);
}

static double linearized_color_channel(int channel) {
    const double value = channel / 255.0;
    if (value <= 0.04045) {
        return value / 12.92;
    }
    return std::pow((value + 0.055) / 1.055, 2.4);
}

static double relative_luminance(int color) {
    const int red = color & 0xff;
    const int green = (color >> 8) & 0xff;
    const int blue = (color >> 16) & 0xff;
    return 0.2126 * linearized_color_channel(red) + 0.7152 * linearized_color_channel(green) +
           0.0722 * linearized_color_channel(blue);
}

static double contrast_ratio(int left, int right) {
    const double left_luminance = relative_luminance(left);
    const double right_luminance = relative_luminance(right);
    const double lighter = (std::max)(left_luminance, right_luminance);
    const double darker = (std::min)(left_luminance, right_luminance);
    return (lighter + 0.05) / (darker + 0.05);
}

static int color_distance(int left, int right) {
    const int red = std::abs((left & 0xff) - (right & 0xff));
    const int green = std::abs(((left >> 8) & 0xff) - ((right >> 8) & 0xff));
    const int blue = std::abs(((left >> 16) & 0xff) - ((right >> 16) & 0xff));
    return red + green + blue;
}

static int blend_color(int source, int target, double amount) {
    auto blend_channel = [&](int shift) {
        const int source_channel = (source >> shift) & 0xff;
        const int target_channel = (target >> shift) & 0xff;
        return static_cast<int>(
            std::round(source_channel * (1.0 - amount) + target_channel * amount));
    };
    return blend_channel(0) | (blend_channel(8) << 8) | (blend_channel(16) << 16);
}

static int default_preedit_cursor_color(const Config::SchemeColors& colors) {
    constexpr double minimum_background_contrast = 4.5;
    constexpr int minimum_text_distance = 96;
    constexpr double blend_amounts[] = {0.0, 0.12, 0.24, 0.36, 0.48, 0.60, 0.72, 0.84};
    const int samples[] = {
        colors.hilited_candidate_back_color,
        colors.hilited_back_color,
        colors.border_color,
        colors.label_text_color,
        colors.candidate_text_color,
        colors.comment_text_color,
        colors.text_color,
        colors.hilited_candidate_text_color,
    };
    const int adjustment_target =
        contrast_ratio(0x000000, colors.back_color) > contrast_ratio(0xffffff, colors.back_color)
        ? 0x000000
        : 0xffffff;
    for (int sample : samples) {
        for (double amount : blend_amounts) {
            const int candidate = blend_color(sample, adjustment_target, amount);
            if (contrast_ratio(candidate, colors.back_color) >= minimum_background_contrast &&
                color_distance(candidate, colors.hilited_text_color) >= minimum_text_distance) {
                return candidate;
            }
        }
    }

    constexpr int cursor_on_light = 0x00c06700;           // RGB #0067c0
    constexpr int cursor_on_light_alternate = 0x002c26a4; // RGB #a4262c
    constexpr int cursor_on_dark = 0x003fd2ff;            // RGB #ffd23f
    constexpr int cursor_on_dark_alternate = 0x00ffc24c;  // RGB #4cc2ff

    const bool light_background = relative_luminance(colors.back_color) >= 0.5;
    const int preferred = light_background ? cursor_on_light : cursor_on_dark;
    const int alternate = light_background ? cursor_on_light_alternate : cursor_on_dark_alternate;
    if (color_distance(preferred, colors.hilited_text_color) >= minimum_text_distance) {
        return preferred;
    }
    return alternate;
}

// True when the file's schema.version ("major.minor") is older than major.minor, or when the file has no
// readable version (files from before versions were written). Compared as numbers: "1.10" is after "1.2".
static bool config_schema_before(const nlohmann::json& j, int major, int minor) {
    if (!j.contains("schema") || !j["schema"].is_object()) return true;
    const auto& schema = j["schema"];
    if (!schema.contains("version") || !schema["version"].is_string()) return true;
    const std::string version = schema["version"].get<std::string>();
    int parts[2] = {0, 0};
    size_t pos = 0;
    for (int i = 0; i < 2; ++i) {
        if (pos >= version.size() || version[pos] < '0' || version[pos] > '9') return true;
        long value = 0;
        while (pos < version.size() && version[pos] >= '0' && version[pos] <= '9') {
            if (value < 100000) value = value * 10 + (version[pos] - '0');
            ++pos;
        }
        parts[i] = static_cast<int>(value);
        if (i == 0) {
            if (pos >= version.size()) break;  // "2": minor 0
            if (version[pos] != '.') return true;
            ++pos;
        }
    }
    if (parts[0] != major) return parts[0] < major;
    return parts[1] < minor;
}

// F4 (dev/skin_model_plugin_design/v4/F4_context_per_role_design.md §2.3): the numbers a file without a
// "context" section had in effect, from the old keys merged so far. A role served by a plugin (plugin_chosen,
// the engine's own rule) gets what the plugin got (min(P, L); next words P); a role served by the built-in
// model what the model read (L; next words 256). So whoever serves a role today keeps its amount, and P = 0
// ("send nothing") only turns off the plugins' roles.
static Config::ContextConfig migrated_context(const Config& config) {
    const int p = config.legacy_context.plugin_chars;
    const int l = config.legacy_context.laya_chars;
    Config::ContextConfig migrated;
    migrated.rank = plugin_chosen(config, ModelScenario::kRank) ? (std::min)(p, l) : l;
    migrated.compose = plugin_chosen(config, ModelScenario::kCompose) ? (std::min)(p, l) : l;
    migrated.next = plugin_chosen(config, ModelScenario::kNext) ? p : 256;
    migrated.translate = config.legacy_context.translator_chars;
    return migrated;
}

// The "context" section, after everything else of the layer was read. A layer without one (an old file, the
// package's data/default.json) is migrated, unless an earlier layer had the section; a layer with one starts
// from the migrated numbers (or the earlier section's) and takes the keys it has that are numbers.
static void apply_context_section(Config& config, nlohmann::json& j) {
    const bool section = j.contains("context") && j["context"].is_object();
    if (!section) {
        if (!config.context_section_loaded) {
            config.context = migrated_context(config);
            if (config.plugins.enable && config.legacy_context.plugin_chars < 32 &&
                (!config.plugins.rank.empty() || !config.plugins.compose.empty() || !config.plugins.next.empty())) {
                CXXIME_LOG(L"Config: context migrated from plugins.context_chars %d", config.legacy_context.plugin_chars);
            }
        }
    } else {
        if (!config.context_section_loaded) config.context = migrated_context(config);
        auto& c = j["context"];
        load_int(c, "rank", config.context.rank);
        load_int(c, "compose", config.context.compose);
        load_int(c, "next", config.context.next);
        load_int(c, "translate", config.context.translate);
        config.context_section_loaded = true;
    }
    normalize_context(config);
}

static void apply_config_json(Config& config, nlohmann::json& j) {
    if (j.contains("engine") && j["engine"].is_object()) {
        auto& e = j["engine"];
        load_int(e, "page_size", config.page_size);
        if (config.page_size < 1) config.page_size = 1;
        if (config.page_size > 100) config.page_size = 100;
        load_int(e, "input_mode", config.input_mode);
        if (config.input_mode < 0) config.input_mode = 0;
        if (config.input_mode > 1) config.input_mode = 0;
        load_string(e, "pinyin_scheme", config.pinyin_scheme);
        // Jyutping is a Traditional method's scheme (method_config), never the loaded runtime's.
        const PinyinSchemeDescriptor* named = find_pinyin_scheme(config.pinyin_scheme);
        if (named && named->kind == PinyinSchemeKind::kJyutping) config.pinyin_scheme = default_pinyin_scheme().id;
        if (!find_pinyin_scheme(config.pinyin_scheme)) {
            CXXIME_LOG(L"Config: unknown pinyin scheme '%S', falling back to full Pinyin",
                       config.pinyin_scheme.c_str());
        }
        config.pinyin_scheme = normalize_pinyin_scheme_id(config.pinyin_scheme);
        // Shuangpin is a pinyin style on top of full pinyin: an old shuangpin pinyin_scheme
        // names the shuangpin scheme.
        if (resolve_pinyin_scheme(config.pinyin_scheme).kind == PinyinSchemeKind::kShuangpin) {
            config.shuangpin_scheme = config.pinyin_scheme;
            config.pinyin_scheme = default_pinyin_scheme().id;
        }
        load_string(e, "shuangpin_scheme", config.shuangpin_scheme);
        config.shuangpin_scheme = normalize_shuangpin_scheme_ref(config.shuangpin_scheme);
        load_bool(e, "wubi_auto_commit", config.wubi_auto_commit);
        load_bool(e, "auto_space", config.auto_space);
        load_bool(e, "emoji_candidates", config.emoji_candidates);
        load_bool(e, "slash_symbols", config.slash_symbols);
        load_bool(e, "wubi_commit_first_on_fifth_key",
                  config.wubi_commit_first_on_fifth_key);
        load_bool(e, "wubi_restart_on_fifth_after_miss",
                  config.wubi_restart_on_fifth_after_miss);
        load_bool(e, "wubi_code_hint", config.wubi_code_hint);
        load_bool(e, "wubi_pinyin_lookup", config.wubi_pinyin_lookup);
        load_bool(e, "candidate_learning", config.candidate_learning);
        // Retired initials mode is part of full pinyin. Explicit input_style wins.
        if (e.contains("pinyin_initials")) config.pinyin_style = PinyinStyle::kFull;
        std::string style;
        load_string(e, "input_style", style);
        if (is_table_method(style)) {  // "wubi" or "table:<id>" (issue #76)
            config.input_mode = 1;
            config.input_methods.hans_table_style = style;
        } else if (style == "full" || style == "initials" || style == "shuangpin") {
            config.input_mode = 0;
            config.pinyin_style = style == "shuangpin" ? PinyinStyle::kShuangpin
                                                         : PinyinStyle::kFull;
        }
        load_bool(e, "fuzzy_pinyin", config.fuzzy_pinyin);
        if (e.contains("fuzzy_groups") && e["fuzzy_groups"].is_array()) {
            config.fuzzy_groups = fuzzy_groups_of(e["fuzzy_groups"]);
        }
        // [{"name": "...", "groups": ["z_zh", ...]}]: a bad, unnamed or repeated entry is skipped.
        if (e.contains("fuzzy_presets") && e["fuzzy_presets"].is_array()) {
            config.fuzzy_presets.clear();
            for (const auto& item : e["fuzzy_presets"]) {
                if (!item.is_object() || !item.contains("name") || !item["name"].is_string() ||
                    !item.contains("groups") || !item["groups"].is_array()) {
                    continue;
                }
                add_fuzzy_preset(config.fuzzy_presets, item["name"].get<std::string>(),
                                 fuzzy_groups_of(item["groups"]));
            }
        }
        load_string(e, "candidate_order", config.candidate_order);
        if (config.candidate_order != "classic") config.candidate_order = "lattice";
        load_double(e, "typo_composer_weight", config.typo_composer_weight);
        config.typo_composer_weight = std::clamp(config.typo_composer_weight, 0.0, 100.0);
        load_int(e, "shown_sentences", config.shown_sentences);
        config.shown_sentences = std::clamp(config.shown_sentences, 1, 12);
        load_double(e, "unfinished_sentence_gap", config.unfinished_sentence_gap);
        config.unfinished_sentence_gap = std::clamp(config.unfinished_sentence_gap, 0.0, 20.0);
        load_int(e, "long_input_syllables", config.long_input_syllables);
        config.long_input_syllables = std::clamp(config.long_input_syllables, 0, 30);
        load_bool(e, "unfinished_prefix_sentence", config.unfinished_prefix_sentence);
        load_int(e, "own_word_min_chars", config.own_word_min_chars);
        config.own_word_min_chars = std::clamp(config.own_word_min_chars, 2, 30);
        load_int(e, "own_word_min_syllables", config.own_word_min_syllables);
        config.own_word_min_syllables = std::clamp(config.own_word_min_syllables, 0, 30);
        load_int(e, "own_word_min_uses", config.own_word_min_uses);
        config.own_word_min_uses = std::clamp(config.own_word_min_uses, 2, 100);
    }

    if (j.contains("initial_state") && j["initial_state"].is_object()) {
        auto& initial = j["initial_state"];
        load_bool(initial, "full_shape", config.initial_full_shape);
        load_bool(initial, "chinese_punct", config.initial_chinese_punct);
        config.legacy_initial_state = true;
    }

    if (j.contains("laya") && j["laya"].is_object()) {
        auto& l = j["laya"];
        // Issue #95: the old master switch laya.enable (before 1.9.1) is read as both rank and compose;
        // the new keys, when the layer has them, win. next_words keeps its own key.
        load_bool(l, "enable", config.laya.rank);
        load_bool(l, "enable", config.laya.compose);
        load_bool(l, "rank", config.laya.rank);
        load_bool(l, "compose", config.laya.compose);
        load_int(l, "promote_position", config.laya.promote_position);
        if (config.laya.promote_position != 2) config.laya.promote_position = 1;
        load_string(l, "model_dir", config.laya.model_dir);
        load_string(l, "onnx", config.laya.onnx);
        load_int(l, "min_candidates", config.laya.min_candidates);
        load_bool(l, "exact_pinyin_first", config.laya.exact_pinyin_first);
        load_double(l, "unfinished_penalty", config.laya.unfinished_penalty);
        config.laya.unfinished_penalty = std::clamp(config.laya.unfinished_penalty, 0.0, 100.0);
        load_double(l, "table_margin", config.laya.table_margin);
        config.laya.table_margin = std::clamp(config.laya.table_margin, 0.0, 100.0);
        load_int(l, "max_candidates", config.laya.max_candidates);
        load_double(l, "rank_prior_weight", config.laya.rank_prior_weight);
        load_double(l, "english_rank_prior_weight", config.laya.english_rank_prior_weight);
        load_double(l, "sentence_score_weight", config.laya.sentence_score_weight);
        load_int(l, "sentence_min_chars", config.laya.sentence_min_chars);
        // F4: a migration input only (legacy_context; the model's amount comes from context.rank).
        load_int(l, "context_chars", config.legacy_context.laya_chars);
        config.legacy_context.laya_chars = std::clamp(config.legacy_context.laya_chars, 0, kMaxContextChars);
        load_int(l, "context_memory_seconds", config.laya.context_memory_seconds);
        config.laya.context_memory_seconds = (std::max)(0, config.laya.context_memory_seconds);
        load_int(l, "threads", config.laya.threads);
        load_bool(l, "cache", config.laya.cache);
        load_bool(l, "context_cache", config.laya.context_cache);
        load_bool(l, "next_words", config.laya.next_words);
        load_double(l, "next_min_probability", config.laya.next_min_probability);
        load_double(l, "next_relative_probability", config.laya.next_relative_probability);
        load_double(l, "next_ngram_weight", config.laya.next_ngram_weight);
        load_int(l, "next_ngram_pool", config.laya.next_ngram_pool);
        load_int(l, "next_marks_per_page", config.laya.next_marks_per_page);
        load_int(l, "next_beam", config.laya.next_beam);
        load_int(l, "next_min_chars", config.laya.next_min_chars);
        load_int(l, "next_max_chars", config.laya.next_max_chars);
        {  // 联想: out of range -> the default (one log line each)
            const Config::LayaConfig d;
            auto& lc = config.laya;
            if (lc.next_beam < 1 || lc.next_beam > 32) {
                CXXIME_LOG(L"Config: laya.next_beam %d not in 1..32, using %d", lc.next_beam, d.next_beam);
                lc.next_beam = d.next_beam;
            }
            if (lc.next_max_chars < 1 || lc.next_max_chars > 8) {
                CXXIME_LOG(L"Config: laya.next_max_chars %d not in 1..8, using %d", lc.next_max_chars,
                           d.next_max_chars);
                lc.next_max_chars = d.next_max_chars;
            }
            if (lc.next_min_chars < 1 || lc.next_min_chars > lc.next_max_chars) {
                CXXIME_LOG(L"Config: laya.next_min_chars %d not in 1..%d, using %d", lc.next_min_chars,
                           lc.next_max_chars, d.next_min_chars);
                lc.next_min_chars = d.next_min_chars;
            }
            if (!(lc.next_relative_probability >= 0.0 && lc.next_relative_probability <= 1.0)) {
                CXXIME_LOG(L"Config: laya.next_relative_probability %g not in 0..1, using %g",
                           lc.next_relative_probability, d.next_relative_probability);
                lc.next_relative_probability = d.next_relative_probability;
            }
            if (lc.next_marks_per_page < 0 || lc.next_marks_per_page > 10) {
                CXXIME_LOG(L"Config: laya.next_marks_per_page %d not in 0..10, using %d", lc.next_marks_per_page,
                           d.next_marks_per_page);
                lc.next_marks_per_page = d.next_marks_per_page;
            }
        }
        load_bool(l, "english", config.laya.english);
        // laya.english_context_chars is no longer read (F4: 1.5 times context.rank, context_budget.h).
        load_bool(l, "continuation", config.laya.continuation);
        load_double(l, "continuation_weight", config.laya.continuation_weight);
        load_int(l, "continuation_min_syllables", config.laya.continuation_min_syllables);
        load_int(l, "continuation_paths", config.laya.continuation_paths);
        load_int(l, "continuation_delay_ms", config.laya.continuation_delay_ms);
        load_bool(l, "continuation_rerank", config.laya.continuation_rerank);
        load_int(l, "decoder_beam", config.laya.decoder_beam);
        load_double(l, "decoder_weight", config.laya.decoder_weight);
        load_bool(l, "decoder_cache", config.laya.decoder_cache);
        load_string(l, "ngram", config.laya.ngram);
        load_string(l, "ngram_hant", config.laya.ngram_hant);
        load_string(l, "ngram_yue", config.laya.ngram_yue);
        load_double(l, "ngram_weight", config.laya.ngram_weight);
        load_double(l, "ngram_weight_hant", config.laya.ngram_weight_hant);
        load_bool(l, "ngram_without_context", config.laya.ngram_without_context);
        load_int(l, "model_sentences", config.laya.model_sentences);
        config.laya.model_sentences = std::clamp(config.laya.model_sentences, 0, 256);
        load_double(l, "model_sentence_ngram_weight", config.laya.model_sentence_ngram_weight);
        load_double(l, "model_sentence_margin", config.laya.model_sentence_margin);
        load_double(l, "compose_lm_weight", config.laya.compose_lm_weight);
        load_double(l, "compose_lm_weight_hant", config.laya.compose_lm_weight_hant);
        load_int(l, "compose_beam", config.laya.compose_beam);
        config.laya.compose_beam = std::clamp(config.laya.compose_beam, 1, 64);
        load_int(l, "compose_sentences", config.laya.compose_sentences);
        config.laya.compose_sentences = std::clamp(config.laya.compose_sentences, 1, 64);
        load_bool(l, "compose_in_aux", config.laya.compose_in_aux);
        // The same for the rank prior: 0.4 was the default until schema 1.1, which turned it off.
        // Applied once: a file saved since then (schema 1.1 or later) keeps what it says.
        const Config::LayaConfig laya_defaults;
        if (config_schema_before(j, 1, 1) && config.laya.rank_prior_weight == 0.4)
            config.laya.rank_prior_weight = laya_defaults.rank_prior_weight;
        // Schema 1.2 (zhen-feather-1206): the model sentences' n-gram weight 3 and margin 12 were 1127's defaults,
        // written into every saved file without a control for them. A file saved before 1.2 holding exactly those
        // gets the new defaults; any other value is the user's own and stays. Files saved since keep what they say.
        if (config_schema_before(j, 1, 2)) {
            if (l.contains("model_sentence_ngram_weight") && config.laya.model_sentence_ngram_weight == 3.0)
                config.laya.model_sentence_ngram_weight = laya_defaults.model_sentence_ngram_weight;
            if (l.contains("model_sentence_margin") && config.laya.model_sentence_margin == 12.0)
                config.laya.model_sentence_margin = laya_defaults.model_sentence_margin;
        }
        // Schema 1.3 (2026-12-08): Chinese 联想 in any mode; its cut-off 0.001 replaces the word-mode 0.01, which every
        // saved file holds (no control for it). Exactly 0.01 in a file saved before 1.3 -> the new default.
        if (config_schema_before(j, 1, 3) && l.contains("next_min_probability") &&
            config.laya.next_min_probability == 0.01)
            config.laya.next_min_probability = laya_defaults.next_min_probability;
        if (l.contains("english_freq_weight") && l["english_freq_weight"].is_number())
            config.laya.english_freq_weight = l["english_freq_weight"].template get<double>();
        if (l.contains("english_correction_weight") && l["english_correction_weight"].is_number())
            config.laya.english_correction_weight =
                l["english_correction_weight"].template get<double>();
    }

    if (j.contains("phrases") && j["phrases"].is_object()) {
        auto& ph = j["phrases"];
        load_bool(ph, "enable", config.phrases.enable);
        load_bool(ph, "builtin_date", config.phrases.builtin_date);
        load_bool(ph, "builtin_time", config.phrases.builtin_time);
        load_bool(ph, "builtin_week", config.phrases.builtin_week);
    }

    if (j.contains("advanced") && j["advanced"].is_object()) {
        auto& adv = j["advanced"];
        load_bool(adv, "u_mode", config.advanced.u_mode);
        load_bool(adv, "v_mode", config.advanced.v_mode);
        load_bool(adv, "aux_code", config.advanced.aux_code);
        load_string(adv, "aux_code_scheme", config.advanced.aux_code_scheme);
        load_string(adv, "aux_code_key", config.advanced.aux_code_key);
        load_string(adv, "aux_code_match", config.advanced.aux_code_match);
        load_bool(adv, "aux_code_show", config.advanced.aux_code_show);
        load_bool(adv, "aux_direct", config.advanced.aux_direct);
        load_string(adv, "aux_gather_key", config.advanced.aux_gather_key);
        load_int(adv, "aux_direct_slots", config.advanced.aux_direct_slots);
        load_int(adv, "aux_direct_budget_ms", config.advanced.aux_direct_budget_ms);
        load_int(adv, "aux_direct_max_keys", config.advanced.aux_direct_max_keys);
        load_bool(adv, "aux_direct_sentence", config.advanced.aux_direct_sentence);
        load_bool(adv, "aux_direct_first", config.advanced.aux_direct_first);
        load_int(adv, "aux_sentence_max_keys", config.advanced.aux_sentence_max_keys);
        load_int(adv, "aux_sentence_two_max_keys", config.advanced.aux_sentence_two_max_keys);
        load_bool(adv, "later_page_segments", config.advanced.later_page_segments);
        load_bool(adv, "source2_ime_fix", config.advanced.source2_ime_fix);
        load_int(adv, "server_reply_timeout_ms", config.advanced.server_reply_timeout_ms);
        config.advanced.server_reply_timeout_ms =
            std::clamp(config.advanced.server_reply_timeout_ms, 200, 10000);
        normalize_aux_code_values(config.advanced.aux_code_scheme, config.advanced.aux_code_key,
                                  config.advanced.aux_code_match);
        normalize_aux_gather_key(config.advanced.aux_code_key, config.advanced.aux_gather_key);
        config.advanced.aux_direct_slots = std::clamp(config.advanced.aux_direct_slots, 0, 3);
        config.advanced.aux_direct_budget_ms = std::clamp(config.advanced.aux_direct_budget_ms, 0, 100);
        config.advanced.aux_direct_max_keys = (std::max)(config.advanced.aux_direct_max_keys, 0);
        config.advanced.aux_sentence_max_keys = std::clamp(config.advanced.aux_sentence_max_keys, 3, 64);
        config.advanced.aux_sentence_two_max_keys = std::clamp(config.advanced.aux_sentence_two_max_keys, 0, 64);
    }

    if (j.contains("punctuation") && j["punctuation"].is_object()) {
        auto& punctuation = j["punctuation"];
        if (punctuation.contains("keys") && punctuation["keys"].is_array()) {
            load_punctuation(punctuation["keys"], config.punctuation);
        }
        // Issue #62: Traditional's and English's own tables ({"keys": [...]} each).
        const auto language_keys = [&](const char* language, std::vector<PunctuationKeyConfig>& keys) {
            if (!punctuation.contains(language) || !punctuation[language].is_object()) return false;
            auto& table = punctuation[language];
            if (table.contains("keys") && table["keys"].is_array()) load_punctuation(table["keys"], keys);
            return true;
        };
        if (language_keys("zh_hant", config.punctuation_hant)) config.punctuation_hant_loaded = true;
        language_keys("en", config.punctuation_en);
        load_bool(punctuation, "auto_pair", config.punctuation_auto_pair);
    }
    // The migration (owner 2026-12-18): until a file has Traditional's table, the keys changed in
    // Simplified's are Traditional's too.
    if (!config.punctuation_hant_loaded) config.punctuation_hant = config.punctuation;

    if (j.contains("zhuyin") && j["zhuyin"].is_object()) {
        load_bool(j["zhuyin"], "tone_relax", config.zhuyin_tone_relax);
        load_int(j["zhuyin"], "space_tone_demote", config.zhuyin_space_tone_demote);
        load_double(j["zhuyin"], "space_tone_penalty", config.zhuyin_space_tone_penalty);
        load_int(j["zhuyin"], "pick_max_syllables", config.zhuyin_pick_max_syllables);
        load_int(j["zhuyin"], "pick_char_limit", config.zhuyin_pick_char_limit);
        config.zhuyin_space_tone_demote = std::clamp(config.zhuyin_space_tone_demote, 0, 1000);
        config.zhuyin_space_tone_penalty = std::clamp(config.zhuyin_space_tone_penalty, 0.0, 100.0);
        config.zhuyin_pick_max_syllables = std::clamp(config.zhuyin_pick_max_syllables, 1, 10);
        config.zhuyin_pick_char_limit = std::clamp(config.zhuyin_pick_char_limit, 9, 500);
    }
    if (j.contains("jyutping") && j["jyutping"].is_object()) {
        auto& jp = j["jyutping"];
        load_double(jp, "lazy_penalty", config.jyutping_lazy_penalty);
        load_double(jp, "colloquial_boost", config.jyutping_colloquial_boost);
        config.jyutping_lazy_penalty = std::clamp(config.jyutping_lazy_penalty, 0.0, 100.0);
        config.jyutping_colloquial_boost = std::clamp(config.jyutping_colloquial_boost, 0.0, 100.0);
    }
    if (j.contains("zh_hant") && j["zh_hant"].is_object()) {
        load_int(j["zh_hant"], "extension_extra_chars", config.hant_extension_extra_chars);
        config.hant_extension_extra_chars = std::clamp(config.hant_extension_extra_chars, -1, 20);
    }

    if (j.contains("english") && j["english"].is_object()) {
        auto& en = j["english"];
        load_bool(en, "mixed_in_chinese", config.english.mixed_in_chinese);
        load_int(en, "min_input", config.english.min_input);
        load_int(en, "position_in_pinyin", config.english.position_in_pinyin);
        load_bool(en, "mixed_in_sentence", config.english.mixed_in_sentence);
        load_double(en, "sentence_weight", config.english.sentence_weight);
        load_int(en, "sentence_ambiguous_position", config.english.sentence_ambiguous_position);
        load_double(en, "sentence_progress_margin", config.english.sentence_progress_margin);
        load_double(en, "sentence_later_margin", config.english.sentence_later_margin);
        load_int(en, "sentence_max_paths", config.english.sentence_max_paths);
        load_int(en, "sentence_deadline_ms", config.english.sentence_deadline_ms);
        config.english.sentence_weight = (std::clamp)(config.english.sentence_weight, 1e-6, 1.0);
        config.english.sentence_ambiguous_position = (std::clamp)(config.english.sentence_ambiguous_position, 1, 10);
        config.english.sentence_progress_margin = (std::clamp)(config.english.sentence_progress_margin, 0.0, 50.0);
        config.english.sentence_later_margin = (std::clamp)(config.english.sentence_later_margin, 0.0, 100.0);
        config.english.sentence_max_paths = (std::clamp)(config.english.sentence_max_paths, 1, 16);
        config.english.sentence_deadline_ms = (std::clamp)(config.english.sentence_deadline_ms, 1, 200);
        load_bool(en, "completion_in_ascii", config.english.completion_in_ascii);
        load_bool(en, "word_mode", config.english.word_mode);
        load_int(en, "min_score", config.english.min_score);
        load_bool(en, "correction", config.english.correction);
        load_int(en, "correction_count", config.english.correction_count);
    }

    if (j.contains("style") && j["style"].is_object()) {
        auto& s = j["style"];
        load_string(s, "font_face", config.font_name);
        load_int(s, "font_point", config.font_size);
        if (config.font_size < 8) config.font_size = 8;
        if (config.font_size > 72) config.font_size = 72;
        load_string(s, "layout", config.layout);
        load_bool(s, "expand_on_down", config.expand_on_down);
        load_string(s, "render_backend", config.render_backend);
        load_string(s, "candidate_backdrop", config.candidate_backdrop);
        load_string(s, "preedit_type", config.preedit_type);
        if (config.preedit_type != "composition" && config.preedit_type != "preview")
            config.preedit_type = "composition";
        load_bool(s, "pinyin_in_candidates", config.pinyin_in_candidates);
        load_bool(s, "language_notice", config.language_notice);
        load_int(s, "language_notice_ms", config.language_notice_ms);
        config.language_notice_ms = std::clamp(config.language_notice_ms, 100, 10000);
        load_int(s, "popup_frame_ms", config.popup_frame_ms);
        config.popup_frame_ms = std::clamp(config.popup_frame_ms, 16, 200);
        load_int(s, "popup_refresh_ms", config.popup_refresh_ms);
        config.popup_refresh_ms = std::clamp(config.popup_refresh_ms, 200, 10000);
        load_int(s, "local_skin_max_kb", config.local_skin_max_kb);
        config.local_skin_max_kb = std::clamp(config.local_skin_max_kb, 0, 65536);
        load_int(s, "local_skin_retries", config.local_skin_retries);
        config.local_skin_retries = std::clamp(config.local_skin_retries, 0, 12);
    }

    if (j.contains("layout") && j["layout"].is_object()) {
        auto& l = j["layout"];
        load_int(l, "min_width", config.layout_config.min_width);
        load_int(l, "max_width", config.layout_config.max_width);
        load_int(l, "max_height", config.layout_config.max_height);
        load_int(l, "margin_x", config.layout_config.margin_x);
        load_int(l, "margin_y", config.layout_config.margin_y);
        load_int(l, "spacing", config.layout_config.spacing);
        load_int(l, "candidate_spacing", config.layout_config.candidate_spacing);
        load_int(l, "row_spacing", config.layout_config.row_spacing);
        load_int(l, "hilite_spacing", config.layout_config.hilite_spacing);
        load_int(l, "hilite_padding_x", config.layout_config.hilite_padding_x);
        load_int(l, "hilite_padding_y", config.layout_config.hilite_padding_y);
        load_int(l, "round_corner", config.layout_config.round_corner);
        load_int(l, "round_corner_ex", config.layout_config.round_corner_ex);
        load_int(l, "label_font_point", config.layout_config.label_font_point);
        load_int(l, "border_width", config.layout_config.border_width);
        load_int(l, "preedit_confirmed_gap", config.layout_config.preedit_confirmed_gap);
        load_int(l, "preedit_boundary_gap", config.layout_config.preedit_boundary_gap);
    }

    {
        // "theme": "system" is "follow system" with the fixed theme kept as it was.
        const std::string fixed_theme = config.theme;
        load_string(j, "theme", config.theme);
        if (config.theme == "system") {
            config.theme = fixed_theme;
            config.theme_follow_system = true;
        }
    }
    load_bool(j, "theme_follow_system", config.theme_follow_system);
    load_string(j, "skin", config.skin);
    load_string(j, "skin_light", config.skin_light);
    load_string(j, "skin_dark", config.skin_dark);
    if (j.contains("plugins") && j["plugins"].is_object()) {
        auto& p = j["plugins"];
        load_bool(p, "enable", config.plugins.enable);
        load_string(p, "next", config.plugins.next);
        load_string(p, "rank", config.plugins.rank);
        load_string(p, "compose", config.plugins.compose);
        load_string(p, "translate", config.plugins.translate);  // F3
        load_string(p, "voice", config.plugins.voice);
        load_string(p, "convert", config.plugins.convert);
        load_string(p, "correct", config.plugins.correct);
        load_string(p, "remember", config.plugins.remember);
        load_string(p, "advanced_rank", config.plugins.advanced_rank);
        load_string(p, "advanced_next", config.plugins.advanced_next);
        load_string(p, "translate_paused", config.plugins.translate_paused);  // Settings only (2026-12-10)
        load_string(p, "voice_paused", config.plugins.voice_paused);
        load_bool(p, "in_private_boxes", config.plugins.in_private_boxes);
        // F4: a migration input only (legacy_context); the numbers per role are the "context" section.
        load_int(p, "context_chars", config.legacy_context.plugin_chars);
        config.legacy_context.plugin_chars = std::clamp(config.legacy_context.plugin_chars, 0, 256);
        load_int(p, "generation", config.plugins.generation);
    }
    if (j.contains("ui") && j["ui"].is_object()) {
        load_string(j["ui"], "language", config.ui_language);
        load_string(j["ui"], "settings_theme", config.settings_theme);
        // User 2026-12-09: "system" (follow Windows' light / dark) is the third choice.
        if (config.settings_theme != "light" && config.settings_theme != "dark" &&
            config.settings_theme != "system") {
            config.settings_theme.clear();
        }
    }


    if (j.contains("ascii_composer") && j["ascii_composer"].is_object()) {
        auto& ac = j["ascii_composer"];
        if (ac.contains("switch_key") && ac["switch_key"].is_object()) {
            for (auto& [key, val] : ac["switch_key"].items()) {
                if (val.is_string()) config.ascii_switch_key[key] = val.get<std::string>();
            }
        }
    }

    if (j.contains("privacy") && j["privacy"].is_object()) {
        load_bool(j["privacy"], "experience_program", config.experience_program);
        load_bool(j["privacy"], "collect_input", config.collect_input);
    }
    if (!config.experience_program) config.collect_input = false;  // needs the first tier
    if (j.contains("profile") && j["profile"].is_object()) {
        auto& p = j["profile"];
        load_bool(p, "enabled", config.profile.enabled);
        load_int(p, "keep_days", config.profile.keep_days);
        load_int(p, "flush_seconds", config.profile.flush_seconds);
        config.profile.keep_days = std::clamp(config.profile.keep_days, 1, 3660);
        config.profile.flush_seconds = std::clamp(config.profile.flush_seconds, 5, 3600);
        if (p.contains("latency_bounds_ms") && p["latency_bounds_ms"].is_array()) {
            // Rising whole milliseconds, 1-16 of them; anything else keeps the earlier list.
            std::vector<int> bounds;
            for (const auto& value : p["latency_bounds_ms"]) {
                if (!value.is_number_integer()) break;
                const int ms = value.template get<int>();
                if (ms <= 0 || (!bounds.empty() && ms <= bounds.back())) break;
                bounds.push_back(ms);
            }
            if (!bounds.empty() && bounds.size() == p["latency_bounds_ms"].size() && bounds.size() <= 16) {
                config.profile.latency_bounds_ms = std::move(bounds);
            }
        }
    }
    if (j.contains("playground") && j["playground"].is_object() && j["playground"].contains("mcp") &&
        j["playground"]["mcp"].is_object()) {
        auto& m = j["playground"]["mcp"];
        load_bool(m, "enable", config.mcp.enable);
        if (m.contains("methods") && m["methods"].is_object()) {
            for (const auto& [name, on] : m["methods"].items()) {
                if (on.is_boolean()) config.mcp.methods[name] = on.template get<bool>();
            }
        }
        const auto load_limit = [&m](const char* key, int max, int& value) {
            load_int(m, key, value);
            value = std::clamp(value, 1, max);
        };
        load_limit("history_count", 1000, config.mcp.history_count);
        load_limit("history_shown", 100, config.mcp.history_shown);
        load_limit("changes_per_reply", 100, config.mcp.changes_per_reply);
        load_limit("settings_per_reply", 200, config.mcp.settings_per_reply);
        load_limit("changes_per_call", 100, config.mcp.changes_per_call);
        load_limit("calls_per_minute", 1000, config.mcp.calls_per_minute);
        load_limit("writes_per_minute", 1000, config.mcp.writes_per_minute);
        load_limit("name_max_chars", 200, config.mcp.name_max_chars);
    }
    if (j.contains("playground") && j["playground"].is_object() && j["playground"].contains("uni") &&
        j["playground"]["uni"].is_object()) {
        auto& u = j["playground"]["uni"];
        load_bool(u, "enable", config.uni.enable);
        if (u.contains("model") && u["model"].is_string()) config.uni.model = u["model"].template get<std::string>();
        if (!config.uni.large_model()) config.uni.model = Config::UniConfig().model;
        if (u.contains("device") && u["device"].is_string()) config.uni.device = u["device"].template get<std::string>();
        load_int(u, "cpu_threads", config.uni.cpu_threads);
        // At most half of the logical processors: typing and other programs need the rest.
        const int half = static_cast<int>(std::thread::hardware_concurrency() / 2);
        config.uni.cpu_threads = std::clamp(config.uni.cpu_threads, 1, std::clamp(half, 1, 64));
        load_int(u, "idle_seconds", config.uni.idle_seconds);
        config.uni.idle_seconds = std::clamp(config.uni.idle_seconds, 10, 86400);
        load_int(u, "min_gpu_memory_mb", config.uni.min_gpu_memory_mb);
        config.uni.min_gpu_memory_mb = std::clamp(config.uni.min_gpu_memory_mb, 0, 1 << 20);
        if (u.contains("large") && u["large"].is_object()) {
            Config::UniConfig::Large& large = config.uni.large;
            load_int(u["large"], "context_tokens", large.context_tokens);
            // The longest prompt must fit (kMinContext in uni_model.cc).
            if (large.context_tokens != 0) large.context_tokens = std::clamp(large.context_tokens, 6144, 32768);
            load_int(u["large"], "min_gpu_memory_mb", large.min_gpu_memory_mb);
            large.min_gpu_memory_mb = std::clamp(large.min_gpu_memory_mb, 0, 1 << 20);
        }
        load_int(u, "common_word", config.uni.common_word);
        config.uni.common_word = (std::max)(config.uni.common_word, 0);
        if (u.contains("own_model") && u["own_model"].is_object()) {
            load_int(u["own_model"], "timeout_ms", config.uni.own_model.timeout_ms);
            config.uni.own_model.timeout_ms = std::clamp(config.uni.own_model.timeout_ms, 1000, 45000);
            for (const auto& [key, chars] : {std::pair{"rank_chars", &config.uni.own_model.rank_chars},
                                             std::pair{"next_chars", &config.uni.own_model.next_chars},
                                             std::pair{"convert_chars", &config.uni.own_model.convert_chars}}) {
                load_int(u["own_model"], key, *chars);
                *chars = context_step(*chars);
            }
        }
        if (u.contains("mixed") && u["mixed"].is_object()) {
            auto& m = u["mixed"];
            const auto number = [&m](const char* key, int min, int max, int& value) {
                load_int(m, key, value);
                value = std::clamp(value, min, max);
            };
            const auto real = [&m](const char* key, double min, double max, double& value) {
                load_double(m, key, value);
                value = std::clamp(value, min, max);
            };
            Config::MixedConfig& mixed = config.mixed;
            number("max_keys", 16, 256, mixed.max_keys);
            number("before_chars", 0, 512, mixed.before_chars);
            number("after_chars", 0, 128, mixed.after_chars);
            number("user_words", 0, 10, mixed.user_words);
            number("dictionary_words", 0, 10, mixed.dictionary_words);
            number("note_chars", 0, 2560, mixed.note_chars);
            number("timeout_ms", 200, 60000, mixed.timeout_ms);
            number("note_ms", 200, 60000, mixed.note_ms);
            number("note_text_chars", 0, 512, mixed.note_text_chars);
            number("late_ms", 0, 600000, mixed.late_ms);
            real("unsure", 0, 1, mixed.unsure);
            real("unsure_no_context", 0, 1, mixed.unsure_no_context);
            number("max_marks", 0, 20, mixed.max_marks);
            real("english_bias", -10, 10, mixed.english_bias);
            real("unknown_english", -20, 0, mixed.unknown_english);
            real("unknown_english_letter", -20, 0, mixed.unknown_english_letter);
            real("tie_band", 0, 10, mixed.tie_band);
            number("tie_max", 0, 3, mixed.tie_max);
            number("tie_ms", 0, 60000, mixed.tie_ms);
            real("fuzzy_cost", 0, 20, mixed.fuzzy_cost);
            number("changed_ms", 0, 10000, mixed.changed_ms);
        }
        if (u.contains("correct") && u["correct"].is_object()) {
            auto& c = u["correct"];
            const auto number = [&c](const char* key, int min, int max, int& value) {
                load_int(c, key, value);
                value = std::clamp(value, min, max);
            };
            Config::UniConfig::Correct& correct = config.uni.correct;
            load_bool(c, "enable", correct.enable);
            number("max_chars", 1, 1000, correct.max_chars);
            number("sentence_chars", 16, 1000, correct.sentence_chars);
            number("before_chars", 0, 128, correct.before_chars);
            number("after_chars", 0, 128, correct.after_chars);
            number("piece_chars", 16, 128, correct.piece_chars);  // twice as many without Chinese: all a prompt holds (uni_model.cc)
            number("tidy_shorter", 1, 20, correct.tidy_shorter);
            number("max_change_chars", 1, 32, correct.max_change_chars);
            load_double(c, "max_changed_ratio", correct.max_changed_ratio);
            correct.max_changed_ratio = std::clamp(correct.max_changed_ratio, 0.0, 1.0);
            number("piece_timeout_ms", 1000, 120000, correct.piece_timeout_ms);
            number("message_ms", 500, 10000, correct.message_ms);
            number("slow_ms", 0, 60000, correct.slow_ms);
            load_double(c, "note_min_score", correct.note_min_score);
            correct.note_min_score = std::clamp(correct.note_min_score, 0.0, 100.0);
            number("user_words", 0, 10, correct.user_words);
        }
        if (u.contains("memory") && u["memory"].is_object()) {
            auto& m = u["memory"];
            const auto number = [&m](const char* key, int min, int max, int& value) {
                load_int(m, key, value);
                value = std::clamp(value, min, max);
            };
            const auto real = [&m](const char* key, double min, double max, double& value) {
                load_double(m, key, value);
                value = std::clamp(value, min, max);
            };
            Config::UniConfig::Memory& memory = config.uni.memory;
            load_bool(m, "enable", memory.enable);
            // A switch before there were three levels.
            if (m.contains("auto") && m["auto"].is_boolean()) memory.model_access = m["auto"].get<bool>() ? "edit" : "read";
            if (m.contains("model_access") && m["model_access"].is_string()) {
                const std::string access = m["model_access"].get<std::string>();
                if (access == "read" || access == "add" || access == "edit") memory.model_access = access;
            }
            number("notes_per_prompt", 0, 10, memory.notes_per_prompt);
            number("found_per_prompt", 0, 10, memory.found_per_prompt);
            number("prompt_chars", 0, 2560, memory.prompt_chars);
            real("min_score", 0, 100, memory.min_score);
            real("k1", 0, 10, memory.k1);
            real("b", 0, 1, memory.b);
            number("min_count", 1, 100000, memory.min_count);
            number("max_notes", 1, 10000, memory.max_notes);
            number("note_chars", 16, 256, memory.note_chars);
            number("max_global", 0, 5, memory.max_global);
            number("global_chars", 16, 1280, memory.global_chars);
            number("change_count", 0, 500, memory.change_count);
            number("auto_shown", 0, 8, memory.auto_shown);
            number("auto_idle_seconds", 1, 3600, memory.auto_idle_seconds);
            number("auto_min_chars", 1, 512, memory.auto_min_chars);
            number("auto_max_chars", 16, 512, memory.auto_max_chars);
            number("auto_max_tokens", 16, 1024, memory.auto_max_tokens);
            number("auto_timeout_ms", 1000, 120000, memory.auto_timeout_ms);
            real("sure_add", -20, 0, memory.sure_add);
            real("sure_change", -20, 0, memory.sure_change);
            real("sure_delete", -20, 0, memory.sure_delete);
            // Schema 1.7: -1 was the default up to 1.9.4, written into every saved file without a control for it. It
            // lets the newer memory model delete too easily.
            if (config_schema_before(j, 1, 7) && memory.sure_delete == -1.0) {
                memory.sure_delete = Config::UniConfig::Memory().sure_delete;
            }
        }
        if (u.contains("choice") && u["choice"].is_object()) {
            auto& c = u["choice"];
            Config::UniConfig::Choice& choice = config.uni.choice;
            load_bool(c, "enable", choice.enable);
            load_double(c, "weight", choice.weight);
            // Schema 1.6 (1.9.5's 0.5B): 0.5 was the default before, written into every saved file without a control for it.
            if (config_schema_before(j, 1, 6) && choice.weight == 0.5) choice.weight = Config::UniConfig::Choice().weight;
            choice.weight = std::clamp(choice.weight, 0.0, 1.0);
            load_double(c, "other_weight", choice.other_weight);
            choice.other_weight = std::clamp(choice.other_weight, 0.0, 1.0);
            load_int(c, "context_chars", choice.context_chars);
            choice.context_chars = std::clamp(choice.context_chars, 0, 512);
            load_int(c, "after_chars", choice.after_chars);
            choice.after_chars = std::clamp(choice.after_chars, 0, 128);
            load_int(c, "user_words", choice.user_words);
            choice.user_words = std::clamp(choice.user_words, 0, 10);
            load_int(c, "timeout_ms", choice.timeout_ms);
            choice.timeout_ms = std::clamp(choice.timeout_ms, 100, 10000);
            load_int(c, "slow_ms", choice.slow_ms);
            choice.slow_ms = std::clamp(choice.slow_ms, 0, 10000);
        }
        if (u.contains("predict") && u["predict"].is_object()) {
            auto& p = u["predict"];
            Config::UniConfig::Predict& predict = config.uni.predict;
            load_bool(p, "enable", predict.enable);
            load_double(p, "weight", predict.weight);
            predict.weight = std::clamp(predict.weight, 0.0, 1.0);
            load_int(p, "context_chars", predict.context_chars);
            predict.context_chars = std::clamp(predict.context_chars, 0, 512);
            load_int(p, "after_chars", predict.after_chars);
            predict.after_chars = std::clamp(predict.after_chars, 0, 128);
            load_int(p, "pool", predict.pool);
            predict.pool = std::clamp(predict.pool, 1, 32);  // 32: the decoder's widest search
            load_int(p, "note_text_chars", predict.note_text_chars);
            predict.note_text_chars = std::clamp(predict.note_text_chars, 0, 512);
            load_double(p, "note_min_score", predict.note_min_score);
            predict.note_min_score = std::clamp(predict.note_min_score, 0.0, 100.0);
            load_int(p, "note_words", predict.note_words);
            predict.note_words = std::clamp(predict.note_words, 0, 50);
            load_int(p, "user_words", predict.user_words);
            predict.user_words = std::clamp(predict.user_words, 0, 10);
            load_int(p, "wait_ms", predict.wait_ms);
            predict.wait_ms = std::clamp(predict.wait_ms, 0, 1000);
        }
    }
    if (j.contains("update") && j["update"].is_object()) {
        load_bool(j["update"], "notify", config.update_notify);
    }
    if (j.contains("startup") && j["startup"].is_object()) {
        load_bool(j["startup"], "autostart", config.autostart);
    }
    config.learning_section_loaded = j.contains("learning") && j["learning"].is_object();
    if (config.learning_section_loaded) {
        load_string(j["learning"], "chinese_target", config.chinese_gloss_target);
        load_string(j["learning"], "english_target", config.english_gloss_target);
        auto& learning = j["learning"];
        load_bool(learning, "translator", config.mt_enable);
        load_bool(learning, "translator_only", config.mt_only);
        load_string(learning, "translator_device", config.mt_device);
        load_int(learning, "translator_context_chars", config.legacy_context.translator_chars);  // F4: migration input
        load_int(learning, "translator_idle_seconds", config.mt_idle_seconds);
        load_int(learning, "translator_min_gpu_memory_mb", config.mt_min_gpu_memory_mb);
        config.mt_min_gpu_memory_mb = std::clamp(config.mt_min_gpu_memory_mb, 0, 1 << 20);
        load_double(learning, "translator_pos_min_probability", config.mt_pos_min_probability);
        load_int(learning, "translator_pos_max_labels", config.mt_pos_max_labels);
        config.mt_pos_min_probability = std::clamp(config.mt_pos_min_probability, 0.0, 1.0);
        config.mt_pos_max_labels = std::clamp(config.mt_pos_max_labels, 0, 5);
        load_bool(learning, "digits_type_translation", config.digits_type_translation);
        config.legacy_context.translator_chars = std::clamp(config.legacy_context.translator_chars, 0, 256);
        config.mt_idle_seconds = (std::max)(5, config.mt_idle_seconds);
        if (learning.contains("space_languages") && learning["space_languages"].is_array()) {
            config.translation_space_languages.clear();
            for (const auto& language : learning["space_languages"]) {
                if (language.is_string()) {
                    config.translation_space_languages.push_back(language.get<std::string>());
                }
            }
        }
    }

    if (j.contains("voice") && j["voice"].is_object()) {
        auto& voice = j["voice"];
        load_bool(voice, "enable", config.voice_enable);
        load_string(voice, "model", config.voice_model);
        if (config.voice_model != "qwen3-asr") config.voice_model = "sensevoice";
        load_string(voice, "device", config.voice_device);
        load_string(voice, "language", config.voice_language);
        load_bool(voice, "itn", config.voice_itn);
        load_bool(voice, "text_in_box", config.voice_text_in_box);
        load_int(voice, "max_seconds", config.voice_max_seconds);
        // Schema 1.5 (issue #122): 60 was the default, written into every saved file without a control for it.
        if (config_schema_before(j, 1, 5) && config.voice_max_seconds == 60)
            config.voice_max_seconds = Config().voice_max_seconds;
        load_string(voice, "key_mode", config.voice_key_mode);
        if (config.voice_key_mode != "hold") config.voice_key_mode = "tap";
        load_int(voice, "auto_stop_ms", config.voice_auto_stop_ms);
        if (config.voice_auto_stop_ms != 0) {
            config.voice_auto_stop_ms = std::clamp(config.voice_auto_stop_ms, 500, 10000);
        }
        load_int(voice, "message_ms", config.voice_message_ms);
        config.voice_message_ms = std::clamp(config.voice_message_ms, 500, 10000);
        load_int(voice, "min_gpu_memory_mb", config.voice_min_gpu_memory_mb);
        config.voice_min_gpu_memory_mb = std::clamp(config.voice_min_gpu_memory_mb, 0, 1 << 20);
        load_bool(voice, "own_voice", config.voice_own_voice);
        load_double(voice, "own_voice_threshold", config.voice_own_voice_threshold);
        load_int(voice, "own_voice_margin_ms", config.voice_own_voice_margin_ms);
        load_int(voice, "own_voice_fade_ms", config.voice_own_voice_fade_ms);
        load_int(voice, "own_voice_lead_ms", config.voice_own_voice_lead_ms);
        load_int(voice, "own_voice_sample_max_seconds", config.voice_own_voice_sample_max_seconds);
        load_int(voice, "own_voice_sample_min_ms", config.voice_own_voice_sample_min_ms);
        config.voice_own_voice_threshold = std::clamp(config.voice_own_voice_threshold, 0.05, 0.95);
        config.voice_own_voice_margin_ms = std::clamp(config.voice_own_voice_margin_ms, 0, 1000);
        config.voice_own_voice_fade_ms = std::clamp(config.voice_own_voice_fade_ms, 0, 100);
        config.voice_own_voice_lead_ms = std::clamp(config.voice_own_voice_lead_ms, 0, 1000);
        config.voice_own_voice_sample_max_seconds = std::clamp(config.voice_own_voice_sample_max_seconds, 5, 30);
        config.voice_own_voice_sample_min_ms = std::clamp(config.voice_own_voice_sample_min_ms, 1000, 10000);
        config.voice_max_seconds = (std::max)(5, (std::min)(config.voice_max_seconds, 300));
        if (config.voice_language != "zh" && config.voice_language != "en" &&
            config.voice_language != "yue") {
            config.voice_language = "auto";
        }
    }
    // Schema 1.4 (2026-12-08): the Models page's voice row is the one switch for voice input ("not used" = off). A
    // file saved before 1.4 with voice input off and a voice plugin chosen never used that plugin: it is no longer
    // chosen, so the row reads "not used" and Apply cannot turn it on. plugins.enable only ever goes off with it
    // (when nothing else is chosen), never on.
    if (config_schema_before(j, 1, 4) && !config.voice_enable && !config.plugins.voice.empty()) {
        config.plugins.voice.clear();
        const Config::PluginsConfig& p = config.plugins;
        config.plugins.enable = config.plugins.enable && (!p.next.empty() || !p.rank.empty() || !p.compose.empty() ||
                                                          !p.translate.empty() || !p.convert.empty() ||
                                                          !p.correct.empty() || !p.remember.empty() ||
                                                          !p.advanced_rank.empty() || !p.advanced_next.empty());
    }

    const KeyboardShortcut punct_before = config.punct_toggle_shortcut;
    const KeyboardShortcut shape_before = config.shape_toggle_shortcut;
    bool switch_keys_loaded = true;
    if (j.contains("shortcuts") && j["shortcuts"].is_object()) {
        auto& shortcuts = j["shortcuts"];
        load_keyboard_shortcut(shortcuts, "activate_ime", config.activate_ime_shortcut,
                               is_valid_activate_ime_shortcut);
        load_page_key(shortcuts, "page_up", "-,[", config.page_up_key);
        load_page_key(shortcuts, "page_down", "=.]", config.page_down_key);
        load_string(shortcuts, "select_second_third", config.select_second_third);
        const std::string& select = config.select_second_third;
        if (select != "semicolon_quote" && select != "shift" && select != "ctrl") config.select_second_third.clear();
        load_int(shortcuts, "hold_ms", config.shortcut_hold_ms);
        config.shortcut_hold_ms = std::clamp(config.shortcut_hold_ms, 100, 2000);
        for (const auto& [key, value] :
             {std::pair{"english_style", &config.english_style_shortcut},
              std::pair{"ascii_toggle", &config.ascii_toggle_shortcut},
              std::pair{"punct_toggle", &config.punct_toggle_shortcut},
              std::pair{"shape_toggle", &config.shape_toggle_shortcut},
              std::pair{"voice_input", &config.voice_input_shortcut}}) {
            if (!load_keyboard_shortcut(shortcuts, key, *value, is_valid_input_mode_shortcut)) {
                switch_keys_loaded = false;
            }
        }
    }
    // A broken or conflicting set of switch keys (edited by hand) falls back to the defaults, those of
    // punctuation and width to what a file without them has, or to none where the file says "disabled".
    if (!switch_keys_loaded || !switch_keys_valid(config)) {
        CXXIME_LOG(L"Config: invalid or conflicting switch keys, using the defaults");
        const auto mixed_before = config.mixed_shortcut;
        reset_switch_keys(config);
        config.mixed_shortcut = mixed_before;
        const auto fall_back = [&](const char* key, KeyboardShortcut& value, const KeyboardShortcut& before) {
            KeyboardShortcut in_file = before;
            const bool none = j.contains("shortcuts") && j["shortcuts"].is_object() &&
                              load_keyboard_shortcut(j["shortcuts"], key, in_file, is_valid_input_mode_shortcut) &&
                              !in_file.enabled();
            if (!none && before != config.activate_ime_shortcut) value = before;
        };
        fall_back("punct_toggle", config.punct_toggle_shortcut, punct_before);
        fall_back("shape_toggle", config.shape_toggle_shortcut, shape_before);
    }
    if (j.contains("shortcuts") && j["shortcuts"].is_object() &&
        !load_keyboard_shortcut(j["shortcuts"], "correct", config.correct_shortcut, is_valid_input_mode_shortcut)) {
        config.correct_shortcut = {};
    }
    drop_taken_correct_shortcut(config);
    if (j.contains("shortcuts") && j["shortcuts"].is_object()) {
        load_keyboard_shortcut(j["shortcuts"], "mixed", config.mixed_shortcut, is_valid_input_mode_shortcut);
    }

    // Issue #76: the limits for importing a table (no control in the settings program).
    if (j.contains("tables") && j["tables"].is_object()) {
        auto& t = j["tables"];
        load_int(t, "import_max_entries", config.tables_import_max_entries);
        config.tables_import_max_entries = std::clamp(config.tables_import_max_entries, 1, 10000000);
        load_double(t, "import_max_bad_ratio", config.tables_import_max_bad_ratio);
        config.tables_import_max_bad_ratio = std::clamp(config.tables_import_max_bad_ratio, 0.0, 1.0);
        load_double(t, "import_utf8_bad_ratio", config.tables_import_utf8_bad_ratio);
        config.tables_import_utf8_bad_ratio = std::clamp(config.tables_import_utf8_bad_ratio, 0.0, 1.0);
        load_double(t, "import_full_code_share", config.tables_import_full_code_share);
        config.tables_import_full_code_share = std::clamp(config.tables_import_full_code_share, 0.5, 1.0);
        load_int(t, "pinyin_lookup_candidates", config.tables_pinyin_lookup_candidates);
        config.tables_pinyin_lookup_candidates = std::clamp(config.tables_pinyin_lookup_candidates, 1, 1000);
        load_int(t, "auto_word_min_chars", config.tables_auto_word_min_chars);
        load_int(t, "auto_word_max_chars", config.tables_auto_word_max_chars);
        config.tables_auto_word_min_chars = std::clamp(config.tables_auto_word_min_chars, 2, 16);
        config.tables_auto_word_max_chars =
            std::clamp(config.tables_auto_word_max_chars, config.tables_auto_word_min_chars, 16);
    }

    if (j.contains("lattice") && j["lattice"].is_object()) {
        for (const auto& [name, price] : kLatticePrices) load_double(j["lattice"], name, config.lattice.*price);
        for (const auto& [name, limit] : kLatticeLimits) load_int(j["lattice"], name, config.lattice.*limit);
        config.lattice.clamp();
    }

    apply_context_section(config, j);
    // Last: the old keys of this layer are read (the migration copies them, input_methods.h).
    load_input_methods(j, config);
}

template <typename Json>
static bool apply_color_schemes(Config& config, Json& schemes) {
    if (!schemes.is_object() || schemes.empty()) return false;

    std::unordered_map<std::string, Config::SchemeColors> parsed_schemes;
    std::vector<std::string> parsed_order;

    for (auto& [name, sc] : schemes.items()) {
        if (!sc.is_object()) return false;
        Config::SchemeColors c;
        load_string(sc, "name", c.name);
        load_int(sc, "back_color", c.back_color);
        load_int(sc, "border_color", c.border_color);
        load_int(sc, "text_color", c.text_color);
        load_int(sc, "candidate_text_color", c.candidate_text_color);
        load_int(sc, "label_text_color", c.label_text_color);
        load_int(sc, "hilited_text_color", c.hilited_text_color);
        load_int(sc, "hilited_back_color", c.hilited_back_color);
        load_int(sc, "hilited_candidate_text_color", c.hilited_candidate_text_color);
        load_int(sc, "hilited_candidate_back_color", c.hilited_candidate_back_color);
        load_int(sc, "preedit_cursor_color", c.preedit_cursor_color);
        load_int(sc, "comment_text_color", c.comment_text_color);
        load_int(sc, "prevpage_color", c.prevpage_color);
        load_int(sc, "nextpage_color", c.nextpage_color);
        // Weasel-style fallback chain (resolved at load time, not render time)
        if (c.text_color == -1) c.text_color = 0xff000000; // black
        if (c.back_color == -1) c.back_color = 0xffffffff; // white
        if (c.candidate_text_color == -1) c.candidate_text_color = c.text_color;
        if (c.border_color == -1) c.border_color = c.text_color;
        if (c.hilited_text_color == -1) c.hilited_text_color = c.text_color;
        if (c.hilited_back_color == -1) c.hilited_back_color = c.back_color;
        if (c.hilited_candidate_text_color == -1)
            c.hilited_candidate_text_color = c.hilited_text_color;
        if (c.hilited_candidate_back_color == -1)
            c.hilited_candidate_back_color = c.hilited_back_color;
        if (c.label_text_color == -1) c.label_text_color = c.text_color;
        if (c.comment_text_color == -1)
            c.comment_text_color = muted_text_color(c.candidate_text_color, c.back_color);
        if (c.preedit_cursor_color == -1)
            c.preedit_cursor_color = default_preedit_cursor_color(c);
        if (c.prevpage_color == -1) c.prevpage_color = c.text_color;
        if (c.nextpage_color == -1) c.nextpage_color = c.text_color;
        parsed_schemes[name] = c;
        parsed_order.push_back(name);
    }
    config.preset_color_schemes = std::move(parsed_schemes);
    config.preset_color_scheme_order = std::move(parsed_order);
    return true;
}

bool Config::english_spaced() const {
    return auto_space && std::find(translation_space_languages.begin(), translation_space_languages.end(), "en") !=
                             translation_space_languages.end();
}

bool Config::mixed_spaced() const {
    return mixed_space && std::find(translation_space_languages.begin(), translation_space_languages.end(), "en") !=
                              translation_space_languages.end();
}

bool Config::load(const std::string& path) {
    if (path.empty()) return true;

    // Read once through the wide API (issue #55: a UTF-8 path such as an install folder with
    // Chinese characters is another file name to the narrow std::ifstream on a GBK system).
    std::string text;
    if (!cxxime::read_text_file_utf8(path, &text)) return false;

    try {
        nlohmann::json j = nlohmann::json::parse(text);
        if (!j.is_object()) {
            return false;  // [] / null / "x" / 5: refused as load_json and the server's ConfigStore do
        }
        apply_config_json(*this, j);
    } catch (const nlohmann::json::exception&) {
        return false;
    }

    cxxime::load_diagnostics_config_json(text, &diagnostics);
    return true;
}

bool Config::load_user(const std::string& path) {
    const DiagnosticsConfig package_diagnostics = diagnostics;
    const std::string package_layout = layout;
    start_from_old_switch_keys(*this);
    if (!load(path)) {
        return false;
    }
    const DiagnosticTraceMode user_trace_mode = diagnostics.trace_mode;
    diagnostics = package_diagnostics;
    diagnostics.trace_mode = user_trace_mode;
    if (!learning_section_loaded) layout = package_layout;  // written before the setting existed
    return true;
}

bool Config::load_json(const std::string& json_text) {
    if (json_text.empty()) {
        return false;
    }

    try {
        nlohmann::json j = nlohmann::json::parse(json_text);
        if (!j.is_object()) {
            return false;
        }
        apply_config_json(*this, j);
    } catch (const nlohmann::json::exception&) {
        return false;
    }

    cxxime::load_diagnostics_config_json(json_text, &diagnostics);
    return true;
}

bool Config::load_user_json(const std::string& json_text) {
    const DiagnosticsConfig package_diagnostics = diagnostics;
    const std::string package_layout = layout;
    start_from_old_switch_keys(*this);
    if (!load_json(json_text)) {
        return false;
    }
    const DiagnosticTraceMode user_trace_mode = diagnostics.trace_mode;
    diagnostics = package_diagnostics;
    diagnostics.trace_mode = user_trace_mode;
    if (!learning_section_loaded) layout = package_layout;  // written before the setting existed
    return true;
}

bool Config::load_runtime_json(const std::string& json_text) {
    if (json_text.empty()) {
        return false;
    }

    try {
        nlohmann::json j = nlohmann::json::parse(json_text);
        if (!j.is_object()) {
            return false;
        }
        apply_config_json(*this, j);
        skin_applied = j.contains("skin_applied") && j["skin_applied"].is_boolean() &&
                       j["skin_applied"].get<bool>();
        skin_glass = j.contains("skin_glass") && j["skin_glass"].is_boolean() &&
                     j["skin_glass"].get<bool>();
        skin_version = j.contains("skin_version") && j["skin_version"].is_string()
                           ? j["skin_version"].get<std::string>()
                           : std::string();
        if (!j.contains("resolved_color_schemes") ||
            !apply_color_schemes(*this, j["resolved_color_schemes"]) ||
            preset_color_schemes.find(theme) == preset_color_schemes.end()) {
            return false;
        }
    } catch (const nlohmann::json::exception&) {
        return false;
    }

    cxxime::load_diagnostics_config_json(json_text, &diagnostics);
    return true;
}

bool Config::load_themes(const std::string& path) {
    std::string text;
    if (!cxxime::read_text_file_utf8(path, &text)) return false;
    try {
        nlohmann::ordered_json j = nlohmann::ordered_json::parse(text);
        if (!j.contains("preset_color_schemes") ||
            !apply_color_schemes(*this, j["preset_color_schemes"])) {
            return false;
        }
        if (preset_color_schemes.find(theme) == preset_color_schemes.end()) {
            theme = preset_color_scheme_order.front();
        }
    } catch (const nlohmann::json::exception&) {
        return false;
    }
    return true;
}

static nlohmann::json build_config_json(const Config& config, bool include_diagnostics) {
    nlohmann::json j;
    j["schema"]["name"] = "知意输入法";
    // 1.1: laya.rank_prior_weight no longer 0.4 by default.
    // 1.2: laya.model_sentence_ngram_weight / model_sentence_margin 3.0 / 12.0 -> 1.0 / 2.0 (zhen-feather-1206).
    // 1.3: laya.next_min_probability 0.01 -> 0.001 (Chinese 联想 in any mode, 2026-12-08).
    // 1.4: a voice plugin kept while voice input was off is no longer chosen (the Models page's voice row, 2026-12-08).
    // 1.6: playground.uni.choice.weight 0.5 -> 0.55 (1.9.5).
    // 1.7: playground.uni.memory.sure_delete -1 -> -0.2 (1.9.6; the default since 1.9.5).
    j["schema"]["version"] = "1.7";
    j["schema"]["description"] = "Zhiyi IME default configuration";

    j["engine"]["page_size"] = config.page_size;
    j["engine"]["input_style"] = config.input_mode == 1 ? config.input_methods.hans_table_style
                                                         : input_style_name(config.input_mode, config.pinyin_style);
    j["engine"]["pinyin_scheme"] = normalize_pinyin_scheme_id(config.pinyin_scheme);
    j["engine"]["wubi_auto_commit"] = config.wubi_auto_commit;
    j["engine"]["auto_space"] = config.auto_space;
    j["engine"]["emoji_candidates"] = config.emoji_candidates;
    j["engine"]["slash_symbols"] = config.slash_symbols;
    j["engine"]["wubi_commit_first_on_fifth_key"] =
        config.wubi_commit_first_on_fifth_key;
    j["engine"]["wubi_restart_on_fifth_after_miss"] =
        config.wubi_restart_on_fifth_after_miss;
    j["engine"]["wubi_code_hint"] = config.wubi_code_hint;
    j["engine"]["wubi_pinyin_lookup"] = config.wubi_pinyin_lookup;
    j["engine"]["candidate_learning"] = config.candidate_learning;
    j["engine"]["shuangpin_scheme"] = normalize_shuangpin_scheme_ref(config.shuangpin_scheme);
    j["engine"]["fuzzy_pinyin"] = config.fuzzy_pinyin;
    j["engine"]["fuzzy_groups"] = fuzzy_group_names(config.fuzzy_groups);
    j["engine"]["fuzzy_presets"] = nlohmann::json::array();
    for (const FuzzyPreset& preset : config.fuzzy_presets) {
        j["engine"]["fuzzy_presets"].push_back(
            {{"name", preset.name}, {"groups", fuzzy_group_names(preset.groups)}});
    }
    j["engine"]["candidate_order"] = config.candidate_order;
    // Only those the user changed: the others are the defaults of the version that reads the file.
    const LatticeConfig defaults;
    for (const auto& [name, price] : kLatticePrices) {
        if (config.lattice.*price != defaults.*price) j["lattice"][name] = config.lattice.*price;
    }
    for (const auto& [name, limit] : kLatticeLimits) {
        if (config.lattice.*limit != defaults.*limit) j["lattice"][name] = config.lattice.*limit;
    }
    j["engine"]["typo_composer_weight"] = config.typo_composer_weight;
    j["engine"]["shown_sentences"] = config.shown_sentences;
    j["engine"]["unfinished_sentence_gap"] = config.unfinished_sentence_gap;
    j["engine"]["long_input_syllables"] = config.long_input_syllables;
    j["engine"]["unfinished_prefix_sentence"] = config.unfinished_prefix_sentence;
    j["engine"]["own_word_min_chars"] = config.own_word_min_chars;
    j["engine"]["own_word_min_syllables"] = config.own_word_min_syllables;
    j["engine"]["own_word_min_uses"] = config.own_word_min_uses;
    j["engine"]["max_pinyin_length"] = kMaxInputCodeLength;

    j["laya"]["rank"] = config.laya.rank;
    j["laya"]["compose"] = config.laya.compose;
    j["laya"]["promote_position"] = config.laya.promote_position;
    j["laya"]["model_dir"] = config.laya.model_dir;
    j["laya"]["onnx"] = config.laya.onnx;
    j["laya"]["min_candidates"] = config.laya.min_candidates;
    j["laya"]["exact_pinyin_first"] = config.laya.exact_pinyin_first;
    j["laya"]["unfinished_penalty"] = config.laya.unfinished_penalty;
    j["laya"]["table_margin"] = config.laya.table_margin;
    j["laya"]["max_candidates"] = config.laya.max_candidates;
    j["laya"]["rank_prior_weight"] = config.laya.rank_prior_weight;
    j["laya"]["english_rank_prior_weight"] = config.laya.english_rank_prior_weight;
    j["laya"]["sentence_score_weight"] = config.laya.sentence_score_weight;
    j["laya"]["sentence_min_chars"] = config.laya.sentence_min_chars;
    j["laya"]["context_memory_seconds"] = config.laya.context_memory_seconds;
    j["laya"]["threads"] = config.laya.threads;
    j["laya"]["cache"] = config.laya.cache;
    j["laya"]["context_cache"] = config.laya.context_cache;
    j["laya"]["next_words"] = config.laya.next_words;
    j["laya"]["next_min_probability"] = config.laya.next_min_probability;
    j["laya"]["next_relative_probability"] = config.laya.next_relative_probability;
    j["laya"]["next_ngram_weight"] = config.laya.next_ngram_weight;
    j["laya"]["next_ngram_pool"] = config.laya.next_ngram_pool;
    j["laya"]["next_marks_per_page"] = config.laya.next_marks_per_page;
    j["laya"]["next_beam"] = config.laya.next_beam;
    j["laya"]["next_min_chars"] = config.laya.next_min_chars;
    j["laya"]["next_max_chars"] = config.laya.next_max_chars;
    j["laya"]["english"] = config.laya.english;
    j["laya"]["continuation"] = config.laya.continuation;
    j["laya"]["continuation_weight"] = config.laya.continuation_weight;
    j["laya"]["continuation_min_syllables"] = config.laya.continuation_min_syllables;
    j["laya"]["continuation_paths"] = config.laya.continuation_paths;
    j["laya"]["continuation_delay_ms"] = config.laya.continuation_delay_ms;
    j["laya"]["continuation_rerank"] = config.laya.continuation_rerank;
    j["laya"]["decoder_beam"] = config.laya.decoder_beam;
    j["laya"]["decoder_weight"] = config.laya.decoder_weight;
    j["laya"]["decoder_cache"] = config.laya.decoder_cache;
    j["laya"]["ngram"] = config.laya.ngram;
    j["laya"]["ngram_hant"] = config.laya.ngram_hant;
    j["laya"]["ngram_yue"] = config.laya.ngram_yue;
    j["laya"]["ngram_weight"] = config.laya.ngram_weight;
    j["laya"]["ngram_weight_hant"] = config.laya.ngram_weight_hant;
    j["laya"]["ngram_without_context"] = config.laya.ngram_without_context;
    j["laya"]["model_sentences"] = config.laya.model_sentences;
    j["laya"]["model_sentence_ngram_weight"] = config.laya.model_sentence_ngram_weight;
    j["laya"]["model_sentence_margin"] = config.laya.model_sentence_margin;
    j["laya"]["compose_lm_weight"] = config.laya.compose_lm_weight;
    j["laya"]["compose_lm_weight_hant"] = config.laya.compose_lm_weight_hant;
    j["laya"]["compose_beam"] = config.laya.compose_beam;
    j["laya"]["compose_sentences"] = config.laya.compose_sentences;
    j["laya"]["compose_in_aux"] = config.laya.compose_in_aux;
    j["laya"]["english_freq_weight"] = config.laya.english_freq_weight;
    j["laya"]["english_correction_weight"] = config.laya.english_correction_weight;

    j["phrases"]["enable"] = config.phrases.enable;
    j["phrases"]["builtin_date"] = config.phrases.builtin_date;
    j["phrases"]["builtin_time"] = config.phrases.builtin_time;
    j["phrases"]["builtin_week"] = config.phrases.builtin_week;

    j["advanced"]["u_mode"] = config.advanced.u_mode;
    j["advanced"]["v_mode"] = config.advanced.v_mode;
    j["advanced"]["aux_code"] = config.advanced.aux_code;
    j["advanced"]["aux_code_scheme"] = config.advanced.aux_code_scheme;
    j["advanced"]["aux_code_key"] = config.advanced.aux_code_key;
    j["advanced"]["aux_code_match"] = config.advanced.aux_code_match;
    j["advanced"]["aux_code_show"] = config.advanced.aux_code_show;
    j["advanced"]["aux_direct"] = config.advanced.aux_direct;
    j["advanced"]["aux_gather_key"] = config.advanced.aux_gather_key;
    j["advanced"]["aux_direct_slots"] = config.advanced.aux_direct_slots;
    j["advanced"]["aux_direct_budget_ms"] = config.advanced.aux_direct_budget_ms;
    j["advanced"]["aux_direct_max_keys"] = config.advanced.aux_direct_max_keys;
    j["advanced"]["aux_direct_sentence"] = config.advanced.aux_direct_sentence;
    j["advanced"]["aux_direct_first"] = config.advanced.aux_direct_first;
    j["advanced"]["aux_sentence_max_keys"] = config.advanced.aux_sentence_max_keys;
    j["advanced"]["aux_sentence_two_max_keys"] = config.advanced.aux_sentence_two_max_keys;
    j["advanced"]["later_page_segments"] = config.advanced.later_page_segments;
    j["advanced"]["source2_ime_fix"] = config.advanced.source2_ime_fix;
    j["advanced"]["server_reply_timeout_ms"] = config.advanced.server_reply_timeout_ms;

    j["punctuation"]["keys"] = punctuation_keys_json(config.punctuation);
    j["punctuation"]["zh_hant"]["keys"] = punctuation_keys_json(config.punctuation_hant);
    j["punctuation"]["en"]["keys"] = punctuation_keys_json(config.punctuation_en);
    j["punctuation"]["auto_pair"] = config.punctuation_auto_pair;

    j["english"]["mixed_in_chinese"] = config.english.mixed_in_chinese;
    j["english"]["min_input"] = config.english.min_input;
    j["english"]["position_in_pinyin"] = config.english.position_in_pinyin;
    j["english"]["mixed_in_sentence"] = config.english.mixed_in_sentence;
    j["english"]["completion_in_ascii"] = config.english.completion_in_ascii;
    j["english"]["word_mode"] = config.english.word_mode;
    j["english"]["min_score"] = config.english.min_score;
    j["english"]["correction"] = config.english.correction;
    j["english"]["correction_count"] = config.english.correction_count;

    j["style"]["font_face"] = config.font_name;
    j["style"]["font_point"] = config.font_size;
    j["style"]["layout"] = config.layout;
    j["style"]["expand_on_down"] = config.expand_on_down;
    j["style"]["render_backend"] = config.render_backend;
    if (config.candidate_backdrop != "auto") {
        j["style"]["candidate_backdrop"] = config.candidate_backdrop;
    }
    j["style"]["preedit_type"] = config.preedit_type;
    j["style"]["pinyin_in_candidates"] = config.pinyin_in_candidates;
    j["style"]["language_notice"] = config.language_notice;
    j["style"]["language_notice_ms"] = config.language_notice_ms;
    j["style"]["popup_frame_ms"] = config.popup_frame_ms;
    j["style"]["popup_refresh_ms"] = config.popup_refresh_ms;
    j["style"]["local_skin_max_kb"] = config.local_skin_max_kb;
    j["style"]["local_skin_retries"] = config.local_skin_retries;

    j["layout"]["min_width"] = config.layout_config.min_width;
    j["layout"]["max_width"] = config.layout_config.max_width;
    j["layout"]["max_height"] = config.layout_config.max_height;
    j["layout"]["margin_x"] = config.layout_config.margin_x;
    j["layout"]["margin_y"] = config.layout_config.margin_y;
    j["layout"]["spacing"] = config.layout_config.spacing;
    j["layout"]["candidate_spacing"] = config.layout_config.candidate_spacing;
    j["layout"]["row_spacing"] = config.layout_config.row_spacing;
    j["layout"]["hilite_spacing"] = config.layout_config.hilite_spacing;
    j["layout"]["hilite_padding_x"] = config.layout_config.hilite_padding_x;
    j["layout"]["hilite_padding_y"] = config.layout_config.hilite_padding_y;
    j["layout"]["round_corner"] = config.layout_config.round_corner;
    j["layout"]["round_corner_ex"] = config.layout_config.round_corner_ex;
    j["layout"]["label_font_point"] = config.layout_config.label_font_point;
    j["layout"]["border_width"] = config.layout_config.border_width;
    j["layout"]["preedit_confirmed_gap"] = config.layout_config.preedit_confirmed_gap;
    j["layout"]["preedit_boundary_gap"] = config.layout_config.preedit_boundary_gap;

    j["theme"] = config.theme;
    j["theme_follow_system"] = config.theme_follow_system;
    j["skin"] = config.skin;
    j["skin_light"] = config.skin_light;
    j["skin_dark"] = config.skin_dark;
    j["plugins"]["enable"] = config.plugins.enable;
    j["plugins"]["next"] = config.plugins.next;
    j["plugins"]["rank"] = config.plugins.rank;
    j["plugins"]["compose"] = config.plugins.compose;
    j["plugins"]["translate"] = config.plugins.translate;  // F3
    j["plugins"]["voice"] = config.plugins.voice;
    j["plugins"]["convert"] = config.plugins.convert;
    j["plugins"]["correct"] = config.plugins.correct;
    j["plugins"]["remember"] = config.plugins.remember;
    j["plugins"]["advanced_rank"] = config.plugins.advanced_rank;
    j["plugins"]["advanced_next"] = config.plugins.advanced_next;
    j["plugins"]["translate_paused"] = config.plugins.translate_paused;
    j["plugins"]["voice_paused"] = config.plugins.voice_paused;
    j["plugins"]["in_private_boxes"] = config.plugins.in_private_boxes;
    // F4: the numbers per role, and the old keys as a mirror for a downgrade: an older version reads
    // plugins.context_chars for every plugin, so the smallest of the plugin roles (it never sends more
    // than the user set); learning.translator_context_chars the translator's cap.
    j["context"]["rank"] = config.context.rank;
    j["context"]["compose"] = config.context.compose;
    j["context"]["next"] = config.context.next;
    j["context"]["translate"] = config.context.translate;
    j["plugins"]["context_chars"] =
        std::clamp((std::min)({config.context.rank, config.context.compose, config.context.next}), 0, 256);
    j["plugins"]["generation"] = config.plugins.generation;
    j["ui"]["language"] = config.ui_language;
    j["ui"]["settings_theme"] = config.settings_theme;


    if (include_diagnostics) {
        j["diagnostics"]["trace_mode"] = diagnostic_trace_mode_name(config.diagnostics.trace_mode);
        j["diagnostics"]["log_max_size"] = config.diagnostics.log_max_size;
        j["diagnostics"]["log_max_files"] = config.diagnostics.log_max_files;
        j["diagnostics"]["normal_sample_rate"] = config.diagnostics.normal_sample_rate;
        j["diagnostics"]["truncated_sample_rate"] = config.diagnostics.truncated_sample_rate;
        j["diagnostics"]["slow_query_us"] = config.diagnostics.slow_query_us;
        j["diagnostics"]["cache_miss_slow_us"] = config.diagnostics.cache_miss_slow_us;
        j["diagnostics"]["slow_ipc_us"] = config.diagnostics.slow_ipc_us;
        j["diagnostics"]["slow_window_us"] = config.diagnostics.slow_window_us;
        j["diagnostics"]["slow_total_us"] = config.diagnostics.slow_total_us;
    }

    nlohmann::json ac;
    nlohmann::json sk;
    for (const auto& [k, v] : config.ascii_switch_key)
        sk[k] = v;
    ac["switch_key"] = sk;
    j["ascii_composer"] = ac;

    j["shortcuts"]["activate_ime"] = keyboard_shortcut_string(config.activate_ime_shortcut);
    j["shortcuts"]["english_style"] = keyboard_shortcut_string(config.english_style_shortcut);
    j["shortcuts"]["ascii_toggle"] = keyboard_shortcut_string(config.ascii_toggle_shortcut);
    j["shortcuts"]["punct_toggle"] = keyboard_shortcut_string(config.punct_toggle_shortcut);
    j["shortcuts"]["shape_toggle"] = keyboard_shortcut_string(config.shape_toggle_shortcut);
    j["shortcuts"]["voice_input"] = keyboard_shortcut_string(config.voice_input_shortcut);
    j["shortcuts"]["correct"] = keyboard_shortcut_string(config.correct_shortcut);
    j["shortcuts"]["mixed"] = keyboard_shortcut_string(config.mixed_shortcut);
    j["shortcuts"]["page_up"] = std::string(config.page_up_key ? 1 : 0, config.page_up_key);
    j["shortcuts"]["page_down"] = std::string(config.page_down_key ? 1 : 0, config.page_down_key);
    j["shortcuts"]["select_second_third"] = config.select_second_third;
    j["shortcuts"]["hold_ms"] = config.shortcut_hold_ms;
    j["privacy"]["experience_program"] = config.experience_program;
    j["privacy"]["collect_input"] = config.collect_input && config.experience_program;
    j["profile"]["enabled"] = config.profile.enabled;
    j["profile"]["keep_days"] = config.profile.keep_days;
    j["profile"]["flush_seconds"] = config.profile.flush_seconds;
    j["profile"]["latency_bounds_ms"] = config.profile.latency_bounds_ms;
    auto& mcp = j["playground"]["mcp"];
    mcp["enable"] = config.mcp.enable;
    mcp["methods"] = nlohmann::json(config.mcp.methods);
    mcp["history_count"] = config.mcp.history_count;
    mcp["history_shown"] = config.mcp.history_shown;
    mcp["changes_per_reply"] = config.mcp.changes_per_reply;
    mcp["settings_per_reply"] = config.mcp.settings_per_reply;
    mcp["changes_per_call"] = config.mcp.changes_per_call;
    mcp["calls_per_minute"] = config.mcp.calls_per_minute;
    mcp["writes_per_minute"] = config.mcp.writes_per_minute;
    mcp["name_max_chars"] = config.mcp.name_max_chars;
    auto& uni = j["playground"]["uni"];
    uni["enable"] = config.uni.enable;
    uni["model"] = config.uni.model;
    uni["device"] = config.uni.device;
    uni["cpu_threads"] = config.uni.cpu_threads;
    uni["idle_seconds"] = config.uni.idle_seconds;
    uni["min_gpu_memory_mb"] = config.uni.min_gpu_memory_mb;
    uni["large"]["context_tokens"] = config.uni.large.context_tokens;
    uni["large"]["min_gpu_memory_mb"] = config.uni.large.min_gpu_memory_mb;
    uni["common_word"] = config.uni.common_word;
    uni["own_model"]["timeout_ms"] = config.uni.own_model.timeout_ms;
    uni["own_model"]["rank_chars"] = config.uni.own_model.rank_chars;
    uni["own_model"]["next_chars"] = config.uni.own_model.next_chars;
    uni["own_model"]["convert_chars"] = config.uni.own_model.convert_chars;
    auto& mixed = uni["mixed"];
    mixed["max_keys"] = config.mixed.max_keys;
    mixed["before_chars"] = config.mixed.before_chars;
    mixed["after_chars"] = config.mixed.after_chars;
    mixed["user_words"] = config.mixed.user_words;
    mixed["dictionary_words"] = config.mixed.dictionary_words;
    mixed["note_chars"] = config.mixed.note_chars;
    mixed["timeout_ms"] = config.mixed.timeout_ms;
    mixed["note_ms"] = config.mixed.note_ms;
    mixed["note_text_chars"] = config.mixed.note_text_chars;
    mixed["late_ms"] = config.mixed.late_ms;
    mixed["unsure"] = config.mixed.unsure;
    mixed["unsure_no_context"] = config.mixed.unsure_no_context;
    mixed["max_marks"] = config.mixed.max_marks;
    mixed["english_bias"] = config.mixed.english_bias;
    mixed["unknown_english"] = config.mixed.unknown_english;
    mixed["unknown_english_letter"] = config.mixed.unknown_english_letter;
    mixed["tie_band"] = config.mixed.tie_band;
    mixed["tie_max"] = config.mixed.tie_max;
    mixed["tie_ms"] = config.mixed.tie_ms;
    mixed["fuzzy_cost"] = config.mixed.fuzzy_cost;
    mixed["changed_ms"] = config.mixed.changed_ms;
    auto& correct = uni["correct"];
    correct["enable"] = config.uni.correct.enable;
    correct["max_chars"] = config.uni.correct.max_chars;
    correct["sentence_chars"] = config.uni.correct.sentence_chars;
    correct["before_chars"] = config.uni.correct.before_chars;
    correct["after_chars"] = config.uni.correct.after_chars;
    correct["piece_chars"] = config.uni.correct.piece_chars;
    correct["tidy_shorter"] = config.uni.correct.tidy_shorter;
    correct["max_change_chars"] = config.uni.correct.max_change_chars;
    correct["max_changed_ratio"] = config.uni.correct.max_changed_ratio;
    correct["piece_timeout_ms"] = config.uni.correct.piece_timeout_ms;
    correct["message_ms"] = config.uni.correct.message_ms;
    correct["slow_ms"] = config.uni.correct.slow_ms;
    correct["note_min_score"] = config.uni.correct.note_min_score;
    correct["user_words"] = config.uni.correct.user_words;
    auto& memory = uni["memory"];
    memory["enable"] = config.uni.memory.enable;
    memory["model_access"] = config.uni.memory.model_access;
    memory["notes_per_prompt"] = config.uni.memory.notes_per_prompt;
    memory["found_per_prompt"] = config.uni.memory.found_per_prompt;
    memory["prompt_chars"] = config.uni.memory.prompt_chars;
    memory["min_score"] = config.uni.memory.min_score;
    memory["k1"] = config.uni.memory.k1;
    memory["b"] = config.uni.memory.b;
    memory["min_count"] = config.uni.memory.min_count;
    memory["max_notes"] = config.uni.memory.max_notes;
    memory["note_chars"] = config.uni.memory.note_chars;
    memory["max_global"] = config.uni.memory.max_global;
    memory["global_chars"] = config.uni.memory.global_chars;
    memory["change_count"] = config.uni.memory.change_count;
    memory["auto_shown"] = config.uni.memory.auto_shown;
    memory["auto_idle_seconds"] = config.uni.memory.auto_idle_seconds;
    memory["auto_min_chars"] = config.uni.memory.auto_min_chars;
    memory["auto_max_chars"] = config.uni.memory.auto_max_chars;
    memory["auto_max_tokens"] = config.uni.memory.auto_max_tokens;
    memory["auto_timeout_ms"] = config.uni.memory.auto_timeout_ms;
    memory["sure_add"] = config.uni.memory.sure_add;
    memory["sure_change"] = config.uni.memory.sure_change;
    memory["sure_delete"] = config.uni.memory.sure_delete;
    auto& choice = uni["choice"];
    choice["enable"] = config.uni.choice.enable;
    choice["weight"] = config.uni.choice.weight;
    choice["other_weight"] = config.uni.choice.other_weight;
    choice["context_chars"] = config.uni.choice.context_chars;
    choice["after_chars"] = config.uni.choice.after_chars;
    choice["user_words"] = config.uni.choice.user_words;
    choice["timeout_ms"] = config.uni.choice.timeout_ms;
    choice["slow_ms"] = config.uni.choice.slow_ms;
    auto& predict = uni["predict"];
    predict["enable"] = config.uni.predict.enable;
    predict["weight"] = config.uni.predict.weight;
    predict["context_chars"] = config.uni.predict.context_chars;
    predict["after_chars"] = config.uni.predict.after_chars;
    predict["pool"] = config.uni.predict.pool;
    predict["note_words"] = config.uni.predict.note_words;
    predict["note_text_chars"] = config.uni.predict.note_text_chars;
    predict["note_min_score"] = config.uni.predict.note_min_score;
    predict["user_words"] = config.uni.predict.user_words;
    predict["wait_ms"] = config.uni.predict.wait_ms;
    j["update"]["notify"] = config.update_notify;
    j["startup"]["autostart"] = config.autostart;
    j["learning"]["chinese_target"] = config.chinese_gloss_target;
    j["learning"]["english_target"] = config.english_gloss_target;
    j["learning"]["translator"] = config.mt_enable;
    j["learning"]["translator_only"] = config.mt_only;
    j["learning"]["translator_device"] = config.mt_device;
    j["learning"]["translator_context_chars"] = std::clamp(config.context.translate, 0, 256);
    j["learning"]["translator_idle_seconds"] = config.mt_idle_seconds;
    j["learning"]["translator_min_gpu_memory_mb"] = config.mt_min_gpu_memory_mb;
    j["learning"]["translator_pos_min_probability"] = config.mt_pos_min_probability;
    j["learning"]["translator_pos_max_labels"] = config.mt_pos_max_labels;
    j["learning"]["space_languages"] = config.translation_space_languages;
    j["learning"]["digits_type_translation"] = config.digits_type_translation;
    j["voice"]["enable"] = config.voice_enable;
    j["voice"]["model"] = config.voice_model;
    j["voice"]["device"] = config.voice_device;
    j["voice"]["language"] = config.voice_language;
    j["voice"]["itn"] = config.voice_itn;
    j["voice"]["text_in_box"] = config.voice_text_in_box;
    j["voice"]["max_seconds"] = config.voice_max_seconds;
    j["voice"]["key_mode"] = config.voice_key_mode;
    j["voice"]["auto_stop_ms"] = config.voice_auto_stop_ms;
    j["voice"]["message_ms"] = config.voice_message_ms;
    j["voice"]["min_gpu_memory_mb"] = config.voice_min_gpu_memory_mb;
    j["voice"]["own_voice"] = config.voice_own_voice;
    j["voice"]["own_voice_threshold"] = config.voice_own_voice_threshold;
    j["voice"]["own_voice_margin_ms"] = config.voice_own_voice_margin_ms;
    j["voice"]["own_voice_fade_ms"] = config.voice_own_voice_fade_ms;
    j["voice"]["own_voice_lead_ms"] = config.voice_own_voice_lead_ms;
    j["voice"]["own_voice_sample_max_seconds"] = config.voice_own_voice_sample_max_seconds;
    j["voice"]["own_voice_sample_min_ms"] = config.voice_own_voice_sample_min_ms;

    write_input_methods(config, j);  // only when the user file has them (input_methods.h)
    return j;
}

std::string Config::to_user_json() const {
    nlohmann::json j = build_config_json(*this, false);
    j["diagnostics"]["trace_mode"] = diagnostic_trace_mode_name(diagnostics.trace_mode);
    return j.dump(4);
}

std::string Config::to_runtime_json() const {
    nlohmann::json j = build_config_json(*this, true);
    if (skin_applied) j["skin_applied"] = true;
    if (skin_glass) j["skin_glass"] = true;
    if (!skin_version.empty()) j["skin_version"] = skin_version;
    j["resolved_color_schemes"] = nlohmann::json::object();
    for (const auto& [name, colors] : preset_color_schemes) {
        auto& scheme = j["resolved_color_schemes"][name];
        scheme["text_color"] = colors.text_color;
        scheme["back_color"] = colors.back_color;
        scheme["border_color"] = colors.border_color;
        scheme["candidate_text_color"] = colors.candidate_text_color;
        scheme["label_text_color"] = colors.label_text_color;
        scheme["hilited_text_color"] = colors.hilited_text_color;
        scheme["hilited_back_color"] = colors.hilited_back_color;
        scheme["hilited_candidate_text_color"] = colors.hilited_candidate_text_color;
        scheme["hilited_candidate_back_color"] = colors.hilited_candidate_back_color;
        scheme["preedit_cursor_color"] = colors.preedit_cursor_color;
        scheme["comment_text_color"] = colors.comment_text_color;
        scheme["prevpage_color"] = colors.prevpage_color;
        scheme["nextpage_color"] = colors.nextpage_color;
    }
    return j.dump(4);
}

} // namespace cxxime
