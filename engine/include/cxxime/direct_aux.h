// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

// Issue #96: aux letters typed inside shuangpin input without a marker (advanced.aux_direct_sentence,
// docs/aux-code.md). A letter after a two-key syllable may be the first letter of the aux code of that
// syllable's character: xiaohe vfjxm = vf + j, xm (针线). This finds where such letters can stand; each
// way is then translated as if the codes had been typed with the lead key (TranslationRequest::slots).

#ifndef CXXIME_DIRECT_AUX_H_
#define CXXIME_DIRECT_AUX_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include <cxxime/dict.h>
#include <cxxime/pinyin_resource.h>
#include <cxxime/translation_result.h>

namespace cxxime {

// One way to read the keys: the pinyin without the aux letters, and the letters as one-letter codes.
struct DirectAuxReading {
    std::string input;
    std::vector<SlotAux> codes;
};

class DirectAuxReader {
public:
    DirectAuxReader() = default;
    // Neither is owned. `resources`: a shuangpin scheme's.
    DirectAuxReader(const Dict* dict, const PinyinResourceSet* resources, const PinyinQueryPolicy& policy)
        : dict_(dict), resources_(resources), policy_(policy) {}

    // The readings of `keys` with exactly `letters` aux letters, each after a syllable of its own that has
    // a character with such a code in `table`; the other keys are whole two-key syllables. The letters
    // nearest the end come first: they were typed last.
    std::vector<DirectAuxReading> readings(const std::string& keys, int letters, const SlotAuxConstraint& table);

    // Whether `keys` are two-key syllables, any of them with such a letter behind it.
    bool reads_with_letters(const std::string& keys, const SlotAuxConstraint& table);

    // Whether `keys` are whole two-key syllables and nothing else.
    bool whole_syllables(const std::string& keys);

private:
    // The syllables a pair of keys spells; none when it is no syllable.
    const std::vector<std::uint32_t>& syllables_of(const std::string& pair);
    // The first letters of the codes of its characters, bit 0 = a.
    std::uint32_t code_letters_of(const std::string& pair, const SlotAuxConstraint& table);
    void forget_letters_of_another(const SlotAuxConstraint& table);
    void read_from(std::size_t at, int letters, DirectAuxReading& reading, const std::string& keys,
                   const SlotAuxConstraint& table, std::vector<DirectAuxReading>& found);

    const Dict* dict_ = nullptr;
    const PinyinResourceSet* resources_ = nullptr;
    PinyinQueryPolicy policy_;
    // Kept across keys, by pair; the letters are of one table.
    std::unordered_map<std::string, std::vector<std::uint32_t>> syllables_;
    std::unordered_map<std::string, std::uint32_t> code_letters_;
    std::uint64_t table_version_ = 0;
};

}  // namespace cxxime

#endif  // CXXIME_DIRECT_AUX_H_
