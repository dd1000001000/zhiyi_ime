// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_PINYIN_RESOURCE_H_
#define CXXIME_PINYIN_RESOURCE_H_

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <cxxime/pinyin_scheme.h>
#include <cxxime/spellings_index.h>
#include <cxxime/syllabifier.h>

namespace cxxime {

struct ShuangpinPackInfo;  // shuangpin_pack.h

enum class PinyinSpellingRequirement {
    kRequired,
    kOptionalForFullPinyin,
};

struct PinyinQueryPolicy {
    bool enable_fuzzy = true;
    uint16_t fuzzy_groups = kAllFuzzyGroups;  // enabled FuzzyGroup bits
    // Syllables typed as their initials (SyllabifierOptions::abbreviations): off only for jyutping's
    // 只打聲母 off (issue #62 J2).
    bool abbreviations = true;
    // >= 0: every fuzzy group costs this many penalty units (fuzzy_pinyin.h) and no pick is learned:
    // jyutping's lazy pairs (懶音), jyutping.lazy_penalty. < 0: the learned picks (FuzzyPicks).
    double fixed_fuzzy_units = -1.0;
};

class PinyinResourceSet final {
public:
    static std::shared_ptr<const PinyinResourceSet>
    create(std::string scheme_id, PinyinSchemeKind kind, const std::string& spellings_path,
           PinyinSpellingRequirement requirement = PinyinSpellingRequirement::kRequired);
    // A table compiled in memory (F8: a shuangpin scheme pack, shuangpin_pack.h); null when the
    // bytes are not a table with spellings. `pack` describes the pack it was compiled from.
    static std::shared_ptr<const PinyinResourceSet>
    create_from_bytes(std::string scheme_id, PinyinSchemeKind kind, std::vector<uint8_t> bytes,
                      std::shared_ptr<const ShuangpinPackInfo> pack = nullptr);

    PinyinResourceSet(const PinyinResourceSet&) = delete;
    PinyinResourceSet& operator=(const PinyinResourceSet&) = delete;
    PinyinResourceSet(PinyinResourceSet&&) = delete;
    PinyinResourceSet& operator=(PinyinResourceSet&&) = delete;

    const std::string& scheme_id() const { return scheme_id_; }
    PinyinSchemeKind kind() const { return kind_; }
    bool has_spellings() const { return spellings_.has_spellings(); }
    const SpellingsIndex& spellings() const { return spellings_; }
    // The scheme pack the table was compiled from; null for a table read from a file.
    const ShuangpinPackInfo* pack_info() const { return pack_.get(); }
    // The key that types a final 儿 after a syllable (F8 §6.5): the scheme's r key, 'r' for full
    // pinyin and a table read from a file; 0: the scheme has no erhua.
    char erhua_key() const { return syllabifier_.erhua_key_; }
    // Whether ; is a final (Microsoft and Sogou shuangpin type ing with it).
    bool types_semicolon() const;
    // Letter units (U盘's u, letter_units.h): Mandarin pinyin's; jyutping's m (唔) is a syllable.
    bool letter_units() const { return kind_ != PinyinSchemeKind::kJyutping; }

    SegmentResult segment(const std::string& input, const QueryDeadline* deadline = nullptr,
                          const SyllabifierOptions& options = {}) const;
    bool has_fuzzy_path(const std::string& input, const SyllabifierOptions& options = {}) const;
    bool matches_without_fuzzy(const std::string& input, const std::string& syllables) const {
        return syllabifier_.matches_without_fuzzy(input, syllables);
    }
    // The syllable graph of `input` under explicit options (TypedReadingMatcher, reading_match.h).
    SyllableGraph build_graph(const std::string& input, const SyllabifierOptions& options) const {
        return syllabifier_.build_graph(input, options);
    }
    // The syllable graph of `input` under `policy` (edges of every type, a completion of the last
    // unfinished syllable included): what plugin_sentences.h reads sentences against.
    SyllableGraph syllable_graph(const std::string& input, const PinyinQueryPolicy& policy) const;
    std::vector<SpellingMatch> prefix_search(std::string_view input,
                                             bool enable_fuzzy = true,
                                             uint16_t fuzzy_groups = kAllFuzzyGroups) const;
    std::vector<SpellingMatch> completion_search(std::string_view input,
                                                 bool enable_fuzzy = true,
                                                 uint16_t fuzzy_groups = kAllFuzzyGroups) const;

private:
    PinyinResourceSet(std::string scheme_id, PinyinSchemeKind kind);

    const std::string scheme_id_;
    const PinyinSchemeKind kind_;
    std::shared_ptr<const ShuangpinPackInfo> pack_;
    SpellingsIndex spellings_;
    Syllabifier syllabifier_;
};

} // namespace cxxime

#endif // CXXIME_PINYIN_RESOURCE_H_
