// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The "Manage schemes" dialog (F8 design §5.2) without its window: the input schemes of one kind
// (shuangpin, aux codes), built-in and imported, with their state; re-checking an imported pack;
// exporting a pack to a .zip; deleting an imported pack (to the Recycle Bin); the key map of a
// shuangpin scheme and the summary of an aux-code table. The sheet is settings/web/pages/schemes.js.
//
// The state of an imported pack is not worked out while listing (an aux table can be 64 MB): a full
// check (recheck, or the import) saves its result beside the pack as .report.json with the sizes
// and write times of the pack's files; the list reads the manifest and that report, and says
// "changed" when the files are not the ones checked. A built-in shuangpin pack is the installer's
// (checked by the dictionary manifest); a built-in aux scheme is ready when its data is there.
#ifndef CXXIME_SETTINGS_SCHEME_MANAGER_H_
#define CXXIME_SETTINGS_SCHEME_MANAGER_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include <cxxime/aux_code.h>
#include <cxxime/scheme_package.h>

namespace cxxime {
namespace settings {
namespace scheme_manager {

// The checker's version in .report.json: a report of another version is checked again.
inline constexpr int kReportVersion = 1;
inline constexpr char kReportFile[] = ".report.json";

// Where the packs are (UTF-8 folders).
struct Places {
    std::string schemes_root;       // user_data_path("schemes"): <root>\shuangpin\<id>, <root>\aux_code\<id>
    std::string shuangpin_builtin;  // data_dir()\schemes\shuangpin
    AuxPackRoots aux;               // the built-in aux packs (flat names), aux_user.tsv, the imported ones
};
Places default_places();

enum class State : std::uint8_t {
    kOk,          // no problem (an imported pack: as its last check found)
    kWarnings,    // usable, with warnings
    kFailed,      // cannot be used: `error` says why
    kChanged,     // imported: its files changed since the last check
    kNotChecked,  // imported: never checked (copied in by hand), or by an older checker
    kNoData,      // a built-in aux scheme whose pack is missing (an incomplete install); "user" without aux_user.tsv
};

struct Entry {
    SchemeKind kind = SchemeKind::kShuangpin;
    std::string ref;        // the configuration's value: "xiaohe_shuangpin", "custom:moqi"
    std::string id;
    bool builtin = false;
    std::string label_key;  // a built-in one: the ui.*.json key of its name
    std::string name;       // the manifest's display name (when it was read)
    std::string version, author, license;
    std::string format;     // converted_from.format of an imported one
    // An imported pack's folder; a built-in shuangpin pack's folder; the folder holding a built-in
    // aux scheme's flat files (or aux_user.tsv for "user"); empty when there is none.
    std::string folder;
    State state = State::kNotChecked;
    std::size_t warnings = 0;
    std::string error;  // kFailed: a scheme.* key, maybe ": details"
    bool pack_files = false;  // its scheme.json (and a built-in aux pack's chars.tsv) is there

    bool can_delete() const { return !builtin; }
    // The pack's files are there ("user" is not a pack).
    bool can_export() const;
};

// The schemes of `kind`: the built-in ones in the dropdowns' order, then the imported ones by
// name (also broken ones, so they can be deleted).
std::vector<Entry> list_entries(SchemeKind kind, const Places& places, bool chinese);
// The entry of `ref` (the General page's status line): one not there is kFailed,
// "scheme.err_not_found".
Entry find_entry(SchemeKind kind, const std::string& ref, const Places& places, bool chinese);

// The manifest of `entry` (its scheme.json; a built-in aux pack's flat file), read and parsed again
// for the scheme's own block on the Languages & input page (DESIGN §3.8). False when there is none
// ("user", a missing or broken pack); `out` is filled as far as it could be read either way.
bool read_manifest(const Entry& entry, SchemeManifest* out);

// ---- Re-check (imported packs only) ----

struct CheckResult {
    bool ok = false;
    SchemeReport report;
};
// The import's full check of the pack (`syllabary`: the full pinyin syllables a shuangpin pack is
// compiled over; empty: not compiled), saved as .report.json. A built-in entry is not checked
// (ok false, nothing written).
CheckResult recheck(const Entry& entry, const std::vector<std::string>& syllabary);
// Writes .report.json for the pack in `folder` (its files as they are now) and `report`.
bool save_report(const std::string& folder, const SchemeReport& report);

// ---- Export ----

// The pack's files into a .zip at `zip_path`, in a folder named after the id: scheme.json, then
// chars.tsv and LICENSE.txt when there (never .report.json or other files). False with a ui key
// in `error_key` when there is nothing to export or it cannot be written (no file is left).
bool export_zip(const Entry& entry, const Places& places, const std::wstring& zip_path, std::string* error_key);

// ---- Delete ----

struct DeleteResult {
    bool ok = false;
    bool was_in_use = false;  // one of `in_use` named it: the caller switches to `fallback`
    std::string fallback;     // default_ref(kind)
    std::string error_key;    // scheme.err_builtin_delete, scheme.err_delete
};
// The defaults a scheme in use falls back to: Xiaohe, components.
std::string default_ref(SchemeKind kind);
// Moves an imported pack's folder to the Recycle Bin (`recycle`; empty: recycle_path). Refused for
// a built-in scheme and for a folder that is not <schemes_root>\<kind>\<id>. `in_use`: the values
// configured (saved, and chosen on the page).
DeleteResult delete_imported(const Entry& entry, const Places& places, const std::vector<std::string>& in_use,
                             const std::function<bool(const std::wstring&)>& recycle = {});

// ---- Key map (shuangpin) ----

struct KeyCell {
    char key = 0;
    std::vector<std::string> initials;  // the initials typed with this key first ("zh")
    std::vector<std::string> finals;    // the finals typed with it second ("ui")
};
struct KeyMap {
    bool ok = false;
    std::string error;
    std::vector<KeyCell> keys;  // the scheme's alphabet in keyboard order (q w e ... a s ... ; z x ...)
    std::vector<std::pair<std::string, std::vector<std::string>>> zero_initials;  // syllable -> codes
    std::vector<std::pair<std::string, std::vector<std::string>>> exceptions;     // its `syllables`
    std::vector<std::string> single_key_codes;
    char erhua_key = 0;  // 0: no erhua
};
// From the compiled scheme (what the IME types), not from the manifest's fields.
KeyMap key_map(const Entry& entry, const std::vector<std::string>& syllabary);

// ---- Code table (aux codes) ----

struct TableSummary {
    bool ok = false;
    std::string error;
    std::size_t lines_read = 0;
    std::size_t skipped = 0;
    std::size_t characters = 0;      // with a code
    std::size_t common_total = 0;    // the common characters (level 1 of the 通用规范汉字表)
    std::size_t common_covered = 0;  // ... with a code
    std::size_t max_code_len = 0;
    // Up to `samples` common characters spread over the list, with their codes.
    std::vector<std::pair<std::string, std::vector<std::string>>> samples;
};
TableSummary table_summary(const Entry& entry, const Places& places, std::size_t samples = 20);

}  // namespace scheme_manager
}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_SCHEME_MANAGER_H_
