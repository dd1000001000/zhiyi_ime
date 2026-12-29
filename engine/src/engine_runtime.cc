// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/engine_runtime.h>

#include <utility>

#include <cxxime/pinyin_scheme.h>

#include "lattice_source.h"

namespace cxxime {

namespace {

// Fuzzy pinyin as set; jyutping (issue #62 J2): its lazy pairs are the fuzzy groups (method_config),
// each costing jyutping.lazy_penalty, and 只打聲母 decides the initials.
PinyinQueryPolicy query_policy(const Config& config, const PinyinResourceSet& resources) {
    PinyinQueryPolicy policy;
    policy.enable_fuzzy = config.fuzzy_pinyin && config.fuzzy_groups != 0;
    policy.fuzzy_groups = config.fuzzy_pinyin ? config.fuzzy_groups : uint16_t{0};
    if (resources.kind() == PinyinSchemeKind::kJyutping) {
        policy.abbreviations = config.input_methods.jyutping.initials_only;
        policy.fixed_fuzzy_units = config.jyutping_lazy_penalty;
    }
    return policy;
}

}  // namespace

EngineRuntimeState::EngineRuntimeState(
    Config config, std::shared_ptr<Dict> pinyin_dict, std::shared_ptr<Dict> wubi_dict,
    std::shared_ptr<const PinyinResourceSet> pinyin_resources,
    std::shared_ptr<const SymbolTable> symbol_table,
    std::shared_ptr<const PinyinResourceSet> shuangpin_resources)
    : config_(std::move(config))
    , pinyin_dict_(std::move(pinyin_dict))
    , wubi_dict_(std::move(wubi_dict))
    , pinyin_resources_(std::move(pinyin_resources))
    , symbol_table_(std::move(symbol_table))
    , shuangpin_resources_(std::move(shuangpin_resources))
    , pinyin_query_policy_(query_policy(config_, *pinyin_resources_))
    , lattice_source_(LatticeSource::make(config_, pinyin_dict_,
                                          config_.pinyin_style == PinyinStyle::kShuangpin && shuangpin_resources_
                                              ? *shuangpin_resources_
                                              : *pinyin_resources_,
                                          pinyin_query_policy_)) {}

std::shared_ptr<const EngineRuntimeState>
EngineRuntimeState::create(Config config, std::shared_ptr<Dict> pinyin_dict,
                           std::shared_ptr<Dict> wubi_dict,
                           std::shared_ptr<const PinyinResourceSet> pinyin_resources,
                           std::shared_ptr<const SymbolTable> symbol_table,
                           std::shared_ptr<const PinyinResourceSet> shuangpin_resources) {
    const PinyinSchemeDescriptor& scheme = resolve_pinyin_scheme(config.pinyin_scheme);
    config.pinyin_scheme = scheme.id;
    if (!pinyin_dict || !pinyin_dict->is_open() || pinyin_dict->kind() != UserDictKind::PINYIN ||
        !pinyin_resources || pinyin_resources->scheme_id() != scheme.id ||
        pinyin_resources->kind() != scheme.kind ||
        (scheme.kind == PinyinSchemeKind::kShuangpin && !pinyin_resources->has_spellings())) {
        return nullptr;
    }
    if (wubi_dict && (!wubi_dict->is_open() || wubi_dict->kind() != UserDictKind::WUBI)) {
        return nullptr;
    }
    if (shuangpin_resources && (shuangpin_resources->kind() != PinyinSchemeKind::kShuangpin ||
                                !shuangpin_resources->has_spellings())) {
        return nullptr;
    }
    if (config.uni.enable) {  // 高级模型 is told the user's own words
        pinyin_dict->index_texts();
        if (wubi_dict) wubi_dict->index_texts();
    }
    return std::shared_ptr<const EngineRuntimeState>(new EngineRuntimeState(
        std::move(config), std::move(pinyin_dict), std::move(wubi_dict),
        std::move(pinyin_resources), std::move(symbol_table), std::move(shuangpin_resources)));
}

} // namespace cxxime
