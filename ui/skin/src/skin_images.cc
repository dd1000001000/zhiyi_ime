// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "skin_images.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

#include <objbase.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <cxxime/skin_package.h>
#include <cxxime/skin_placement.h>

namespace cxxime {
namespace {

using Microsoft::WRL::ComPtr;

// WIC needs COM on the calling thread; a thread that already chose its apartment keeps it.
class ComScope {
public:
    ComScope() : result_(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
    ~ComScope() {
        if (SUCCEEDED(result_)) CoUninitialize();
    }
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;

private:
    HRESULT result_;
};

ComPtr<IWICImagingFactory> imaging_factory() {
    ComPtr<IWICImagingFactory> factory;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                     IID_PPV_ARGS(&factory));
    return factory;
}

// `part` of the source resampled to width x height; `factory` is made when first needed, so the
// pieces of one picture share it (the caller holds a ComScope around its lifetime).
SkinBitmap resample(const SkinBitmap& source, const RECT& part, int width, int height,
                    ComPtr<IWICImagingFactory>* factory) {
    const int part_width = part.right - part.left;
    const int part_height = part.bottom - part.top;
    if (part.left < 0 || part.top < 0 || part.right > source.width ||
        part.bottom > source.height || part_width <= 0 || part_height <= 0 || width <= 0 ||
        height <= 0) {
        return {};
    }
    SkinBitmap cut = make_skin_bitmap(part_width, part_height);
    if (cut.empty()) return {};
    for (int y = 0; y < part_height; ++y) {
        std::memcpy(cut.pixel(0, y), source.pixel(part.left, part.top + y),
                    static_cast<std::size_t>(part_width) * 4);
    }
    if (width == part_width && height == part_height) return cut;
    if (!*factory) *factory = imaging_factory();
    ComPtr<IWICBitmap> bitmap;
    ComPtr<IWICBitmapScaler> scaler;
    SkinBitmap result = make_skin_bitmap(width, height);
    if (!*factory || result.empty() ||
        FAILED((*factory)->CreateBitmapFromMemory(
            part_width, part_height, GUID_WICPixelFormat32bppPBGRA, part_width * 4,
            static_cast<UINT>(cut.pixels.size()), cut.pixels.data(), &bitmap)) ||
        FAILED((*factory)->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(bitmap.Get(), width, height, WICBitmapInterpolationModeFant)) ||
        FAILED(scaler->CopyPixels(nullptr, width * 4, static_cast<UINT>(result.pixels.size()),
                                  result.pixels.data()))) {
        return {};
    }
    return result;
}

// The file as the package described it (never more than the limit), or nothing.
std::vector<std::uint8_t> read_image_file(const SkinImage& image) {
    std::vector<std::uint8_t> bytes;
    if (image.file_size == 0 || image.file_size > kSkinMaxImageBytes) return bytes;
    if (image.bytes) {
        if (image.bytes->size() == image.file_size) bytes.assign(image.bytes->begin(), image.bytes->end());
        return bytes;
    }
    HANDLE file = CreateFileW(image.file.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file == INVALID_HANDLE_VALUE) return bytes;
    BY_HANDLE_FILE_INFORMATION info = {};
    if (GetFileInformationByHandle(file, &info) &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) &&
        ((static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow) ==
            image.file_size &&
        ((static_cast<std::uint64_t>(info.ftLastWriteTime.dwHighDateTime) << 32) |
         info.ftLastWriteTime.dwLowDateTime) == image.write_time) {
        bytes.resize(static_cast<std::size_t>(image.file_size));
        DWORD read = 0;
        if (!ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr) ||
            read != bytes.size()) {
            bytes.clear();
        }
    }
    CloseHandle(file);
    return bytes;
}

// The stored pixels turned upright by the EXIF orientation (1..8): 2 mirrored, 3 turned half
// round, 4 flipped, 5 transposed, 6 turned a quarter clockwise, 7 transversed, 8 turned a quarter
// counter-clockwise.
SkinBitmap oriented(const SkinBitmap& stored, int orientation) {
    if (orientation < 2 || orientation > 8) return stored;
    const int w = stored.width, h = stored.height;
    const bool turned = orientation >= 5;
    SkinBitmap result = make_skin_bitmap(turned ? h : w, turned ? w : h);
    if (result.empty()) return result;
    for (int y = 0; y < result.height; ++y) {
        for (int x = 0; x < result.width; ++x) {
            int sx = x, sy = y;
            switch (orientation) {
            case 2: sx = w - 1 - x; break;
            case 3: sx = w - 1 - x; sy = h - 1 - y; break;
            case 4: sy = h - 1 - y; break;
            case 5: sx = y; sy = x; break;
            case 6: sx = y; sy = h - 1 - x; break;
            case 7: sx = w - 1 - y; sy = h - 1 - x; break;
            case 8: sx = w - 1 - y; sy = x; break;
            }
            std::memcpy(result.pixel(x, y), stored.pixel(sx, sy), 4);
        }
    }
    return result;
}

std::shared_ptr<const SkinBitmap> decode(const SkinImage& image) {
    static const std::uint8_t kPng[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    static const std::uint8_t kJpeg[3] = {0xFF, 0xD8, 0xFF};
    std::vector<std::uint8_t> bytes = read_image_file(image);
    if (bytes.size() < sizeof(kPng) ||
        std::memcmp(bytes.data(), image.jpeg ? kJpeg : kPng,
                    image.jpeg ? sizeof(kJpeg) : sizeof(kPng)) != 0) {
        return nullptr;
    }
    // WIC is lenient: it draws a cut-off or damaged picture as far as it got and says nothing. The
    // whole file is checked first (checksums, the complete pixel data), so that such a file is
    // "cannot be decoded" here, in validate and in the loader.
    if (!check_skin_image(bytes.data(), bytes.size(), image.jpeg).ok) return nullptr;
    const ComScope com;
    const ComPtr<IWICImagingFactory> factory = imaging_factory();
    if (!factory) return nullptr;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    // The built-in codec of the sniffed format only, never whatever a file name would pick.
    if (FAILED(factory->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(bytes.data(), static_cast<DWORD>(bytes.size()))) ||
        FAILED(factory->CreateDecoder(image.jpeg ? GUID_ContainerFormatJpeg
                                                 : GUID_ContainerFormatPng,
                                      &GUID_VendorMicrosoft, &decoder)) ||
        FAILED(decoder->Initialize(stream.Get(), WICDecodeMetadataCacheOnDemand)) ||
        FAILED(decoder->GetFrame(0, &frame))) {
        return nullptr;
    }
    // The package gives the size as shown; the frame has the stored one.
    const bool turned = image.orientation >= 5 && image.orientation <= 8;
    const int stored_width = turned ? image.height : image.width;
    const int stored_height = turned ? image.width : image.height;
    UINT width = 0, height = 0;
    if (FAILED(frame->GetSize(&width, &height)) || width == 0 || height == 0 ||
        width > static_cast<UINT>(kSkinMaxImageSide) ||
        height > static_cast<UINT>(kSkinMaxImageSide) ||
        static_cast<int>(width) != stored_width || static_cast<int>(height) != stored_height) {
        return nullptr;
    }
    // Premultiplied before any resampling, or transparent edges turn dark.
    if (FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA,
                                     WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom))) {
        return nullptr;
    }
    auto bitmap = std::make_shared<SkinBitmap>(
        make_skin_bitmap(static_cast<int>(width), static_cast<int>(height)));
    if (bitmap->empty() ||
        FAILED(converter->CopyPixels(nullptr, width * 4,
                                     static_cast<UINT>(bitmap->pixels.size()),
                                     bitmap->pixels.data()))) {
        return nullptr;
    }
    if (image.orientation >= 2 && image.orientation <= 8) {
        auto upright = std::make_shared<SkinBitmap>(oriented(*bitmap, image.orientation));
        if (upright->empty()) return nullptr;
        return upright;
    }
    return bitmap;
}

