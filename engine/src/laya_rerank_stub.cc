// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// LayaRerank for the x86 build, which only produces the in-process modules for 32-bit
// applications. The model runs in the 64-bit server, so candidates keep their order here.

#include <cxxime/laya_rerank.h>
#include <cxxime/pinyin_composer.h>

namespace cxxime {

LayaRerank& LayaRerank::instance() {
    static LayaRerank rerank;
    return rerank;
}

bool LayaRerank::apply(const Config&, const std::string&, const std::string&, TranslationResult&,
                       const std::string&, const LayaApplyOptions&) {
    return false;
}

bool LayaRerank::promote_model_sentence(const Config&, const std::string&, TranslationResult&, SpanScorer&,
                                        const std::function<bool(const Candidate&)>&) {
    return false;
}

std::unique_ptr<SpanScorer> LayaRerank::span_scorer(const Config&, const std::string&, char, const LayaTyped&) {
    return nullptr;
}

bool LayaRerank::prepare_sentences(const Config&, const std::string&, const std::string&, const TranslationResult&,
                                   SpanScorer&, const FuzzyPinyin*, const AuxConstraint*, const SlotAuxConstraint*) {
    return false;
}

std::shared_ptr<const ContinuationWork> LayaRerank::take_continuation_work(SpanScorer&) {
    return nullptr;
}

bool LayaRerank::apply_english(const Config&, const std::string&, const std::string&,
                               std::vector<EnglishWord>&, bool, const SecondScores&, std::string*) {
    return false;
}

void LayaRerank::preload(const Config&) {}

void LayaRerank::configure(const Config&) {}

LayaRerankStats LayaRerank::stats() const {
    return {};
}

}  // namespace cxxime
