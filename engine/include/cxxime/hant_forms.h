// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Issue #62 P16: what the Traditional pinyin dictionary (pinyin-hant.*) adds to the words it gives
// for the user's 字形 (languages.zh_hant.variant). The dictionary keeps the OpenCC standard forms
// (裏, 着); under 台灣 / 香港 each word it gives is shown in that region's forms (裡, 著:
// ScriptConverter::apply_variants), and the region's wording weights (pinyin-hant.regions.tsv,
// docs/dictionary.md) replace the dictionary's frequency of the words they list:
//
//   # comment
//   variant<TAB>text<TAB>syllables<TAB>weight      (variant tw / hk, text in standard forms,
//                                                  syllables "a:li", a weight only ever higher)
//
// 通用 (generic) has no rows and no form changes. The Dict of the Traditional dictionary holds one
// HantForms (Dict::set_hant_forms); another 字形 is another HantForms, the dictionary stays.
#ifndef CXXIME_HANT_FORMS_H_
#define CXXIME_HANT_FORMS_H_

#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <cxxime/candidate.h>
#include <cxxime/script_convert.h>

namespace cxxime {

class HantForms {
public:
    // The forms of `variant`: the weights of its rows in `regions_text` (the file's contents; ""
    // none) and `converter`'s region forms (null: the standard forms stay).
    HantForms(Variant variant, std::string_view regions_text, std::shared_ptr<const ScriptConverter> converter);
    // The same from the file (a file that cannot be read: no weights).
    static std::shared_ptr<const HantForms> load(Variant variant, const std::string& regions_path,
                                                 std::shared_ptr<const ScriptConverter> converter);

    Variant variant() const { return variant_; }
    std::size_t weight_count() const { return weights_.size(); }
    // The region's weight of a dictionary word (standard forms); 0 when it has none.
    int weight(std::string_view text, std::string_view syllables) const;
    // Whether some word of these syllables ("a:li") has a region weight: a lookup that stops once
    // its list is full (the dictionary keeps homophones by frequency) reads them all then.
    bool weights_syllables(std::string_view syllables) const;
    // The text as shown in the region's forms.
    std::string shown(std::string_view text) const;
    // The text in Taiwan's forms whatever the region: Traditional's n-gram holds no others, and texts shown in different
    // regions (裡, 裏) are the same word when these are equal.
    std::string taiwan(std::string_view text) const;
    // A word just read from the dictionary (text in standard forms, frequency `frequency_boost`
    // over source_frequency): its weight when the region has a higher one, then the shown forms.
    // Marks it traditional.
    void apply(Candidate& candidate, int frequency_boost) const;
    // A list of the Top-N index (scores as scripts/build_pinyin_topn.py gives them): each word's
    // score moved by its weight within its group (complete / completion / extension word), the
    // list sorted again, then apply's forms. A word the index does not list for the key is not
    // added: a weighted word missing from it shows only once the input is longer.
    void apply_topn(std::vector<Candidate>& candidates) const;

private:
    Variant variant_;
    std::unordered_map<std::string, int> weights_;  // "text\tsyllables" -> weight
    std::unordered_set<std::string> weighted_syllables_;
    std::shared_ptr<const ScriptConverter> converter_;
};

}  // namespace cxxime

#endif  // CXXIME_HANT_FORMS_H_
