// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Decoded skin images (cached by file, size and write time) and the pixel operations on them.
#ifndef CXXIME_UI_SKIN_IMAGES_H_
#define CXXIME_UI_SKIN_IMAGES_H_

#include <memory>
#include <string>

#include <windows.h>

#include <cxxime/skin_draw.h>

namespace cxxime {
namespace skin {

// The image's pixels at its own size; null when it cannot be decoded, or is no longer the file
// the package describes and was not cached.
std::shared_ptr<const SkinBitmap> decoded_image(const SkinImage& image);
// Entries not used since the generation before the new one are dropped.
void begin_image_generation();

// The crash guard around drawing on screen: `part` of the package with these images, at this
// scale, for the first time. True: the marker was written (only for packages prepared with a
// marker path); give the same arguments to end_first_draw. `drawn` false: guarded again.
bool begin_first_draw(const std::string& signature, int part, float scale);
void end_first_draw(const std::string& signature, int part, float scale, bool drawn);

// `part` of `source` resampled to width x height (WIC); empty on failure.
SkinBitmap scale_image(const SkinBitmap& source, const RECT& part, int width, int height);
SkinBitmap scale_image(const SkinBitmap& source, int width, int height);
// Nine-slice: the corners keep their shape, the edges and the middle stretch. `factor` is
// physical pixels per source pixel.
SkinBitmap nine_slice(const SkinBitmap& source, const SkinSlice& slice, double factor, int width,
                      int height);

// The signed distance from the point to a rounded rectangle's edge (negative inside).
double rounded_distance(double x, double y, double left, double top, double right,
                        double bottom, double radius);
// How much of the pixel whose center is (x, y) the rounded rectangle covers (0..1).
double rounded_coverage(double x, double y, double left, double top, double right,
                        double bottom, double radius);
// Cuts the bitmap's corners to the radius.
void mask_rounded(SkinBitmap* bitmap, int radius);

}  // namespace skin
}  // namespace cxxime

#endif  // CXXIME_UI_SKIN_IMAGES_H_
