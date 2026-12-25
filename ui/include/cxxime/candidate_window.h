// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_CANDIDATE_WINDOW_H_
#define CXXIME_CANDIDATE_WINDOW_H_

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <windows.h>

#include <cxxime/candidate.h>
#include <cxxime/candidate_glass.h>
#include <cxxime/candidate_presentation.h>
#include <cxxime/config.h>
#include <cxxime/expanded_layout.h>
#include <cxxime/ipc_protocol.h>
#include <cxxime/layout.h>
#include <cxxime/mixed_layout.h>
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
    // Issue #69: a click on a cell of the expanded panel (its global index), and the panel's
    // button (kOpen / kClose) or the wheel over the panel (kStepNext down, kStepPrevious up).
    using ExpandedSelectionCallback = std::function<void(std::size_t)>;
    using ExpandedActionCallback = std::function<void(ExpandedPanelAction)>;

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
    // F1 aux codes: the preedit's last `suffix_bytes` are the lead key and letters (drawn apart);
    // `error`: they match no candidate (warning colour, the list greyed with no highlight).
    // Applies from the next update.
    void set_aux_code(size_t suffix_bytes, bool error) {
        aux_suffix_bytes_ = suffix_bytes;
        aux_error_ = error;
    }
    // Issue #64: preedit bytes [start, end) are typed keys the highlighted candidate reads as other
    // letters (faded); equal: none. Applies from the next update.
    void set_corrected_keys(size_t start, size_t end) {
        corrected_start_ = start;
        corrected_end_ = end;
    }
    // Issue #69: the expanded panel for the page of the next update (open: the panel; closed
    // and expandable: the bar with the open button; else the plain bar). Horizontal layout only.
    void set_expanded(const ExpandedCandidateView& view) { expanded_view_ = view; }
    void set_expanded_selection_callback(ExpandedSelectionCallback cb) {
        expanded_selection_cb_ = std::move(cb);
    }
    void set_expanded_action_callback(ExpandedActionCallback cb) {
        expanded_action_cb_ = std::move(cb);
    }
    // 混输: the line of the next update (open: it is drawn over the page, the words of a group).
    // `texts`: the words of its hint row.
    void set_mixed(const MixedView& view, const MixedTexts& texts = {});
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
    // The glass window (User 2026-12-09): a plain popup with the built-in glass look or a skin's
    // backdrop, and what it got from DWM (candidate_glass.h).
    bool is_glass_window() const { return glass_window_; }
    // The glass window on the plain blur (BackdropMethod::kBlur): WS_EX_LAYERED, presented with
    // UpdateLayeredWindow from a 32-bit DIB, shaped by a rounded window region.
    bool is_glass_layered() const { return glass_layered_; }
    const BackdropPlan& backdrop_plan() const { return backdrop_; }
    // Tests: the alpha of the last frame presented to the layered glass window at (x, y), -1 when
    // there is none.
    int glass_frame_alpha_for_test(int x, int y) const;
    // Tests: that frame, premultiplied BGRA rows (empty when there is none).
    std::vector<uint8_t> glass_frame_for_test(SIZE* size) const;
    const Theme& theme_for_test() const { return theme_; }
    // Tests: the facts the window would otherwise read from Windows (set before create).
    void set_backdrop_facts_for_test(const BackdropFacts& facts) {
        facts_override_ = facts;
        facts_ = facts;
    }
    // Tests: the DPI the window takes as its monitor's (0: the real one), for moving between
    // monitors of different DPI on one test desktop.
    void set_dpi_for_test(UINT dpi) { dpi_override_ = dpi; }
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
    RECT preedit_cursor_rect_for_test() const { return render_ctx_.preedit_cursor_rect; }
    bool preedit_cursor_in_focus_for_test() const { return render_ctx_.preedit_cursor_in_focus; }
    bool preedit_cursor_emphasized_for_test() const {
        return render_ctx_.preedit_cursor_emphasized;
    }
    Color preedit_cursor_idle_for_test() const { return render_ctx_.preedit_cursor_idle; }
    const std::vector<PreeditTextRun>& preedit_runs_for_test() const {
        return render_ctx_.preedit_runs;
    }
    const MixedLayout& mixed_layout_for_test() const { return mixed_layout_; }
    int highlighted_for_test() const { return render_ctx_.highlighted; }
    const std::vector<CandidateRect>& candidate_rects_for_test() const { return candidate_rects_; }
    // Issue #69: the expanded panel's button, scroll bar and grid as drawn.
    RECT expand_button_rect_for_test() const { return render_ctx_.expand_button_rect; }
    RECT scrollbar_thumb_rect_for_test() const { return render_ctx_.scrollbar_thumb_rect; }
    int expanded_grid_rows_for_test() const { return expanded_open_ ? expanded_grid_rows_ : 0; }
    CandidatePlacementSide placement_side_for_test() const { return placement_side_; }
    // Tests: the caret and work area the window places itself by, without a real monitor.
    void set_work_area_for_test(const RECT& work_area) { work_area_override_ = work_area; }

