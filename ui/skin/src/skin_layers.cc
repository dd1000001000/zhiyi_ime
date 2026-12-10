// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "skin_layers.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "skin_images.h"

namespace cxxime {
namespace skin {
namespace {

constexpr std::size_t kScaledEntries = 24;
constexpr std::size_t kScaledBytes = 96 * 1024 * 1024;  // the newest stays whatever its size

void add_to_bounds(RECT* bounds, const RECT& rect, const RECT& monitor) {
    RECT visible = {};
    if (!IntersectRect(&visible, &rect, &monitor)) return;
    if (IsRectEmpty(bounds)) {
        *bounds = visible;
    } else {
        const RECT before = *bounds;
        UnionRect(bounds, &before, &visible);
    }
}

// One pixel of the shadow, `alpha` of its color, over what the target has there.
void shade(SkinBitmap* target, const RECT& bounds, LONG x, LONG y, const SkinColor& color,
           int alpha) {
    std::uint8_t* to = target->pixel(x - bounds.left, y - bounds.top);
    const std::uint8_t channels[3] = {color.b, color.g, color.r};
    for (int c = 0; c < 3; ++c) {
        to[c] = static_cast<std::uint8_t>((channels[c] * alpha + to[c] * (255 - alpha) + 127) / 255);
    }
    to[3] = static_cast<std::uint8_t>(alpha + (to[3] * (255 - alpha) + 127) / 255);
}

// The widths of three box blurs that together come close to a Gaussian of this sigma.
std::vector<int> box_blur_widths(double sigma) {
    constexpr int kPasses = 3;
    const double ideal = std::sqrt(12.0 * sigma * sigma / kPasses + 1.0);
    int lower = static_cast<int>(std::floor(ideal));
    if (lower % 2 == 0) --lower;
    lower = (std::max)(1, lower);
    const int upper = lower + 2;
    const double wanted = (12.0 * sigma * sigma - kPasses * lower * lower - 4.0 * kPasses * lower -
                           3.0 * kPasses) / (-4.0 * lower - 4.0);
    const int smaller = static_cast<int>(std::lround(wanted));
    std::vector<int> widths;
    for (int pass = 0; pass < kPasses; ++pass) widths.push_back(pass < smaller ? lower : upper);
    return widths;
}

// One box blur of `width` (odd) along rows (step 1) or columns (step = row length), zero outside.
void box_blur(std::vector<float>* values, int columns, int rows, int width, bool along_rows) {
    const int radius = width / 2;
    if (radius <= 0) return;
    const int lines = along_rows ? rows : columns;
    const int length = along_rows ? columns : rows;
    const std::size_t step = along_rows ? 1 : static_cast<std::size_t>(columns);
    std::vector<float> line(static_cast<std::size_t>(length));
    for (int index = 0; index < lines; ++index) {
        const std::size_t start = along_rows ? static_cast<std::size_t>(index) * columns
                                             : static_cast<std::size_t>(index);
        for (int i = 0; i < length; ++i) line[i] = (*values)[start + i * step];
        double sum = 0;
        for (int i = 0; i < (std::min)(radius, length); ++i) sum += line[i];
        for (int i = 0; i < length; ++i) {
            if (i + radius < length) sum += line[i + radius];
            if (i - radius - 1 >= 0) sum -= line[i - radius - 1];
            (*values)[start + i * step] = static_cast<float>(sum / width);
        }
    }
}

// How solid the box's picture is at a pixel for its shadow: half opaque or more is the box itself, as
// a translucent box without a picture is (it casts a full shadow and has none under it); less fades
// out, so see-through parts and a faint haze cast next to nothing.
float solid(const SkinBitmap& shape, int x, int y) {
    return (std::min)(1.0f, shape.pixel(x, y)[3] / 128.0f);
}

// The shadow of a box with a picture: its outline moved by the offset and blurred (three box blurs,
// close to the Gaussian of the rounded rectangle's shadow), nothing where the box covers.
void draw_shape_shadow(SkinBitmap* target, const RECT& bounds, const SkinShadow& shadow,
                       const RECT& box, const SkinBitmap& shape, float scale) {
    RECT area = skin_shadow_rect(shadow, box, scale);
    if (!IntersectRect(&area, &area, &bounds)) return;
    const int pad = static_cast<int>(std::ceil(shadow.blur * scale));
    const LONG offset_x = std::lround(shadow.offset_x * scale);
    const LONG offset_y = std::lround(shadow.offset_y * scale);
    const int columns = shape.width + 2 * pad, rows = shape.height + 2 * pad;
    std::vector<float> mask(static_cast<std::size_t>(columns) * rows, 0.0f);
    for (int y = 0; y < shape.height; ++y) {
        for (int x = 0; x < shape.width; ++x) {
            mask[static_cast<std::size_t>(y + pad) * columns + x + pad] = solid(shape, x, y);
        }
    }
    const double sigma = shadow.blur * scale / 2.0;
    if (sigma >= 0.5) {
        for (const int width : box_blur_widths(sigma)) {
            box_blur(&mask, columns, rows, width, true);
            box_blur(&mask, columns, rows, width, false);
        }
    }
    // The mask's top left corner on the screen.
    const LONG mask_left = box.left + offset_x - pad, mask_top = box.top + offset_y - pad;
    for (LONG y = area.top; y < area.bottom; ++y) {
        for (LONG x = area.left; x < area.right; ++x) {
            const LONG mx = x - mask_left, my = y - mask_top;
            if (mx < 0 || my < 0 || mx >= columns || my >= rows) continue;
            const double coverage = mask[static_cast<std::size_t>(my) * columns + mx];
            // Nothing under the box itself, so a translucent box does not turn darker.
            double outside = 1.0;
            if (x >= box.left && y >= box.top && x - box.left < shape.width &&
                y - box.top < shape.height) {
                outside = 1.0 - solid(shape, x - box.left, y - box.top);
            }
            const int alpha = static_cast<int>(shadow.color.a * coverage * outside + 0.5);
            if (alpha > 0) shade(target, bounds, x, y, shadow.color, (std::min)(alpha, 255));
        }
    }
}

// A soft rounded rectangle: the box's shape, moved by the offset and blurred. With a `shape` of
// the box's size (its picture), that outline instead.
void draw_shadow(SkinBitmap* target, const RECT& bounds, const SkinShadow& shadow,
                 const RECT& box, int corner_radius, float scale, const SkinBitmap* shape) {
    if (shadow.color.a == 0) return;
    if (shape && !shape->empty() && shape->width == box.right - box.left &&
        shape->height == box.bottom - box.top) {
        draw_shape_shadow(target, bounds, shadow, box, *shape, scale);
        return;
    }
    RECT area = skin_shadow_rect(shadow, box, scale);
    if (!IntersectRect(&area, &area, &bounds)) return;
    const double offset_x = std::lround(shadow.offset_x * scale);
    const double offset_y = std::lround(shadow.offset_y * scale);
    const double sigma = shadow.blur * scale / 2.0;
    for (LONG y = area.top; y < area.bottom; ++y) {
        for (LONG x = area.left; x < area.right; ++x) {
            const double px = x + 0.5, py = y + 0.5;
            // Nothing under the box itself, so a translucent box does not turn darker.
            const double outside =
                1.0 - rounded_coverage(px, py, box.left, box.top, box.right, box.bottom,
                                       corner_radius);
            if (outside <= 0) continue;
            const double distance = rounded_distance(
                px, py, box.left + offset_x, box.top + offset_y, box.right + offset_x,
                box.bottom + offset_y, corner_radius);
            const double coverage =
                sigma < 0.5 ? (std::max)(0.0, (std::min)(1.0, 0.5 - distance))
                            : 0.5 * std::erfc(distance / (sigma * 1.4142135623730951));
            const int alpha =
                static_cast<int>(shadow.color.a * coverage * outside + 0.5);
            if (alpha <= 0) continue;
            shade(target, bounds, x, y, shadow.color, alpha);
        }
    }
}

}  // namespace

std::shared_ptr<const SkinBitmap> ScaledImages::scaled(
    const std::shared_ptr<const SkinBitmap>& source, int width, int height) {
    if (!source) return nullptr;
    for (auto entry = entries_.begin(); entry != entries_.end(); ++entry) {
        if (entry->source == source && entry->width == width && entry->height == height) {
            entries_.splice(entries_.begin(), entries_, entry);
            return entries_.front().result;
        }
    }
    auto result = std::make_shared<SkinBitmap>(scale_image(*source, width, height));
    if (result->empty()) return nullptr;
    entries_.push_front({source, result, width, height});
    std::size_t bytes = 0;
    for (const Entry& entry : entries_) bytes += entry.result->pixels.size();
    while (entries_.size() > 1 && (entries_.size() > kScaledEntries || bytes > kScaledBytes)) {
        bytes -= entries_.back().result->pixels.size();
        entries_.pop_back();
    }
    return result;
}

SkinBitmap box_picture(const SkinBackgroundImage& background, const SkinBitmap& source,
                       const SkinColor& fill, int width, int height, int corner_radius,
                       float scale) {
    SkinBitmap image =
        nine_slice(source, background.slice, scale / background.image.scale, width, height);
    if (!image.empty() && background.opacity < 1.0) {
        // A faded picture lies on the box color.
        SkinBitmap faded = make_skin_bitmap(width, height, fill);
        composite_skin_bitmap(&faded, image, 0, 0, background.opacity);
        image = std::move(faded);
    }
    mask_rounded(&image, corner_radius);
    return image;
}

SkinBitmap box_shape(const SkinCandidate& look, int width, int height, int corner_radius,
                     float scale) {
    if (!look.background_image || width <= 0 || height <= 0) return {};
    const auto source = decoded_image(look.background_image->image);
    if (!source) return {};
    // Only the alpha counts: the fill's is the box color's (the theme's colors are opaque).
    const SkinColor fill = look.colors.background ? *look.colors.background
                                                  : SkinColor{0, 0, 0, 255};
    return box_picture(*look.background_image, *source, fill, width, height, corner_radius,
                       scale);
}

RECT layer_bounds(const SkinCandidate& look,
                  const std::vector<SkinDecorationPlacement>& placements,
                  SkinDecorationLayer layer, const RECT& box, float scale, const RECT& monitor) {
    RECT bounds = {};
    if (layer == SkinDecorationLayer::kBack && look.shadow && look.shadow->color.a > 0) {
        add_to_bounds(&bounds, skin_shadow_rect(*look.shadow, box, scale), monitor);
    }
    for (const SkinDecorationPlacement& placement : placements) {
        const SkinDecoration& decoration = look.decorations[placement.index];
        if (placement.shown() && decoration.layer == layer && decoration.opacity > 0) {
            add_to_bounds(&bounds, placement.visible, monitor);
        }
    }
    return bounds;
}

SkinBitmap compose_layer(const SkinCandidate& look,
                         const std::vector<SkinDecorationPlacement>& placements,
                         SkinDecorationLayer layer, const RECT& bounds, const RECT& box,
                         int corner_radius, float scale, ScaledImages* cache) {
    SkinBitmap result =
        make_skin_bitmap(bounds.right - bounds.left, bounds.bottom - bounds.top);
    if (result.empty()) return result;
    for (const SkinDecorationPlacement& placement : placements) {
        const SkinDecoration& decoration = look.decorations[placement.index];
        if (!placement.shown() || decoration.layer != layer) continue;
        const auto picture = cache->scaled(decoded_image(decoration.image),
                                           placement.rect.right - placement.rect.left,
                                           placement.rect.bottom - placement.rect.top);
        // The bounds are inside the monitor, so cutting to them cuts to the monitor too.
        if (picture) {
            composite_skin_bitmap(&result, *picture, placement.rect.left - bounds.left,
                                  placement.rect.top - bounds.top, decoration.opacity);
        }
    }
    // The box casts its shadow onto what is behind it, in the outline of its picture if it has
    // one.
    if (layer == SkinDecorationLayer::kBack && look.shadow && look.shadow->color.a > 0) {
        const SkinBitmap shape = box_shape(look, box.right - box.left, box.bottom - box.top,
                                           corner_radius, scale);
        draw_shadow(&result, bounds, *look.shadow, box, corner_radius, scale,
                    shape.empty() ? nullptr : &shape);
    }
    return result;
}

bool Surface::reset(int width, int height) {
    if (width <= 0 || height <= 0) return false;
    if (width == width_ && height == height_ && bits_) {
        std::memset(bits_, 0, static_cast<std::size_t>(width) * height * 4);
        return true;
    }
    release();
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    dc_ = CreateCompatibleDC(nullptr);
    if (dc_) bitmap_ = CreateDIBSection(dc_, &info, DIB_RGB_COLORS, &bits_, nullptr, 0);
    if (!bitmap_ || !bits_) {
        release();
        return false;
    }
    previous_ = SelectObject(dc_, bitmap_);
    width_ = width;
    height_ = height;
    std::memset(bits_, 0, static_cast<std::size_t>(width) * height * 4);
    return true;
}

void Surface::release() {
    if (dc_ && previous_) SelectObject(dc_, previous_);
    if (bitmap_) DeleteObject(bitmap_);
    if (dc_) DeleteDC(dc_);
    dc_ = nullptr;
    bitmap_ = nullptr;
    previous_ = nullptr;
    bits_ = nullptr;
    width_ = height_ = 0;
}

void Surface::copy_from(const SkinBitmap& bitmap) {
    if (bitmap.width != width_ || bitmap.height != height_ || !bits_) return;
    GdiFlush();
    std::memcpy(bits_, bitmap.pixels.data(), bitmap.pixels.size());
}

SkinBitmap Surface::to_bitmap() const {
    SkinBitmap bitmap = make_skin_bitmap(width_, height_);
    if (!bitmap.empty() && bits_) {
        GdiFlush();
        std::memcpy(bitmap.pixels.data(), bits_, bitmap.pixels.size());
    }
    return bitmap;
}

bool Surface::present(HWND window, const POINT* position) const {
    if (!dc_) return false;
    GdiFlush();
    SIZE size = {width_, height_};
    POINT source = {0, 0};
    POINT destination = position ? *position : POINT{};
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    return UpdateLayeredWindow(window, nullptr, position ? &destination : nullptr, &size, dc_,
                               &source, 0, &blend, ULW_ALPHA) != FALSE;
}

void make_opaque(SkinBitmap* bitmap, int corner_radius) {
    if (!bitmap) return;
    for (std::size_t i = 3; i < bitmap->pixels.size(); i += 4) bitmap->pixels[i] = 255;
    mask_rounded(bitmap, corner_radius);
}

}  // namespace skin
}  // namespace cxxime