using ImageKey = std::tuple<std::wstring, std::uint64_t, std::uint64_t>;

struct CachedImage {
    std::shared_ptr<const SkinBitmap> bitmap;  // null: it could not be decoded
    std::uint64_t generation = 0;
};

struct ImageCache {
    std::mutex mutex;
    std::map<ImageKey, CachedImage> images;
    std::uint64_t generation = 0;
};

ImageCache& image_cache() {
    static ImageCache cache;
    return cache;
}

std::atomic<std::size_t> g_decodes{0};

// The crash guard's marker (skin_package.h): in the file only while something runs that may take
// the process down, so that a process that is ended at any other time leaves none behind.
struct CrashGuard {
    std::mutex mutex;
    std::vector<std::string> active;  // the signatures being decoded or drawn
    std::string leftover;             // what an earlier run left in the file
    std::set<std::string> verified;   // signatures that prepare_skin_images got through
    std::map<std::string, std::string> markers;      // signature -> marker path, once prepared
    std::set<std::tuple<std::string, int, int>> drawn;  // signature, part, scale per mille
};

CrashGuard& crash_guard() {
    static CrashGuard guard;
    return guard;
}

// Both with the guard's mutex held.
void enter_marker(CrashGuard& guard, const std::string& path, const std::string& signature) {
    if (guard.active.empty()) guard.leftover = read_skin_loading_marker(path);
    guard.active.push_back(signature);
    write_skin_loading_marker(path, signature);
}

