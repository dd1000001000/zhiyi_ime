// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Issue #62 J2: the Cantonese colloquial characters and words (粵語口語字詞) of data/yue_colloquial.txt
// (data/tools/build_jyutping_dictionary.py): one text a line, '#' comments. With 粵語口語優先
// (methods.zh_hant.jyutping.colloquial_first) on, a jyutping candidate whose text is in it ranks
// jyutping.colloquial_boost higher (the candidate search: engine_lattice.cc; else PinyinTranslator::set_colloquial_boost).
#ifndef CXXIME_YUE_COLLOQUIAL_H_
#define CXXIME_YUE_COLLOQUIAL_H_

#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>

namespace cxxime {

class YueColloquial {
public:
    // nullptr when the file cannot be read or lists nothing.
    static std::shared_ptr<const YueColloquial> load(const std::string& path);
    static std::shared_ptr<const YueColloquial> parse(std::string_view text);  // the file's contents
    // The table the server opened with the jyutping dictionary (manifest role yue_colloquial); null when
    // there is none (nothing is boosted).
    static std::shared_ptr<const YueColloquial> shared();
    static void set_shared(std::shared_ptr<const YueColloquial> table);

    bool contains(std::string_view text) const { return texts_.count(std::string(text)) != 0; }
    std::size_t size() const { return texts_.size(); }

private:
    std::unordered_set<std::string> texts_;
};

}  // namespace cxxime

#endif  // CXXIME_YUE_COLLOQUIAL_H_
