// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Custom phrases (issue #40, docs/custom-phrases.md): letters that bring up a text at a chosen
// place on the page ("dh" → a phone number, "wjx" → ★ ☆), kept in the user's phrases.ini in
// Sogou Pinyin's format, so a Sogou user's file works as it is:
//
//   ; a comment
//   dh,1=13901234567
//   wjx,1=★
//   wjx,2=☆
//   dz,1=
//   北京市西城区1号院
//   (the lines up to the next "code,place=" belong to the phrase)
//   rq,1=#$year年$month月$day日
//
// A phrase of several lines may have one that would read as something else (a ";" first, "a,1=x",
// an empty first line). A file with such a phrase has the line kPhraseEscapeLine, and "\" before
// each of those lines; other files stay as Sogou reads them.
//
// A phrase starting with # is filled with the date and time ($year ... $second_cn, as Sogou);
// "#[+1]" / "#[-1]" first fills them for tomorrow / yesterday (#92, up to +/- 3650 days).
// Pinyin read as 日期 / 时间 / 星期 (riqi, rq, shijian, shij, sj, xq ...) brings up the date, time
// and weekday built in, unless the user has a phrase for the same letters; the / menu has them
// too. Committing one learns nothing (CandidateSource::kPhrase).
//
// A code may end in one "/" (issue #97, as Rime's custom_phrase.txt writes them): "jmzz/,1=踺" is
// offered when the gather key (docs/aux-code.md; "/" where the method has none) is pressed after
// jmzz, never for jmzz alone. The "/" stands for that key whichever key it is set to.
#ifndef CXXIME_CUSTOM_PHRASES_H_
#define CXXIME_CUSTOM_PHRASES_H_

#include <cxxime/phrase_template.h>

#include <ctime>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace cxxime {

inline constexpr int kMaxCustomPhrasePosition = 9;
inline constexpr std::size_t kMaxCustomPhrases = 100000;
inline constexpr std::size_t kMaxCustomPhraseBytes = 30000 * 3;  // 30,000 Chinese characters
inline constexpr std::size_t kMaxCustomPhraseCodeBytes = 32;
inline constexpr char kGatherCodeMark = '/';  // a code's last character: the gather key pressed
inline constexpr char kPhraseEscapeLine[] = "; escape=1  行首的 \\ 不算短语内容，表示这一行照原样属于上面的短语";
inline constexpr int kMaxCustomPhraseDayOffset = 3650;  // "#[+N]" / "#[-N]": N days, about 10 years

struct CustomPhrase {
    std::string code;  // lowercase letters, then kGatherCodeMark or nothing
    int position = 1;  // 1 .. kMaxCustomPhrasePosition
    std::string text;  // literal / legacy # phrase, or the shared definitions of a template
    // Only a versioned record can have outputs. Never interpret ordinary text as code.
    std::vector<std::string> outputs;
    CompiledPhraseTemplate program;  // cached in the table, never serialized
    bool is_template() const { return !outputs.empty(); }
};

// The entries of a phrase file that were not read, by reason (issue #97: an import says so).
struct PhraseSkips {
    std::size_t bad_row = 0;     // not in the format (no code column, text before any entry)
    std::size_t bad_code = 0;    // is_valid_custom_phrase_code refuses the code
    std::size_t bad_text = 0;    // empty or longer than kMaxCustomPhraseBytes
    std::size_t over_limit = 0;  // past kMaxCustomPhrases
    std::size_t total() const { return bad_row + bad_code + bad_text + over_limit; }
};

// Sogou's phrases.ini in any encoding of import_text.h; entries that do not parse are skipped
// (counted in `skips`). `imported`: another program's file, where a line "code,place=" with a code
// we cannot have (ab1, ab;) is an entry left out; in the user's own phrases.ini it stays, as
// always, a line of the phrase above it.
std::vector<CustomPhrase> parse_custom_phrases(std::string_view bytes, PhraseSkips* skips = nullptr,
                                               bool imported = false);
// Rime's custom_phrase.txt (text<Tab>code<Tab>weight): each code's phrases placed 1, 2, ... by
// weight, highest first. Rows that do not parse are skipped (counted in `skips`).
std::vector<CustomPhrase> parse_rime_custom_phrases(std::string_view bytes, PhraseSkips* skips = nullptr);
// Adds the phrases of `read` that `into` does not have (same code and text), up to
// kMaxCustomPhrases (`over_limit` counts on for those past it); the number added.
std::size_t merge_custom_phrases(std::vector<CustomPhrase>& into, const std::vector<CustomPhrase>& read,
                                 std::size_t* over_limit = nullptr);
// phrases.ini text (UTF-8, CRLF), the entries in order.
std::string serialize_custom_phrases(const std::vector<CustomPhrase>& phrases);
// Rime's custom_phrase.txt (UTF-8): text<Tab>code<Tab>weight, a place's weight 10 - place so
// that parse_rime_custom_phrases gives the places back. Rime has no multi-line phrases nor
// date variables: those are left out and counted in `skipped`.
std::string serialize_rime_custom_phrases(const std::vector<CustomPhrase>& phrases,
                                          std::size_t* skipped = nullptr);
// Whether `code` can be a phrase's: letters a-z, then at most one kGatherCodeMark.
bool is_valid_custom_phrase_code(std::string_view code);
// Nothing but spaces and line ends: no phrase.
// Change the preview's civil date, keeping its local time of day. Empty means today.
bool phrase_preview_day(std::string_view iso, std::tm& local);

bool is_blank_custom_phrase(std::string_view text);

// `text` with the date and time filled in when it starts with # (the # dropped); else as it is.
// "#[+N]" / "#[-N]" right after the # (N 0 .. kMaxCustomPhraseDayOffset) fills them for N days
// later / earlier and is dropped too; a malformed or larger offset stays in the text as typed.
// `filled`: set to whether the phrase holds a variable.
std::string expand_custom_phrase(const std::string& text, const std::tm& now, bool* filled = nullptr);
// The built-in date, time and weekday.
enum class BuiltinTime { kNone, kDate, kTime, kWeek };
// Which one the pinyin letters read as: 日期 ri qi, 时间 shi jian, 星期 xing qi, each syllable
// typed in full or in part (riqi, rq, riq, shijian, shij, sj, xingq, xq); kNone otherwise.
BuiltinTime builtin_time_for(const std::string& code);
// Its texts, in their order (2026年10月31日, 2026-10-31 ...).
std::vector<std::string> builtin_time_phrases(BuiltinTime kind, const std::tm& now);

// The phrases by their letters, in file order. One table is shared by every session
// (set by the server when phrases.ini is read or changed).
class CustomPhraseTable {
public:
    explicit CustomPhraseTable(std::vector<CustomPhrase> phrases = {});
    const std::vector<CustomPhrase>* lookup(const std::string& code) const;
    // Some phrase's code is `prefix` or starts with it.
    bool has_code_starting_with(const std::string& prefix) const;
    std::size_t size() const { return count_; }

    static std::shared_ptr<const CustomPhraseTable> shared();
    static void set_shared(std::shared_ptr<const CustomPhraseTable> table);

private:
    std::map<std::string, std::vector<CustomPhrase>> by_code_;
    std::size_t count_ = 0;
};

}  // namespace cxxime

#endif  // CXXIME_CUSTOM_PHRASES_H_
