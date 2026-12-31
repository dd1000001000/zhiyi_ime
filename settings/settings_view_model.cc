// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "settings_view_model.h"

#include <algorithm>
#include <utility>

#include <cxxime/context_budget.h>

#include "settings_theme.h"

namespace cxxime {
namespace settings {

std::string input_style_of(const Config& config) {
    if (config.input_mode == 1) return "wubi";
    switch (config.pinyin_style) {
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
    if (style != "full" && style != "shuangpin") return false;
    config.input_mode = 0;
    config.pinyin_style = style == "shuangpin" ? PinyinStyle::kShuangpin
                                                 : PinyinStyle::kFull;
    return true;
}

void normalize_loaded(Config& config) {
    config.settings_theme = stored_settings_theme(config.settings_theme);
}

bool same_input_methods(const InputMethodsConfig& left, const InputMethodsConfig& right) {
    // Compared as written (write_input_methods), so a new field is compared without a list here.
    const auto written = [](const InputMethodsConfig& methods) {
        Config config;
        config.input_methods = methods;
        config.input_methods.in_user_file = true;
        nlohmann::json j = nlohmann::json::object();
        write_input_methods(config, j);
        return j;
    };
    return written(left) == written(right);
}

void flat_from_input_methods(Config& config) {
    InputMethodsConfig& m = config.input_methods;
    const PinyinMethodSettings& p = m.hans_pinyin["full"];
    config.fuzzy_pinyin = p.fuzzy_pinyin;
    config.fuzzy_groups = p.fuzzy_groups;
    config.advanced.aux_code = p.aux_code;
    config.advanced.aux_code_scheme = p.aux_code_scheme;
    config.advanced.aux_code_key = p.aux_code_key;
    config.advanced.aux_code_match = p.aux_code_match;
    config.advanced.aux_code_show = p.aux_code_show;
    config.advanced.aux_direct = p.aux_direct;
    config.advanced.aux_direct_sentence = p.aux_direct_sentence;
    config.advanced.aux_direct_first = p.aux_direct_first;
    config.advanced.aux_gather_key = p.aux_gather_key;
    config.english.mixed_in_chinese = p.mixed_in_chinese;
    config.english.mixed_in_sentence = p.mixed_in_sentence;
    config.mixed_space = p.mixed_space;
    config.shuangpin_scheme = m.hans_pinyin["shuangpin"].shuangpin_scheme;
    config.wubi_auto_commit = m.hans_wubi.auto_commit_unique;
    config.wubi_commit_first_on_fifth_key = m.hans_wubi.commit_on_overflow;
    config.wubi_restart_on_fifth_after_miss = m.hans_wubi.empty_code != "keep";  // "clear" restarts too
    config.wubi_code_hint = m.hans_wubi.code_hint;
    config.wubi_pinyin_lookup = m.hans_wubi.pinyin_lookup;
    config.table = m.hans_wubi;
    config.english.correction = m.en_words.correction;
    config.auto_space = m.en_words.auto_space;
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
    KEEP_PAGE_EDIT(expand_on_down);  // the same card: Down opens more candidates (#69)
    KEEP_PAGE_EDIT(language_notice);  // the General page (#128)
    KEEP_PAGE_EDIT(chinese_gloss_target);
    KEEP_PAGE_EDIT(english_gloss_target);
    KEEP_PAGE_EDIT(digits_type_translation);
    KEEP_PAGE_EDIT(mt_enable);
    KEEP_PAGE_EDIT(mt_only);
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
    KEEP_PAGE_EDIT(profile.enabled);
    KEEP_PAGE_EDIT(diagnostics.trace_mode);
    KEEP_PAGE_EDIT(mcp.enable);  // the Advanced page
    KEEP_PAGE_EDIT(mcp.methods);
    KEEP_PAGE_EDIT(uni.enable);
    KEEP_PAGE_EDIT(uni.model);
    KEEP_PAGE_EDIT(uni.device);
    KEEP_PAGE_EDIT(uni.correct.enable);
    KEEP_PAGE_EDIT(uni.memory.enable);
    KEEP_PAGE_EDIT(uni.memory.model_access);
    KEEP_PAGE_EDIT(uni.choice.enable);
    KEEP_PAGE_EDIT(uni.predict.enable);
    KEEP_PAGE_EDIT(update_notify);
    KEEP_PAGE_EDIT(autostart);
    KEEP_PAGE_EDIT(laya.rank);
    KEEP_PAGE_EDIT(laya.compose);
    KEEP_PAGE_EDIT(laya.promote_position);
    KEEP_PAGE_EDIT(laya.exact_pinyin_first);
    KEEP_PAGE_EDIT(laya.next_words);
    KEEP_PAGE_EDIT(fuzzy_pinyin);
    KEEP_PAGE_EDIT(fuzzy_groups);
    KEEP_PAGE_EDIT(fuzzy_presets);
    KEEP_PAGE_EDIT(page_up_key);
    KEEP_PAGE_EDIT(page_down_key);
    KEEP_PAGE_EDIT(select_second_third);
    KEEP_PAGE_EDIT(voice_enable);
    KEEP_PAGE_EDIT(voice_device);
    KEEP_PAGE_EDIT(voice_model);
    KEEP_PAGE_EDIT(voice_language);
    KEEP_PAGE_EDIT(voice_itn);
    KEEP_PAGE_EDIT(voice_text_in_box);
    KEEP_PAGE_EDIT(voice_own_voice);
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
    KEEP_PAGE_EDIT(advanced.aux_direct);
    KEEP_PAGE_EDIT(advanced.aux_direct_sentence);
    KEEP_PAGE_EDIT(advanced.aux_direct_first);
    KEEP_PAGE_EDIT(advanced.aux_gather_key);
    KEEP_PAGE_EDIT(punctuation);
    KEEP_PAGE_EDIT(punctuation_hant);  // #62: each language its own table
    KEEP_PAGE_EDIT(punctuation_en);
    KEEP_PAGE_EDIT(punctuation_auto_pair);
    KEEP_PAGE_EDIT(plugins.enable);
    KEEP_PAGE_EDIT(plugins.next);
    KEEP_PAGE_EDIT(plugins.rank);
    KEEP_PAGE_EDIT(plugins.compose);
    KEEP_PAGE_EDIT(plugins.translate);  // the Models page's translation and voice rows (F3)
    KEEP_PAGE_EDIT(plugins.voice);
    KEEP_PAGE_EDIT(plugins.convert);  // 高级模型's functions
    KEEP_PAGE_EDIT(plugins.correct);
    KEEP_PAGE_EDIT(plugins.remember);
    KEEP_PAGE_EDIT(plugins.advanced_rank);
    KEEP_PAGE_EDIT(plugins.advanced_next);
    KEEP_PAGE_EDIT(plugins.translate_paused);  // the choice kept while translation / voice is off (2026-12-10)
    KEEP_PAGE_EDIT(plugins.voice_paused);
    KEEP_PAGE_EDIT(plugins.in_private_boxes);  // the General page
    // F4: the four context numbers (the file's old plugins.context_chars is only their downgrade mirror).
    KEEP_PAGE_EDIT(context.rank);
    KEEP_PAGE_EDIT(context.compose);
    KEEP_PAGE_EDIT(context.next);
    KEEP_PAGE_EDIT(context.translate);
    KEEP_PAGE_EDIT(uni.own_model.rank_chars);
    KEEP_PAGE_EDIT(uni.own_model.next_chars);
    KEEP_PAGE_EDIT(uni.own_model.convert_chars);
#undef KEEP_PAGE_EDIT
    normalize_context(merged);  // the derived members follow the merged numbers
    // Issue #62: the languages and methods as one (a list's rules span its members); the flat
    // fields follow them, as after a read.
    // The memory scope is independent of the lists. Editing just the scope must not overwrite
    // a newer language order or the selection restored by importing settings elsewhere.
    const bool scope_changed = ui.input_methods.memory_scope != before.input_methods.memory_scope;
    auto original_methods = before.input_methods;
    original_methods.memory_scope = ui.input_methods.memory_scope;
    if (!same_input_methods(ui.input_methods, original_methods) ||
        (!scope_changed && ui.input_methods.in_user_file != before.input_methods.in_user_file)) {
        merged.input_methods = ui.input_methods;
        // Traditional's method in use is the switch key's, as engine.input_style beside it.
        if (ui.input_methods.hant_input_style == before.input_methods.hant_input_style) {
            merged.input_methods.hant_input_style = disk.input_methods.hant_input_style;
        }
        // So is 混输's script.
        if (ui.input_methods.mixed_input_style == before.input_methods.mixed_input_style) {
            merged.input_methods.mixed_input_style = disk.input_methods.mixed_input_style;
        }
        flat_from_input_methods(merged);
    }
    merged.input_methods.memory_scope = scope_changed ? ui.input_methods.memory_scope : disk.input_methods.memory_scope;
    if (scope_changed) merged.input_methods.in_user_file = true;
    // The switch keys move together, so a merge never repeats a key.
    if (!(ui.ascii_switch_key == before.ascii_switch_key) ||
        ui.ascii_toggle_shortcut != before.ascii_toggle_shortcut ||
        ui.english_style_shortcut != before.english_style_shortcut ||
        ui.punct_toggle_shortcut != before.punct_toggle_shortcut ||
        ui.shape_toggle_shortcut != before.shape_toggle_shortcut ||
        ui.voice_input_shortcut != before.voice_input_shortcut ||
        ui.correct_shortcut != before.correct_shortcut ||
        ui.mixed_shortcut != before.mixed_shortcut) {
        merged.ascii_switch_key = ui.ascii_switch_key;
        merged.ascii_toggle_shortcut = ui.ascii_toggle_shortcut;
        merged.english_style_shortcut = ui.english_style_shortcut;
        merged.punct_toggle_shortcut = ui.punct_toggle_shortcut;
        merged.shape_toggle_shortcut = ui.shape_toggle_shortcut;
        merged.voice_input_shortcut = ui.voice_input_shortcut;
        merged.correct_shortcut = ui.correct_shortcut;
        merged.mixed_shortcut = ui.mixed_shortcut;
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

enum class Kind { kBool, kEnum, kLanguage, kPosition };

struct Field {
    const char* path;
    Kind kind;
    std::vector<std::string> choices;  // kEnum
};

const std::vector<Field>& fields() {
    static const std::vector<Field> table = {
        {"engine.emoji_candidates", Kind::kBool, {}},
        {"engine.slash_symbols", Kind::kBool, {}},
        {"laya.rank", Kind::kBool, {}},
        {"laya.compose", Kind::kBool, {}},
        {"laya.promote_position", Kind::kPosition, {}},  // 1 or 2 (issue #95)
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
    if (path == "engine.emoji_candidates") return &config.emoji_candidates;
    if (path == "engine.slash_symbols") return &config.slash_symbols;
    if (path == "laya.rank") return &config.laya.rank;
    if (path == "laya.compose") return &config.laya.compose;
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
    if (path == "laya.promote_position") return config.laya.promote_position == 2 ? 2 : 1;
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
    // Issue #95: laya.rank, laya.compose and laya.next_words are three independent switches (each for the
    // built-in model and the plugin of its scenario). "Exact pinyin first" orders the words and sentences
    // that the model or a plugin ranks: grayed while neither switch is on.
    if (path == "laya.exact_pinyin_first") return config.laya.rank || config.laya.compose;
    // Where the picked word goes: word choice only, grayed with it off.
    if (path == "laya.promote_position") return config.laya.rank;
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
        config.settings_theme = text;  // ui.settings_theme, the one enum here
        return SetError::kNone;
    }
    case Kind::kPosition: {
        if (!value.is_number_integer()) return SetError::kWrongType;
        const int position = value.get<int>();
        if (position != 1 && position != 2) return SetError::kBadValue;
        config.laya.promote_position = position;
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
