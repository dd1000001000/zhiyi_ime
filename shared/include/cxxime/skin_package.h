// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// User skins for the candidate window: <user data>\skins\<id>\skin.json (or the package's
// data\skins\<id>\) with images under the same folder. Data only, no code. This is the one parser
// and validator, used by the server, the skin tool and Settings. It never decodes an image (only
// the PNG and JPEG headers are read); drawing is done elsewhere from the paths and parameters
// here. All sizes are DIP unless said otherwise. The format: data\skins\spec\skin.v1.json-schema.json.
#ifndef CXXIME_SKIN_PACKAGE_H_
#define CXXIME_SKIN_PACKAGE_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace cxxime {

constexpr int kSkinSchemaVersion = 1;
constexpr char kSkinDocumentName[] = "skin.json";
constexpr std::size_t kSkinMaxJsonBytes = 64 * 1024;
constexpr std::uint64_t kSkinMaxImageBytes = 4 * 1024 * 1024;
constexpr int kSkinMaxImageSide = 2048;  // source pixels
constexpr std::size_t kSkinMaxImages = 16;  // different files in one skin
constexpr std::uint64_t kSkinMaxDecodedBytes = 32 * 1024 * 1024;  // 4 bytes per pixel, all files
constexpr std::size_t kSkinMaxDecorations = 8;
constexpr double kSkinMaxDecorationOutset = 800;  // DIP a decoration may reach beyond the box
// DIP squared of all decorations of one layout together: they are resampled to the screen's
// scale (at 200 % four pixels, 16 bytes, per DIP squared).
constexpr double kSkinMaxDecorationArea = 1000 * 1000;
constexpr int kSkinMaxPreeditIconSide = 64;
constexpr std::size_t kSkinMaxNameChars = 40;

// The crash guard (local data folder). Whoever draws skin images in the server writes the
// package's image_signature there while it decodes them and while it draws them on screen for
// the first time (at each scale), and removes it right after; a package without a signature
// needs no marker and must not touch it. Found at the next start, it keeps that skin's images
// off.
constexpr char kSkinLoadingMarkerName[] = "skin_loading";
// The result of the server's last load (in the local data folder).
constexpr char kSkinStatusName[] = "skin_status.json";

struct SkinColor {
    std::uint8_t r = 0, g = 0, b = 0, a = 255;  // a = 0: transparent
};

inline bool operator==(const SkinColor& x, const SkinColor& y) {
    return x.r == y.r && x.g == y.g && x.b == y.b && x.a == y.a;
}

// `over` composited onto an opaque `under`; the result is opaque.
SkinColor skin_flatten(const SkinColor& over, const SkinColor& under);

// "#RGB", "#RRGGBB", "#RRGGBBAA" or "transparent".
bool parse_skin_color(const std::string& text, SkinColor* color);

// Colors the skin gives. An empty one comes from the base theme (data\themes.json) or, for those
// the themes do not have, is derived as without a skin.
struct SkinColors {
    std::optional<SkinColor> background;
    std::optional<SkinColor> border;
    std::optional<SkinColor> text;
    std::optional<SkinColor> label;
    std::optional<SkinColor> comment;
    std::optional<SkinColor> preedit_text;
    std::optional<SkinColor> preedit_separator;  // without a skin: the comment color
    std::optional<SkinColor> preedit_caret;
    std::optional<SkinColor> preedit_active_background;
    std::optional<SkinColor> preedit_active_border;
    std::optional<SkinColor> highlight_background;
    std::optional<SkinColor> highlight_text;
    std::optional<SkinColor> highlight_label;    // without a skin: the highlight text color
    std::optional<SkinColor> highlight_comment;  // without a skin: the highlight text color
    std::optional<SkinColor> hover_background;   // without a skin: between background and highlight
    std::optional<SkinColor> divider;            // between the preedit line and the candidates
    std::optional<SkinColor> page_arrow;
    std::optional<SkinColor> placeholder_text;
    std::optional<SkinColor> recommend_start;
    std::optional<SkinColor> recommend_end;
};

// Geometry the skin gives (DIP); an empty one keeps the user's layout value.
struct SkinGeometry {
    std::optional<int> corner_radius;            // LayoutConfig::round_corner_ex
    std::optional<int> border_width;             // border_width
    std::optional<int> padding_x;                // margin_x
    std::optional<int> padding_y;                // margin_y
    std::optional<int> preedit_gap;              // spacing
    std::optional<int> candidate_gap;            // candidate_spacing
    std::optional<int> row_gap;                  // row_spacing
    std::optional<int> label_gap;                // hilite_spacing
    std::optional<int> highlight_padding_x;      // hilite_padding_x
    std::optional<int> highlight_padding_y;      // hilite_padding_y
    std::optional<int> highlight_corner_radius;  // round_corner
    std::optional<int> min_width;                // min_width
    std::optional<int> max_width;                // max_width (0: automatic)
};

