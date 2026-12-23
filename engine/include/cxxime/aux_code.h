// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Auxiliary codes (F1, docs/aux-code.md): after the pinyin, the lead key (` or /) and a few
// letters of the wanted character's shape put the candidates whose character has such a code
// first; nothing is removed.
//
//   zhang`gc   张 first (components: 弓 g + 长 z/c)     zhang`xt   张 (Wubi 86 xtay)
//   zhang`lz   章 first (立 l/w + 早 z)                  zhang`zhz  张 (strokes h s p n z)
//
// The codes come from the built-in scheme packs (built by data/tools/build_aux_data.py and shipped
// in the program's data\auxcode, see below; before the packs, from the columns of one
// aux_chars.v<N>.tsv, one character a line:
//
//   # char<TAB>components<TAB>wubi<TAB>strokes
//   张	gz,gc	xtay	zhzphzn
//
// ) and from the user's own files in <data folder>\zhiyi\auxcode\: aux_user.tsv, a scheme of its
// own ("user"), and aux_user.components.tsv / aux_user.wubi.tsv / aux_user.strokes.tsv adding codes to a built-in
// scheme ("-code" takes a built-in code away). Their lines: char<TAB>code1,code2.
//
// F8 (dev/skin_model_plugin_design/v4/F8_scheme_format_design.md §2.5, §4.4): every scheme is a
// scheme pack, a scheme.json and a chars.tsv (scheme_package.h, scheme_chars.h). The server reads
// only the packs the input methods' aux_code_scheme name (AuxCodeTable::load_scheme):
//
//   components / wubi / strokes   built-in: the program's data\auxcode\<id>.scheme.json and
//                                 <id>.chars.tsv (flat names; the installer's since 2026-12-08),
//                                 else the same in <data folder>\zhiyi\auxcode (downloaded by an
//                                 older version, left there), else the column of an
//                                 aux_chars.v<N>.tsv in either (the release before the packs)
//   user                          aux_user.tsv (a generated manifest: a-z, 6 letters)
//   custom:<id>                   imported: <data folder>\zhiyi\schemes\aux_code\<id>\ (scheme.json)
//
// plus the user's codes for it, aux_user.<id>.tsv (aux_user.custom_<id>.tsv for an imported one).
// Such a table holds one scheme and knows which (scheme_ref, ready_for); a pack that fails gives
// an empty table saying why (load_error), never the scheme that was loaded before.
//
// zhiyi-server's AuxCodeService reads the files on its own thread and shares the tables, one
// for each scheme in use (set_shared_tables); every translation takes its scheme's (shared) once and
// uses it throughout, so a table swapped in meanwhile never pulls the data from under it. shared
// never reads a file.
#ifndef CXXIME_AUX_CODE_H_
#define CXXIME_AUX_CODE_H_

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cxxime {

enum class AuxScheme : std::uint8_t {
    kComponents = 0,  // first and last part's reading initials: 2 letters
    kWubi = 1,        // Wubi 86 full codes: up to 4
    kStrokes = 2,     // the first 8 strokes (h s p n z)
    kUser = 3,        // aux_user.tsv: 1 to 6 letters
    kCustom = 4,      // an imported pack ("custom:<id>", F8): 1 to 24 letters, as its manifest says
};
inline constexpr int kAuxBuiltinSchemeCount = 3;  // components, wubi, strokes (the data file's columns)
inline constexpr int kAuxSchemeCount = 5;

// Which characters of a candidate are looked at.
enum class AuxMatchMode : std::uint8_t {
    kLast,  // the last Chinese character (the default)
    kAny,   // any Chinese character
};

// The most letters a code of the scheme has (more are not taken): 2, 4, 8, 6; kCustom: 24.
std::size_t aux_code_max_length(AuxScheme scheme);
// The same for the scheme `configured`; an imported one: its pack's max_code_len once shared.
std::size_t aux_code_max_length(std::string_view configured);
// "components" "wubi" "strokes" "user", and "custom:<id>" (kCustom) for an imported pack; false
// (and `out` unchanged) for anything else.
bool parse_aux_scheme(std::string_view name, AuxScheme* out);
const char* aux_scheme_name(AuxScheme scheme);
// "last" "any".
bool parse_aux_match_mode(std::string_view name, AuxMatchMode* out);

// ---- Files ----

inline constexpr char kAuxCodeFolder[] = "auxcode";
inline constexpr char kAuxCodeStateFile[] = "state.json";  // {"version": N, "file": "aux_chars.vN.tsv"}
inline constexpr char kAuxUserFile[] = "aux_user.tsv";
// aux_user.<scheme>.tsv for the built-in schemes, by AuxScheme.
inline constexpr const char* kAuxUserSupplementFiles[kAuxBuiltinSchemeCount] = {
    "aux_user.components.tsv", "aux_user.wubi.tsv", "aux_user.strokes.tsv"};

// <data folder>\zhiyi\auxcode (user_data_path), without a trailing '\'.
std::string aux_code_directory();
// "aux_chars.v<version>.tsv".
std::string aux_data_file_name(int version);
// Whether `name` (a bare file name) is "aux_chars.v<N>.tsv" with N >= 1, and N.
bool parse_aux_data_file_name(std::string_view name, int* version);
// The data file in `directory` (UTF-8): the one state.json names when it is there, else the highest
// version; its full path and version, or empty when there is none.
std::string find_aux_data_file(const std::string& directory, int* version);

// Where load_scheme looks (UTF-8 folders; an empty one is not looked at).
struct AuxPackRoots {
    // The user's files (aux_user.tsv, aux_user.<id>.tsv), and built-in packs an older version
    // downloaded (flat: <id>.scheme.json, <id>.chars.tsv; read only when the program's are
    // missing): aux_code_directory().
    std::string builtin;
    // The built-in packs the installer puts there (read first): data_dir()\auxcode.
    std::string builtin_fallback;
    // Imported packs, <id>\scheme.json + chars.tsv: user_data_path("schemes\\aux_code").
    std::string custom;
};
AuxPackRoots default_aux_pack_roots();
// Whether the table of `configured` could change with a write to `path`'s files: the folders of
// the scheme's files, for watching (built-in root and fallback, the imported pack's folder).
std::vector<std::string> aux_pack_folders(std::string_view configured, const AuxPackRoots& roots);

// The texts of the files (empty: no such file, or an empty one).
struct AuxCodeFiles {
    std::string data;  // aux_chars.v<N>.tsv
    int data_version = 0;
    std::string user;  // aux_user.tsv
    std::string supplements[kAuxBuiltinSchemeCount];  // aux_user.<scheme>.tsv
    // Whether each file was there (for the counts Settings shows); a non-empty text counts too.
    bool data_present = false;
    bool user_present = false;
    bool supplements_present[kAuxBuiltinSchemeCount] = {};
};

// The files a table was made of, for their counts.
enum class AuxCodeSource : std::uint8_t {
    kComponents = 0,  // aux_user.components.tsv
    kWubi = 1,        // aux_user.wubi.tsv
    kStrokes = 2,     // aux_user.strokes.tsv
    kData = 3,        // aux_chars.v<N>.tsv
    kUser = 4,        // aux_user.tsv
};
inline constexpr int kAuxCodeSourceCount = 5;

struct AuxFileStats {
    bool present = false;
    std::size_t chars = 0;    // lines read
    std::size_t skipped = 0;  // lines that did not parse
};

// How a candidate's text matched (AuxCodeTable::match).
struct AuxMatch {
    bool matched = false;
    char32_t character = 0;  // the character that matched; 0 for an empty code
    std::size_t offset = 0;  // its bytes in the text
    std::size_t length = 0;
    std::string_view code;  // its code that the typed letters start (the table's text)
    bool exact = false;     // the code is just what was typed
    bool last = false;      // the character is the text's last one (as kLast picks it)
    // The order inside the matching block, best first: kLast 0 exact, 1 by prefix; kAny the same
    // for the last character, 2 and 3 for another one.
    int tier = 0;
};

// The codes of every character, by scheme. Immutable once made; shared as a snapshot.
class AuxCodeTable {
public:
    // A table of the files' texts; nullptr when the data file has text but not one line of it
    // parses (a broken download: the server keeps the table it has).
    static std::shared_ptr<const AuxCodeTable> parse(const AuxCodeFiles& files);
    // The files of `directory` (UTF-8; the data file found by find_aux_data_file, else the
    // highest one in `fallback_directory`, a file placed there by the build or by hand); the
    // user's files only from `directory`. nullptr when a file there cannot be read or parse fails.
    // Either folder may be empty (not looked at).
    static std::shared_ptr<const AuxCodeTable> load(const std::string& directory,
                                                    const std::string& fallback_directory = {});
    // F8: the table of the one scheme `configured` names (advanced.aux_code_scheme), from its pack
    // and the user's codes for it. Never null: a built-in scheme with no data gives an empty table
    // (not failed: an incomplete install); a pack that is missing (imported, or an id this version
    // does not know) or broken gives an empty table that failed() with the reason.
    static std::shared_ptr<const AuxCodeTable> load_scheme(std::string_view configured,
                                                           const AuxPackRoots& roots);

    // The table shared for the scheme `configured` (it may have failed(): ask ready_for), or a shared
    // column table, which has several; nullptr until the server set one. Never loads.
    static std::shared_ptr<const AuxCodeTable> shared(std::string_view configured);
    // Replaces the shared tables (none null): one a scheme.
    static void set_shared_tables(std::vector<std::shared_ptr<const AuxCodeTable>> tables);
    static void set_shared(std::shared_ptr<const AuxCodeTable> table);  // only this one; nullptr: none

    AuxCodeTable(const AuxCodeTable&) = delete;
    AuxCodeTable& operator=(const AuxCodeTable&) = delete;

    // Different for every table made in this process, rising (cache keys).
    std::uint64_t version() const { return version_; }
    // The data file's N (0: none).
    int data_version() const { return data_version_; }
    // Whether the scheme can be used: a built-in one needs the data file, "user" aux_user.tsv; a
    // pack table (load_scheme) only its own scheme.
    bool ready(AuxScheme scheme) const;
    // Whether this table serves advanced.aux_code_scheme `configured`: a pack table only the
    // scheme it was loaded for (another imported one is not it), a column table any it has.
    bool ready_for(std::string_view configured) const;
    // The scheme a pack table was loaded for ("components", "custom:moqi"); empty for a table of
    // the column file (load, parse).
    const std::string& scheme_ref() const { return scheme_ref_; }
    // A pack table whose pack could not be read: why (a scheme.* key and details); empty otherwise.
    const std::string& load_error() const { return load_error_; }
    bool failed() const { return !load_error_.empty(); }
    // The longest code of a pack table's scheme (its max_code_len); 0 for a column table.
    std::size_t max_code_length() const { return max_code_length_; }
    // Characters with at least one code in the scheme.
    std::size_t size(AuxScheme scheme) const;
    const AuxFileStats& stats(AuxCodeSource source) const {
        return stats_[static_cast<int>(source)];
    }

    // The character's codes in the scheme, the usual one first (the hint shows it); views into
    // the table.
    std::vector<std::string_view> codes(char32_t character, AuxScheme scheme) const;

    // Whether any character has a code in the scheme that starts with `prefix`.
    bool has_code_starting_with(std::string_view prefix, AuxScheme scheme) const;

    // Whether `text` (UTF-8) matches the typed letters `aux`: a character picked by `mode` has a
    // code starting with them. An empty `aux` matches everything. Text without a Chinese
    // character, letters other than a-z, or a character without a code in the scheme: no match.
    AuxMatch match(std::string_view text, std::string_view aux, AuxScheme scheme,
                   AuxMatchMode mode) const;

private:
    struct SchemeCodes {
        std::vector<char32_t> chars;       // sorted
        std::vector<std::uint32_t> first;  // chars.size() + 1 indexes into codes
        std::vector<std::pair<std::uint32_t, std::uint8_t>> codes;  // (offset into text_, length)
    };
    struct Builder;

    AuxCodeTable();
    int find(const SchemeCodes& scheme, char32_t character) const;
    // The best code of the character for `aux` (0 exact, 1 prefix, -1 none).
    int match_character(char32_t character, std::string_view aux, AuxScheme scheme,
                        std::string_view* code) const;

    static void pack_codes(AuxCodeTable* table, Builder* builder);

    std::uint64_t version_ = 0;
    int data_version_ = 0;
    std::string scheme_ref_;  // load_scheme's
    AuxScheme pack_scheme_ = AuxScheme::kComponents;
    std::string load_error_;
    std::size_t max_code_length_ = 0;
    std::string text_;  // every code's letters
    SchemeCodes schemes_[kAuxSchemeCount];
    AuxFileStats stats_[kAuxCodeSourceCount];
};

// ---- The candidate's hint ----

// The hint of a candidate the typed aux letters matched (user 2026-12-09): `typed` as typed
// ("R", "r", "MR") after the hint the candidate has (a fuzzy pinyin): "shi · R". When the two do
// not fit the candidate comment (kCandidateCommentCapacity) the code alone: the letters just
// typed are what the user looks for, the hint is dropped rather than them.
std::string aux_code_hint_with(std::string_view hint, std::string_view typed);

// ---- Putting the matching candidates first ----

enum class AuxPartitionOrder : std::uint8_t {
    kKeep,    // the matches in their order (after the models, §4.1)
    kByTier,  // the matches by AuxMatch::tier, each tier in its order (the translator, §4.2)
};

// Moves the entries whose text matches to the front, both sides keeping their order (a stable
// partition: nothing is dropped); returns how many match. `text_of(entry)` gives an entry's text.
// No table: nothing matches a non-empty code. An empty code matches everything (unchanged).
template <class Entries, class TextOf>
std::size_t aux_partition(Entries& entries, const AuxCodeTable* table, std::string_view aux,
                          AuxScheme scheme, AuxMatchMode mode, TextOf&& text_of,
                          AuxPartitionOrder order = AuxPartitionOrder::kKeep) {
    if (aux.empty()) return entries.size();
    if (table == nullptr) return 0;
    constexpr int kMiss = 1 << 20;
    std::vector<std::pair<int, std::size_t>> keys;  // (rank, original index)
    keys.reserve(entries.size());
    std::size_t matched = 0;
    std::size_t index = 0;
    for (const auto& entry : entries) {
        const AuxMatch m = table->match(text_of(entry), aux, scheme, mode);
        int rank = kMiss;
        if (m.matched) {
            rank = order == AuxPartitionOrder::kByTier ? m.tier : 0;
            ++matched;
        }
        keys.emplace_back(rank, index++);
    }
    if (matched == 0 || (matched == entries.size() && order == AuxPartitionOrder::kKeep)) return matched;
    std::stable_sort(keys.begin(), keys.end(),
                     [](const auto& a, const auto& b) { return a.first < b.first; });
    Entries sorted;
    sorted.reserve(entries.size());
    for (const auto& key : keys) sorted.push_back(std::move(entries[key.second]));
    entries = std::move(sorted);
    return matched;
}

}  // namespace cxxime

#endif  // CXXIME_AUX_CODE_H_