void leave_marker(CrashGuard& guard, const std::string& path, const std::string& signature) {
    const auto found = std::find(guard.active.begin(), guard.active.end(), signature);
    if (found != guard.active.end()) guard.active.erase(found);
    // A marker an earlier run left for other images stays.
    if (!guard.active.empty()) {
        write_skin_loading_marker(path, guard.active.back());
    } else if (!guard.leftover.empty() && guard.leftover != signature) {
        write_skin_loading_marker(path, guard.leftover);
    } else {
        remove_skin_loading_marker(path);
    }
}

// The marker for as long as this lives (an exception is not a crash).
class MarkerScope {
public:
    MarkerScope(const std::string& path, const std::string& signature)
        : path_(path), signature_(signature) {
        CrashGuard& guard = crash_guard();
        const std::lock_guard<std::mutex> lock(guard.mutex);
        enter_marker(guard, path_, signature_);
    }
    ~MarkerScope() {
        CrashGuard& guard = crash_guard();
        const std::lock_guard<std::mutex> lock(guard.mutex);
        leave_marker(guard, path_, signature_);
    }
    MarkerScope(const MarkerScope&) = delete;
    MarkerScope& operator=(const MarkerScope&) = delete;

private:
    const std::string path_, signature_;
};

}  // namespace

std::size_t skin_image_decode_count() { return g_decodes.load(); }

