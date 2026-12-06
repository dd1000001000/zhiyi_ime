// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_CANDIDATE_WINDOW_H_
#define CXXIME_CANDIDATE_WINDOW_H_

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <windows.h>

#include <cxxime/candidate.h>
#include <cxxime/candidate_presentation.h>
#include <cxxime/config.h>
#include <cxxime/layout.h>
#include <cxxime/render_context.h>
#include <cxxime/window_position.h>

namespace cxxime {

struct Config;
class SkinPainter;  // skin_painter.h
enum class RenderBackend { GDI, D2D };
enum class CandidatePageDirection { Previous, Next };

class CandidateWindow {
public:
    using CandidateSelectionCallback = std::function<void(std::size_t)>;
    using LayoutChangedCallback = std::function<void()>;
    using PageCallback = std::function<void(CandidatePageDirection)>;

    CandidateWindow();
    ~CandidateWindow();

    bool create(HWND owner, const Config& config);
    bool ensure_created(HWND owner);
    bool ensure_created_with_ownerless_fallback(HWND preferred_owner, bool* ownerless = nullptr);
    void destroy();
    bool is_created() const;
    void show();
    void hide();
    void reset_placement();
    bool is_visible() const;
    void set_config(const Config& config);
    void update(const CandidatePresentationPage& page);
    void update(const CandidatePage& page);
    void set_preedit(const std::string& preedit);
    void set_preedit(const std::string& preedit, size_t cursor);
    void set_preedit(const std::string& preedit, size_t cursor,
                     size_t converted_prefix, size_t focused_start, size_t focused_end,
                     bool has_syllable_boundaries);
    void set_layout(const std::string& layout);
    // V mode: label the candidates a, b, c ... (applies from the next update).
    void set_letter_labels(bool letters) { letter_labels_ = letters; }
    void move_to_caret(const RECT& caretRect);
    void move_to_screen_position(int x, int y);
    void set_candidate_selection_callback(CandidateSelectionCallback cb);
    void set_layout_changed_callback(LayoutChangedCallback cb);
    void set_page_callback(PageCallback cb);
    void set_draggable(bool draggable);
    void set_theme(const Theme& theme);
    void set_render_backend(RenderBackend backend);
    void set_page_info(int current, int total);
    void set_owner(HWND owner);
    bool owner_matches(HWND owner) const;
    int visible_candidate_count() const;
    SIZE window_size() const;
    SIZE layout_size() const;
    UINT dpi() const;
    bool get_window_rect(RECT* rect) const;
    HWND native_handle() const { return hwnd_; }

    // A skin (config.skin_package) is drawn by the painter of the registered factory
    // (skin_painter.h); without one, as in the TSF modules, only its colors, geometry and font
    // show. This sets a painter of the caller's own instead (before create).
    void set_skin_painter(std::unique_ptr<SkinPainter> painter);
    // False hides the skin's decorations: the caret rectangle cannot be trusted.
    void set_caret_reliable(bool reliable) { caret_reliable_ = reliable; }
    // Offscreen rendering (skin preview and tests), set before create: the window is never to be
    // shown, with a fixed DPI and monitor width and, optionally, a forced high contrast state.
    void set_offscreen(UINT dpi, int display_width, std::optional<bool> high_contrast = {});
    // Paints the current content as the window would, into a memory DC of layout_size().
    void paint_offscreen(HDC hdc, const RECT& rect) { paint(hdc, rect); }
    // The box is a per-pixel-alpha layered window (else opaque, shaped by a window region).
    bool uses_per_pixel_alpha() const { return layered_; }
    // The radius of the box's visible rounded corners, in pixels.
    int box_corner_radius() const;
    // The Direct2D renderer is the one drawing (else GDI).
    bool draws_with_d2d() const;
    void set_hovered_candidate(int index);
    RECT preedit_icon_rect_for_test() const { return render_ctx_.preedit_icon_rect; }
    HWND hwnd_for_test() const { return hwnd_; }
    RECT page_button_rect_for_test(CandidatePageDirection direction) const {
        return direction == CandidatePageDirection::Previous ? render_ctx_.prev_button_rect
                                                             : render_ctx_.next_button_rect;
    }
    RECT candidate_rect_for_test(std::size_t index) const {
        return index < candidate_rects_.size() ? candidate_rects_[index].highlight_rect
                                               : RECT{};
    }
    RECT preedit_active_rect_for_test() const { return render_ctx_.preedit_active_rect; }
    RECT preedit_cursor_rect_for_test() const { return render_ctx_.preedit_cursor_rect; }
    bool preedit_cursor_in_focus_for_test() const { return render_ctx_.preedit_cursor_in_focus; }
    bool preedit_cursor_emphasized_for_test() const {
        return render_ctx_.preedit_cursor_emphasized;
    }
    Color preedit_cursor_idle_for_test() const { return render_ctx_.preedit_cursor_idle; }
    int preedit_corner_radius_for_test() const { return render_ctx_.preedit_corner_radius; }
    int preedit_border_width_for_test() const { return render_ctx_.preedit_border_width; }
    const std::vector<PreeditTextRun>& preedit_runs_for_test() const {
        return render_ctx_.preedit_runs;
    }

private:
    void rebuild_render_context(const LayoutConfig& cfg, int window_width);
    bool refresh_dpi_scale();
    bool refresh_preedit_cursor_width();
    void clear_preedit_cursor_emphasis();
    void recreate_renderers_for_dpi();
    void init_gdi_renderer();
    void init_d2d_renderer();
    void paint(HDC hdc, const RECT& rect);
    void move_window_now(int x, int y);
    bool restore_if_minimized();
    bool calculate_target_position(const RECT& caret_rect, int width, int height, POINT& target);
    void update_window_region(int width, int height, int corner);
    int monitor_display_width() const;
    void update_content(const CandidatePage& page);
    UINT effective_dpi() const;
    bool high_contrast_enabled() const;
    void select_skin();
    bool wants_layered() const;
    // Destroys and creates the window again when it needs the other kind (layered or not).
    bool refresh_window_mode();
    bool skin_images_active() const;
    bool skin_corners() const;
    void present_layered(const POINT* position);
    void request_redraw(const RECT* rect);
    void apply_pending_move();
    void sync_overlays();

