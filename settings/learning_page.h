// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Settings > Learning without a window (INVENTORY §3.8, dev/settings_web/DESIGN.md §11 step 6):
// the three settings of the "Candidate translation" card as JSON paths with their checks, the
// target lists (a language without an installed pack is grayed out unless the chosen translation
// plugin offers it), the preview's lines, and the language packs' rows: what each row shows, which
// action its button runs, and how a check or a download result changes it. The same rules as the
// Win32 page (editor_learning_panel.cc); the WebView2 page (web_api_data.cc) uses them, and
// test/settings/data_pages_test.cc tests them.

#ifndef CXXIME_SETTINGS_LEARNING_PAGE_H_
#define CXXIME_SETTINGS_LEARNING_PAGE_H_

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <json.hpp>

#include <cxxime/config.h>
#include <cxxime/glossary.h>
#include <cxxime/update.h>

#include "glossary_packs.h"
#include "settings_view_model.h"

namespace cxxime {
namespace settings {
namespace learning {

// ---- The "Candidate translation" card: learning.chinese_target, learning.english_target,
// learning.digits_type_translation.
const std::vector<std::string>& paths();

// What a target list needs to know about the computer.
struct Offers {
    // The pack <source>-<target> is installed.
    std::function<bool(const std::string& source, const std::string& target)> installed;
    // The chosen translation plugin's targets for `source` (DataServices::translate_targets); false without one.
    std::function<bool(const Config&, const std::string& source, std::vector<std::string>* targets)> plugin_targets;
};

// A target can be chosen: its pack is installed, or the translation plugin offers it.
bool offered(const Config& config, const std::string& source, const std::string& target, const Offers& offers);
// The target the page shows for "zh" / "en": the configured one when it can be chosen, else "" (Off), as the
// Win32 list showed it.
std::string shown_target(const Config& config, const std::string& source, const Offers& offers);

nlohmann::json value(const Config& config, const std::string& path, const Offers& offers);
// The number-keys switch needs a translation to type: grayed while both lists say Off.
bool enabled(const Config& config, const std::string& path, const Offers& offers);
// A target must be "" or one of glossary_targets(source) that can be chosen (kBadValue: not downloaded).
// Both lists Off turns the number keys back to the candidates. The layout stays: the vertical window
// shows the translations on the right, the horizontal one under the candidates.
general::SetError set(Config& config, const std::string& path, const nlohmann::json& value, const Offers& offers);
// [{v: "", off: true}, {v: "ja", offered, installed, byPlugin}, ...] for view.options[path].
nlohmann::json target_options(const Config& config, const std::string& source, const Offers& offers);

// After a pack was removed: a list showing a target that cannot be chosen any more says Off (Win32:
// populate_learning() then read_learning()). True when `config` changed.
bool drop_unoffered_targets(Config& config, const Offers& offers);

// ---- The preview: three candidates of "shijian" (Chinese) or "light" (English) with their
// translations in the first chosen target's pack.
struct PreviewSample {
    const char* text;
    const char* key;        // the glossary key
    const char* syllables;  // Chinese reading, "" for English
};
const std::vector<PreviewSample>& preview_samples(const std::string& source);
// {source, target, query, items: [{text, gloss}]}: the source and target are the Chinese list's when it
// is not Off, else the English one's (glosses are "" with both Off).
nlohmann::json preview_json(const std::string& source, const std::string& target,
                            const std::vector<std::string>& glosses);
// "n. time · v. ..." (editor_learning_panel.cc sense_line).
std::string sense_line(const std::vector<GlossSense>& senses);

// ---- The language packs (two tabs of seven rows).
struct PackRow {
    std::string source;  // "zh" or "en"
    std::string target;
    bool installed = false;
    std::uint32_t version = 0;
    std::uint32_t entries = 0;
    std::uint64_t size = 0;
    bool builtin = false;
    enum class Busy { kNone, kChecking, kDownloading };
    Busy busy = Busy::kNone;
    std::uint64_t done = 0;   // downloading: bytes
    std::uint64_t total = 0;  // 0: not known yet
    std::string job;          // downloading: the job (WebApi::start_job)
    bool remote_known = false;
    update::GlossaryPack remote;
    nlohmann::json note;  // {key, args} after the status, or null
    bool note_good = false;

    std::string id() const { return glossary_pack_id(source, target); }
};

// Every pack: "zh" -> its targets, then "en" -> its targets (glossary_targets).
std::vector<PackRow> make_rows();
int find_row(const std::vector<PackRow>& rows, const std::string& id);  // -1: none
void set_installed(PackRow& row, const InstalledPack& installed, bool builtin);

// The server's pack is one this program reads (its format, its oldest program version).
bool usable(const update::GlossaryPack& pack, const std::string& app_version);

// What the row's button does now (Win32: on_pack_action).
enum class Action { kNone, kCancel, kCheck, kDownload, kRestore };
// `builtin_version`: of the pack the installation brings (0: none). A removed built-in pack comes back from
// the installation unless the server is known to have a newer one.
Action action_for(const PackRow& row, std::uint32_t builtin_version);

// A check ended: rows checking (all of them with `row` -1, else that row) get the remote pack or why not.
void apply_check(std::vector<PackRow>& rows, int row, const update::GlossaryCheckResult& result,
                 const std::string& app_version);
// Rows to check for "Check all": the installed ones that are not busy (they become kChecking). Returns how
// many; with `row` >= 0 only that one (installed or not).
int start_check(std::vector<PackRow>& rows, int row);
// A download ended with `status` (kOk: installed is whether the pack could be put in place).
void apply_download(PackRow& row, update::Status status, bool installed);
// {key} of a failed download or check.
nlohmann::json status_note(update::Status status);

// The row as the page draws it: {id, source, target, installed, version, entries, size, busy, done, total,
// job, note, noteGood, status: {key, args}, action: {key, args, primary, enabled}, removable}.
nlohmann::json row_json(const PackRow& row);
// "12.3" (MB with one decimal, the Win32 page's megabytes()).
std::string megabytes(std::uint64_t bytes);

}  // namespace learning
}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_LEARNING_PAGE_H_