// An image file of the skin, checked but not decoded.
struct SkinImage {
    std::string path;    // inside the skin folder, '/' separated
    std::wstring file;   // absolute
    double scale = 1.0;  // source pixels per DIP (1..4)
    int width = 0, height = 0;  // source pixels as shown (after `orientation`), from the header
    bool jpeg = false;   // by the content, not the name
    // The EXIF orientation (1..8) of a JPEG's APP1 or a PNG's eXIf chunk; 1 without one. The
    // pixels are turned upright when decoded; 5..8 swap the stored width and height.
    int orientation = 1;
    // With `file`, the key for caches of decoded pixels.
    std::uint64_t file_size = 0;
    std::uint64_t write_time = 0;  // FILETIME
    // The file itself, of a skin that did not come from a folder (load_skin_files): `file` is only
    // a name for the caches then.
    std::shared_ptr<const std::string> bytes;
};

// A file the skin is made of.
struct SkinFile {
    std::string path;   // inside the skin folder, '/' separated
    std::wstring file;  // absolute; of load_skin_files a name for the caches
    std::uint64_t size = 0;
    std::uint64_t write_time = 0;  // FILETIME
};

// Nine-slice insets in source pixels: top, right, bottom, left.
struct SkinSlice {
    int top = 0, right = 0, bottom = 0, left = 0;
};

struct SkinBackgroundImage {
    SkinImage image;
    SkinSlice slice;
    double opacity = 1.0;
};

struct SkinHighlightImage {
    SkinImage image;
    SkinSlice slice;
};

// Left of the preedit line; the preedit text moves right by width + gap.
struct SkinPreeditIcon {
    SkinImage image;
    double width = 0, height = 0;  // DIP, both set (from the image when not given)
    double gap = 6;
};

struct SkinShadow {
    SkinColor color{0, 0, 0, 64};
    double blur = 8;  // DIP, 0..32
    double offset_x = 0, offset_y = 2;
};

// A point of the box (anchor) or of the image (pivot).
enum class SkinPoint {
    kTopLeft, kTop, kTopRight,
    kLeft, kCenter, kRight,
    kBottomLeft, kBottom, kBottomRight,
};

// 0, 0.5 or 1: where the point is across and down.
double skin_point_x(SkinPoint point);
double skin_point_y(SkinPoint point);

enum class SkinDecorationLayer { kBack, kTop };

// A picture around the box: the image's `pivot` point is put on the box's `anchor` point, then
// moved by `offset`.
struct SkinDecoration {
    std::string id;
    SkinImage image;
    double width = 0, height = 0;  // DIP as drawn, both set
    SkinPoint anchor = SkinPoint::kTopRight;
    SkinPoint pivot = SkinPoint::kBottomRight;
    double offset_x = 0, offset_y = 0;
    SkinDecorationLayer layer = SkinDecorationLayer::kTop;
    double opacity = 1.0;
    bool horizontal = true, vertical = true;       // candidate layouts it is shown with
    bool below_caret = true, above_caret = true;   // window placements it is shown with
    bool hide_on_caret_overlap = true;             // "caret_overlap": "hide" or "keep"
};

// Everything about the candidate window for one appearance and one layout, already merged.
struct SkinCandidate {
    std::string font_family;  // as written
    std::vector<std::string> font_fallback;
    std::string font;  // the first installed of them; empty: the user's font
    SkinColors colors;
    SkinGeometry geometry;
    std::optional<SkinBackgroundImage> background_image;
    std::optional<SkinHighlightImage> highlight_image;
    std::optional<SkinPreeditIcon> preedit_icon;
    std::optional<SkinShadow> shadow;
    std::vector<SkinDecoration> decorations;  // those for this layout, in file order
    // Issue #69: "expanded": {"cell_min_width": n}, the narrowest cell (DIP) of the expanded
    // candidate panel (LayoutConfig::expanded_cell_min_width). Only the horizontal layout has the
    // panel, so a skin writes it under layouts.horizontal. Empty: the user's value (0: by font).
    std::optional<int> expanded_cell_min_width;

    // The box itself needs per-pixel alpha (a layered window, grayscale text).
    bool needs_layered_box() const {
        return background_image.has_value() ||
               (colors.background && colors.background->a < 255);
    }
};

struct SkinPackage {
    std::string id;
    std::string folder;  // absolute, UTF-8, with a trailing '\'
    std::string name, name_en, version, author, description, license;
    // The built-in theme (data/themes.json: moon_light or moon_dark) the colors the skin does not
    // give come from. The input box's mode (Config::theme) is set to it when the skin is chosen.
    std::string base = "moon_light";
    // User 2026-12-09: "glass": true puts the box on the Windows backdrop (acrylic) like the
    // built-in themes; the skin's own colours, geometry and pictures stay (the background colour
    // is the tint over it). Off: the skin looks as it always has.
    bool glass = false;
    SkinCandidate horizontal, vertical;
    // Names every image of the skin with its size and time ("" without images, or with
    // images_disabled): the content of the crash guard's marker.
    std::string image_signature;
    // The crash guard took the images, decorations and shadow out: colors and geometry only.
    bool images_disabled = false;
    // skin.json, then each image once.
    std::vector<SkinFile> files;

