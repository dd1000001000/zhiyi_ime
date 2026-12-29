// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What the windows around the box (and the preview) show: the pixels behind it (decorations of
// the "back" layer and the shadow) and above it ("top" decorations); a 32-bit surface to put
// pixels into a window.
#ifndef CXXIME_UI_SKIN_LAYERS_H_
#define CXXIME_UI_SKIN_LAYERS_H_

#include <cstddef>
#include <list>
#include <memory>
#include <vector>

#include <windows.h>

#include <cxxime/skin_draw.h>
#include <cxxime/skin_placement.h>

namespace cxxime {
namespace skin {

// The last resampled pictures, so a key press that changes nothing about them costs nothing.
class ScaledImages {
public:
    // More than `max_bytes` of pictures: the oldest go (the newest stays whatever its size).
    explicit ScaledImages(std::size_t max_bytes = kDefaultScaledBytes) : max_bytes_(max_bytes) {}
    // `source` resampled to width x height; null on failure.
    std::shared_ptr<const SkinBitmap> scaled(const std::shared_ptr<const SkinBitmap>& source,
                                             int width, int height);
    void clear() { entries_.clear(); }

private:
    struct Entry {
        std::shared_ptr<const SkinBitmap> source, result;
        int width = 0, height = 0;
    };
    std::list<Entry> entries_;  // most recently used first
    std::size_t max_bytes_;
};

// The box's background picture as the box shows it: nine-sliced to width x height, laid on `fill`
// when it is faded (opacity below 1), its corners cut to the radius. Empty on failure.
SkinBitmap box_picture(const SkinBackgroundImage& background, const SkinBitmap& source,
                       const SkinColor& fill, int width, int height, int corner_radius,
                       float scale);
// The box's outline for its shadow: the background picture as box_picture draws it (only its
// alpha counts). Empty when the box has no picture, or it cannot be decoded: the box is then its
// rounded rectangle.
SkinBitmap box_shape(const SkinCandidate& look, int width, int height, int corner_radius,
                     float scale);

// The part of the screen a layer needs, cut to the monitor's work area (`monitor`, so never over
// the taskbar); empty: the layer shows nothing.
RECT layer_bounds(const SkinCandidate& look,
                  const std::vector<SkinDecorationPlacement>& placements,
                  SkinDecorationLayer layer, const RECT& box, float scale, const RECT& monitor);
// The layer's pixels for those bounds. The shadow (back layer) follows the box's outline
// (box_shape: where the picture is at least half opaque, else the rounded rectangle) and is
// cut out where the box is.
SkinBitmap compose_layer(const SkinCandidate& look,
                         const std::vector<SkinDecorationPlacement>& placements,
                         SkinDecorationLayer layer, const RECT& bounds, const RECT& box,
                         int corner_radius, float scale, ScaledImages* cache);

// A top-down 32-bit DIB selected into a memory DC.
class Surface {
public:
    Surface() = default;
    ~Surface() { release(); }
    Surface(const Surface&) = delete;
    Surface& operator=(const Surface&) = delete;

    // A cleared surface of this size; false: it cannot be made.
    bool reset(int width, int height);
    HDC dc() const { return dc_; }
    int width() const { return width_; }
    int height() const { return height_; }
    std::uint8_t* pixels() const { return static_cast<std::uint8_t*>(bits_); }
    void copy_from(const SkinBitmap& bitmap);
    SkinBitmap to_bitmap() const;
    // UpdateLayeredWindow with the surface's per-pixel alpha; position null: stays.
    bool present(HWND window, const POINT* position) const;

private:
    void release();

    HDC dc_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ previous_ = nullptr;
    void* bits_ = nullptr;
    int width_ = 0, height_ = 0;
};

// After drawing without alpha (GDI): the rounded shape becomes opaque, the rest clear.
void make_opaque(SkinBitmap* bitmap, int corner_radius);

}  // namespace skin
}  // namespace cxxime

#endif  // CXXIME_UI_SKIN_LAYERS_H_
