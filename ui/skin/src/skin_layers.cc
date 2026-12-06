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

// A soft rounded rectangle: the box's shape, moved by the offset and blurred.
void draw_shadow(SkinBitmap* target, const RECT& bounds, const SkinShadow& shadow,
                 const RECT& box, int corner_radius, float scale) {
    if (shadow.color.a == 0) return;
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
            std::uint8_t* to = target->pixel(x - bounds.left, y - bounds.top);
            const std::uint8_t color[3] = {shadow.color.b, shadow.color.g, shadow.color.r};
            for (int c = 0; c < 3; ++c) {
                to[c] = static_cast<std::uint8_t>(
                    (color[c] * alpha + to[c] * (255 - alpha) + 127) / 255);
            }
            to[3] = static_cast<std::uint8_t>(alpha + (to[3] * (255 - alpha) + 127) / 255);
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
    // The box casts its shadow onto what is behind it.
    if (layer == SkinDecorationLayer::kBack && look.shadow) {
        draw_shadow(&result, bounds, *look.shadow, box, corner_radius, scale);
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
