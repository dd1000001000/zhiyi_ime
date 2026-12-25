// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/context_budget.h>

#include <algorithm>

#include <cxxime/config.h>
#include <cxxime/model_provider.h>

namespace cxxime {

namespace {

int clamp_chars(int chars) { return std::clamp(chars, 0, kMaxContextChars); }

// Learning mode shows translations: a target language (either layout shows them).
bool learning_mode_shown(const Config& config) {
    return !config.chinese_gloss_target.empty() || !config.english_gloss_target.empty();
}

}  // namespace

int approx_builtin_cap(ContextRole role, bool /*english*/) {
    // About 4 characters a token covers English too (3.7 measured); the windows: word choice and next
    // words 128 tokens, composition 160 (with its prefix). The translator: what fit_translation_context
    // leaves the text before the caret in its 368-token room (kTranslateBuiltinChars). The engine also caps
    // by the loaded model.
    switch (role) {
        case ContextRole::kRank: return 512;
        case ContextRole::kCompose: return 640;
        case ContextRole::kNext: return 512;
        case ContextRole::kTranslate: return kTranslateBuiltinChars;
    }
    return 0;
}

int approx_builtin_chars(ContextRole role) {
    switch (role) {
        case ContextRole::kRank: return 170;
        case ContextRole::kCompose: return 200;
        case ContextRole::kNext: return 170;
        case ContextRole::kTranslate: return kTranslateBuiltinChars;
    }
    return 0;
}

int english_chars(int rank_chars) {
    const int chars = clamp_chars(rank_chars);
    return (std::min)(kMaxContextChars, chars * 3 / 2);
}

int role_chars(const Config& config, ContextRole role) {
    switch (role) {
        case ContextRole::kRank: return clamp_chars(config.context.rank);
        case ContextRole::kCompose: return clamp_chars(config.context.compose);
        case ContextRole::kNext: return clamp_chars(config.context.next);
        case ContextRole::kTranslate: return clamp_chars(config.context.translate);
    }
    return 0;
}

bool translation_wants_context(const Config& config) {
    return config.mt_enable && !config.mt_device.empty() && learning_mode_shown(config);
}

int role_read_units(const Config& config, ContextRole role) {
    const int chars = role_chars(config, role);
    const auto builtin = [&](bool runs) { return runs ? (std::min)(chars, approx_builtin_cap(role)) : 0; };
    switch (role) {
        case ContextRole::kRank: {  // word choice and English word completion
            // laya.rank is the switch for both providers (issue #95), as compose and next_words below.
            if (!config.laya.rank) return 0;
            if (plugin_chosen(config, ModelScenario::kRank)) return chars;
            int units = builtin(true);
            if (config.laya.english) {
                units = (std::max)(units, (std::min)(english_chars(chars), approx_builtin_cap(role, true)));
            }
            return units;
        }
        case ContextRole::kCompose:
            if (!config.laya.compose) return 0;
            if (plugin_chosen(config, ModelScenario::kCompose)) return chars;
            return builtin(config.laya.continuation);
        case ContextRole::kNext:
            // laya.next_words is the switch for both providers (SessionManager::schedule_next_words).
            if (!config.laya.next_words) return 0;
            if (plugin_chosen(config, ModelScenario::kNext)) return chars;
            return builtin(true);
        case ContextRole::kTranslate:
            // A translate plugin takes its number as the other plugins do (only while learning mode asks
            // for translations); the built-in translator at most its cap.
            if (translate_plugin_chosen(config)) return learning_mode_shown(config) ? chars : 0;
            return builtin(translation_wants_context(config));
    }
    return 0;
}

int uni_read_units(const Config& config) {
    int units = 0;
    if (!config.uni.enable) return 0;
    if (config.uni.choice.enable && config.laya.rank) units = (std::max)(units, config.uni.choice.context_chars);
    if (config.uni.predict.enable && config.laya.next_words) units = (std::max)(units, config.uni.predict.context_chars);
    return units;
}

int uni_after_units(const Config& config) {
    int units = 0;
    if (!config.uni.enable) return 0;
    if (config.uni.choice.enable && config.laya.rank) units = (std::max)(units, config.uni.choice.after_chars);
    if (config.uni.predict.enable && config.laya.next_words) units = (std::max)(units, config.uni.predict.after_chars);
    return units;
}

int context_read_units(const Config& config) {
    int need = uni_read_units(config);
    for (const ContextRole role :
         {ContextRole::kRank, ContextRole::kCompose, ContextRole::kNext, ContextRole::kTranslate}) {
        need = (std::max)(need, role_read_units(config, role));
    }
    return (std::min)(need, kMaxContextChars);
}

void normalize_context(Config& config) {
    config.context.rank = clamp_chars(config.context.rank);
    config.context.compose = clamp_chars(config.context.compose);
    config.context.next = clamp_chars(config.context.next);
    config.context.translate = clamp_chars(config.context.translate);
    const Config::ContextConfig& c = config.context;
    config.laya.context_chars = (std::min)(c.rank, approx_builtin_cap(ContextRole::kRank));
    config.laya.compose_context_chars = (std::min)(c.compose, approx_builtin_cap(ContextRole::kCompose));
    config.laya.english_context_chars = (std::min)(english_chars(c.rank), approx_builtin_cap(ContextRole::kRank, true));
}

}  // namespace cxxime
