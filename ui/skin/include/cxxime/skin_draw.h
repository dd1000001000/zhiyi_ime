// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Skin drawing (library cxxime-ui-skin): the painter of candidate windows, the decoded images and
// plain pixel buffers. It decodes images, through WIC as a COM object: a program that shows no skin
// loads no image codec.
#ifndef CXXIME_SKIN_DRAW_H_
#define CXXIME_SKIN_DRAW_H_

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <cxxime/skin_package.h>
#include <cxxime/skin_painter.h>

namespace cxxime {

// Premultiplied BGRA pixels, rows from the top, no padding.
struct SkinBitmap {
    int width = 0, height = 0;
    std::vector<std::uint8_t> pixels;

    bool empty() const { return pixels.empty(); }
    const std::uint8_t* pixel(int x, int y) const {
        return pixels.data() + (static_cast<std::size_t>(y) * width + x) * 4;
    }
    std::uint8_t* pixel(int x, int y) {
        return pixels.data() + (static_cast<std::size_t>(y) * width + x) * 4;
    }
};

SkinBitmap make_skin_bitmap(int width, int height, const SkinColor& color = {0, 0, 0, 0});
// `source` over `destination` with its top left corner at (x, y); what falls outside is cut.
void composite_skin_bitmap(SkinBitmap* destination, const SkinBitmap& source, int x, int y,
                           double opacity = 1.0);
bool save_skin_png(const SkinBitmap& bitmap, const std::wstring& path);

// The most a painter keeps of pictures scaled to the screen.
constexpr std::size_t kDefaultScaledBytes = 96 * 1024 * 1024;

// Makes create_skin_painter() (candidate windows) return this library's painter.
void install_skin_painter(std::size_t scaled_bytes = kDefaultScaledBytes);
std::unique_ptr<SkinPainter> make_skin_painter();
// For a DLL that is unloaded: the class of the windows around the box, once they are gone.
void unregister_skin_window_class();

// Decodes the package's images into the cache and draws each once, so that no key press waits
// for it; call it off the UI thread when a package arrives. With a marker path, the crash
// guard's marker (skin_package.h) holds the package's image_signature while this runs for the
// first time, and the painter holds it there again while it first draws the package on screen.
// False: an image cannot be drawn (`error` names it); the rest still is.
bool prepare_skin_images(const SkinPackage& package, const std::string& marker_path,
                         std::string* error = nullptr);

// The package's image files that cannot be decoded (the parser reads only their headers), each
// once, as paths inside the skin.
std::vector<std::string> undecodable_skin_images(const SkinPackage& package);

// Forgets the decoded images, when no skin is in use any more.
void release_skin_images();

// How many image files were decoded in this process (the cache's effect, for tests).
std::size_t skin_image_decode_count();

}  // namespace cxxime

#endif  // CXXIME_SKIN_DRAW_H_