    HWND hwnd_ = nullptr;
    std::unique_ptr<SkinPainter> painter_;
    bool has_skin_ = false;        // the painter has a skin for the layout in use
    bool layered_ = false;         // the window has WS_EX_LAYERED
    bool layered_failed_ = false;  // per-pixel alpha did not work: opaque until a new config
    bool pending_move_ = false;    // layered: moved together with the next content
    bool redraw_pending_ = false;  // layered: a redraw message is queued
    bool caret_reliable_ = true;
    bool offscreen_ = false;
    UINT dpi_override_ = 0;
    int display_width_override_ = 0;
    std::optional<bool> high_contrast_override_;
    // update() redraws synchronously. When the window was already visible,
    // the immediately following show() only needs to restore z-order.
    bool skip_next_show_redraw_ = false;
    float dpi_scale_ = 1.0f;
    LayoutConfig scaled_cfg_;
    CandidatePage page_;
    std::string preedit_text_;
    size_t preedit_cursor_ = 0;
    size_t converted_prefix_ = 0;
    size_t focused_preedit_start_ = 0;
    size_t focused_preedit_end_ = 0;
    bool preedit_has_syllable_boundaries_ = false;
    bool letter_labels_ = false;
    int preedit_cursor_width_ = 1;
    bool preedit_cursor_emphasized_ = false;
    std::string layout_orientation_ = "horizontal";
    CandidateSelectionCallback candidate_selection_cb_;
    LayoutChangedCallback layout_changed_cb_;
    PageCallback page_cb_;
    bool draggable_ = false;
    std::vector<CandidateRect> candidate_rects_;
    RenderContext render_ctx_;
    Theme theme_;
    // Runtime theme derived from theme_, with Windows high-contrast colors applied when active.
    Theme render_theme_;
    RenderBackend backend_ = RenderBackend::GDI;
    const Config* config_ = nullptr;

    class GdiRenderer;  GdiRenderer* gdi_renderer_ = nullptr;
    class D2DRenderer; D2DRenderer* d2d_renderer_ = nullptr;

    int page_current_ = 1, page_total_ = 1;
    int visible_candidate_count_ = 0;
    // Laya recommendation mark: restarts its twinkle when the recommended word changes.
    std::string sparkle_text_;
    unsigned long long sparkle_start_ms_ = 0;
    bool sparkle_animating_ = false;
    void update_sparkle(const CandidatePage& page);
    void tick_sparkle();
    int window_width_ = 0, window_height_ = 0, window_corner_ = -1;
    bool has_last_caret_rect_ = false;
    RECT last_caret_rect_{};
    CandidatePlacementSide placement_side_ = CandidatePlacementSide::Unset;
    HMONITOR placement_monitor_ = nullptr;

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
};

} // namespace cxxime
#endif