namespace skin {

std::shared_ptr<const SkinBitmap> decoded_image(const SkinImage& image) {
    ImageCache& cache = image_cache();
    const ImageKey key{image.file, image.file_size, image.write_time};
    {
        const std::lock_guard<std::mutex> lock(cache.mutex);
        const auto found = cache.images.find(key);
        if (found != cache.images.end()) {
            found->second.generation = cache.generation;
            return found->second.bitmap;
        }
    }
    // Decoded outside the lock, so a window never waits for another thread's image.
    std::shared_ptr<const SkinBitmap> bitmap;
    try {
        bitmap = decode(image);
    } catch (const std::exception&) {  // out of memory: not remembered, tried again
        return nullptr;
    }
    if (bitmap) ++g_decodes;
    const std::lock_guard<std::mutex> lock(cache.mutex);
    CachedImage& entry = cache.images[key];
    if (!entry.bitmap) entry.bitmap = bitmap;
    entry.generation = cache.generation;
    return entry.bitmap;
}

void begin_image_generation() {
    ImageCache& cache = image_cache();
    const std::lock_guard<std::mutex> lock(cache.mutex);
    ++cache.generation;
    for (auto entry = cache.images.begin(); entry != cache.images.end();) {
        if (entry->second.generation + 1 < cache.generation) {
            entry = cache.images.erase(entry);
        } else {
            ++entry;
        }
    }
}

bool begin_first_draw(const std::string& signature, int part, float scale) {
    if (signature.empty()) return false;
    const int per_mille = static_cast<int>(std::lround(scale * 1000));
    CrashGuard& guard = crash_guard();
    const std::lock_guard<std::mutex> lock(guard.mutex);
    const auto marker = guard.markers.find(signature);
    if (marker == guard.markers.end() || guard.drawn.count({signature, part, per_mille})) {
        return false;
    }
    enter_marker(guard, marker->second, signature);
    return true;
}

void end_first_draw(const std::string& signature, int part, float scale, bool drawn) {
    CrashGuard& guard = crash_guard();
    const std::lock_guard<std::mutex> lock(guard.mutex);
    const auto marker = guard.markers.find(signature);
    if (marker == guard.markers.end()) return;
    leave_marker(guard, marker->second, signature);
    if (drawn) guard.drawn.insert({signature, part, static_cast<int>(std::lround(scale * 1000))});
}

SkinBitmap scale_image(const SkinBitmap& source, const RECT& part, int width, int height) {
    const ComScope com;
    ComPtr<IWICImagingFactory> factory;
    return resample(source, part, width, height, &factory);
}

SkinBitmap scale_image(const SkinBitmap& source, int width, int height) {
    return scale_image(source, RECT{0, 0, source.width, source.height}, width, height);
}

SkinBitmap nine_slice(const SkinBitmap& source, const SkinSlice& slice, double factor, int width,
                      int height) {
    if (source.empty() || width <= 0 || height <= 0 || factor <= 0) return {};
    // The borders in the result; a box smaller than both shares itself between them.
    const auto borders = [factor](int first, int second, int length) {
        int a = static_cast<int>(std::lround(first * factor));
        int b = static_cast<int>(std::lround(second * factor));
        if (a + b > length && a + b > 0) {
            a = static_cast<int>(static_cast<long long>(length) * a / (a + b));
            b = length - a;
        }
        return std::make_pair(a, b);
    };
    const auto across = borders(slice.left, slice.right, width);
    const auto down = borders(slice.top, slice.bottom, height);
    const int source_x[4] = {0, slice.left, source.width - slice.right, source.width};
    const int source_y[4] = {0, slice.top, source.height - slice.bottom, source.height};
    const int target_x[4] = {0, across.first, width - across.second, width};
    const int target_y[4] = {0, down.first, height - down.second, height};
    SkinBitmap result = make_skin_bitmap(width, height);
    if (result.empty()) return {};
    const ComScope com;
    ComPtr<IWICImagingFactory> factory;  // released before the scope ends
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
            const int w = target_x[column + 1] - target_x[column];
            const int h = target_y[row + 1] - target_y[row];
            if (w <= 0 || h <= 0) continue;
            RECT part = {source_x[column], source_y[row], source_x[column + 1],
                         source_y[row + 1]};
            // The slices may take the whole image: the line at their edge stretches.
            if (part.right <= part.left) {
                part.left = (std::max)(0L, (std::min)(part.left,
                                                      static_cast<LONG>(source.width - 1)));
                part.right = part.left + 1;
            }
            if (part.bottom <= part.top) {
                part.top = (std::max)(0L, (std::min)(part.top,
                                                     static_cast<LONG>(source.height - 1)));
                part.bottom = part.top + 1;
            }
            const SkinBitmap piece = resample(source, part, w, h, &factory);
            if (piece.empty()) return {};
            for (int y = 0; y < h; ++y) {
                std::memcpy(result.pixel(target_x[column], target_y[row] + y), piece.pixel(0, y),
                            static_cast<std::size_t>(w) * 4);
            }
        }
    }
    return result;
}

double rounded_distance(double x, double y, double left, double top, double right,
                        double bottom, double radius) {
    const double half_width = (right - left) / 2, half_height = (bottom - top) / 2;
    const double r = (std::max)(0.0, (std::min)(radius, (std::min)(half_width, half_height)));
    const double dx = std::fabs(x - (left + right) / 2) - (half_width - r);
    const double dy = std::fabs(y - (top + bottom) / 2) - (half_height - r);
    const double outside = std::hypot((std::max)(dx, 0.0), (std::max)(dy, 0.0));
    return outside + (std::min)((std::max)(dx, dy), 0.0) - r;
}

double rounded_coverage(double x, double y, double left, double top, double right,
                        double bottom, double radius) {
    return (std::max)(0.0, (std::min)(1.0, 0.5 - rounded_distance(x, y, left, top, right,
                                                                  bottom, radius)));
}

