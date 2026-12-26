// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/pinyin_resource.h>

#include <utility>

#include <cxxime/shuangpin_pack.h>

namespace cxxime {

PinyinResourceSet::PinyinResourceSet(std::string scheme_id, PinyinSchemeKind kind)
    : scheme_id_(std::move(scheme_id))
    , kind_(kind)
    , syllabifier_(spellings_) {
    syllabifier_.scheme_ = kind;
    // Jyutping (issue #62 J2): no erhua r after a syllable.
    if (kind == PinyinSchemeKind::kJyutping) syllabifier_.erhua_key_ = 0;
}

std::shared_ptr<const PinyinResourceSet>
PinyinResourceSet::create(std::string scheme_id, PinyinSchemeKind kind,
                          const std::string& spellings_path,
                          PinyinSpellingRequirement requirement) {
    if (kind == PinyinSchemeKind::kShuangpin &&
        requirement == PinyinSpellingRequirement::kOptionalForFullPinyin) {
        return nullptr;
    }

    std::unique_ptr<PinyinResourceSet> resources(new PinyinResourceSet(std::move(scheme_id), kind));
    if (!spellings_path.empty() && resources->spellings_.load(spellings_path) &&
        resources->spellings_.has_spellings()) {
        return std::shared_ptr<const PinyinResourceSet>(resources.release());
    }
    if (kind == PinyinSchemeKind::kFullPinyin &&
        requirement == PinyinSpellingRequirement::kOptionalForFullPinyin) {
        return std::shared_ptr<const PinyinResourceSet>(resources.release());
    }
    return nullptr;
}

std::shared_ptr<const PinyinResourceSet>
PinyinResourceSet::create_from_bytes(std::string scheme_id, PinyinSchemeKind kind,
                                     std::vector<uint8_t> bytes,
                                     std::shared_ptr<const ShuangpinPackInfo> pack) {
    std::unique_ptr<PinyinResourceSet> resources(new PinyinResourceSet(std::move(scheme_id), kind));
    resources->pack_ = std::move(pack);
    if (resources->pack_) resources->syllabifier_.erhua_key_ = resources->pack_->erhua_key;  // F8 §6.5
    if (!resources->spellings_.load_from_bytes(std::move(bytes)) ||
        !resources->spellings_.has_spellings()) {
        return nullptr;
    }
    return std::shared_ptr<const PinyinResourceSet>(resources.release());
}

bool PinyinResourceSet::types_semicolon() const {
    if (kind_ != PinyinSchemeKind::kShuangpin) return false;
    for (char c = 'a'; c <= 'z'; ++c) {
        for (const SpellingMatch& match : prefix_search(std::string{c, ';'}, false)) {
            if (match.input_key_len == 2 && match.type == kNormalSpelling) return true;
        }
    }
    return false;
}

SegmentResult PinyinResourceSet::segment(const std::string& input, const QueryDeadline* deadline,
                                         const SyllabifierOptions& options) const {
    return syllabifier_.segment(input, deadline, options);
}

bool PinyinResourceSet::has_fuzzy_path(const std::string& input,
                                       const SyllabifierOptions& options) const {
    return syllabifier_.has_fuzzy_path(input, options);
}

SyllableGraph PinyinResourceSet::syllable_graph(const std::string& input,
                                                const PinyinQueryPolicy& policy) const {
    SyllabifierOptions options;
    options.enable_fuzzy = policy.enable_fuzzy;
    options.fuzzy_groups = policy.enable_fuzzy ? policy.fuzzy_groups : 0;
    options.enable_terminal_completion = true;
    options.abbreviations = policy.abbreviations;
    return syllabifier_.build_graph(input, options);
}

std::vector<SpellingMatch> PinyinResourceSet::prefix_search(std::string_view input,
                                                            bool enable_fuzzy,
                                                            uint16_t fuzzy_groups) const {
    return spellings_.prefix_search(input, enable_fuzzy, fuzzy_groups);
}

std::vector<SpellingMatch> PinyinResourceSet::completion_search(std::string_view input,
                                                                bool enable_fuzzy,
                                                                uint16_t fuzzy_groups) const {
    return spellings_.completion_search(input, enable_fuzzy, fuzzy_groups);
}

} // namespace cxxime
