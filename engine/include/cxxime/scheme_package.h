// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Input-scheme packs (F8, dev/skin_model_plugin_design/v4/F8_scheme_format_design.md): one
// format for shuangpin schemes and aux-code schemes, built-in and imported alike.
//
//   xiaohe_shuangpin\scheme.json            the folder's name is the id
//   components\scheme.json + chars.tsv      (downloaded built-in aux packs use flat names:
//                                            components.scheme.json, components.chars.tsv)
//
// This file reads and checks scheme.json (§2.3-2.6, §3.3, §3.5). The checks that need the
// syllables (coverage, collisions, the spellings allowed in `syllables`) are the shuangpin
// compiler's (shuangpin_compiler.h); chars.tsv is read by scheme_chars.h.
//
// Data only: nothing in a scheme is executed. Text in, never throws, never reads a file; the
// caller reads the files safely (a size limit first, no links) and passes their text.
//
// Problems are reported as issues with the key of the message in ui.*.json ("scheme.err_field")
// and its arguments; errors refuse the pack, warnings are listed for the user.
#ifndef CXXIME_SCHEME_PACKAGE_H_
#define CXXIME_SCHEME_PACKAGE_H_

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace cxxime {

inline constexpr int kSchemeFormatVersion = 1;                  // schema_version
inline constexpr std::size_t kSchemeJsonMaxBytes = 256 * 1024;  // scheme.json
inline constexpr int kSchemeJsonMaxDepth = 32;                  // objects and arrays nested

enum class SchemeKind : std::uint8_t { kShuangpin, kAuxCode };

// Where a pack came from decides how strict the checks are, never a field in the file (§2.3):
// built-in packs must cover every syllable, have no collision but readings spelled two ways,
// and carry the hash of their data; imported ones get warnings and filled-in codes instead.
enum class SchemeOrigin : std::uint8_t { kBuiltin, kImported };

struct SchemeIssue {
    bool error = false;
    std::string key;                // "scheme.err_field", "scheme.warn_missing", ...
    std::vector<std::string> args;  // {0} {1} ... of the message
    std::string where;              // a JSON pointer ("/shuangpin/finals/ai") or "chars.tsv:12"
};

class SchemeReport {
public:
    void error(std::string key, std::vector<std::string> args = {}, std::string where = {});
    void warning(std::string key, std::vector<std::string> args = {}, std::string where = {});

    bool ok() const { return errors_ == 0; }  // no error
    std::size_t error_count() const { return errors_; }
    bool has(std::string_view key) const { return find(key) != nullptr; }
    const SchemeIssue* find(std::string_view key) const;
    std::size_t count(std::string_view key) const;
    const std::vector<SchemeIssue>& issues() const { return issues_; }
    // One issue a line ("error scheme.err_field [/name] name: too long"), for logs and tests.
    std::string summary() const;

private:
    std::vector<SchemeIssue> issues_;
    std::size_t errors_ = 0;
};

// ---- shuangpin (§2.4) ----

enum class ZeroInitialMode : std::uint8_t {
    kExplicit,       // only zero_initials, one syllable at a time (the default)
    kDoubleFirst,    // a -> aa; ai -> ai, a+key(ai); ang -> a+key(ang)  (Xiaohe, Ziranma)
    kFirstPlusFinal, // a -> a+key(a); ai -> a+key(ai)                   (Pinyin Jiajia)
    kFixedKey,       // key + key(final): o a -> oa                      (Smart ABC)
};

struct ZeroInitialRule {
    ZeroInitialMode mode = ZeroInitialMode::kExplicit;
    char key = 0;  // kFixedKey (or `also` kFixedKey)
    bool has_also = false;
    ZeroInitialMode also = ZeroInitialMode::kExplicit;  // a second set of codes
    bool keep_literal = false;  // two-letter syllables also keep themselves (ai -> ai)
};

// Spelling or code -> codes / syllables, as written (arrays keep their order).
using SchemeCodeMap = std::map<std::string, std::vector<std::string>>;

struct ShuangpinSpec {
    std::string alphabet;  // a-z and maybe ';'
    // As written. Initials left out are themselves (b -> b); zh, ch, sh must be written when
    // finals are. Finals left out: a e i o u v are themselves, van vn ve those of uan un ue.
    std::map<std::string, char> initials;
    bool has_finals = false;
    std::map<std::string, std::vector<char>> finals;  // one key or several (Microsoft ue: t, v)
    ZeroInitialRule zero_initial;
    SchemeCodeMap zero_initials;  // a syllable written here wins over the mode
    // Absent: the standard ü spellings after j q x y (u: u or v, uan: van, ue: ve, un: vn;
    // issue #49), dropped one by one where they make two syllables collide. Written (even {}):
    // exactly what is written.
    bool has_final_aliases = false;
    std::map<std::string, SchemeCodeMap> final_aliases_by_initial;  // initial -> final -> finals
    SchemeCodeMap syllables;            // exceptions (or a whole table): spelling -> codes
    SchemeCodeMap expected_collisions;  // code -> syllables typed with it on purpose
    std::string example_text, example_keys;
};

// ---- aux codes (§2.5) ----

struct AuxCodeSpec {
    std::string alphabet;  // a-z only
    int max_code_len = 0;  // 1-24: longer codes in chars.tsv are cut
    std::string data = "chars.tsv";
    std::string data_sha256;  // checked for built-in packs only
    std::map<std::string, char> root_initial_keys;  // zh/ch/sh -> key, for a hint in Settings
    std::string match = "prefix";
    std::string suggested_match;  // "last", "any" or empty
    std::string example_zh, example_en;
    bool hint_column = false;  // chars.tsv's third column: how the character splits
};

struct SchemeConvertedFrom {
    std::string format, file, sha256;
    std::string options_json;  // the options object as JSON text
};

struct SchemeManifest {
    int schema_version = 0;
    SchemeKind kind = SchemeKind::kShuangpin;
    std::string id;
    std::string name, name_en, short_name, short_name_en;  // control and format characters removed
    std::string version, author, license, source_url, description, description_en;
    bool has_converted_from = false;
    SchemeConvertedFrom converted_from;
    ShuangpinSpec shuangpin;  // kind kShuangpin
    AuxCodeSpec aux_code;     // kind kAuxCode

    // name / name_en (name when there is no English one).
    const std::string& display_name(bool chinese) const;
    // short_name / short_name_en for the tray menu, else the display name.
    const std::string& menu_name(bool chinese) const;
};

struct SchemeParseOptions {
    SchemeOrigin origin = SchemeOrigin::kImported;
    // The folder's name (or the flat prefix of a downloaded pack): the id, which `id` in the
    // file must equal. Empty for a zip being imported.
    std::string folder_id;
    // A zip without `id` and without a folder: the id derived from the zip's name.
    std::string fallback_id;
};

// Reads scheme.json (UTF-8, a BOM allowed). False when there is an error (`report` says which);
// `out` is filled as far as it could be read either way. Unknown fields are warnings.
bool parse_scheme_manifest(std::string_view text, const SchemeParseOptions& options,
                           SchemeManifest* out, SchemeReport* report);

// ^[a-z0-9][a-z0-9._-]{0,63}$, no trailing '.', not a Windows device name: the skins' rule.
bool valid_scheme_id(std::string_view id);
// The text without control (Cc) and format (Cf) characters: bidi marks, zero-width spaces.
std::string strip_invisible_characters(std::string_view text);
// UTF-8 code points (a broken byte counts as one).
std::size_t utf8_length(std::string_view text);

// ---- Names in the configuration (§2.2, §4.6) ----

// Built-in schemes by their bare id ("xiaohe_shuangpin"), imported ones as "custom:<id>".
inline constexpr char kCustomSchemePrefix[] = "custom:";
struct SchemeRef {
    bool custom = false;
    std::string id;
};
// False (and `out` unchanged) unless the value is a valid id, or "custom:" and a valid id.
bool parse_scheme_ref(std::string_view value, SchemeRef* out);
std::string scheme_ref_string(const SchemeRef& ref);

// The flat file name of a downloaded built-in pack's file: ("components", "chars.tsv") ->
// "components.chars.tsv" (§4.5: signed downloads and offline packs take bare names only).
std::string flat_scheme_file_name(std::string_view id, std::string_view file);
// The user's codes added to an aux scheme (§2.5): "aux_user.components.tsv", or for an imported
// one "aux_user.custom_<id>.tsv" (no ':' in file names).
std::string aux_supplement_file_name(const SchemeRef& ref);

}  // namespace cxxime

#endif  // CXXIME_SCHEME_PACKAGE_H_