private:
    void rebuild_render_context(const LayoutConfig& cfg, int window_width);
    bool refresh_dpi_scale();
    bool refresh_preedit_cursor_width();
    void clear_preedit_cursor_emphasis();
    void name_window();
    void recreate_renderers_for_dpi();
    void init_gdi_renderer();
    void init_d2d_renderer();
    void paint(HDC hdc, const RECT& rect);
    void move_window_now(int x, int y);
    bool restore_if_minimized();
    bool calculate_target_position(const RECT& caret_rect, int width, int height, POINT& target);
    // Issue #69: the grid rows the panel opening now gets (`layout` with all it asked for, the
    // window `full_height` tall); may move the window above the caret (fit_expanded_panel).
    int fit_expanded_grid_rows(int full_height, const ExpandedLayout& layout);
    void update_window_region(int width, int height, int corner);
    int monitor_work_width() const;
    void update_content(const CandidatePage& page);
    UINT effective_dpi() const;
    bool high_contrast_enabled() const;
    void select_skin();
    bool wants_layered() const;
    // The glass window kind: the built-in glass look, or a skin with "glass" whose backdrop is
    // available now.
    bool wants_glass_window() const;
    bool builtin_glass() const;
    bool skin_backdrop_available() const;
    // The glass window wants the layered blur (the plan for theme_ is kBlur).
    bool wants_glass_layered() const;
    // The request of style.candidate_backdrop, with ZHIYI_GLASS_TINT's tint over it.
    BackdropRequest backdrop_request() const;
    // The backdrop plan for theme_, the facts and the configuration (nothing applied);
    // `force_opaque`: the opaque one with the same corners.
    BackdropPlan planned_backdrop(bool force_opaque = false) const;
    // The window is drawn into memory and presented with UpdateLayeredWindow (a skin's layered
    // window or the layered glass window).
    bool per_pixel_window() const { return layered_ || glass_layered_; }
    // Reads the system facts again (WM_SETTINGCHANGE, WM_DWMCOMPOSITIONCHANGED, showing).
    void refresh_backdrop_facts();
    // Plans the backdrop for theme_ and puts it on the window; true when translucency changed
    // (the Direct2D renderer is then made again).
    bool apply_glass_backdrop();
    // The render context's glass fields for the current plan, theme and DPI.
    void sync_glass_context();
    // Windows' light/dark, transparency, high contrast or composition changed.
    void refresh_system_appearance();
    // The translucent box failed to draw: the opaque fallback from now on.
    void fall_back_to_opaque();
    // Destroys and creates the window again when it needs the other kind (layered or not).
    bool refresh_window_mode();
    bool skin_images_active() const;
    bool skin_corners() const;
    void present_layered(const POINT* position);
    // The layered glass window's frame: drawn into the glass DIB, presented with its alpha.
    void present_glass_layered(const POINT* position);
    // The glass DIB of `size` (made again when the size changes); false when it cannot be made.
    bool ensure_glass_surface(HDC compatible, const SIZE& size);
    void release_glass_surface();
    // The layered glass window's region for a frame of `size` just drawn (made again only when
    // the size, the corner or the kind of outline changes).
    void shape_glass_region(const SIZE& size);
    // The radius of the layered glass window's corners (its region and drawn box), in pixels.
    int glass_layered_corner() const;
    void request_redraw(const RECT* rect);
    void apply_pending_move();
    void sync_overlays();

    HWND hwnd_ = nullptr;
    std::unique_ptr<SkinPainter> painter_;
    bool has_skin_ = false;        // the painter has a skin for the layout in use
    bool layered_ = false;         // the window has WS_EX_LAYERED
    bool layered_failed_ = false;  // per-pixel alpha did not work: opaque until a new config
    bool glass_window_ = false;    // the glass kind (not layered, no region where DWM rounds)
    bool glass_failed_ = false;    // the translucent box did not draw: opaque until a new config
    bool glass_layered_ = false;   // the glass window is WS_EX_LAYERED (the plain blur)
    int env_tint_percent_ = 0;     // ZHIYI_GLASS_TINT when the window was made (0: none)
    BackdropPlan backdrop_;        // what the glass window has
    BackdropFacts facts_;          // the system as last read
    std::optional<BackdropFacts> facts_override_;
    // The translucent box is drawn into this 32-bit surface, then copied with its alpha.
    HDC glass_dc_ = nullptr;
    HBITMAP glass_bitmap_ = nullptr;
    HGDIOBJ glass_old_bitmap_ = nullptr;
    void* glass_bits_ = nullptr;
    SIZE glass_size_{};
    // The layered glass window's region was made for this frame size, radius and outline kind.
    SIZE glass_region_size_{};
    int glass_region_radius_ = 0;
    bool glass_region_from_alpha_ = false;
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
    size_t aux_suffix_bytes_ = 0;
    bool aux_error_ = false;
    size_t corrected_start_ = 0;
    size_t corrected_end_ = 0;
    int preedit_cursor_width_ = 1;
    bool preedit_cursor_emphasized_ = false;
    std::string layout_orientation_ = "horizontal";
    CandidateSelectionCallback candidate_selection_cb_;
    LayoutChangedCallback layout_changed_cb_;
    PageCallback page_cb_;
    // Issue #69: the panel as last set, its callbacks, and its width while it stays open.
    ExpandedCandidateView expanded_view_;
    ExpandedSelectionCallback expanded_selection_cb_;
    ExpandedActionCallback expanded_action_cb_;
    int expanded_panel_width_ = 0;
    // The panel as drawn: open, its grid rows (fixed when it opens: fewer when there is no room
    // under the caret), the first grid row shown, and the page it opened on (-1: closed).
    bool expanded_open_ = false;
    int expanded_grid_rows_ = 0;
    int expanded_first_row_ = -1;  // the rows shown from (row 0 counted); -1: not laid out
    int expanded_row0_offset_ = -1;
    int wheel_remainder_ = 0;     // WM_MOUSEWHEEL delta short of a step
    int row0_rect_count_ = 0;     // the page's candidates drawn (the rects before the cells)
    // 混输: the line as last set, its place, the marks of changed words as last set (they go after
    // Config::MixedConfig::changed_ms) and the width the window keeps until the line ends.
    MixedView mixed_view_;
    MixedTexts mixed_texts_;
    MixedLayout mixed_layout_;
    std::vector<MixedView::Span> mixed_changed_;
    int mixed_width_ = 0;
    std::wstring window_name_;
    std::optional<RECT> work_area_override_;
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
    // Horizontal learning mode: the most gloss lines a page had since the window was last hidden.
    int kept_gloss_lines_ = 0;
    // Issue #69: the expanded panel's gloss band lines, kept apart (its narrow cells wrap to more
    // lines than the bar, which must not grow from them): the most since the panel opened.
    int kept_expanded_gloss_lines_ = 0;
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
