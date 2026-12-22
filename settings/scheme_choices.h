// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The two scheme dropdowns of the General page (F8 design §5.1) and importing a scheme pack from a
// .zip (§5.3), without their windows:
//
//   - the items are listed BY ID: the built-in schemes first (their labels are ui.*.json keys), the
//     imported ones ("custom:<id>", sorted by name), and, when the configured scheme is neither, a
//     "not found" row for it, chosen, so saving the page writes the id back as it was (a missing
//     scheme is never turned into Xiaohe or "components" by a save);
//   - an import checks the pack with the IME's own parser (and, for shuangpin, its compiler) and is
//     lenient as F8 §2.3 says for imported packs: errors refuse it, warnings are listed.
#ifndef CXXIME_SETTINGS_SCHEME_CHOICES_H_
#define CXXIME_SETTINGS_SCHEME_CHOICES_H_

#include <functional>
#include <string>
#include <utility>
#include <vector>

#include <cxxime/aux_table_import.h>
#include <cxxime/scheme_package.h>

namespace cxxime {
namespace settings {
namespace schemes {

// One item of a dropdown.
struct Choice {
    std::string ref;               // the config value: "xiaohe_shuangpin", "custom:moqi", "components"
    std::string label_key;         // a built-in one: its ui.*.json key; else empty
    std::string name;              // an imported one: its display name; a missing one: its id
    bool imported = false;         // shown as "{name} (imported)"
    bool missing = false;          // the configured scheme, not found (scheme.missing_row)
};

// The folder of imported packs of `kind` under `schemes_root` (user_data_path("schemes")):
// <root>\shuangpin or <root>\aux_code.
std::string kind_folder(const std::string& schemes_root, SchemeKind kind);

// The items for `configured` (the saved value): built-in, imported (packs whose scheme.json reads
// without an error, of this kind), then a missing row when `configured` is none of them.
std::vector<Choice> list_choices(SchemeKind kind, const std::string& configured, const std::string& schemes_root,
                                 bool chinese);
// The item of `value`; -1 when there is none.
int index_of(const std::vector<Choice>& choices, const std::string& value);
// The value of item `index`; `configured` (unchanged) for an index the list does not have.
std::string value_at(const std::vector<Choice>& choices, int index, const std::string& configured);

// ---- Import (§5.3) ----

// kFail: an imported pack of the id is there: id_taken, nothing done. kReplace: the old one goes
// to `remove_old`. kRename: installed as free_id(...) ("<id>-2"...), its scheme.json's id changed
// to that and its names marked " (2)", so both are listed (§5.3 step 5).
enum class Collision { kFail, kReplace, kRename };

struct ImportResult {
    bool ok = false;
    SchemeKind kind = SchemeKind::kShuangpin;
    std::string id;           // the pack's id; the config value is "custom:<id>"
    bool id_taken = false;    // an imported scheme of that id is there (and kFail was asked)
    bool replaced = false;    // one was there and was moved to the Recycle Bin
    bool renamed = false;     // kRename: installed under another id (`id`, the pack's was taken)
    SchemeReport report;      // the parser's and compiler's issues, and the import's own
    std::vector<std::string> ignored_files;  // files in the zip that are not part of a pack
    // A failure the report does not hold (the zip, the disk): a ui.*.json key and its arguments.
    std::string error_key;
    std::vector<std::string> error_args;
    // A table file (not a zip) converted into a pack (issue #91, aux_table_import.h): how it read.
    bool converted = false;
    std::string format, encoding;
    std::size_t chars = 0, skipped = 0;
    std::vector<std::string> skipped_examples;
    std::size_t dropped = 0;  // codes and characters left out of lines that were read
    std::vector<std::string> dropped_examples;
    std::string reading;      // the pinyin taken off the codes: the ui.*.json key of how it was written
    std::size_t no_aux = 0;   // characters whose codes were only that
    // A table with several schemes and no `column`: their names; nothing done, import again with one.
    bool needs_column = false;
    std::vector<std::string> columns;
    std::string ref() const { return "custom:" + id; }
};

// Imports the pack in `zip_path` (scheme.json [+ chars.tsv] [+ LICENSE.txt] at its root or in one
// folder) into kind_folder(schemes_root, kind)\<id>. A file that is not a zip is read as a plain
// aux-code table (convert_aux_table; `column`: the scheme of several, `max_bad_ratio`: the config's
// tables.import_max_bad_ratio; `readings`: called for such a file only) and installed as the pack it makes.
// `syllabary`: the full pinyin syllables for
// compiling a shuangpin pack (empty: the compile is skipped). The zip is read with SafeZip into a
// staging folder of our own under `schemes_root`, which is removed afterwards. A pack replaced
// (kReplace) is handed to `remove_old` (empty: moved to the Recycle Bin, recycle_path).
ImportResult import_zip(const std::wstring& zip_path, const std::string& schemes_root,
                        const std::vector<std::string>& syllabary, Collision collision = Collision::kFail,
                        const std::function<bool(const std::wstring&)>& remove_old = {}, int column = -1,
                        double max_bad_ratio = 0.05, const std::function<AuxReadings()>& readings = {});

// The characters' readings from the pinyin dictionary `dict_path` (pinyin.dict.bin) and the codes of
// the built-in shuangpin schemes in `shuangpin_root`. What cannot be read is left empty.
AuxReadings load_aux_readings(const std::string& dict_path, const std::string& shuangpin_root,
                              const std::vector<std::string>& syllabary);

// The first "<id>-2", "<id>-3"... (the id cut to fit 64 characters) with no imported pack of
// `kind`; empty when none up to 99 is free.
std::string free_id(const std::string& schemes_root, SchemeKind kind, const std::string& id);

}  // namespace schemes
}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_SCHEME_CHOICES_H_
