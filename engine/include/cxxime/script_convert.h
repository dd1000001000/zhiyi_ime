// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Simplified <-> Traditional Chinese by word (#62), for the places that have no Traditional data
// of their own (custom phrases, dates, emoji lookups ...). It reads OpenCC's dictionary text in
// data/opencc/ (Apache-2.0, ver.1.4.2) the way OpenCC's s2t / t2s do: from the left, the longest
// key of the phrase and character tables, its first value; text no key starts with stays as it is.
// No OpenCC library, no ICU.
//
//   STPhrases.txt + STCharacters.txt   Simplified -> Traditional (OpenCC standard forms: 裏, 麪)
//   TSPhrases.txt + TSCharacters.txt   Traditional -> Simplified
//   TWVariants.txt / HKVariants.txt    standard forms -> Taiwan / Hong Kong forms (裏 -> 裡)
//
// A file that cannot be read leaves its table empty, so that conversion returns the text unchanged.
#ifndef CXXIME_SCRIPT_CONVERT_H_
#define CXXIME_SCRIPT_CONVERT_H_

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace cxxime {

enum class ConvertDirection { kToTraditional, kToSimplified };

// The Traditional forms the user picks (config languages.zh_hant.variant).
enum class Variant { kGeneric, kTaiwan, kHongKong };
// "generic" / "tw" / "hk"; nullopt for anything else.
std::optional<Variant> parse_variant(std::string_view id);

class ScriptConverter {
public:
    // The tables in `folder` (data/opencc), read now.
    static std::shared_ptr<const ScriptConverter> load(const std::string& folder);
    // data_dir()\opencc, read once on first use and shared by every session.
    static std::shared_ptr<const ScriptConverter> shared();
    // Whether shared() has been asked for (and so read its tables): Simplified typing never does.
    static bool shared_loaded();

    std::string convert(std::string_view text, ConvertDirection direction) const;
    // Standard Traditional forms -> the Taiwan / Hong Kong ones; kGeneric returns `text`.
    std::string apply_variants(std::string_view text, Variant variant) const;
    // Issue #62 P18: text written for Simplified (dates, V mode numbers, custom phrases) as
    // Traditional types it: converted, then in the forms of `variant`.
    std::string traditional_text(std::string_view text, Variant variant) const;
    // Whether `text` reads as Simplified: converting it to Traditional changes it and converting
    // it to Simplified does not (Traditional or mixed text the user wrote is left as it is). 吃 is no
    // Simplified: Taiwan and Hong Kong write it, though the standard form is 喫.
    bool written_simplified(std::string_view text) const;
    // Whether a character of `text` is written in Simplified only (issue #107): 说, 韩, 这, but not 里, 朴, 后, 台, which are
    // Traditional characters too. Such is a key of STCharacters.txt that is none of its own values, no key of
    // TSCharacters.txt (坏, 么), and in none of the texts the Traditional and regional tables write (霉, 群, 床).
    bool has_simplified_only(std::string_view text) const;

private:
    // key -> its first value; longest key in code points.
    struct Table {
        std::unordered_map<std::string, std::string> values;
        std::size_t longest = 0;
    };
    static std::string longest_match(std::string_view text, const Table& table);

    Table to_hant_;
    Table to_hans_;
    Table taiwan_;
    Table hong_kong_;
    std::unordered_set<std::string> simplified_only_;
};

}  // namespace cxxime

#endif  // CXXIME_SCRIPT_CONVERT_H_