    const SkinCandidate& candidate(const std::string& layout) const {
        return layout == "vertical" ? vertical : horizontal;
    }
};

struct SkinDiagnostic {
    bool error = false;   // an error: the skin is not used
    std::string pointer;  // JSON pointer into skin.json ("" = the whole file or folder)
    std::string zh, en;
};

struct SkinLoadResult {
    // Set when there is no error. A skin is one look (no light/dark variants).
    std::shared_ptr<const SkinPackage> package;
    std::vector<SkinDiagnostic> diagnostics;

    bool ok() const { return package != nullptr; }
};

struct SkinLoadOptions {
    // Whether a font family is installed; empty: ask Windows.
    std::function<bool(const std::string& family)> font_installed;
    // Read every picture completely (check_skin_image) instead of only its header, so that a
    // cut-off or damaged file is an error. Off by default: the loader of the running input method
    // decodes the pictures itself (zhiyi-skin and the import turn it on).
    bool verify_images = false;
};

// Whether the bytes of a PNG or JPEG file are a complete picture. PNG: the size says how many bytes
// of pixels there must be, every critical chunk has its checksum, and the zlib stream of the pixel
// data inflates to exactly that many bytes with a correct checksum. JPEG: the segments and scans
// are whole and the file ends with the end-of-image marker (the entropy-coded data itself is not
// decoded). Pictures are never read with this unless a caller asks (it inflates the whole picture).
struct SkinImageCheck {
    bool ok = true;
    std::string zh, en;  // what is wrong, when not ok
};
SkinImageCheck check_skin_image(const unsigned char* bytes, std::size_t size, bool jpeg);

// The folders skins are looked for in (UTF-8, with a trailing '\'); the user's comes first.
struct SkinRoots {
    std::string user;     // <user data>\skins
    std::string builtin;  // <data>\skins
};
SkinRoots default_skin_roots();

// ^[a-z0-9][a-z0-9._-]{0,63}$ (and not a Windows device name, no trailing '.').
bool valid_skin_id(const std::string& id);

// The folder of skin `id`, with a trailing '\'; empty when neither root has it.
std::string find_skin_folder(const SkinRoots& roots, const std::string& id);

// Loads and validates the skin in `folder` (any folder; its name is the id). Never throws.
SkinLoadResult load_skin_folder(const std::string& folder, const SkinLoadOptions& options = {});
// The same for a skin whose files are not in a folder here (the TSF modules get them from the
// server): `read` gives the bytes of a file by its path in the skin, false when there is none. Every
// image is checked completely. `name` tells this version of the skin from others in the caches of
// decoded images.
using SkinFileReader = std::function<bool(const std::string& path, std::string* bytes)>;
SkinLoadResult load_skin_files(const std::string& id, const std::string& name, const SkinFileReader& read);

// Names this version of the skin's files, by their sizes and times: changes when one of them does.
std::string skin_files_version(const SkinPackage& package);
// `count` bytes of the file from `offset` on, only while it still is the one the package was loaded
// from (size and time).
bool read_skin_file(const SkinFile& file, std::uint64_t offset, std::size_t count, std::string* bytes);

// The same for the skin `id` of the roots.
SkinLoadResult load_skin(const SkinRoots& roots, const std::string& id,
                         const SkinLoadOptions& options = {});

// The ids with a skin.json in the roots, sorted (a user's skin hides a built-in one).
std::vector<std::string> list_skin_ids(const SkinRoots& roots);

// The keys the parser knows, by object ("root", "candidate", "colors", ...). The JSON Schema
// lists the same ones.
const std::map<std::string, std::vector<std::string>>& skin_key_table();

// Writes `contents` to `path` (UTF-8) through a temporary file and a rename, so a reader (the
// server) never sees half of it. False when it cannot.
bool write_file_atomically(const std::string& path, const std::string& contents);

// skin_status.json: what the server made of the skin it was asked to use.
struct SkinStatus {
    std::string id;
    bool ok = false;  // the files loaded without errors and are in use
    bool using_last_good = false;  // broken now: the version loaded before stays in use
    bool images_disabled = false;  // the crash guard
    std::string time;              // local, "2026-12-05T14:30:05"
    std::vector<SkinDiagnostic> errors, warnings;
};
std::string skin_status_json(const SkinStatus& status);
bool parse_skin_status_json(const std::string& json_text, SkinStatus* status);
// Written to a temporary file and renamed.
bool write_skin_status(const std::string& path, const SkinStatus& status);
bool read_skin_status(const std::string& path, SkinStatus* status);

// The crash guard's marker file; its content is a SkinPackage::image_signature.
std::string read_skin_loading_marker(const std::string& path);  // "" when absent
bool write_skin_loading_marker(const std::string& path, const std::string& signature);
void remove_skin_loading_marker(const std::string& path);

}  // namespace cxxime

#endif  // CXXIME_SKIN_PACKAGE_H_