void mask_rounded(SkinBitmap* bitmap, int radius) {
    if (!bitmap || bitmap->empty() || radius <= 0) return;
    const int width = bitmap->width, height = bitmap->height;
    const int across = (std::min)(radius, (width + 1) / 2);
    const int down = (std::min)(radius, (height + 1) / 2);
    for (int y = 0; y < height; ++y) {
        if (y >= down && y < height - down) continue;
        for (int x = 0; x < width; ++x) {
            if (x >= across && x < width - across) continue;
            const double coverage =
                rounded_coverage(x + 0.5, y + 0.5, 0, 0, width, height, radius);
            if (coverage >= 1.0) continue;
            std::uint8_t* pixel = bitmap->pixel(x, y);
            for (int c = 0; c < 4; ++c) {
                pixel[c] = static_cast<std::uint8_t>(pixel[c] * coverage + 0.5);
            }
        }
    }
}

}  // namespace skin

SkinBitmap make_skin_bitmap(int width, int height, const SkinColor& color) {
    SkinBitmap bitmap;
    // Larger than any window or monitor: refused rather than allocated.
    constexpr long long kMaximumPixels = 64LL * 1024 * 1024;
    if (width <= 0 || height <= 0 || static_cast<long long>(width) * height > kMaximumPixels) {
        return bitmap;
    }
    bitmap.width = width;
    bitmap.height = height;
    bitmap.pixels.assign(static_cast<std::size_t>(width) * height * 4, 0);
    if (color.a == 0) return bitmap;
    const auto premultiply = [&color](std::uint8_t value) {
        return static_cast<std::uint8_t>((value * color.a + 127) / 255);
    };
    const std::uint8_t pixel[4] = {premultiply(color.b), premultiply(color.g),
                                   premultiply(color.r), color.a};
    for (std::size_t i = 0; i < bitmap.pixels.size(); i += 4) {
        std::memcpy(&bitmap.pixels[i], pixel, 4);
    }
    return bitmap;
}

void composite_skin_bitmap(SkinBitmap* destination, const SkinBitmap& source, int x, int y,
                           double opacity) {
    if (!destination || destination->empty() || source.empty()) return;
    const int scale = static_cast<int>(
        std::lround((std::max)(0.0, (std::min)(1.0, opacity)) * 255));
    if (scale == 0) return;
    const int left = (std::max)(0, -x), top = (std::max)(0, -y);
    const int right = (std::min)(source.width, destination->width - x);
    const int bottom = (std::min)(source.height, destination->height - y);
    for (int row = top; row < bottom; ++row) {
        for (int column = left; column < right; ++column) {
            const std::uint8_t* from = source.pixel(column, row);
            const int alpha = (from[3] * scale + 127) / 255;
            if (alpha == 0) continue;
            std::uint8_t* to = destination->pixel(x + column, y + row);
            for (int c = 0; c < 4; ++c) {
                const int value =
                    (from[c] * scale + 127) / 255 + (to[c] * (255 - alpha) + 127) / 255;
                to[c] = static_cast<std::uint8_t>((std::min)(value, 255));
            }
        }
    }
}

bool save_skin_png(const SkinBitmap& bitmap, const std::wstring& path) {
    if (bitmap.empty()) return false;
    // PNG keeps straight alpha.
    std::vector<std::uint8_t> straight = bitmap.pixels;
    for (std::size_t i = 0; i < straight.size(); i += 4) {
        const int alpha = straight[i + 3];
        if (alpha == 0 || alpha == 255) continue;
        for (int c = 0; c < 3; ++c) {
            straight[i + c] = static_cast<std::uint8_t>(
                (std::min)(255, (straight[i + c] * 255 + alpha / 2) / alpha));
        }
    }
    const ComScope com;
    const ComPtr<IWICImagingFactory> factory = imaging_factory();
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    return factory && SUCCEEDED(factory->CreateStream(&stream)) &&
           SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
           SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatPng, &GUID_VendorMicrosoft,
                                            &encoder)) &&
           SUCCEEDED(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache)) &&
           SUCCEEDED(encoder->CreateNewFrame(&frame, nullptr)) &&
           SUCCEEDED(frame->Initialize(nullptr)) &&
           SUCCEEDED(frame->SetSize(bitmap.width, bitmap.height)) &&
           SUCCEEDED(frame->SetPixelFormat(&format)) &&
           IsEqualGUID(format, GUID_WICPixelFormat32bppBGRA) &&
           SUCCEEDED(frame->WritePixels(bitmap.height, bitmap.width * 4,
                                        static_cast<UINT>(straight.size()), straight.data())) &&
           SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
}

