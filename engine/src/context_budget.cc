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

int context_step(int chars) {
    int step = 0;
    for (const int one : kContextSteps) {
        if (one <= chars) step = one;
    }
    return step;
}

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

int english_chars(int rank_chars) {
    const int chars = clamp_chars(rank_chars);
    return (std::min)(kMaxContextChars, chars * 3 / 2);
}

int role_chars(const Config& config, ContextRole role) {
    const Config::ContextConfig defaults;
    switch (role) {
        case ContextRole::kRank:
            return plugin_chosen(config, ModelScenario::kRank) ? clamp_chars(config.context.rank) : defaults.rank;
        case ContextRole::kCompose:
            return plugin_chosen(config, ModelScenario::kCompose) ? clamp_chars(config.context.compose) : defaults.compose;
        case ContextRole::kNext:
            return plugin_chosen(config, ModelScenario::kNext) ? clamp_chars(config.context.next) : defaults.next;
        case ContextRole::kTranslate:
            return translate_plugin_chosen(config) ? clamp_chars(config.context.translate) : defaults.translate;
    }
    return 0;
}

bool translation_wants_context(const Config& config) {
    return config.mt_enable && !config.mt_device.empty() && learning_mode_shown(config);
}

int role_read_units(const Config& config, ContextRole role) {
    const int chars = role_chars(config, role);
    switch (role) {
        case ContextRole::kRank: {  // word choice and English word completion
            // laya.rank is the switch for both providers (issue #95), as compose and next_words below.
            if (!config.laya.rank) return 0;
            if (plugin_chosen(config, ModelScenario::kRank) || !config.laya.english) return chars;
            return english_chars(chars);
        }
        case ContextRole::kCompose:
            if (!config.laya.compose) return 0;
            return plugin_chosen(config, ModelScenario::kCompose) || config.laya.continuation ? chars : 0;
        case ContextRole::kNext:
            // laya.next_words is the switch for both providers (SessionManager::schedule_next_words).
            return config.laya.next_words ? chars : 0;
        case ContextRole::kTranslate:
            if (translate_plugin_chosen(config)) return learning_mode_shown(config) ? chars : 0;
            return translation_wants_context(config) ? chars : 0;
    }
    return 0;
}

AroundCaret advanced_chars(const Config& config, AdvancedFunction function) {
    const bool rank = function == AdvancedFunction::kRank;
    if (asked_already(config.plugins, function)) return {};
    const bool own = !own_model(config.plugins, function).empty();
    const Config::UniConfig& uni = config.uni;
    if (rank) return {own ? uni.own_model.rank_chars : uni.choice.context_chars, uni.choice.after_chars};
    return {own ? uni.own_model.next_chars : uni.predict.context_chars, uni.predict.after_chars};
}

int convert_chars(const Config& config) {
    const bool own = !own_model(config.plugins, AdvancedFunction::kConvert).empty();
    return own ? config.uni.own_model.convert_chars : config.mixed.before_chars;
}

namespace {

// The most of the two that are on.
AroundCaret advanced_units(const Config& config) {
    AroundCaret most;
    const auto add = [&](bool on, AdvancedFunction function) {
        if (!on) return;
        const AroundCaret chars = advanced_chars(config, function);
        most.before = (std::max)(most.before, chars.before);
        most.after = (std::max)(most.after, chars.after);
    };
    add(config.uni.enable && config.uni.choice.enable && config.laya.rank, AdvancedFunction::kRank);
    add(config.uni.enable && config.uni.predict.enable && config.laya.next_words, AdvancedFunction::kNext);
    return most;
}

}  // namespace

int uni_read_units(const Config& config) { return advanced_units(config).before; }

int uni_after_units(const Config& config) { return advanced_units(config).after; }

int context_read_units(const Config& config) {
    int need = uni_read_units(config);
    for (const ContextRole role :
         {ContextRole::kRank, ContextRole::kCompose, ContextRole::kNext, ContextRole::kTranslate}) {
        need = (std::max)(need, role_read_units(config, role));
    }
    return (std::min)(need, kMaxContextChars);
}

void normalize_context(Config& config) {
    config.context.rank = context_step(config.context.rank);
    config.context.compose = context_step(config.context.compose);
    config.context.next = context_step(config.context.next);
    config.context.translate = context_step(config.context.translate);
    const Config::ContextConfig defaults;
    config.laya.context_chars = defaults.rank;
    config.laya.compose_context_chars = defaults.compose;
    config.laya.english_context_chars = english_chars(defaults.rank);
}

}  // namespace cxxime
