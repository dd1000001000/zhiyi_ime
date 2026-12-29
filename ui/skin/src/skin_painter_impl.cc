// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The painter of candidate windows with a skin: its images inside the box, the surface of a
// per-pixel-alpha box, and the two click-through windows around it.

#include <cxxime/skin_draw.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <list>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <d2d1.h>
#include <wrl/client.h>

#include <cxxime/config.h>
#include <cxxime/skin_placement.h>
#include <cxxime/window_module.h>

#include "skin_images.h"
#include "skin_layers.h"

namespace cxxime {
namespace {

constexpr const wchar_t* kOverlayClass = L"ZhiyiIMECandidateSkinWindow";
constexpr std::size_t kComposedEntries = 16;
// The parts the crash guard tells apart.
constexpr int kBoxPart = 0;
constexpr int kOverlayPart = 1;

Color to_color(const SkinColor& color) { return {color.r, color.g, color.b, color.a}; }

std::optional<Color> to_color(const std::optional<SkinColor>& color) {
    return color ? std::optional<Color>(to_color(*color)) : std::nullopt;
}

// A text color with alpha, mixed with the opaque color under the text.
std::optional<Color> flattened(const std::optional<SkinColor>& color, const Color& under) {
    if (!color) return std::nullopt;
    return to_color(skin_flatten(*color, SkinColor{under.r, under.g, under.b, 255}));
}

// ---- a window around the box ----

LRESULT CALLBACK overlay_proc(HWND window, UINT message, WPARAM wp, LPARAM lp);

// Click-through, never activated, never in the taskbar.
class OverlayWindow {
public:
    explicit OverlayWindow(bool above) : above_(above) {}
    ~OverlayWindow() { destroy(); }
    OverlayWindow(const OverlayWindow&) = delete;
    OverlayWindow& operator=(const OverlayWindow&) = delete;

    void hide() {
        if (window_ && IsWindowVisible(window_)) ShowWindow(window_, SW_HIDE);
        // Hidden, it is not tied to the program's window (as CandidateWindow::hide).
        if (!above_) set_owner(nullptr);
    }

    void destroy() {
        if (window_) DestroyWindow(window_);
        window_ = nullptr;
        key_.clear();
    }

    // The pixels shown are of another skin: composed again at the next show.
    void invalidate() { key_.clear(); }