bool prepare_skin_images(const SkinPackage& package, const std::string& marker_path,
                         std::string* error) {
    if (package.image_signature.empty()) return true;  // nothing to decode
    static std::mutex mutex;  // one preparation at a time
    static std::string current;
    const std::lock_guard<std::mutex> lock(mutex);
    const std::string& signature = package.image_signature;
    if (signature != current) {
        skin::begin_image_generation();
        current = signature;
    }
    std::optional<MarkerScope> mark;
    if (!marker_path.empty()) {
        CrashGuard& guard = crash_guard();
        bool verified = false;
        {
            const std::lock_guard<std::mutex> guard_lock(guard.mutex);
            guard.markers[signature] = marker_path;
            verified = guard.verified.count(signature) != 0;
        }
        if (!verified) mark.emplace(marker_path, signature);
    }
    bool ok = true;
    const auto check = [&ok, error](const SkinImage& image, bool drawn) {
        if (drawn) return;
        if (ok && error) *error = image.path;
        ok = false;
    };
    for (const SkinCandidate* look : {&package.horizontal, &package.vertical}) {
        // Each image once through the steps drawing takes, at a typical size.
        if (look->background_image) {
            const SkinBackgroundImage& background = *look->background_image;
            const auto bitmap = skin::decoded_image(background.image);
            check(background.image,
                  bitmap && !skin::nine_slice(*bitmap, background.slice,
                                              1.0 / background.image.scale, 480, 96)
                                 .empty());
        }
        if (look->highlight_image) {
            const SkinHighlightImage& highlight = *look->highlight_image;
            const auto bitmap = skin::decoded_image(highlight.image);
            check(highlight.image,
                  bitmap && !skin::nine_slice(*bitmap, highlight.slice,
                                              1.0 / highlight.image.scale, 96, 32)
                                 .empty());
        }
        if (look->preedit_icon) {
            const auto bitmap = skin::decoded_image(look->preedit_icon->image);
            check(look->preedit_icon->image,
                  bitmap && !skin::scale_image(*bitmap, 16, 16).empty());
        }
        for (const SkinDecoration& decoration : look->decorations) {
            const auto bitmap = skin::decoded_image(decoration.image);
            const RECT rect = skin_decoration_rect(decoration, RECT{0, 0, 0, 0}, 1.0f);
            check(decoration.image,
                  bitmap && !skin::scale_image(*bitmap, rect.right - rect.left,
                                               rect.bottom - rect.top)
                                 .empty());
        }
    }
    mark.reset();
    if (!marker_path.empty()) {
        CrashGuard& guard = crash_guard();
        const std::lock_guard<std::mutex> guard_lock(guard.mutex);
        guard.verified.insert(signature);
    }
    return ok;
}

std::vector<std::string> undecodable_skin_images(const SkinPackage& package) {
    std::vector<std::string> failed;
    const auto check = [&failed](const SkinImage& image) {
        if (!skin::decoded_image(image) &&
            std::find(failed.begin(), failed.end(), image.path) == failed.end()) {
            failed.push_back(image.path);
        }
    };
    for (const SkinCandidate* look : {&package.horizontal, &package.vertical}) {
        if (look->background_image) check(look->background_image->image);
        if (look->highlight_image) check(look->highlight_image->image);
        if (look->preedit_icon) check(look->preedit_icon->image);
        for (const SkinDecoration& decoration : look->decorations) check(decoration.image);
    }
    return failed;
}

void release_skin_images() {
    {
        ImageCache& cache = image_cache();
        const std::lock_guard<std::mutex> lock(cache.mutex);
        cache.images.clear();
    }
    CrashGuard& guard = crash_guard();
    const std::lock_guard<std::mutex> lock(guard.mutex);
    guard.verified.clear();  // decoded again, so guarded again
    guard.drawn.clear();
}

}  // namespace cxxime
