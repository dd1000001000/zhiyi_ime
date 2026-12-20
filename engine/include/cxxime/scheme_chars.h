// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// chars.tsv, the data of an aux-code scheme pack (F8 §2.5, §3.5), and the user's supplement
// files aux_user.<id>.tsv (codes added, "-code" taken away):
//
//   # comment lines start with #; blank lines are skipped
//   # char<TAB>code1,code2[<TAB>hint]
//   张	gz,gc	弓长
//   # a line without a tab may also be char=code or char code (issue #91)
//
// UTF-8 (a BOM allowed), CRLF or LF. The first column is one Chinese character (CJK unified
// ideographs and extensions A-J, and 〇 as the engine counts it); compatibility ideographs are
// folded to the unified one they stand for (candidates carry the unified one). Codes are letters
// of the scheme's alphabet; one longer than max_code_len is cut to it (a prefix match never sees
// the rest), not dropped. A character on several lines has its codes merged, the first seen first
// (the first is the one the hint shows); 16 codes a character at most, counted while merging.
//
// A bad line is skipped and counted by reason (three examples each); a file that is not UTF-8,
// too big, or has no usable line is an error. Never throws, never reads a file.
#ifndef CXXIME_SCHEME_CHARS_H_
#define CXXIME_SCHEME_CHARS_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <cxxime/scheme_package.h>

namespace cxxime {

struct AuxCharsLimits {
    std::size_t max_bytes = 64ULL * 1024ULL * 1024ULL;
    std::size_t max_lines = 200000;        // lines with data (comments and blank ones not counted)
    std::size_t max_line_bytes = 1024;     // a longer line is skipped
    std::size_t max_codes_per_char = 16;   // more are dropped while merging
    std::size_t max_total_codes = 1000000; // more is an error
};

enum class AuxCharsKind : std::uint8_t {
    kData,        // chars.tsv
    kSupplement,  // aux_user.<id>.tsv: "-code" removes a code
};

struct AuxCharsEntry {
    char32_t character = 0;
    std::vector<std::string> codes;  // empty when a supplement took them all away
    std::string hint;                // the third column (hint_column), the first one seen
};

class AuxCharsTable {
public:
    struct Stats {
        std::size_t lines = 0;      // lines with data
        std::size_t chars = 0;      // lines read
        std::size_t skipped = 0;    // lines skipped
        std::size_t truncated = 0;  // codes cut to max_code_len
        std::size_t folded = 0;     // compatibility ideographs folded
        std::size_t dropped = 0;    // codes over the 16 of a character
        std::size_t removed = 0;    // codes a supplement took away
    };

    // In the order the characters first appear.
    const std::vector<AuxCharsEntry>& entries() const { return entries_; }
    const AuxCharsEntry* find(char32_t character) const;
    std::size_t total_codes() const { return total_codes_; }
    const Stats& stats() const { return stats_; }

private:
    friend bool read_aux_chars(std::string_view, const AuxCodeSpec&, AuxCharsKind, AuxCharsTable*, SchemeReport*,
                               const AuxCharsLimits&);
    std::vector<AuxCharsEntry> entries_;
    std::unordered_map<char32_t, std::size_t> index_;
    std::size_t total_codes_ = 0;
    Stats stats_;
};

// Reads `text` into `table` (more files can be read into the same table: the data, then the
// supplement). False on an error (see the report); the lines read before it stay.
bool read_aux_chars(std::string_view text, const AuxCodeSpec& spec, AuxCharsKind kind, AuxCharsTable* table,
                    SchemeReport* report, const AuxCharsLimits& limits = {});

// Built-in packs: chars.tsv must have the SHA-256 the manifest gives (scheme.err_hash).
// Imported ones are not checked (the user may edit them; the hash would protect nothing).
bool check_aux_data_hash(std::string_view text, const AuxCodeSpec& spec, SchemeOrigin origin,
                         SchemeReport* report);

// Lowercase hex SHA-256 (Windows CNG); empty if it cannot be computed.
std::string sha256_hex(std::string_view bytes);

// A character the first column may hold (after folding).
bool is_aux_han(char32_t c);
// The unified ideograph a compatibility ideograph stands for (its NFC form); `c` itself otherwise.
char32_t fold_cjk_compatibility(char32_t c);

}  // namespace cxxime

#endif  // CXXIME_SCHEME_CHARS_H_