    // Shows what `key` describes at `bounds`; `render` is asked only when the key changed.
    template <typename Render>
    void show(HWND box, const std::vector<long long>& key, const RECT& bounds,
              const Render& render) {
        // The one above is owned by the box window, so it always stays above it. The one below has
        // the box's own owner: Windows keeps it with the box where the program's window is above
        // ordinary topmost ones (the search box).
        const HWND owner = above_ ? box : GetWindow(box, GW_OWNER);
        if (above_ && window_ && GetWindow(window_, GW_OWNER) != owner) destroy();
        if (!window_ && !create(owner)) return;
        set_owner(owner);
        if (IsIconic(window_)) ShowWindow(window_, SW_SHOWNOACTIVATE);
        const POINT position = {bounds.left, bounds.top};
        if (key != key_) {
            const SkinBitmap bitmap = render();
            if (bitmap.empty() || !surface_.reset(bitmap.width, bitmap.height)) {
                hide();
                key_.clear();
                return;
            }
            surface_.copy_from(bitmap);
            if (!surface_.present(window_, &position)) {
                hide();
                key_.clear();
                return;
            }
            key_ = key;
        } else {
            RECT now = {};
            if (GetWindowRect(window_, &now) &&
                (now.left != position.x || now.top != position.y)) {
                SetWindowPos(window_, nullptr, position.x, position.y, 0, 0,
                             SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
            }
        }
        const bool visible = IsWindowVisible(window_) != FALSE;
        if (!visible) ShowWindow(window_, SW_SHOWNOACTIVATE);
        if (!above_) {
            if (GetWindow(box, GW_HWNDNEXT) != window_) {
                SetWindowPos(window_, box, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
            }
        } else if (!visible) {
            SetWindowPos(window_, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    }

    // The window was destroyed (with its owner, too).
    void forget() {
        window_ = nullptr;
        key_.clear();
    }

private:
    void set_owner(HWND owner) {
        if (window_ && GetWindow(window_, GW_OWNER) != owner) {
            SetWindowLongPtrW(window_, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(owner));
        }
    }

    bool create(HWND owner) {
        WNDCLASSEXW window_class = {};  // again for each window: it fails, harmlessly
        window_class.cbSize = sizeof(window_class);
        window_class.lpfnWndProc = overlay_proc;
        window_class.hInstance = own_module();
        window_class.lpszClassName = kOverlayClass;
        RegisterClassExW(&window_class);
        window_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE |
                                      WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
                                  kOverlayClass, L"", WS_POPUP, 0, 0, 1, 1,
                                  owner, nullptr, own_module(), nullptr);
        if (window_) {
            SetWindowLongPtrW(window_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        }
        key_.clear();
        return window_ != nullptr;
    }

    const bool above_;
    HWND window_ = nullptr;
    std::vector<long long> key_;
    skin::Surface surface_;
};

LRESULT CALLBACK overlay_proc(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    switch (message) {
    case WM_NCHITTEST: return HTTRANSPARENT;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_SYSCOMMAND:
        if ((wp & 0xFFF0) == SC_MINIMIZE) return 0;
        break;
    case WM_NCDESTROY:
        if (auto* self = reinterpret_cast<OverlayWindow*>(
                GetWindowLongPtrW(window, GWLP_USERDATA))) {
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            self->forget();
        }
        break;
    }
    return DefWindowProcW(window, message, wp, lp);
}

// ---- the painter ----

class Painter : public SkinPainter {
public:
    explicit Painter(std::size_t scaled_bytes) : scaled_(scaled_bytes) {}

    bool select(const Config& config, const std::string& layout) override {
        const std::shared_ptr<const SkinPackage> package = config.skin_package;
        const SkinCandidate* look = package ? &package->candidate(layout) : nullptr;
        if (package != package_ || look != look_) {
            package_ = package;
            look_ = look;
            composed_.clear();
            scaled_.clear();
            // Their keys hold look_'s address, which a later package may get again.
            below_.invalidate();
            above_.invalidate();
            background_.reset();
            highlight_.reset();
            icon_.reset();
            decorations_.clear();
            if (look) {
                // Held while the skin is in use; prepare_skin_images has decoded them already,
                // so no key press waits.
                if (look->background_image) {
                    background_ = skin::decoded_image(look->background_image->image);
                }
                if (look->highlight_image) {
                    highlight_ = skin::decoded_image(look->highlight_image->image);
                }
                if (look->preedit_icon) icon_ = skin::decoded_image(look->preedit_icon->image);
                for (const SkinDecoration& decoration : look->decorations) {
                    decorations_.push_back(skin::decoded_image(decoration.image));
                }
            }
        }
        style_ = SkinStyle{};
        if (!look_) return false;

        const Theme theme = build_theme_from_config(config);  // the skin's opaque colors
        const SkinColors& colors = look_->colors;
        style_.layered = look_->needs_layered_box();
        style_.background = to_color(colors.background);
        style_.border = to_color(colors.border);
        style_.highlight_background = to_color(colors.highlight_background);
        style_.preedit_separator = flattened(colors.preedit_separator, theme.background);
        style_.highlight_label = flattened(colors.highlight_label, theme.hilited_back);
        style_.highlight_comment = flattened(colors.highlight_comment, theme.hilited_back);
        style_.placeholder_text = flattened(colors.placeholder_text, theme.background);
        style_.hover_background = to_color(colors.hover_background);
        style_.divider = to_color(colors.divider);
        style_.recommend_start = to_color(colors.recommend_start);
        style_.recommend_end = to_color(colors.recommend_end);
        if (look_->preedit_icon && icon_) {
            style_.preedit_icon_width = static_cast<float>(look_->preedit_icon->width);
            style_.preedit_icon_height = static_cast<float>(look_->preedit_icon->height);
            style_.preedit_icon_gap = static_cast<float>(look_->preedit_icon->gap);
        }
        background_color_ = colors.background
                                ? *colors.background
                                : SkinColor{theme.background.r, theme.background.g,
                                            theme.background.b, 255};
        if (look_->background_image && !background_) {
            // Without its picture a see-through box would show nothing to read on: it is drawn
            // opaque, in the theme's flattened colors.
            style_.layered = false;
            style_.background.reset();
        }
        return true;
    }

    const SkinStyle& style() const override { return style_; }

    void begin_box(float scale) override {
        box_scale_ = scale;
        box_signature_ = package_ ? package_->image_signature : std::string();
        box_guarded_ = skin::begin_first_draw(box_signature_, kBoxPart, scale);
    }

    void end_box(bool drawn) override {
        if (box_guarded_) skin::end_first_draw(box_signature_, kBoxPart, box_scale_, drawn);
        box_guarded_ = false;
    }

    bool draw_background(ID2D1RenderTarget* target, const SIZE& box, int corner_radius,
                         float scale) override {
        if (!look_ || !look_->background_image || !background_) return false;
        const SkinBackgroundImage& background = *look_->background_image;
        const auto picture = composed(0, box.cx, box.cy, scale, [&] {
            return skin::box_picture(background, *background_, background_color_, box.cx, box.cy,
                                     corner_radius, scale);
        });
        return picture && draw(target, *picture, 0, 0);
    }

    bool draw_highlight(ID2D1RenderTarget* target, const RECT& rect, float scale) override {
        if (!look_ || !look_->highlight_image || !highlight_) return false;
        const SkinHighlightImage& highlight = *look_->highlight_image;
        const int width = rect.right - rect.left, height = rect.bottom - rect.top;
        const auto picture = composed(1, width, height, scale, [&] {
            return skin::nine_slice(*highlight_, highlight.slice,
                                    scale / highlight.image.scale, width, height);
        });
        return picture && draw(target, *picture, rect.left, rect.top);
    }

    void draw_preedit_icon(ID2D1RenderTarget* target, const RECT& rect) override {
        try {
            const auto picture =
                scaled_.scaled(icon_, rect.right - rect.left, rect.bottom - rect.top);
            if (picture) draw(target, *picture, rect.left, rect.top);
        } catch (const std::exception&) {  // out of memory: without the icon
        }
    }

    HDC begin_frame(const SIZE& size) override {
        return frame_.reset(size.cx, size.cy) ? frame_.dc() : nullptr;
    }

    void make_frame_opaque(int corner_radius) override {
        SkinBitmap bitmap = frame_.to_bitmap();
        skin::make_opaque(&bitmap, corner_radius);
        frame_.copy_from(bitmap);
    }

    bool present_frame(HWND window, const POINT* position) override {
        return frame_.present(window, position);
    }

    void update_overlays(const SkinOverlayState& state) override {
        if (!look_ || !state.box || (!look_->shadow && look_->decorations.empty())) {
            hide_overlays();
            return;
        }
        const HMONITOR handle = MonitorFromRect(&state.box_rect, MONITOR_DEFAULTTONEAREST);
        MONITORINFO monitor = {sizeof(monitor)};
        if (!GetMonitorInfoW(handle, &monitor)) {
            hide_overlays();
            return;
        }
        const std::string signature = package_ ? package_->image_signature : std::string();
        const bool guarded = skin::begin_first_draw(signature, kOverlayPart, state.scale);
        bool drawn = false;
        try {
            const std::vector<SkinDecorationPlacement> placements = place_skin_decorations(
                look_->decorations, state.box_rect, state.scale, state.above_caret,
                state.has_caret ? &state.caret : nullptr, monitor.rcWork);
            const bool below = update_layer(&below_, SkinDecorationLayer::kBack, state,
                                            placements, monitor.rcWork);
            const bool above = update_layer(&above_, SkinDecorationLayer::kTop, state,
                                            placements, monitor.rcWork);
            drawn = below || above;
        } catch (const std::exception&) {  // out of memory: the box alone
            hide_overlays();
        }
        if (guarded) skin::end_first_draw(signature, kOverlayPart, state.scale, drawn);
    }

    void hide_overlays() override {
        above_.hide();
        below_.hide();
    }

    void destroy_overlays() override {
        above_.destroy();
        below_.destroy();
    }

private:
    struct Composed {
        int kind = 0, width = 0, height = 0, scale = 0;
        std::shared_ptr<const SkinBitmap> picture;
    };

    // The last pictures made for a box or highlight size.
    template <typename Make>
    std::shared_ptr<const SkinBitmap> composed(int kind, int width, int height, float scale,
                                               const Make& make) {
        const int scale_key = static_cast<int>(std::lround(scale * 1000));
        for (auto entry = composed_.begin(); entry != composed_.end(); ++entry) {
            if (entry->kind == kind && entry->width == width && entry->height == height &&
                entry->scale == scale_key) {
                composed_.splice(composed_.begin(), composed_, entry);
                return composed_.front().picture;
            }
        }
        try {
            auto picture = std::make_shared<SkinBitmap>(make());
            if (picture->empty()) return nullptr;
            composed_.push_front({kind, width, height, scale_key, picture});
            if (composed_.size() > kComposedEntries) composed_.pop_back();
            return picture;
        } catch (const std::exception&) {  // out of memory: drawn without the picture
            return nullptr;
        }
    }

    // One pixel of the picture on one pixel of the target.
    static bool draw(ID2D1RenderTarget* target, const SkinBitmap& picture, LONG x, LONG y) {
        Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
        const D2D1_BITMAP_PROPERTIES properties = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f,
            96.0f);
        if (FAILED(target->CreateBitmap(D2D1::SizeU(picture.width, picture.height),
                                        picture.pixels.data(), picture.width * 4, properties,
                                        &bitmap))) {
            return false;
        }
        target->DrawBitmap(bitmap.Get(),
                           D2D1::RectF(static_cast<float>(x), static_cast<float>(y),
                                       static_cast<float>(x + picture.width),
                                       static_cast<float>(y + picture.height)),
                           1.0f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        return true;
    }

    // False: the layer shows nothing.
    bool update_layer(OverlayWindow* window, SkinDecorationLayer layer,
                      const SkinOverlayState& state,
                      const std::vector<SkinDecorationPlacement>& placements,
                      const RECT& monitor) {
        const RECT bounds = skin::layer_bounds(*look_, placements, layer, state.box_rect,
                                               state.scale, monitor);
        if (IsRectEmpty(&bounds)) {
            window->hide();
            return false;
        }
        // Everything the pixels depend on, relative to the box: moving the box only moves.
        const RECT& box = state.box_rect;
        std::vector<long long> key = {
            static_cast<long long>(reinterpret_cast<std::uintptr_t>(look_)),
            static_cast<long long>(std::lround(state.scale * 1000)),
            box.right - box.left, box.bottom - box.top, state.corner_radius};
        const auto add = [&key, &box](const RECT& rect) {
            key.insert(key.end(), {rect.left - box.left, rect.top - box.top,
                                   rect.right - box.left, rect.bottom - box.top});
        };
        add(bounds);
        for (const SkinDecorationPlacement& placement : placements) {
            if (placement.shown() && look_->decorations[placement.index].layer == layer) {
                key.push_back(static_cast<long long>(placement.index));
                add(placement.rect);
            }
        }
        window->show(state.box, key, bounds, [&] {
            return skin::compose_layer(*look_, placements, layer, bounds, box,
                                       state.corner_radius, state.scale, &scaled_);
        });
        return true;
    }

    std::shared_ptr<const SkinPackage> package_;  // also keeps look_ alive
    const SkinCandidate* look_ = nullptr;
    SkinStyle style_;
    SkinColor background_color_;
    std::shared_ptr<const SkinBitmap> background_, highlight_, icon_;
    std::vector<std::shared_ptr<const SkinBitmap>> decorations_;  // kept in the cache
    std::list<Composed> composed_;
    skin::ScaledImages scaled_;
    skin::Surface frame_;
    OverlayWindow below_{false};
    OverlayWindow above_{true};
    std::string box_signature_;
    float box_scale_ = 1.0f;
    bool box_guarded_ = false;
};

}  // namespace

namespace {
std::atomic<std::size_t> g_scaled_bytes{kDefaultScaledBytes};
}

std::unique_ptr<SkinPainter> make_skin_painter() { return std::make_unique<Painter>(g_scaled_bytes.load()); }

void install_skin_painter(std::size_t scaled_bytes) {
    g_scaled_bytes = scaled_bytes;
    set_skin_painter_factory(&make_skin_painter);
}

void unregister_skin_window_class() { UnregisterClassW(kOverlayClass, own_module()); }

}  // namespace cxxime
