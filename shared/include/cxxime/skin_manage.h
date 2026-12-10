// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Managing the user's skins: list them (the two built-in looks first), choose one (the pure
// mapping between a list row and the config keys `skin` and `theme`), import a folder or a .zip,
// delete to the Recycle Bin, and rename (a display name kept in <user skins>\.names.json, skin.json
// is never rewritten). Shared by the Settings app and the zhiyi-skin tool. Windows only.
//
// Built-in looks are not packages: they are rows with the ids "@light" and "@dark" (never a
// valid skin id, never stored in the config). Choosing "@light" writes skin = "" and theme =
// "moon_light"; "@dark" skin = "" and theme = "moon_dark"; a skin writes skin = <id> and theme =
// the skin's own `base`, so everything that follows the input box's mode (the voice overlay)
// matches it.
#ifndef CXXIME_SKIN_MANAGE_H_
#define CXXIME_SKIN_MANAGE_H_

#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <json.hpp>

#include <cxxime/safe_zip.h>
#include <cxxime/skin_package.h>

namespace cxxime {

constexpr char kSkinLightId[] = "@light";
constexpr char kSkinDarkId[] = "@dark";
constexpr char kSkinNamesFile[] = ".names.json";  // in the user skins folder
constexpr char kSkinStagingFolder[] = ".staging";  // in the user skins folder

// ---- listing ----

enum class SkinOrigin { kBuiltinLook, kPackaged, kUser };

struct SkinEntry {
    std::string id;  // "@light", "@dark" or the folder name
    SkinOrigin origin = SkinOrigin::kUser;
    // Display names. A user skin renamed in Settings has the new name in both (the overlay wins
    // in both UI languages). The two built-in looks get 知意浅色 / Zhiyi Light and 知意深色 /
    // Zhiyi Dark here; the caller may replace them with its UI strings.
    std::string name, name_en;
    std::string author, version, description;
    bool ok = false;            // loads without errors (image headers checked, not decoded)
    std::size_t warnings = 0;
    std::string problem_zh, problem_en;  // the first error when !ok
    std::string folder;         // with a trailing '\'; "" for the built-in looks
    std::string base = "moon_light";  // the theme the entry looks like (the skin's `base`)
    // The parsed skin for drawing a swatch from package->candidate(layout).colors (missing colors
    // come from the frozen base theme, skin_base_scheme); null for the built-in looks and for a
    // skin with errors.
    std::shared_ptr<const SkinPackage> package;

