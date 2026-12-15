// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "settings_view_model.h"

#include <algorithm>
#include <utility>

#include <cxxime/context_budget.h>

#include "models_util.h"
#include "settings_theme.h"

namespace cxxime {
namespace settings {

std::string input_style_of(const Config& config) {
    if (config.input_mode == 1) return "wubi";
    if (config.input_mode == 3) return "shape";
    switch (config.pinyin_style) {
    case PinyinStyle::kInitials:
        return "initials";
    case PinyinStyle::kShuangpin:
        return "shuangpin";
    default:
        return "full";
    }
}

bool set_input_style(Config& config, const std::string& style) {
    if (style == "wubi") {
        config.input_mode = 1;
        return true;
    }
    if (style == "shape") {
        config.input_mode = 3;
        return true;
    }
    if (style != "full" && style != "initials" && style != "shuangpin") return false;
    config.input_mode = 0;
    config.pinyin_style = style == "initials"    ? PinyinStyle::kInitials
                          : style == "shuangpin" ? PinyinStyle::kShuangpin
                                                 : PinyinStyle::kFull;
    return true;
}

void normalize_loaded(Config& config) {
    config.settings_theme = stored_settings_theme(config.settings_theme);
}

Config merge_page_edits(const Config& disk, const Config& page, const Config& before) {
    // Start from the files; a value changed on a page since the last load stays.
    Config merged = disk;
    const Config& ui = page;
#define KEEP_PAGE_EDIT(member) \
    if (!(ui.member == before.member)) merged.member = ui.member
    KEEP_PAGE_EDIT(input_mode);
    KEEP_PAGE_EDIT(pinyin_style);
    KEEP_PAGE_EDIT(shuangpin_scheme);
    KEEP_PAGE_EDIT(theme);  // the candidate box's look: the Skin page keeps these in step
    KEEP_PAGE_EDIT(skin);
    KEEP_PAGE_EDIT(skin_light);  // the Skin page's skins for Windows' light / dark mode
    KEEP_PAGE_EDIT(skin_dark);
    KEEP_PAGE_EDIT(theme_follow_system);  // the Skin page's switch "follow Windows' light / dark mode"
    KEEP_PAGE_EDIT(settings_theme);  // the Settings window's own
    KEEP_PAGE_EDIT(font_size);
    KEEP_PAGE_EDIT(layout);
    KEEP_PAGE_EDIT(pinyin_in_candidates);  // the Skin page's candidate box card (#61)
    KEEP_PAGE_EDIT(chinese_gloss_target);
    KEEP_PAGE_EDIT(english_gloss_target);
    KEEP_PAGE_EDIT(digits_type_translation);
    KEEP_PAGE_EDIT(mt_enable);
    KEEP_PAGE_EDIT(mt_device);
    KEEP_PAGE_EDIT(page_size);
    KEEP_PAGE_EDIT(ui_language);
    KEEP_PAGE_EDIT(english.word_mode);
    KEEP_PAGE_EDIT(english.correction);
    KEEP_PAGE_EDIT(english.mixed_in_sentence);
    KEEP_PAGE_EDIT(auto_space);
    KEEP_PAGE_EDIT(emoji_candidates);
    KEEP_PAGE_EDIT(slash_symbols);
    KEEP_PAGE_EDIT(candidate_learning);
    KEEP_PAGE_EDIT(experience_program);
    KEEP_PAGE_EDIT(collect_input);
    KEEP_PAGE_EDIT(update_notify);
    KEEP_PAGE_EDIT(autostart);
    KEEP_PAGE_EDIT(laya.enable);
    KEEP_PAGE_EDIT(laya.exact_pinyin_first);
    KEEP_PAGE_EDIT(laya.next_words);
    KEEP_PAGE_EDIT(fuzzy_pinyin);
    KEEP_PAGE_EDIT(fuzzy_groups);
    KEEP_PAGE_EDIT(page_up_key);
    KEEP_PAGE_EDIT(page_down_key);
    KEEP_PAGE_EDIT(voice_enable);
    KEEP_PAGE_EDIT(voice_device);
    KEEP_PAGE_EDIT(voice_model);
    KEEP_PAGE_EDIT(voice_language);
    KEEP_PAGE_EDIT(voice_itn);
    KEEP_PAGE_EDIT(voice_key_mode);
    KEEP_PAGE_EDIT(phrases.enable);
    KEEP_PAGE_EDIT(phrases.builtin_date);
    KEEP_PAGE_EDIT(phrases.builtin_time);
    KEEP_PAGE_EDIT(phrases.builtin_week);
    KEEP_PAGE_EDIT(advanced.u_mode);
    KEEP_PAGE_EDIT(advanced.v_mode);
    KEEP_PAGE_EDIT(advanced.aux_code);
    KEEP_PAGE_EDIT(advanced.aux_code_scheme);
    KEEP_PAGE_EDIT(advanced.aux_code_key);
    KEEP_PAGE_EDIT(advanced.aux_code_match);
    KEEP_PAGE_EDIT(advanced.aux_code_show);
    KEEP_PAGE_EDIT(punctuation);
    KEEP_PAGE_EDIT(punctuation_auto_pair);
    KEEP_PAGE_EDIT(plugins.enable);
    KEEP_PAGE_EDIT(plugins.next);
    KEEP_PAGE_EDIT(plugins.rank);
    KEEP_PAGE_EDIT(plugins.compose);
    KEEP_PAGE_EDIT(plugins.translate);  // the Models page's translation and voice rows (F3)
    KEEP_PAGE_EDIT(plugins.voice);
    KEEP_PAGE_EDIT(plugins.translate_paused);  // the choice kept while translation / voice is off (2026-12-10)
    KEEP_PAGE_EDIT(plugins.voice_paused);
    // F4: the four context numbers (the file's old plugins.context_chars is only their downgrade mirror).
    KEEP_PAGE_EDIT(context.rank);
    KEEP_PAGE_EDIT(context.compose);
    KEEP_PAGE_EDIT(context.next);
    KEEP_PAGE_EDIT(context.translate);
#undef KEEP_PAGE_EDIT
    normalize_context(merged);  // the derived members follow the merged numbers
    // The switch keys move together, so a merge never repeats a key.
    if (!(ui.ascii_switch_key == before.ascii_switch_key) ||
        ui.ascii_toggle_shortcut != before.ascii_toggle_shortcut ||
        ui.english_style_shortcut != before.english_style_shortcut ||
        ui.punct_toggle_shortcut != before.punct_toggle_shortcut ||
        ui.shape_toggle_shortcut != before.shape_toggle_shortcut ||
        ui.voice_input_shortcut != before.voice_input_shortcut) {
        merged.ascii_switch_key = ui.ascii_switch_key;
        merged.ascii_toggle_shortcut = ui.ascii_toggle_shortcut;
        merged.english_style_shortcut = ui.english_style_shortcut;
        merged.punct_toggle_shortcut = ui.punct_toggle_shortcut;
        merged.shape_toggle_shortcut = ui.shape_toggle_shortcut;
        merged.voice_input_shortcut = ui.voice_input_shortcut;
    }
    return merged;
}

void SettingsDraft::load(Config loaded) {
    normalize_loaded(loaded);
    draft_ = loaded;
    loaded_ = std::move(loaded);
}

void SettingsDraft::refresh(Config disk) {
    normalize_loaded(disk);
    Config merged = merge_page_edits(disk, draft_, loaded_);
    draft_ = std::move(merged);
    loaded_ = std::move(disk);
}

bool SettingsDraft::dirty() const {
    return draft_.to_user_json() != loaded_.to_user_json();
}

namespace general {
namespace {

enum class Kind { kBool, kEnum, kScheme, kLanguage };

struct Field {
    const char* path;
    Kind kind;
    std::vector<std::string> choices;  // kEnum
};

const std::vector<Field>& fields() {
    static const std::vector<Field> table = {
    {"engine.input_style", Kind::kEnum, {"full", "initials", "wubi", "shuangpin", "shape"}},
        {"engine.shuangpin_scheme", Kind::kScheme, {}},
        {"advanced.aux_code", Kind::kBool, {}},
        {"advanced.aux_code_scheme", Kind::kScheme, {}},
        {"english.word_mode", Kind::kBool, {}},
        {"english.correction", Kind::kBool, {}},
        {"engine.auto_space", Kind::kBool, {}},
        {"english.mixed_in_sentence", Kind::kBool, {}},
        {"engine.emoji_candidates", Kind::kBool, {}},
        {"engine.slash_symbols", Kind::kBool, {}},
        {"laya.enable", Kind::kBool, {}},
        {"laya.exact_pinyin_first", Kind::kBool, {}},
        {"laya.next_words", Kind::kBool, {}},
        {"ui.settings_theme", Kind::kEnum, {"system", "light", "dark"}},
        {"ui.language", Kind::kLanguage, {}},
        {"startup.autostart", Kind::kBool, {}},
    };
    return table;
}

const Field* find_field(const std::string& path) {
    for (const Field& field : fields()) {
        if (path == field.path) return &field;
    }
    return nullptr;
}

// The member behind a bool path (const for a const config).
template <typename ConfigT>
auto bool_member(ConfigT& config, const std::string& path) -> decltype(&config.autostart) {
    if (path == "advanced.aux_code") return &config.advanced.aux_code;
    if (path == "english.word_mode") return &config.english.word_mode;
    if (path == "english.correction") return &config.english.correction;
    if (path == "engine.auto_space") return &config.auto_space;
    if (path == "english.mixed_in_sentence") return &config.english.mixed_in_sentence;
    if (path == "engine.emoji_candidates") return &config.emoji_candidates;
    if (path == "engine.slash_symbols") return &config.slash_symbols;
    if (path == "laya.enable") return &config.laya.enable;
    if (path == "laya.exact_pinyin_first") return &config.laya.exact_pinyin_first;
    if (path == "laya.next_words") return &config.laya.next_words;
    if (path == "startup.autostart") return &config.autostart;
    return nullptr;
}

}  // namespace

const std::vector<std::string>& paths() {
    static const std::vector<std::string> list = [] {
        std::vector<std::string> out;
        for (const Field& field : fields()) out.emplace_back(field.path);
        return out;
    }();
    return list;
}

nlohmann::json value(const Config& config, const std::string& path) {
    if (const bool* member = bool_member(config, path)) return *member;
    if (path == "engine.input_style") return input_style_of(config);
    if (path == "engine.shuangpin_scheme") return config.shuangpin_scheme;
    if (path == "advanced.aux_code_scheme") return config.advanced.aux_code_scheme;
    if (path == "ui.settings_theme") return stored_settings_theme(config.settings_theme);
    if (path == "ui.language") return config.ui_language;
    return nullptr;
}

nlohmann::json values(const Config& config) {
    nlohmann::json out = nlohmann::json::object();
    for (const std::string& path : paths()) out[path] = value(config, path);
    return out;
}

bool enabled(const Config& config, const std::string& path) {
    // Plugins do not depend on laya.enable: "next words" also drives a next plugin, and "exact
    // pinyin first" the word and sentence order a rank or compose plugin gives.
    const Config::PluginsConfig& plugins = config.plugins;
    if (path == "laya.exact_pinyin_first") {
        return config.laya.enable || models::plugin_chosen_for(plugins, plugins.rank) ||
               models::plugin_chosen_for(plugins, plugins.compose);
    }
    if (path == "laya.next_words") {
        return config.laya.enable || models::plugin_chosen_for(plugins, plugins.next);
    }
    return find_field(path) != nullptr;
}

nlohmann::json enabled_map(const Config& config) {
    nlohmann::json out = nlohmann::json::object();
    for (const std::string& path : paths()) out[path] = enabled(config, path);
    return out;
}

SetError set(Config& config, const std::string& path, const nlohmann::json& value, const SetContext& context) {
    const Field* field = find_field(path);
    if (!field) return SetError::kUnknownPath;
    if (!enabled(config, path)) return SetError::kDisabled;
    switch (field->kind) {
    case Kind::kBool:
        if (!value.is_boolean()) return SetError::kWrongType;
        *bool_member(config, path) = value.get<bool>();
        return SetError::kNone;
    case Kind::kEnum: {
        if (!value.is_string()) return SetError::kWrongType;
        const std::string text = value.get<std::string>();
        if (std::find(field->choices.begin(), field->choices.end(), text) == field->choices.end()) {
            return SetError::kBadValue;
        }
        if (path == "engine.input_style") {
            set_input_style(config, text);
        } else {
            config.settings_theme = text;
        }
        return SetError::kNone;
    }
    case Kind::kScheme: {
        if (!value.is_string()) return SetError::kWrongType;
        const std::string text = value.get<std::string>();
        const SchemeKind kind = path == "engine.shuangpin_scheme" ? SchemeKind::kShuangpin : SchemeKind::kAuxCode;
        if (text.empty() || !context.scheme_ok || !context.scheme_ok(kind, text)) return SetError::kBadValue;
        (kind == SchemeKind::kShuangpin ? config.shuangpin_scheme : config.advanced.aux_code_scheme) = text;
        return SetError::kNone;
    }
    case Kind::kLanguage: {
        if (!value.is_string()) return SetError::kWrongType;
        const std::string text = value.get<std::string>();
        if (text != "auto" && (!context.language_ok || !context.language_ok(text))) return SetError::kBadValue;
        config.ui_language = text;
        return SetError::kNone;
    }
    }
    return SetError::kUnknownPath;
}

const char* error_code(SetError error) {
    switch (error) {
    case SetError::kNone:
        return "";
    case SetError::kUnknownPath:
        return "unknown_path";
    case SetError::kWrongType:
        return "wrong_type";
    case SetError::kBadValue:
        return "bad_value";
    case SetError::kDisabled:
        return "disabled";
    }
    return "bad_request";
}

std::vector<std::string> dirty_paths(const Config& draft, const Config& loaded) {
    std::vector<std::string> out;
    for (const std::string& path : paths()) {
        if (value(draft, path) != value(loaded, path)) out.push_back(path);
    }
    return out;
}

}  // namespace general

}  // namespace settings
}  // namespace cxxime