    bool builtin_look() const { return origin == SkinOrigin::kBuiltinLook; }
    bool deletable() const { return origin == SkinOrigin::kUser; }
    bool renamable() const { return origin == SkinOrigin::kUser; }
};

// The two built-in looks, then the user's skins (by id), then the packaged ones. A user skin
// hides a packaged one with the same id. `.names.json` is applied.
std::vector<SkinEntry> list_skins(const SkinRoots& roots, const SkinLoadOptions& options = {});
// One entry of the roots (user first); nullopt-like: id empty in the result when it is not there.
SkinEntry skin_entry(const SkinRoots& roots, const std::string& id,
                     const SkinLoadOptions& options = {});
// The built-in look: kSkinDarkId when `dark`, else kSkinLightId.
SkinEntry builtin_skin_entry(bool dark);
// en: name_en when it is not empty, else name; the id when both are empty.
std::string skin_display_name(const SkinEntry& entry, bool english);

// ---- choosing ----

// The two config keys a choice sets.
struct SkinSelection {
    std::string skin;   // "" = a built-in look
    std::string theme;  // moon_light, moon_dark (or another preset the user has)
};

// The row in use: "@dark" for skin == "" and theme == "moon_dark", "@light" for skin == "" and
// any other theme, else the skin id.
std::string skin_entry_id(const SkinSelection& current);

// What choosing `entry` writes: "@light" -> {"", moon_light}; "@dark" -> {"", moon_dark}; a skin
// that loads -> {id, its base}; a skin that does not load (shown because it is configured) ->
// {id, current.theme}.
SkinSelection select_skin_entry(const SkinEntry& entry, const SkinSelection& current);

// {"skin": ..., "theme": ...}: the patch for the control pipe (patch_user_config).
nlohmann::json skin_selection_patch(const SkinSelection& selection);

// ---- ids ----

// A skin id from a folder or zip name (without extension): lower case, anything outside
// [a-z0-9._-] becomes '-', runs of '-' collapse, leading non-alphanumerics and trailing '.'/'-'
// go, at most 64 characters; "skin" when nothing is left or the result is not a valid id (a
// Windows device name). Names without ASCII letters (Chinese) become "skin".
std::string derive_skin_id(const std::string& name);
// `base`, else base-2, base-3 ...: the first that exists in neither root.
std::string unused_skin_id(const SkinRoots& roots, const std::string& base);

// ---- import ----

enum class SkinCollision { kFail, kRename, kReplace };

struct SkinImportOptions {
    std::string id;  // "" = derived from the source
    SkinCollision collision = SkinCollision::kFail;
    // Moves a replaced user folder away (default: recycle_path, the Recycle Bin). Tests inject.
    std::function<bool(const std::wstring&)> recycle;
    // font_installed, for tests. Every picture is read completely (check_skin_image) unless a test
    // turns it off: a cut-off or damaged picture must not be installed.
    SkinLoadOptions load = [] {
        SkinLoadOptions options;
        options.verify_images = true;
        return options;
    }();
};

struct SkinImportResult {
    bool ok = false;
    std::string id, folder;     // the installed skin; folder with a trailing '\'
    bool replaced = false;
    bool id_taken = false;      // collision kFail and the id exists: suggested_id is free
    std::string suggested_id;
    std::vector<SkinDiagnostic> diagnostics;  // the parser's errors and warnings
    std::string error_zh, error_en;           // archive or disk problems
    std::size_t ignored_files = 0;            // files that are not part of a skin (not copied)
};

// `source`: a folder holding skin.json; a folder holding exactly one folder that holds it; a .zip
// (skin.json at its top or in its only top folder); or the path of a skin.json. Nothing is
// installed unless the skin has no errors; the final folder appears in one rename (a crash leaves
// only <user skins>\.staging). Warnings do not block. Images are read completely (not decoded to
// pixels) unless options.load.verify_images is off. kReplace replaces only a real skin (a folder of
// exactly the id's name, not a link, with a skin.json); with anything else of that name in the way
// the import takes another id, and a link is an error.
SkinImportResult import_skin(const SkinRoots& roots, const std::string& source,
                             const SkinImportOptions& options = {});

// ---- remove, rename ----

struct SkinRemoveResult {
    bool ok = false;
    std::string error_zh, error_en;
};
// Moves the folder of a USER skin to the Recycle Bin (`recycle` as in SkinImportOptions). Refuses
// anything else: a bad id, a built-in look, a packaged skin, a link, a folder not directly under
// the user skins folder. Nothing is deleted for good. The caller first switches away from a skin
// in use (patch skin = "").
SkinRemoveResult remove_user_skin(const SkinRoots& roots, const std::string& id,
                                  const std::function<bool(const std::wstring&)>& recycle = {});

struct SkinRenameResult {
    bool ok = false;
    std::string error_zh, error_en;
};
// Sets the display name of a user skin in <user skins>\.names.json: 1..40 characters after
// trimming, no control characters. The name wins in both UI languages.
SkinRenameResult rename_user_skin(const SkinRoots& roots, const std::string& id,
                                  const std::string& new_name);

// The display-name overlay: id -> name ({} when absent or unreadable).
std::map<std::string, std::string> read_skin_names(const SkinRoots& roots);

}  // namespace cxxime

#endif  // CXXIME_SKIN_MANAGE_H_
