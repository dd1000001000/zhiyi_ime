// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/candidate_window.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <dwmapi.h>

#include <cxxime/config.h>
#include <cxxime/renderer.h>
#include <cxxime/skin_painter.h>
#include <cxxime/window_position.h>

#include "dpi_awareness.h"
#include "gdi_renderer.h"
#include "sparkle.h"

namespace cxxime {

class CandidateWindow::GdiRenderer : public cxxime::GdiRenderer {};
class CandidateWindow::D2DRenderer : public cxxime::D2DRenderer {};

namespace {

constexpr int kPreeditCursorMinimumWidthDips = 2;
constexpr int kPreeditCursorMaximumWidthDips = 20;
constexpr int kPreeditCursorHeightPercent = 80;
constexpr int kPreeditCursorTextGapDips = 1;
constexpr int kPreeditCursorIdleAccentPercent = 65;
constexpr UINT_PTR kPreeditCursorEmphasisTimerId = 1;
constexpr UINT_PTR kSparkleTimerId = 2;
constexpr UINT_PTR kMixedChangedTimerId = 3;
constexpr UINT kPreeditCursorEmphasisDurationMs = 160;
// Layered windows only: they are not painted through WM_PAINT.
constexpr UINT kRedrawMessage = WM_APP + 1;
constexpr UINT kApplyMoveMessage = WM_APP + 2;
// The glass look's metrics (DIP, dev/candidate_glass/NOTES.md §2): the window's corner radius
// and its padding outside the pills.
constexpr int kGlassCornerDips = 8;
constexpr int kGlassEdgeDips = 6;
// A taller caret rectangle is a whole view or window, not a caret (DIP).
constexpr int kMaximumCaretHeightDips = 256;

bool system_high_contrast_enabled() {
    HIGHCONTRASTW high_contrast = {sizeof(high_contrast)};
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(high_contrast), &high_contrast, 0) &&
           (high_contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

DWORD system_caret_width() {
    DWORD width = 1;
    if (!SystemParametersInfoW(SPI_GETCARETWIDTH, 0, &width, 0) || width == 0) {
        return 1;
    }
    return width;
}

Color system_color(int index) {
    const COLORREF color = GetSysColor(index);
    return {GetRValue(color), GetGValue(color), GetBValue(color), 255};
}

Color blend_color(const Color& source, const Color& target, int target_percent) {
    const int source_percent = 100 - target_percent;
    const auto blend_channel = [&](uint8_t source_channel, uint8_t target_channel) {
        return static_cast<uint8_t>(
            (source_channel * source_percent + target_channel * target_percent + 50) / 100);
    };
    return {
        blend_channel(source.r, target.r),
        blend_channel(source.g, target.g),
        blend_channel(source.b, target.b),
        255,
    };
}

Theme theme_for_rendering(const Theme& configured, bool high_contrast) {
    if (!high_contrast) {
        return configured;
    }
    Theme result = configured;
    result.background = system_color(COLOR_WINDOW);
    result.text = system_color(COLOR_WINDOWTEXT);
    result.comment_text = system_color(COLOR_WINDOWTEXT);
    result.label_text = system_color(COLOR_WINDOWTEXT);
    result.preedit_text = system_color(COLOR_WINDOWTEXT);
    result.preedit_separator = system_color(COLOR_WINDOWTEXT);
    result.preedit_cursor = system_color(COLOR_WINDOWTEXT);
    result.hilited_text = system_color(COLOR_HIGHLIGHTTEXT);
    result.hilited_back = system_color(COLOR_HIGHLIGHT);
    result.border = system_color(COLOR_WINDOWTEXT);
    result.unsure = system_color(COLOR_WINDOWTEXT);
    result.prev_page = system_color(COLOR_WINDOWTEXT);
    result.next_page = system_color(COLOR_WINDOWTEXT);
    // The glass look keeps its layout; its own colours become the system's too (NOTES §1).
    if (result.glass_style) result.glass = high_contrast_glass_colors(result);
    return result;
}

// The glass look's LayoutConfig (NOTES §2, DIP): a 6 px window padding outside the pills, which
// have 8 x 4 padding and stand 2 apart, labels 5 before the text, an 8 px window corner and 4 px
// pills; the preedit row's line 3 below it and the list 5 below the line. A metric replaces only
// a value left as shipped (data/default.json, or LayoutConfig's own default): one the user set in
// the advanced layout settings is theirs. The size limits stay.
LayoutConfig glass_layout_config(const LayoutConfig& configured) {
    LayoutConfig cfg = configured;
    constexpr int kPillX = 8, kPillY = 4, kBetweenPills = 2;
    struct Metric {
        int LayoutConfig::*field;
        int shipped;         // data/default.json
        int struct_default;  // LayoutConfig{}
        int glass;
    };
    static constexpr Metric kMetrics[] = {
        {&LayoutConfig::margin_x, 12, 12, kGlassEdgeDips + kPillX},
        {&LayoutConfig::margin_y, 12, 12, kGlassEdgeDips + kPillY},
        {&LayoutConfig::hilite_padding_x, 5, 4, kPillX},
        {&LayoutConfig::hilite_padding_y, 2, 2, kPillY},
        {&LayoutConfig::candidate_spacing, 11, 8, kBetweenPills + kPillX * 2},
        {&LayoutConfig::row_spacing, 4, 4, kBetweenPills + kPillY * 2},
        {&LayoutConfig::hilite_spacing, 4, 4, 5},
        {&LayoutConfig::round_corner, 4, 4, 4},
        {&LayoutConfig::round_corner_ex, 4, 4, kGlassCornerDips},
        {&LayoutConfig::border_width, 1, 1, 0},  // the 1 px edge is DWM's or drawn in the box
        {&LayoutConfig::spacing, 10, 10, 14},
    };
    for (const Metric& metric : kMetrics) {
        int& value = cfg.*metric.field;
        if (value == metric.shipped || value == metric.struct_default) value = metric.glass;
    }
    return cfg;
}

std::wstring utf8_to_wstring(const std::string& text) {
    if (text.empty()) {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                           static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0) {
        return {};
    }
    std::wstring result(static_cast<std::size_t>(length), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                            static_cast<int>(text.size()), &result[0], length) != length) {
        return {};
    }
    return result;
}

std::size_t clamp_utf8_boundary(const std::string& text, std::size_t offset) {
    offset = (std::min)(offset, text.size());
    while (offset > 0 && offset < text.size() &&
           (static_cast<unsigned char>(text[offset]) & 0xc0) == 0x80) {
        --offset;
    }
    return offset;
}

int measure_text_width(HDC hdc, HFONT font, const std::string& text) {
    const std::wstring wide = utf8_to_wstring(text);
    if (wide.empty()) {
        return 0;
    }
    HFONT old = static_cast<HFONT>(SelectObject(hdc, font));
    SIZE size = {};
    GetTextExtentPoint32W(hdc, wide.c_str(), static_cast<int>(wide.size()), &size);
    SelectObject(hdc, old);
    return size.cx;
}

void append_preedit_runs(RenderContext& context, HDC hdc, HFONT font, const std::string& text,
                         PreeditRunKind kind, bool has_syllable_boundaries, bool focused, int top,
                         int height, int& x) {
    std::size_t begin = 0;
    while (begin < text.size()) {
        const std::size_t separator = !has_syllable_boundaries || kind == PreeditRunKind::Converted
                                          ? std::string::npos
                                          : text.find('\'', begin);
        const std::size_t end = separator == std::string::npos ? text.size() : separator;
        if (end > begin) {
            PreeditTextRun run;
            run.text = text.substr(begin, end - begin);
            run.kind = kind;
            run.focused = focused;
            const int width = measure_text_width(hdc, font, run.text);
            run.rect = {x, top, x + width + (std::max)(2, height / 4), top + height};
            context.preedit_runs.push_back(std::move(run));
            x += width;
        }
        if (separator == std::string::npos) {
            break;
        }
        PreeditTextRun run;
        run.text = "'";
        run.kind = PreeditRunKind::Separator;
        run.focused = focused;
        const int width = measure_text_width(hdc, font, run.text);
        run.rect = {x, top, x + width + (std::max)(2, height / 4), top + height};
        context.preedit_runs.push_back(std::move(run));
        x += width;
        begin = separator + 1;
    }
}

// The runs over bytes [begin, end) of the preedit become `kind` (F1's aux suffix, issue #64's
// corrected keys); a run across either end is split there, each piece but the last as wide as its
// text.
void mark_preedit_runs(RenderContext& context, HDC hdc, HFONT font, std::size_t begin,
                       std::size_t end, PreeditRunKind kind) {
    std::vector<PreeditTextRun> adjusted;
    adjusted.reserve(context.preedit_runs.size() + 2);
    std::size_t run_begin = 0;
    for (const PreeditTextRun& original : context.preedit_runs) {
        const std::size_t run_end = run_begin + original.text.size();
        std::size_t from = run_begin;
        int left = original.rect.left;
        for (const std::size_t to : {begin, end, run_end}) {
            if (to <= from || to > run_end) continue;
            PreeditTextRun piece = original;
            piece.text = original.text.substr(from - run_begin, to - from);
            if (from >= begin && to <= end) piece.kind = kind;
            piece.rect.left = left;
            if (to < run_end) piece.rect.right = left + measure_text_width(hdc, font, piece.text);
            left = piece.rect.right;
            adjusted.push_back(std::move(piece));
            from = to;
        }
        run_begin = run_end;
    }
    context.preedit_runs = std::move(adjusted);
}

// F1 aux codes matching nothing in high contrast, where the colours are the system's: a mark
// after the preedit.
void append_aux_error_mark(RenderContext& context, HDC hdc, HFONT font) {
    if (context.preedit_runs.empty()) return;
    PreeditTextRun mark = context.preedit_runs.back();
    mark.text = "×";
    mark.kind = PreeditRunKind::AuxError;
    mark.rect.left = context.preedit_runs.back().rect.left +
                     measure_text_width(hdc, font, context.preedit_runs.back().text);
    const int run_height = static_cast<int>(mark.rect.bottom - mark.rect.top);
    mark.rect.right = mark.rect.left + measure_text_width(hdc, font, mark.text) +
                      (std::max)(2, run_height / 4);
    context.preedit_runs.push_back(std::move(mark));
}

void insert_preedit_cursor_slot(RenderContext& context, HDC hdc, HFONT font, std::size_t cursor,
                                int caret_x, int slot_width) {
    std::vector<PreeditTextRun> adjusted;
    adjusted.reserve(context.preedit_runs.size() + 1);
    std::size_t run_begin = 0;
    bool inserted = false;

    for (const PreeditTextRun& original : context.preedit_runs) {
        const std::size_t run_end = run_begin + original.text.size();
        if (inserted) {
            PreeditTextRun shifted = original;
            shifted.rect.left += slot_width;
            shifted.rect.right += slot_width;
            adjusted.push_back(std::move(shifted));
        } else if (cursor == run_begin) {
            inserted = true;
            PreeditTextRun shifted = original;
            shifted.rect.left += slot_width;
            shifted.rect.right += slot_width;
            adjusted.push_back(std::move(shifted));
        } else if (cursor > run_begin && cursor < run_end) {
            inserted = true;
            const std::size_t split = cursor - run_begin;
            PreeditTextRun prefix = original;
            prefix.text = original.text.substr(0, split);
            prefix.rect.right = prefix.rect.left + measure_text_width(hdc, font, prefix.text);
            adjusted.push_back(std::move(prefix));

            PreeditTextRun suffix = original;
            suffix.text = original.text.substr(split);
            suffix.rect.left = caret_x + slot_width;
            const int run_height = static_cast<int>(suffix.rect.bottom - suffix.rect.top);
            suffix.rect.right = suffix.rect.left + measure_text_width(hdc, font, suffix.text) +
                                (std::max)(2, run_height / 4);
            adjusted.push_back(std::move(suffix));
        } else {
            adjusted.push_back(original);
        }
        run_begin = run_end;
    }
    context.preedit_runs = std::move(adjusted);
}

} // namespace

CandidateWindow::CandidateWindow() = default;

CandidateWindow::~CandidateWindow() {
    destroy();
}

void CandidateWindow::set_skin_painter(std::unique_ptr<SkinPainter> painter) {
    if (hwnd_) return;
    painter_ = std::move(painter);
    has_skin_ = false;
}

void CandidateWindow::set_offscreen(UINT dpi, int display_width,
                                    std::optional<bool> high_contrast) {
    offscreen_ = true;
    dpi_override_ = dpi;
    display_width_override_ = display_width;
    high_contrast_override_ = high_contrast;
}

UINT CandidateWindow::effective_dpi() const {
    if (dpi_override_) return dpi_override_;
    return hwnd_ ? GetDpiForWindow(hwnd_) : USER_DEFAULT_SCREEN_DPI;
}

bool CandidateWindow::high_contrast_enabled() const {
    return high_contrast_override_ ? *high_contrast_override_ : system_high_contrast_enabled();
}

void CandidateWindow::select_skin() {
    if (!config_) return;
    if (config_->skin_package && !painter_) painter_ = create_skin_painter();
    has_skin_ = painter_ && painter_->select(*config_, layout_orientation_);
}

bool CandidateWindow::wants_layered() const {
    // A skin with "glass" is on the backdrop instead, while that is available.
    return has_skin_ && config_ && painter_->style().layered && config_->render_backend != "gdi" &&
           !layered_failed_ && !high_contrast_enabled() && !skin_backdrop_available();
}

bool CandidateWindow::builtin_glass() const {
    // Both built-in themes are the glass look, so "follow system" needs no reading here.
    return config_ && !config_->skin_applied &&
           (config_->theme_follow_system || is_glass_scheme(config_->theme));
}

bool CandidateWindow::skin_backdrop_available() const {
    if (!config_ || !config_->skin_applied || !config_->skin_glass || glass_failed_) return false;
    BackdropFacts facts = facts_;
    facts.wants_backdrop = true;
    facts.glass_style = false;
    facts.high_contrast = high_contrast_enabled();
    facts.direct2d = config_->render_backend != "gdi";
    facts.offscreen = offscreen_;
    facts.request = backdrop_request();
    return plan_backdrop(facts).translucent;
}

bool CandidateWindow::wants_glass_window() const {
    return !wants_layered() && (builtin_glass() || skin_backdrop_available());
}

bool CandidateWindow::wants_glass_layered() const {
    return wants_glass_window() && planned_backdrop().layered;
}

BackdropRequest CandidateWindow::backdrop_request() const {
    BackdropRequest request =
        parse_backdrop_request(config_ ? config_->candidate_backdrop : std::string());
    if (env_tint_percent_ > 0) request.tint_percent = env_tint_percent_;  // the dev switch
    return request;
}

BackdropPlan CandidateWindow::planned_backdrop(bool force_opaque) const {
    if (!config_) return {};
    BackdropFacts facts = facts_;
    facts.wants_backdrop = theme_.backdrop && !glass_failed_;
    facts.glass_style = theme_.glass_style;
    facts.dark = theme_.dark;
    facts.high_contrast = high_contrast_enabled();
    facts.direct2d = config_->render_backend != "gdi";
    facts.offscreen = offscreen_;
    facts.request = backdrop_request();
    if (force_opaque) facts.request.method = BackdropMethod::kOpaque;
    return plan_backdrop(facts);
}

int CandidateWindow::glass_layered_corner() const {
    if (theme_.glass_style) return static_cast<int>(std::lround(kGlassCornerDips * dpi_scale_));
    return (std::max)(0, scaled_cfg_.round_corner_ex);  // a skin's own corners
}

void CandidateWindow::refresh_backdrop_facts() {
    facts_ = facts_override_ ? *facts_override_ : read_backdrop_facts();
}

bool CandidateWindow::apply_glass_backdrop() {
    const bool was_translucent = backdrop_.translucent;
    if (!glass_window_ || !hwnd_ || !config_) {
        backdrop_ = {};
        return was_translucent;
    }
    backdrop_ = planned_backdrop();
    // The window's kind (layered or not) is made with it: until refresh_window_mode makes it
    // again, a plan for the other kind is the opaque one on this window.
    if (backdrop_.layered != glass_layered_) backdrop_ = planned_backdrop(true);
    if (glass_layered_) {
        // The region shapes the layered window: no DWM corners, border or shadow on it.
        backdrop_.dwm_corners = false;
        backdrop_.draw_edge = theme_.glass_style && !backdrop_.square;
    }
    if (!offscreen_) {
        // DWM's border: the edge over the box (it takes no alpha).
        const Color under = backdrop_.translucent ? theme_.glass.tint : theme_.glass.opaque;
        const Color edge = backdrop_.translucent ? theme_.glass.edge : theme_.glass.edge_opaque;
        const auto mix = [&](uint8_t top, uint8_t bottom) {
            return static_cast<uint8_t>((top * edge.a + bottom * (255 - edge.a) + 127) / 255);
        };
        const Color border = theme_.glass_style
                                 ? Color{mix(edge.r, under.r), mix(edge.g, under.g),
                                         mix(edge.b, under.b), 255}
                                 : theme_.border;
        apply_backdrop(hwnd_, backdrop_, theme_.dark, border, theme_.glass_style
                                                                ? theme_.glass.tint
                                                                : theme_.background);
    }
    sync_glass_context();
    return was_translucent != backdrop_.translucent;
}

void CandidateWindow::sync_glass_context() {
    render_ctx_.translucent = glass_window_ && backdrop_.translucent;
    render_ctx_.draw_edge = glass_window_ && backdrop_.draw_edge;
    // Drawn corners where nothing else shapes the window: the layered glass window (its region
    // cuts the same corners, the drawing gives them their anti-aliased edge), and an opaque box
    // without DWM's rounding (Windows 10, previews), which the window region cuts as well.
    const bool drawn_corner =
        glass_window_ && !backdrop_.square &&
        (glass_layered_ ||
         (theme_.glass_style && !backdrop_.dwm_corners && !backdrop_.translucent));
    render_ctx_.glass_corner =
        !drawn_corner    ? 0.0f
        : glass_layered_ ? static_cast<float>(glass_layered_corner())
                         : static_cast<float>(std::lround(kGlassCornerDips * dpi_scale_));
    Color tint = theme_.glass_style ? theme_.glass.tint : theme_.background;
    if (!theme_.glass_style && has_skin_ && painter_ && painter_->style().background) {
        tint = *painter_->style().background;  // a skin's own alpha is its tint
    }
    if (theme_.glass_style || tint.a == 255) {
        tint.a = static_cast<uint8_t>(std::lround(backdrop_.tint_alpha * 255.0f));
    }
    render_ctx_.backdrop_tint = tint;
}

void CandidateWindow::fall_back_to_opaque() {
    if (!glass_window_ || !backdrop_.translucent) return;
    glass_failed_ = true;
    if (apply_glass_backdrop() && d2d_renderer_) {
        d2d_renderer_->finalize();
        delete d2d_renderer_;
        d2d_renderer_ = nullptr;
        if (backend_ == RenderBackend::D2D) init_d2d_renderer();
    }
}

void CandidateWindow::refresh_system_appearance() {
    if (!hwnd_ || !config_) return;
    refresh_backdrop_facts();
    // "Follow system", high contrast: the theme again. A change of window kind (a skin's backdrop
    // coming or going) waits for the next update, which makes the window again.
    set_theme(build_theme_from_config(*config_));
    if (glass_window_ && apply_glass_backdrop() && d2d_renderer_) {
        d2d_renderer_->finalize();
        delete d2d_renderer_;
        d2d_renderer_ = nullptr;
        if (backend_ == RenderBackend::D2D) init_d2d_renderer();
    }
}

bool CandidateWindow::skin_images_active() const {
    return has_skin_ && !render_ctx_.high_contrast && backend_ == RenderBackend::D2D &&
           d2d_renderer_ != nullptr;
}

bool CandidateWindow::draws_with_d2d() const {
    return backend_ == RenderBackend::D2D && d2d_renderer_ != nullptr;
}

// Also where there is no painter (the TSF modules): the geometry comes with the configuration.
bool CandidateWindow::skin_corners() const {
    return config_ && config_->skin_applied;
}

int CandidateWindow::box_corner_radius() const {
    if (glass_window_) {
        if (glass_layered_) return backdrop_.square ? 0 : glass_layered_corner();
        if (backdrop_.square || (backdrop_.translucent && !backdrop_.dwm_corners)) return 0;
        return static_cast<int>(std::lround(kGlassCornerDips * dpi_scale_));
    }
    const int corner = (std::max)(0, window_corner_);
    // The window region takes the corner ellipse's size, half of it is the radius.
    return layered_ ? corner : corner / 2;
}

bool CandidateWindow::refresh_window_mode() {
    if (!hwnd_ || !config_ ||
        (wants_layered() == layered_ && wants_glass_window() == glass_window_ &&
         wants_glass_layered() == glass_layered_)) {
        return false;
    }
    const HWND owner = GetWindow(hwnd_, GW_OWNER);
    const Config* config = config_;
    const bool had_caret = has_last_caret_rect_;
    const RECT caret = last_caret_rect_;
    const CandidatePlacementSide side = placement_side_;
    const HMONITOR monitor = placement_monitor_;
    destroy();
    sparkle_text_.clear();  // its timer went with the window
    sparkle_animating_ = false;
    render_ctx_.sparkle_t = -1.0f;
    if (!create(owner, *config) && !(owner && create(nullptr, *config))) return false;
    has_last_caret_rect_ = had_caret;
    last_caret_rect_ = caret;
    placement_side_ = side;
    placement_monitor_ = monitor;
    return true;
}

bool CandidateWindow::create(HWND owner, const Config& config) {
    if (hwnd_ && IsWindow(hwnd_)) {
        config_ = &config;
        select_skin();
        return true;
    }
    if (hwnd_) {
        destroy();
    }

    config_ = &config;
    select_skin();
    if (!facts_override_) refresh_backdrop_facts();
    env_tint_percent_ = glass_tint_from_environment();
    theme_ = build_theme_from_config(config);  // the backdrop plan below needs it
    layered_ = wants_layered();
    glass_window_ = wants_glass_window();
    backdrop_ = {};
    glass_layered_ = glass_window_ && planned_backdrop().layered;
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandle(nullptr);
    wc.lpszClassName = L"ZhiyiIMECandidateWindow";
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassExW(&wc);
    ScopedDpiAwarenessContext dpi_context(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    hwnd_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE |
                                (per_pixel_window() ? WS_EX_LAYERED : 0),
                            L"ZhiyiIMECandidateWindow", L"", WS_POPUP, 0, 0, 300, 30,
                            owner, nullptr, GetModuleHandle(nullptr), this);
    if (hwnd_) {
        SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        render_ctx_.high_contrast = high_contrast_enabled();
        render_theme_ = theme_for_rendering(theme_, render_ctx_.high_contrast);
        dpi_scale_ = dpi_to_scale(effective_dpi());
        if (dpi_scale_ <= 0.0f) {
            dpi_scale_ = 1.0f;
        }
        // Before the renderer: a translucent box needs a per-pixel-alpha one.
        apply_glass_backdrop();
        if (config.render_backend != "gdi") set_render_backend(RenderBackend::D2D);
        refresh_preedit_cursor_width();
        init_gdi_renderer();
    }
    return hwnd_ != nullptr;
}

bool CandidateWindow::ensure_created(HWND owner) {
    if (owner && !IsWindow(owner)) {
        return false;
    }
    if (!is_created()) {
        if (!config_) {
            return false;
        }
        const Config* config = config_;
        if (hwnd_) {
            destroy();
        }
        if (!create(owner, *config)) {
            return false;
        }
    }
    const bool was_visible = is_visible();
    if (!owner_matches(owner) && was_visible) {
        hide();
    }
    set_owner(owner);
    if (was_visible && owner_matches(owner)) {
        show();
    }
    return is_created() && owner_matches(owner);
}

bool CandidateWindow::ensure_created_with_ownerless_fallback(HWND preferred_owner,
                                                             bool* ownerless) {
    if (ownerless) {
        *ownerless = false;
    }
    if (ensure_created(preferred_owner)) {
        return true;
    }

    // A normal-integrity server cannot always bind its popup to an elevated host.
    // Keep the candidate available as an ownerless topmost window in that case.
    if (!preferred_owner || !config_) {
        return false;
    }
    const Config* config = config_;
    set_owner(nullptr);
    if (!is_created() && !create(nullptr, *config)) {
        return false;
    }
    if (!owner_matches(nullptr)) {
        return false;
    }
    if (ownerless) {
        *ownerless = true;
    }
    return true;
}

void CandidateWindow::init_gdi_renderer() {
    ScopedDpiAwarenessContext dpi_context(GetWindowDpiAwarenessContext(hwnd_));
    gdi_renderer_ = new GdiRenderer();
    gdi_renderer_->initialize(hwnd_, render_theme_, effective_dpi());
}
void CandidateWindow::init_d2d_renderer() {
    ScopedDpiAwarenessContext dpi_context(GetWindowDpiAwarenessContext(hwnd_));
    d2d_renderer_ = new D2DRenderer();
    const bool translucent = glass_window_ && backdrop_.translucent;
    if (!d2d_renderer_->initialize(render_theme_, effective_dpi(),
                                   per_pixel_window() || translucent)) {
        delete d2d_renderer_;
        d2d_renderer_ = nullptr;
        backend_ = RenderBackend::GDI;
        if (layered_) layered_failed_ = true;
        if (translucent) fall_back_to_opaque();  // GDI cannot draw over the backdrop
    }
}

void CandidateWindow::paint(HDC hdc, const RECT& rect) {
    render_ctx_.skin =
        has_skin_ && !render_ctx_.high_contrast ? &painter_->style() : nullptr;
    render_ctx_.painter = skin_images_active() ? painter_.get() : nullptr;
    render_ctx_.scale = dpi_scale_;
    render_ctx_.true_corner = skin_corners();
    // The skin's crash guard around drawing its images on screen.
    struct BoxGuard {
        SkinPainter* painter;
        bool drawn = false;
        ~BoxGuard() {
            if (painter) painter->end_box(drawn);
        }
    } guard{offscreen_ ? nullptr : render_ctx_.painter};
    if (guard.painter) guard.painter->begin_box(dpi_scale_);
    sync_glass_context();
    // Over the backdrop the box is drawn with alpha into a 32-bit surface and copied with it:
    // the window's surface keeps the alpha where the frame is extended over it, and a window
    // DC target would lose it.
    HDC target = hdc;
    RECT target_rect = rect;
    // (The layered glass window is drawn into that surface already: present_glass_layered.)
    const bool through_surface = render_ctx_.translucent && !offscreen_ && !glass_layered_ &&
                                 backend_ == RenderBackend::D2D && d2d_renderer_;
    if (through_surface) {
        const SIZE size = {rect.right - rect.left, rect.bottom - rect.top};
        if (ensure_glass_surface(hdc, size)) {
            target = glass_dc_;
            target_rect = {0, 0, size.cx, size.cy};
        }
    }
    if (backend_ == RenderBackend::D2D && d2d_renderer_ && (!through_surface || target != hdc)) {
        HRESULT hr = d2d_renderer_->render(target, target_rect, render_ctx_);
        if (SUCCEEDED(hr) && through_surface) {
            GdiFlush();
            BitBlt(hdc, rect.left, rect.top, target_rect.right, target_rect.bottom, target, 0, 0,
                   SRCCOPY);
        }
        if (SUCCEEDED(hr)) {
            guard.drawn = true;
            return;
        }
        // A lost device (driver reset, adapter change) needs a new target. Any other failure
        // leaves this window on GDI until the configuration selects D2D again, so a broken
        // renderer never shows as an empty window.
        d2d_renderer_->finalize();
        delete d2d_renderer_;
        d2d_renderer_ = nullptr;
        if (hr == D2DERR_RECREATE_TARGET) {
            init_d2d_renderer();
            if (d2d_renderer_) {
                hr = d2d_renderer_->render(target, target_rect, render_ctx_);
                if (SUCCEEDED(hr)) {
                    if (through_surface) {
                        GdiFlush();
                        BitBlt(hdc, rect.left, rect.top, target_rect.right, target_rect.bottom,
                               target, 0, 0, SRCCOPY);
                    }
                    guard.drawn = true;
                    return;
                }
                d2d_renderer_->finalize();
                delete d2d_renderer_;
                d2d_renderer_ = nullptr;
            }
        }
        backend_ = RenderBackend::GDI;
        if (layered_) layered_failed_ = true;
    }
    // GDI has no alpha: over the backdrop its box would be see-through.
    if (glass_window_ && backdrop_.translucent) {
        fall_back_to_opaque();
        sync_glass_context();
    }
    render_ctx_.painter = nullptr;
    if (gdi_renderer_)
        gdi_renderer_->render(hdc, rect, render_ctx_);
}

bool CandidateWindow::ensure_glass_surface(HDC compatible, const SIZE& size) {
    const SIZE wanted = {(std::max)(1L, size.cx), (std::max)(1L, size.cy)};
    if (glass_dc_ && wanted.cx == glass_size_.cx && wanted.cy == glass_size_.cy) return true;
    release_glass_surface();
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = wanted.cx;
    info.bmiHeader.biHeight = -wanted.cy;  // top-down
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    glass_dc_ = CreateCompatibleDC(compatible);
    glass_bitmap_ =
        glass_dc_ ? CreateDIBSection(glass_dc_, &info, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (!glass_bitmap_ || !bits) {
        release_glass_surface();
        return false;
    }
    glass_old_bitmap_ = SelectObject(glass_dc_, glass_bitmap_);
    glass_bits_ = bits;
    glass_size_ = wanted;
    return true;
}

void CandidateWindow::release_glass_surface() {
    if (glass_dc_ && glass_old_bitmap_) SelectObject(glass_dc_, glass_old_bitmap_);
    if (glass_bitmap_) DeleteObject(glass_bitmap_);
    if (glass_dc_) DeleteDC(glass_dc_);
    glass_dc_ = nullptr;
    glass_bitmap_ = nullptr;
    glass_old_bitmap_ = nullptr;
    glass_bits_ = nullptr;
    glass_size_ = {};
}

int CandidateWindow::glass_frame_alpha_for_test(int x, int y) const {
    if (!glass_layered_ || !glass_bits_ || x < 0 || y < 0 || x >= glass_size_.cx ||
        y >= glass_size_.cy) {
        return -1;
    }
    GdiFlush();
    const auto* pixels = static_cast<const uint8_t*>(glass_bits_);
    return pixels[(static_cast<std::size_t>(y) * glass_size_.cx + x) * 4 + 3];
}

std::vector<uint8_t> CandidateWindow::glass_frame_for_test(SIZE* size) const {
    if (size) *size = {};
    if (!glass_layered_ || !glass_bits_) return {};
    GdiFlush();
    const auto* pixels = static_cast<const uint8_t*>(glass_bits_);
    if (size) *size = glass_size_;
    return std::vector<uint8_t>(
        pixels, pixels + static_cast<std::size_t>(glass_size_.cx) * glass_size_.cy * 4);
}

// The plain blur (desktop probe 2026-12-09, technique 4): the box with its per-pixel alpha in a
// 32-bit DIB, presented with UpdateLayeredWindow; DWM blurs what is behind the window (the
// accent), the window region keeps the blur inside the rounded box. All in CPU memory, so any
// GPU drives the monitor and a DPI change only draws again at the new size.
void CandidateWindow::present_glass_layered(const POINT* position) {
    if (!glass_layered_ || offscreen_ || !hwnd_ || !render_ctx_.theme) return;
    if (window_width_ <= 0 || window_height_ <= 0) return;
    ScopedDpiAwarenessContext dpi_context(GetWindowDpiAwarenessContext(hwnd_));
    SIZE size = {window_width_, window_height_};
    HDC screen = GetDC(nullptr);
    const bool surface = ensure_glass_surface(screen, size);
    if (screen) ReleaseDC(nullptr, screen);
    if (!surface) {
        glass_failed_ = true;  // the next update makes the plain glass window, opaque
        return;
    }
    GdiFlush();
    std::memset(glass_bits_, 0, static_cast<std::size_t>(size.cx) * size.cy * 4);
    const RECT rect = {0, 0, size.cx, size.cy};
    paint(glass_dc_, rect);
    GdiFlush();
    auto* pixels = static_cast<uint8_t*>(glass_bits_);
    const std::size_t bytes = static_cast<std::size_t>(size.cx) * size.cy * 4;
    if (!draws_with_d2d()) {
        // GDI writes no alpha: the box is opaque, the window region rounds it.
        for (std::size_t i = 3; i < bytes; i += 4) pixels[i] = 255;
    } else if (!theme_.glass_style) {
        // A layered window lets the mouse through where its alpha is 0, and a "glass" skin's
        // background (or picture) may be clear: the least alpha there (1, black: not visible)
        // keeps hover, clicks and the paging arrows on the whole box. The region cuts the
        // corners. (The built-in box always has its tint.)
        for (std::size_t i = 3; i < bytes; i += 4) {
            if (pixels[i] == 0) pixels[i] = 1;
        }
    }
    shape_glass_region(size);
    POINT source = {0, 0};
    POINT destination = position ? *position : POINT{};
    BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    if (!UpdateLayeredWindow(hwnd_, nullptr, position ? &destination : nullptr, &size, glass_dc_,
                             &source, 0, &blend, ULW_ALPHA)) {
        glass_failed_ = true;  // the next update makes the plain glass window, opaque
    }
}

// The layered glass window's region, which keeps DWM's blur inside the box. The built-in box drawn
// by Direct2D: its own outline, every pixel with alpha row by row (review 2026-12-09: a
// CreateRoundRectRgn corner cut up to ~13 anti-aliased pixels a corner, alpha up to 168, and left
// the corner a staircase; no single ellipse size fits D2D's corner at both 96 and 120 DPI). A
// skin (whose clear background has no outline) and GDI: the rounded rectangle.
void CandidateWindow::shape_glass_region(const SIZE& size) {
    const int radius = box_corner_radius();
    const bool from_alpha = theme_.glass_style && radius > 0 && draws_with_d2d();
    if (size.cx == glass_region_size_.cx && size.cy == glass_region_size_.cy &&
        radius == glass_region_radius_ && from_alpha == glass_region_from_alpha_) {
        return;  // the outline depends on these only
    }
    HRGN region = nullptr;
    if (radius > 0 && !from_alpha) {
        region = CreateRoundRectRgn(0, 0, size.cx + 1, size.cy + 1, radius * 2, radius * 2);
        if (!region) return;
    } else if (from_alpha) {
        // One span a row (a rounded rectangle), equal rows merged.
        const auto* pixels = static_cast<const uint8_t*>(glass_bits_);
        std::vector<RECT> spans;
        for (int y = 0; y < size.cy; ++y) {
            const uint8_t* row = pixels + static_cast<std::size_t>(y) * size.cx * 4;
            int left = 0, right = size.cx;
            while (left < size.cx && row[left * 4 + 3] == 0) ++left;
            while (right > left && row[(right - 1) * 4 + 3] == 0) --right;
            if (left >= right) continue;
            if (!spans.empty() && spans.back().bottom == y && spans.back().left == left &&
                spans.back().right == right) {
                spans.back().bottom = y + 1;
            } else {
                spans.push_back({left, y, right, y + 1});
            }
        }
        if (spans.empty()) return;
        std::vector<uint8_t> data(sizeof(RGNDATAHEADER) + spans.size() * sizeof(RECT));
        auto* header = reinterpret_cast<RGNDATAHEADER*>(data.data());
        header->dwSize = sizeof(RGNDATAHEADER);
        header->iType = RDH_RECTANGLES;
        header->nCount = static_cast<DWORD>(spans.size());
        header->nRgnSize = static_cast<DWORD>(spans.size() * sizeof(RECT));
        header->rcBound = {0, 0, size.cx, size.cy};
        std::memcpy(data.data() + sizeof(RGNDATAHEADER), spans.data(),
                    spans.size() * sizeof(RECT));
        region = ExtCreateRegion(nullptr, static_cast<DWORD>(data.size()),
                                 reinterpret_cast<const RGNDATA*>(data.data()));
        if (!region) return;
    }
    // Square (high contrast): no region.
    if (!SetWindowRgn(hwnd_, region, TRUE)) {
        if (region) DeleteObject(region);
        return;
    }
    glass_region_size_ = size;
    glass_region_radius_ = radius;
    glass_region_from_alpha_ = from_alpha;
}

void CandidateWindow::present_layered(const POINT* position) {
    if (glass_layered_) {
        present_glass_layered(position);
        return;
    }
    if (!layered_ || offscreen_ || !hwnd_ || !painter_ || !render_ctx_.theme) return;
    if (window_width_ <= 0 || window_height_ <= 0) return;
    ScopedDpiAwarenessContext dpi_context(GetWindowDpiAwarenessContext(hwnd_));
    const SIZE size = {window_width_, window_height_};
    HDC dc = painter_->begin_frame(size);
    if (!dc) {
        layered_failed_ = true;
        return;
    }
    const RECT rect = {0, 0, size.cx, size.cy};
    paint(dc, rect);
    GdiFlush();
    if (!draws_with_d2d()) painter_->make_frame_opaque(box_corner_radius());
    if (!painter_->present_frame(hwnd_, position)) layered_failed_ = true;
}

void CandidateWindow::request_redraw(const RECT* rect) {
    if (!hwnd_) return;
    if (!per_pixel_window()) {
        InvalidateRect(hwnd_, rect, FALSE);
    } else if (!redraw_pending_ && !offscreen_) {
        redraw_pending_ = PostMessageW(hwnd_, kRedrawMessage, 0, 0) != FALSE;
    }
}

void CandidateWindow::apply_pending_move() {
    if (!pending_move_ || !hwnd_ || !has_last_caret_rect_) return;
    pending_move_ = false;
    ScopedDpiAwarenessContext dpi_context(GetWindowDpiAwarenessContext(hwnd_));
    RECT window_rect = {};
    GetWindowRect(hwnd_, &window_rect);
    POINT target = {};
    if (calculate_target_position(last_caret_rect_, window_rect.right - window_rect.left,
                                  window_rect.bottom - window_rect.top, target)) {
        move_window_now(target.x, target.y);
    }
    sync_overlays();
}

void CandidateWindow::sync_overlays() {
    if (!painter_) return;
    if (offscreen_ || !hwnd_ || !skin_images_active() || window_width_ <= 0 ||
        !IsWindowVisible(hwnd_) || IsIconic(hwnd_)) {
        painter_->hide_overlays();
        return;
    }
    ScopedDpiAwarenessContext dpi_context(GetWindowDpiAwarenessContext(hwnd_));
    SkinOverlayState state;
    state.box = hwnd_;
    if (!GetWindowRect(hwnd_, &state.box_rect)) {
        painter_->hide_overlays();
        return;
    }
    state.scale = dpi_scale_;
    state.corner_radius = box_corner_radius();
    state.above_caret = placement_side_ == CandidatePlacementSide::Above;
    const int caret_height = last_caret_rect_.bottom - last_caret_rect_.top;
    state.has_caret = has_last_caret_rect_ && caret_reliable_ && caret_height > 0 &&
                      caret_height <= static_cast<int>(kMaximumCaretHeightDips * dpi_scale_);
    state.caret = last_caret_rect_;
    painter_->update_overlays(state);
}

bool CandidateWindow::refresh_dpi_scale() {
    if (!hwnd_)
        return false;

    float next_scale = dpi_to_scale(effective_dpi());
    if (next_scale <= 0.0f)
        next_scale = 1.0f;
    if (std::fabs(next_scale - dpi_scale_) < 0.01f)
        return false;

    dpi_scale_ = next_scale;
    return true;
}

bool CandidateWindow::refresh_preedit_cursor_width() {
    const UINT window_dpi = effective_dpi();
    const int minimum_width =
        (std::max)(1, MulDiv(kPreeditCursorMinimumWidthDips, static_cast<int>(window_dpi),
                             USER_DEFAULT_SCREEN_DPI));
    int maximum_width = (std::max)(minimum_width, MulDiv(kPreeditCursorMaximumWidthDips,
                                                         static_cast<int>(window_dpi),
                                                         USER_DEFAULT_SCREEN_DPI));
    const int work_width = monitor_work_width();
    if (work_width > 0) {
        maximum_width =
            (std::max)(minimum_width,
                       (std::min)(maximum_width, (std::max)(1, work_width / 4)));
    }
    const DWORD requested_width = system_caret_width();
    const int bounded_system_width = requested_width > static_cast<DWORD>(maximum_width)
                                         ? maximum_width
                                         : static_cast<int>(requested_width);
    const int next_width = (std::max)(bounded_system_width, minimum_width);
    if (next_width == preedit_cursor_width_) {
        return false;
    }
    preedit_cursor_width_ = next_width;
    return true;
}

void CandidateWindow::clear_preedit_cursor_emphasis() {
    if (hwnd_) {
        KillTimer(hwnd_, kPreeditCursorEmphasisTimerId);
    }
    preedit_cursor_emphasized_ = false;
    render_ctx_.preedit_cursor_emphasized = false;
}

void CandidateWindow::recreate_renderers_for_dpi() {
    ScopedDpiAwarenessContext dpi_context(GetWindowDpiAwarenessContext(hwnd_));
    refresh_preedit_cursor_width();
    mixed_width_ = 0;  // in pixels of the old DPI
    if (gdi_renderer_) {
        gdi_renderer_->finalize();
        gdi_renderer_->initialize(hwnd_, render_theme_, effective_dpi());
    }
    if (d2d_renderer_) {
        d2d_renderer_->finalize();
        delete d2d_renderer_;
        d2d_renderer_ = nullptr;
        if (backend_ == RenderBackend::D2D)
            init_d2d_renderer();
    }
}

void CandidateWindow::destroy() {
    skip_next_show_redraw_ = false;
    pending_move_ = false;
    redraw_pending_ = false;
    clear_preedit_cursor_emphasis();
    if (painter_) painter_->destroy_overlays();
    if (gdi_renderer_) { gdi_renderer_->finalize(); delete gdi_renderer_; gdi_renderer_ = nullptr; }
    if (d2d_renderer_) { d2d_renderer_->finalize(); delete d2d_renderer_; d2d_renderer_ = nullptr; }
    release_glass_surface();
    if (hwnd_) { DestroyWindow(hwnd_); hwnd_ = nullptr; }
    window_name_.clear();
    glass_window_ = false;
    glass_layered_ = false;
    glass_region_size_ = {};
    glass_region_radius_ = 0;
    glass_region_from_alpha_ = false;
    backdrop_ = {};
    window_width_ = 0;
    window_height_ = 0;
    window_corner_ = -1;
    visible_candidate_count_ = 0;
    reset_placement();
}

bool CandidateWindow::is_created() const {
    return hwnd_ && IsWindow(hwnd_);
}

void CandidateWindow::show() {
    if (!is_created()) {
        skip_next_show_redraw_ = false;
        return;
    }

    ScopedDpiAwarenessContext dpi_context(GetWindowDpiAwarenessContext(hwnd_));
    const bool was_visible_before_show = IsWindowVisible(hwnd_) != FALSE;
    const bool restored = restore_if_minimized();
    const bool skin_wants_glass = config_ && config_->skin_applied && config_->skin_glass;
    if ((glass_window_ || skin_wants_glass) && !was_visible_before_show && !facts_override_) {
        // Battery saver and remote sessions come and go without WM_SETTINGCHANGE. (A "glass"
        // skin without the backdrop now gets the glass window again at the next update.)
        const BackdropFacts before = facts_;
        refresh_backdrop_facts();
        if (before.battery_saver != facts_.battery_saver ||
            before.remote_session != facts_.remote_session ||
            before.transparency_enabled != facts_.transparency_enabled ||
            before.composition_enabled != facts_.composition_enabled) {
            refresh_system_appearance();
        }
    }
    const bool skip_redraw = skip_next_show_redraw_ && was_visible_before_show && !restored;

    if ((!was_visible_before_show || restored) && has_last_caret_rect_) {
        RECT wr = {};
        GetWindowRect(hwnd_, &wr);
        POINT target = {};
        if (calculate_target_position(last_caret_rect_,
                                      wr.right - wr.left,
                                      wr.bottom - wr.top,
                                      target)) {
            move_window_now(target.x, target.y);
        }
        pending_move_ = false;
    }
    apply_pending_move();

    // A layered window is shown with its content already there.
    if (per_pixel_window() && !skip_redraw) present_layered(nullptr);
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (!was_visible_before_show && glass_window_ && backdrop_.translucent &&
        backdrop_.method == BackdropMethod::kSystem) {
        // The window is never activated, and the system backdrop of an inactive window may turn
        // solid (NOTES §3): its frame is told it is active (WM_NCACTIVATE below keeps it so).
        // Painting only: focus and the foreground window do not change.
        SendMessageW(hwnd_, WM_NCACTIVATE, TRUE, 0);
    }
    visible_candidate_count_ = row0_rect_count_;
    const bool redraw = !skip_redraw && !per_pixel_window();
    skip_next_show_redraw_ = false;
    if (redraw) {
        RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
    }
    sync_overlays();
}
void CandidateWindow::hide() {
    skip_next_show_redraw_ = false;
    pending_move_ = false;
    clear_preedit_cursor_emphasis();
    if (painter_) painter_->hide_overlays();
    if (hwnd_ && IsWindowVisible(hwnd_))
        ShowWindow(hwnd_, SW_HIDE);
    set_owner(nullptr);
    visible_candidate_count_ = 0;
    kept_gloss_lines_ = 0;
    kept_expanded_gloss_lines_ = 0;
    mixed_width_ = 0;
    set_mixed({});
    name_window();
}

// Another program can minimize the window (screen capture tools hide windows
// that way). SWP_SHOWWINDOW never restores a minimized window, and SetWindowPos
// on one changes only its minimized caption, so every later page would show as
// an empty caption bar until the server restarts. Restore it without
// activating it, and keep it hidden if it was hidden.
bool CandidateWindow::restore_if_minimized() {
    if (!hwnd_ || !IsIconic(hwnd_)) return false;
    const bool visible = IsWindowVisible(hwnd_) != FALSE;
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    if (!visible) ShowWindow(hwnd_, SW_HIDE);
    return true;
}

void CandidateWindow::reset_placement() {
    placement_side_ = CandidatePlacementSide::Unset;
    placement_monitor_ = nullptr;
    has_last_caret_rect_ = false;
    last_caret_rect_ = {};
}

void CandidateWindow::set_owner(HWND owner) {
    skip_next_show_redraw_ = false;
    if (!hwnd_ || (owner && !IsWindow(owner))) {
        return;
    }

    HWND actual_owner = GetWindow(hwnd_, GW_OWNER);
    HWND root_owner = owner ? GetAncestor(owner, GA_ROOT) : nullptr;
    if (actual_owner == owner || (root_owner && actual_owner == root_owner)) {
        return;
    }

    SetWindowLongPtrW(hwnd_, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(owner));
    actual_owner = GetWindow(hwnd_, GW_OWNER);
    if (actual_owner == owner || (root_owner && actual_owner == root_owner)) {
        return;
    }

    if (config_) {
        const Config* config = config_;
        destroy();
        create(owner, *config);
    }
}
bool CandidateWindow::is_visible() const {
    if (!is_created() || IsWindowVisible(hwnd_) == FALSE) {
        return false;
    }
    DWORD cloaked = 0;
    return FAILED(DwmGetWindowAttribute(hwnd_, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) ||
           cloaked == 0;
}
bool CandidateWindow::owner_matches(HWND owner) const {
    if (!is_created() || (owner && !IsWindow(owner))) {
        return false;
    }

    HWND actual_owner = GetWindow(hwnd_, GW_OWNER);
    HWND root_owner = owner ? GetAncestor(owner, GA_ROOT) : nullptr;
    return actual_owner == owner || (root_owner && actual_owner == root_owner);
}
int CandidateWindow::visible_candidate_count() const {
    return visible_candidate_count_;
}
SIZE CandidateWindow::window_size() const {
    RECT rect = {};
    ScopedDpiAwarenessContext dpi_context(GetWindowDpiAwarenessContext(hwnd_));
    if (!hwnd_ || !GetWindowRect(hwnd_, &rect)) {
        return {};
    }
    return {rect.right - rect.left, rect.bottom - rect.top};
}
SIZE CandidateWindow::layout_size() const {
    return {window_width_, window_height_};
}
UINT CandidateWindow::dpi() const {
    ScopedDpiAwarenessContext dpi_context(GetWindowDpiAwarenessContext(hwnd_));
    return hwnd_ ? effective_dpi() : 0;
}
bool CandidateWindow::get_window_rect(RECT* rect) const {
    ScopedDpiAwarenessContext dpi_context(GetWindowDpiAwarenessContext(hwnd_));
    return rect && hwnd_ && IsWindow(hwnd_) && GetWindowRect(hwnd_, rect) != FALSE;
}
void CandidateWindow::set_config(const Config& config) {
    config_ = &config;
    layered_failed_ = false;
    glass_failed_ = false;
    select_skin();
    if (painter_ && !has_skin_) painter_->hide_overlays();
    refresh_preedit_cursor_width();
    set_theme(build_theme_from_config(config));
    RenderBackend next_backend = config.render_backend != "gdi" ? RenderBackend::D2D : RenderBackend::GDI;
    if (d2d_renderer_) {
        d2d_renderer_->finalize();
        delete d2d_renderer_;
        d2d_renderer_ = nullptr;
    }
    set_render_backend(next_backend);
}
void CandidateWindow::set_theme(const Theme& t) {
    skip_next_show_redraw_ = false;
    ScopedDpiAwarenessContext dpi_context(GetWindowDpiAwarenessContext(hwnd_));
    theme_ = t;
    render_ctx_.high_contrast = high_contrast_enabled();
    render_theme_ = theme_for_rendering(theme_, render_ctx_.high_contrast);
    render_ctx_.preedit_cursor_idle = blend_color(
        render_theme_.preedit_text, render_theme_.preedit_cursor,
        kPreeditCursorIdleAccentPercent);
    if (gdi_renderer_) {
        gdi_renderer_->finalize();
        gdi_renderer_->initialize(hwnd_, render_theme_, effective_dpi());
    }
    // Light or dark: DWM's dark mode and border colour follow (the D2D renderer is made again by
    // set_config, or by refresh_system_appearance when translucency changes).
    if (glass_window_ && apply_glass_backdrop() && d2d_renderer_) {
        d2d_renderer_->finalize();
        delete d2d_renderer_;
        d2d_renderer_ = nullptr;
        if (backend_ == RenderBackend::D2D) init_d2d_renderer();
    }
    if (hwnd_ && per_pixel_window())
        request_redraw(nullptr);
    else if (hwnd_)
        RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW | RDW_ALLCHILDREN);
}
void CandidateWindow::set_render_backend(RenderBackend b) {
    skip_next_show_redraw_ = false;
    backend_ = b;
    if (b == RenderBackend::D2D && !d2d_renderer_) init_d2d_renderer();
}
void CandidateWindow::set_page_info(int cur, int tot) {
    skip_next_show_redraw_ = false;
    page_current_ = cur;
    page_total_ = tot;
}
void CandidateWindow::set_preedit(const std::string& preedit) {
    set_preedit(preedit, preedit.size());
}

void CandidateWindow::set_preedit(const std::string& preedit, size_t cursor) {
    set_preedit(preedit, cursor, 0, preedit.size(), preedit.size(), false);
}

void CandidateWindow::set_preedit(const std::string& preedit, size_t cursor,
                                  size_t converted_prefix, size_t focused_start,
                                  size_t focused_end, bool has_syllable_boundaries) {
    skip_next_show_redraw_ = false;
    const size_t next_cursor = clamp_utf8_boundary(preedit, cursor);
    const bool text_changed = preedit != preedit_text_;
    const bool cursor_moved = !text_changed && next_cursor != preedit_cursor_;
    if (text_changed) {
        clear_preedit_cursor_emphasis();
    } else if (cursor_moved) {
        preedit_cursor_emphasized_ =
            hwnd_ && SetTimer(hwnd_, kPreeditCursorEmphasisTimerId,
                              kPreeditCursorEmphasisDurationMs, nullptr) != 0;
    }
    preedit_text_ = preedit;
    preedit_cursor_ = next_cursor;
    converted_prefix_ = clamp_utf8_boundary(preedit, converted_prefix);
    focused_preedit_start_ = clamp_utf8_boundary(preedit, focused_start);
    focused_preedit_end_ = clamp_utf8_boundary(preedit, focused_end);
    preedit_has_syllable_boundaries_ = has_syllable_boundaries;
    if (focused_preedit_start_ < converted_prefix_ ||
        focused_preedit_end_ < focused_preedit_start_) {
        focused_preedit_start_ = preedit.size();
        focused_preedit_end_ = preedit.size();
    } else if (focused_preedit_start_ == 0 && focused_preedit_end_ == 0 &&
               !preedit.empty()) {
        focused_preedit_start_ = preedit.size();
        focused_preedit_end_ = preedit.size();
    }
}
void CandidateWindow::set_layout(const std::string& l) {
    skip_next_show_redraw_ = false;
    layout_orientation_ = l;
    select_skin();
}
void CandidateWindow::set_hovered_candidate(int index) {
    render_ctx_.hovered_target =
        index < 0 ? CandidateHoverTarget::None : CandidateHoverTarget::Candidate;
    render_ctx_.hovered_candidate_index = index;
    request_redraw(nullptr);
}
void CandidateWindow::set_candidate_selection_callback(CandidateSelectionCallback cb) {
    candidate_selection_cb_ = std::move(cb);
}
void CandidateWindow::set_layout_changed_callback(LayoutChangedCallback cb) {
    layout_changed_cb_ = std::move(cb);
}
void CandidateWindow::set_page_callback(PageCallback cb) { page_cb_ = std::move(cb); }
void CandidateWindow::set_draggable(bool draggable) { draggable_ = draggable; }

void CandidateWindow::move_window_now(int x, int y) {
    ScopedDpiAwarenessContext dpi_context(GetWindowDpiAwarenessContext(hwnd_));
    SetWindowPos(hwnd_, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

bool CandidateWindow::calculate_target_position(const RECT& caret_rect, int width, int height,
                                                POINT& target) {
    ScopedDpiAwarenessContext dpi_context(GetWindowDpiAwarenessContext(hwnd_));
    HMONITOR hMon = MonitorFromRect(&caret_rect, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {sizeof(mi)};
    if (!GetMonitorInfo(hMon, &mi))
        return false;
    if (work_area_override_) mi.rcWork = *work_area_override_;

    if (placement_monitor_ != hMon) {
        placement_side_ = CandidatePlacementSide::Unset;
        placement_monitor_ = hMon;
    }

    // The expanded panel keeps its side while open: it grows away from the caret instead.
    const CandidateWindowPlacement placement = calculate_candidate_window_position(
        caret_rect, width, height, kCandidateCaretGapPx, mi.rcWork, placement_side_,
        expanded_open_);
    placement_side_ = placement.side;
    target = placement.position;
    return true;
}

int CandidateWindow::fit_expanded_grid_rows(int full_height, const ExpandedLayout& layout) {
    if (!has_last_caret_rect_) return layout.grid_rows;
    ScopedDpiAwarenessContext dpi_context(GetWindowDpiAwarenessContext(hwnd_));
    HMONITOR monitor = MonitorFromRect(&last_caret_rect_, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {sizeof(info)};
    if (!GetMonitorInfo(monitor, &info)) return layout.grid_rows;
    if (work_area_override_) info.rcWork = *work_area_override_;
    if (placement_monitor_ != monitor) {
        placement_side_ = CandidatePlacementSide::Unset;
        placement_monitor_ = monitor;
    }
    const ExpandedPanelFit fit = fit_expanded_panel(
        last_caret_rect_, full_height, layout.grid_row_pitch, layout.grid_rows,
        kExpandedMinGridRows, kCandidateCaretGapPx, info.rcWork, placement_side_);
    placement_side_ = fit.side;
    return fit.grid_rows;
}

int CandidateWindow::monitor_work_width() const {
    if (display_width_override_ > 0) return display_width_override_;
    ScopedDpiAwarenessContext dpi_context(GetWindowDpiAwarenessContext(hwnd_));
    HMONITOR monitor = nullptr;
    if (has_last_caret_rect_) {
        monitor = MonitorFromRect(&last_caret_rect_, MONITOR_DEFAULTTONEAREST);
    } else {
        HWND foreground = GetForegroundWindow();
        monitor = MonitorFromWindow(foreground ? foreground : hwnd_, MONITOR_DEFAULTTONEAREST);
    }

    MONITORINFO info = {sizeof(info)};
    if (!monitor || !GetMonitorInfoW(monitor, &info)) {
        return 0;
    }
    return info.rcWork.right - info.rcWork.left;
}

void CandidateWindow::update_window_region(int width, int height, int corner) {
    if (!hwnd_ || width <= 0 || height <= 0)
        return;
    if (width == window_width_ && height == window_height_ && corner == window_corner_)
        return;
    if (corner < 0) {
        // The glass window where DWM rounds it, or square: no region (with one DWM would not
        // round the window or draw its border and shadow).
        SetWindowRgn(hwnd_, nullptr, TRUE);
        window_width_ = width;
        window_height_ = height;
        window_corner_ = corner;
        return;
    }

    HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1, corner, corner);
    if (region) {
        if (SetWindowRgn(hwnd_, region, TRUE)) {
            window_width_ = width;
            window_height_ = height;
            window_corner_ = corner;
        } else {
            DeleteObject(region);
        }
    }
}

void CandidateWindow::move_to_caret(const RECT& caretRect) {
    if (!hwnd_) return;
    skip_next_show_redraw_ = false;
    refresh_window_mode();
    if (!hwnd_) return;

    ScopedDpiAwarenessContext dpi_context(GetWindowDpiAwarenessContext(hwnd_));

    has_last_caret_rect_ = true;
    last_caret_rect_ = caretRect;

    // A layered window keeps its old picture while it moves: on the same monitor it moves
    // together with the new content (the message covers a caller that does not update).
    if (per_pixel_window() && IsWindowVisible(hwnd_) &&
        MonitorFromRect(&caretRect, MONITOR_DEFAULTTONEAREST) ==
            MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST)) {
        if (!pending_move_) {
            pending_move_ = true;
            PostMessageW(hwnd_, kApplyMoveMessage, 0, 0);
        }
        return;
    }
    pending_move_ = false;

    RECT wr = {};
    GetWindowRect(hwnd_, &wr);
    int ww = wr.right - wr.left;
    int wh = wr.bottom - wr.top;

    POINT target = {};
    if (!calculate_target_position(caretRect, ww, wh, target))
        return;

    move_window_now(target.x, target.y);
    if (refresh_dpi_scale()) {
        recreate_renderers_for_dpi();
        update_content(page_);
    }
}

void CandidateWindow::move_to_screen_position(int x, int y) {
    if (!hwnd_) {
        return;
    }
    skip_next_show_redraw_ = false;
    pending_move_ = false;
    ScopedDpiAwarenessContext dpi_context(GetWindowDpiAwarenessContext(hwnd_));
    move_window_now(x, y);
    if (refresh_dpi_scale()) {
        recreate_renderers_for_dpi();
        update_content(page_);
    }
    sync_overlays();
}

void CandidateWindow::set_mixed(const MixedView& view, const MixedTexts& texts) {
    // The changed words are marked for a moment; the same ones again are not marked anew.
    const bool same_changed = view.changed == mixed_changed_;
    const bool mark_over = same_changed && mixed_view_.changed.empty();
    mixed_view_ = view;
    mixed_texts_ = texts;
    mixed_changed_ = view.changed;
    if (mark_over) mixed_view_.changed.clear();
    if (!view.open) mixed_width_ = 0;
    if (!hwnd_ || offscreen_ || same_changed) return;
    KillTimer(hwnd_, kMixedChangedTimerId);
    if (!view.changed.empty()) {
        SetTimer(hwnd_, kMixedChangedTimerId, static_cast<UINT>(config_->mixed.changed_ms), nullptr);
    }
}

// Screen readers: the window's name is the sentence of 混输.
void CandidateWindow::name_window() {
    std::wstring name = mixed_view_.open ? utf8_to_wstring(mixed_view_.text) : std::wstring();
    if (!hwnd_ || name == window_name_) return;
    window_name_ = std::move(name);
    SetWindowTextW(hwnd_, window_name_.c_str());
}

void CandidateWindow::rebuild_render_context(const LayoutConfig& cfg, int window_width) {
    render_ctx_.rects = &candidate_rects_;
    render_ctx_.theme = &render_theme_;
    render_ctx_.layout_cfg = &cfg;
    render_ctx_.mixed = mixed_view_.open ? &mixed_layout_ : nullptr;
    render_ctx_.preedit = mixed_view_.open ? std::string() : preedit_text_;
    render_ctx_.preedit_cursor = preedit_cursor_;
    render_ctx_.preedit_cursor_emphasized = preedit_cursor_emphasized_;
    render_ctx_.preedit_cursor_idle = blend_color(
        render_theme_.preedit_text, render_theme_.preedit_cursor,
        kPreeditCursorIdleAccentPercent);
    render_ctx_.page_current = page_current_;
    render_ctx_.page_total = page_total_;
    render_ctx_.highlighted = page_.candidates.empty() || aux_error_ ? -1 : page_.highlighted;
    render_ctx_.candidates_greyed = aux_error_ && !page_.candidates.empty();

    // Page nav placement depends on layout orientation
    render_ctx_.prev_button_rect = {};
    render_ctx_.next_button_rect = {};
    render_ctx_.nav_separator_x = 0;
    if (page_total_ > 1 && !candidate_rects_.empty()) {
        auto& last = candidate_rects_.back();
        const bool glass = theme_.glass_style;
        const PageNavigationMetrics nav = candidate_page_navigation_metrics(dpi(), glass);
        const int pw = nav.button_width;
        const int nw = nav.button_width;
        int nav_h = last.highlight_rect.bottom - last.highlight_rect.top;

        if (glass) {
            // NOTES §2: 22 x 28 buttons; horizontal after a line beside the last pill, centred on
            // its row; vertical below the last pill (2 below it, 2 in from its left).
            const int two = MulDiv(2, static_cast<int>(dpi()), USER_DEFAULT_SCREEN_DPI);
            int nav_x = 0, nav_y = 0;
            nav_h = nav.button_height;
            if (layout_orientation_ == "vertical") {
                nav_x = last.highlight_rect.left + two;
                nav_y = last.highlight_rect.bottom + two;
            } else {
                render_ctx_.nav_separator_x = last.highlight_rect.right + nav.separator_offset;
                nav_x = last.highlight_rect.right + nav.leading_gap;
                nav_y = (last.highlight_rect.top + last.highlight_rect.bottom - nav_h) / 2;
            }
            render_ctx_.prev_button_rect = {nav_x, nav_y, nav_x + pw, nav_y + nav_h};
            render_ctx_.next_button_rect = {nav_x + pw + nav.gap, nav_y,
                                            nav_x + pw + nav.gap + nw, nav_y + nav_h};
            render_ctx_.page_indicator_rect = {};
        } else if (layout_orientation_ == "vertical") {
            // Vertical layout: nav buttons at bottom-left, use text row height (no highlight padding)
            nav_h = last.text_rect.bottom - last.text_rect.top;
            int nav_y = last.text_rect.bottom;
            int nav_x = cfg.margin_x;
            render_ctx_.prev_button_rect = {nav_x, nav_y, nav_x + pw, nav_y + nav_h};
            render_ctx_.next_button_rect = {nav_x + pw + nav.gap, nav_y,
                                            nav_x + pw + nav.gap + nw, nav_y + nav_h};
            render_ctx_.page_indicator_rect = {};
        } else {
            // Horizontal layout: nav buttons after last candidate, same row
            int nav_y = last.highlight_rect.top;
            int x = last.highlight_rect.right + nav.leading_gap;
            render_ctx_.prev_button_rect = {x, nav_y, x + pw, nav_y + nav_h};
            render_ctx_.next_button_rect = {x + pw + nav.gap, nav_y,
                                            x + pw + nav.gap + nw, nav_y + nav_h};
            render_ctx_.page_indicator_rect = {};
        }
    }

    // Issue #69: the closed bar's open button, after the page arrows (or the last candidate when
    // there are none). The open panel's comes with its layout (update_content).
    render_ctx_.expand_button_rect = {};
    render_ctx_.expand_button_open = false;
    render_ctx_.scrollbar_track_rect = {};
    render_ctx_.scrollbar_thumb_rect = {};
    if (!expanded_open_ && expanded_view_.expandable && layout_orientation_ == "horizontal" &&
        !candidate_rects_.empty()) {
        const bool glass = theme_.glass_style;
        const PageNavigationMetrics nav = candidate_page_navigation_metrics(dpi(), glass);
        const int width = expanded_button_width(dpi(), glass);
        RECT button = {};
        if (page_total_ > 1) {
            button = render_ctx_.next_button_rect;
            button.left = button.right + nav.gap;
        } else {
            const RECT& last = candidate_rects_.back().highlight_rect;
            button.left = last.right + nav.leading_gap;
            button.top = last.top;
            button.bottom = last.bottom;
            if (glass) {
                button.top = (last.top + last.bottom - nav.button_height) / 2;
                button.bottom = button.top + nav.button_height;
            }
        }
        button.right = button.left + width;
        render_ctx_.expand_button_rect = button;
    }
}

void CandidateWindow::update(const CandidatePresentationPage& presentation) {
    CandidatePage page;
    page.page_index = presentation.page_index;
    page.page_offset = presentation.page_offset;
    page.page_size = presentation.page_size;
    page.extent = presentation.extent;
    page.highlighted = presentation.highlighted;
    page.candidates.reserve(presentation.items.size());
    for (const CandidatePresentationItem& item : presentation.items) {
        Candidate candidate;
        candidate.text = item.text;
        candidate.comment = item.hint;
        candidate.recommended = item.recommended;
        candidate.gloss = item.gloss;
        page.candidates.push_back(std::move(candidate));
    }
    update(page);
}

void CandidateWindow::update_sparkle(const CandidatePage& page) {
    std::string text;
    for (const Candidate& c : page.candidates) {
        if (c.recommended) {
            text = c.text;
            break;
        }
    }
    if (text == sparkle_text_) return;
    sparkle_text_ = text;
    if (text.empty() || !hwnd_ || offscreen_) {
        if (hwnd_) KillTimer(hwnd_, kSparkleTimerId);
        sparkle_animating_ = false;
        render_ctx_.sparkle_t = -1.0f;
        return;
    }
    sparkle_start_ms_ = GetTickCount64();
    sparkle_animating_ = SetTimer(hwnd_, kSparkleTimerId, kSparkleFrameMs, nullptr) != 0;
    render_ctx_.sparkle_t = sparkle_animating_ ? 0.0f : -1.0f;
}

void CandidateWindow::tick_sparkle() {
    const unsigned long long elapsed = GetTickCount64() - sparkle_start_ms_;
    if (!sparkle_animating_ || elapsed >= kSparkleDurationMs) {
        KillTimer(hwnd_, kSparkleTimerId);
        sparkle_animating_ = false;
        render_ctx_.sparkle_t = -1.0f;
    } else {
        render_ctx_.sparkle_t = static_cast<float>(elapsed) / 1000.0f;
    }
    for (const auto& cr : candidate_rects_) {
        if (cr.recommended) request_redraw(&cr.highlight_rect);
    }
}

void CandidateWindow::update(const CandidatePage& page) {
    const bool was_visible = hwnd_ && IsWindowVisible(hwnd_) != FALSE;
    const bool recreated = refresh_window_mode();
    update_content(page);
    if (recreated && was_visible) show();
}

void CandidateWindow::update_content(const CandidatePage& page) {
    if (!hwnd_) {
        skip_next_show_redraw_ = false;
        return;
    }
    restore_if_minimized();
    skip_next_show_redraw_ = IsWindowVisible(hwnd_) != FALSE;
    ScopedDpiAwarenessContext dpi_context(GetWindowDpiAwarenessContext(hwnd_));
    if (refresh_dpi_scale())
        recreate_renderers_for_dpi();

    page_ = page;
    update_sparkle(page);
    candidate_rects_.clear();

    // Apply DPI scaling to pixel values (like Weasel's Layout constructor). The glass look has
    // metrics of its own; a skin keeps the configuration's (its geometry is already in it).
    scaled_cfg_ = theme_.glass_style ? glass_layout_config(config_->layout_config)
                                     : config_->layout_config;
    float s = dpi_scale_;
    scaled_cfg_.margin_x = (int)(scaled_cfg_.margin_x * s);
    scaled_cfg_.margin_y = (int)(scaled_cfg_.margin_y * s);
    scaled_cfg_.spacing = (int)(scaled_cfg_.spacing * s);
    scaled_cfg_.candidate_spacing = (int)(scaled_cfg_.candidate_spacing * s);
    scaled_cfg_.row_spacing = (int)(scaled_cfg_.row_spacing * s);
    scaled_cfg_.hilite_padding_x = (int)(scaled_cfg_.hilite_padding_x * s);
    scaled_cfg_.hilite_padding_y = (int)(scaled_cfg_.hilite_padding_y * s);
    scaled_cfg_.round_corner = (int)(scaled_cfg_.round_corner * s);
    scaled_cfg_.round_corner_ex = (int)(scaled_cfg_.round_corner_ex * s);
    scaled_cfg_.border_width = (int)(scaled_cfg_.border_width * s);
    scaled_cfg_.preedit_confirmed_gap = (int)(scaled_cfg_.preedit_confirmed_gap * s);
    scaled_cfg_.preedit_boundary_gap = (int)(scaled_cfg_.preedit_boundary_gap * s);
    scaled_cfg_.min_width = (int)(scaled_cfg_.min_width * s);
    scaled_cfg_.max_width = (int)(scaled_cfg_.max_width * s);
    scaled_cfg_.max_height = (int)(scaled_cfg_.max_height * s);
    scaled_cfg_.expanded_cell_min_width = (int)(scaled_cfg_.expanded_cell_min_width * s);
    int work_width = monitor_work_width();
    if (work_width > 0) {
        int window_width_limit = work_width;
        if (scaled_cfg_.max_width <= 0) {
            window_width_limit = calculate_auto_candidate_window_max_width(work_width, s);
        }
        int layout_width =
            (std::max)(1, window_width_limit - scaled_cfg_.border_width * 2);
        if (scaled_cfg_.max_width <= 0 || scaled_cfg_.max_width > layout_width) {
            scaled_cfg_.max_width = layout_width;
        }
        if (scaled_cfg_.min_width > layout_width) {
            scaled_cfg_.min_width = layout_width;
        }
    }
    auto& cfg = scaled_cfg_;
    HDC hdc = GetDC(hwnd_);
    const UINT window_dpi = effective_dpi();
    GlassLayout glass_layout;
    glass_layout.enabled = theme_.glass_style;
    // The padding outside the pills: what the scaled margin leaves beside the pill's padding.
    glass_layout.edge = (std::max)(0, cfg.margin_x - cfg.hilite_padding_x);
    // Horizontal learning mode: the translations' lines under the candidates never shrink while
    // the window shows, and one is kept from the start, so typing does not make the window jump.
    const bool learning_mode = !config_->chinese_gloss_target.empty() ||
                               !config_->english_gloss_target.empty();
    const int min_gloss_lines = (std::max)(kept_gloss_lines_, learning_mode ? 1 : 0);
    // Issue #69: the expanded panel (horizontal only). Its width and rows are fixed while it stays
    // open on this page; a new page or closing starts afresh.
    const bool horizontal = layout_orientation_ == "horizontal";
    expanded_open_ = horizontal && expanded_view_.open && expanded_view_.columns > 0 &&
                     !page.candidates.empty();
    if (!expanded_open_ || expanded_view_.row0_offset != expanded_row0_offset_) {
        expanded_panel_width_ = 0;
        expanded_grid_rows_ = 0;
        expanded_first_row_ = -1;
        wheel_remainder_ = 0;
        kept_expanded_gloss_lines_ = 0;
    }
    expanded_row0_offset_ = expanded_open_ ? expanded_view_.row0_offset : -1;
    // The closed bar keeps the button's room while the panel is on for the session, drawn or
    // not (expandable), so the bar's width never depends on it (#81).
    const int expand_button_w = horizontal && (expanded_open_ || expanded_view_.allowed ||
                                               expanded_view_.expandable)
                                    ? expanded_button_width(window_dpi, theme_.glass_style)
                                    : 0;
    ExpandedLayout expanded;
    auto calculate_layout = [&]() {
        if (expanded_open_) {
            ExpandedLayoutRequest request;
            request.row0 = &page.candidates;
            request.view = &expanded_view_;
            request.font_name = config_->font_name;
            request.font_size = config_->font_size;
            request.cfg = &cfg;
            request.dpi = window_dpi;
            request.letter_labels = letter_labels_;
            request.glass = glass_layout;
            request.min_gloss_lines = (std::max)(min_gloss_lines, kept_expanded_gloss_lines_);
            request.page_total = page_total_;
            request.panel_width = expanded_panel_width_;
            request.grid_rows =
                expanded_grid_rows_ > 0 ? expanded_grid_rows_ : kExpandedVisibleGridRows;
            // The engine scrolls for the rows it assumes; with fewer the window scrolls itself.
            request.first_row = request.grid_rows < kExpandedVisibleGridRows &&
                                        expanded_first_row_ >= 0
                                    ? expanded_first_row_
                                    : expanded_view_.scroll_row;
            expanded = calculate_expanded_layout(hdc, request);
            LayoutResult result;
            result.rects = expanded.rects;
            result.width = expanded.width;
            result.height = expanded.height;
            result.row_height = expanded.row_height;
            result.gloss_lines = expanded.gloss_lines;
            return result;
        }
        if (horizontal) {
            return calculate_horizontal_layout(
                hdc, page.candidates, config_->font_name, config_->font_size, cfg, page_total_,
                window_dpi, letter_labels_, glass_layout, min_gloss_lines, expand_button_w);
        }
        return calculate_vertical_layout(
            hdc, page.candidates, config_->font_name, config_->font_size, cfg, window_dpi,
            letter_labels_, glass_layout);
    };
    LayoutResult lr = calculate_layout();
    // The panel's band lines stay with the panel; the bar keeps its own (closing the panel shows
    // the bar as tall as before).
    if (expanded_open_) {
        kept_expanded_gloss_lines_ = (std::max)(kept_expanded_gloss_lines_, lr.gloss_lines);
    } else {
        kept_gloss_lines_ = (std::max)(kept_gloss_lines_, lr.gloss_lines);
    }
    if (page.extent.known_count > 0 ||
        page.extent.state != CandidateExtentState::kExhausted) {
        int visible_count =
            expanded_open_ ? expanded.row0_count : static_cast<int>(lr.rects.size());
        bool has_next = candidate_extent_may_continue(
            page.extent, page.page_offset + visible_count);
        int adjusted_page_total = page_current_ + (has_next ? 1 : 0);
        bool nav_visibility_changed = (page_total_ > 1) != (adjusted_page_total > 1);
        page_total_ = adjusted_page_total;
        if (nav_visibility_changed) {
            lr = calculate_layout();
        }
    }

    render_ctx_.preedit_runs.clear();
    render_ctx_.preedit_cursor_rect = {};
    render_ctx_.preedit_cursor_in_focus = false;
    render_ctx_.preedit_icon_rect = {};
    const bool high_contrast = high_contrast_enabled();
    if (render_ctx_.high_contrast != high_contrast) {
        render_ctx_.high_contrast = high_contrast;
        render_theme_ = theme_for_rendering(theme_, high_contrast);
        if (gdi_renderer_) {
            gdi_renderer_->finalize();
            gdi_renderer_->initialize(hwnd_, render_theme_, window_dpi);
        }
    } else {
        render_theme_ = theme_for_rendering(theme_, high_contrast);
    }
    const int converted_active_gap = (std::max)(0, cfg.preedit_confirmed_gap);
    const int focused_boundary_gap = (std::max)(0, cfg.preedit_boundary_gap);
    const int preedit_cursor_text_gap =
        (std::max)(1, MulDiv(kPreeditCursorTextGapDips, static_cast<int>(window_dpi),
                             USER_DEFAULT_SCREEN_DPI));
    const int preedit_cursor_slot_width =
        preedit_cursor_width_ + preedit_cursor_text_gap * 2;
    // The list goes under the preedit or the line of 混输.
    const auto move_list_down = [&](int distance) {
        for (auto& cr : lr.rects) {
            cr.label_rect.top += distance;       cr.label_rect.bottom += distance;
            cr.text_rect.top += distance;        cr.text_rect.bottom += distance;
            cr.comment_rect.top += distance;     cr.comment_rect.bottom += distance;
            cr.highlight_rect.top += distance;   cr.highlight_rect.bottom += distance;
            cr.mark_rect.top += distance;        cr.mark_rect.bottom += distance;
            cr.gloss_rect.top += distance;       cr.gloss_rect.bottom += distance;
        }
        OffsetRect(&expanded.expand_button, 0, distance);
        OffsetRect(&expanded.scrollbar_track, 0, distance);
        OffsetRect(&expanded.scrollbar_thumb, 0, distance);
    };
    if (mixed_view_.open) {
        const bool list_below = !lr.rects.empty();
        MixedLayoutRequest request;
        request.view = &mixed_view_;
        request.texts = &mixed_texts_;
        request.cfg = &cfg;
        request.font_name = theme_.font_name;
        request.font_size = theme_.font_size;
        request.small_font_size = theme_.preedit_font_size;
        request.dpi = window_dpi;
        request.min_width = (std::max)(lr.width, mixed_width_);
        request.caret_width = (std::max)(preedit_cursor_width_, static_cast<int>(std::lround(2 * dpi_scale_)));
        request.list_below = list_below;
        mixed_layout_ = calculate_mixed_layout(hdc, request);
        move_list_down(mixed_layout_.height);
        // The panel's button and scroll bar stay at the right edge under a line wider than the panel.
        for (RECT* part : {&expanded.expand_button, &expanded.scrollbar_track, &expanded.scrollbar_thumb}) {
            if (!IsRectEmpty(part)) OffsetRect(part, mixed_layout_.width - lr.width, 0);
        }
        lr.width = mixed_layout_.width;
        lr.height = mixed_layout_.height + (list_below ? lr.height : cfg.margin_y * 2);
    }
    // Preedit layout is measured once and shared by GDI and D2D renderers.
    if (!mixed_view_.open && !preedit_text_.empty()) {
        HFONT hf = CreateFontW(-MulDiv(theme_.preedit_font_size,
                                      window_dpi, 72),
                               0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                               DEFAULT_PITCH | FF_DONTCARE, theme_.font_name.c_str());
        TEXTMETRICW metrics = {};
        int text_height = lr.row_height;
        if (hf) {
            HFONT old = (HFONT)SelectObject(hdc, hf);
            if (GetTextMetricsW(hdc, &metrics) && metrics.tmHeight > 0) {
                text_height = metrics.tmHeight;
            }
            SelectObject(hdc, old);
        }
        const int row_h = lr.row_height > 0 ? lr.row_height : text_height;
        // A skin's icon at the left of the line moves the text right.
        int icon_width = 0, icon_height = 0, icon_space = 0;
        if (skin_images_active() && painter_->style().preedit_icon_width > 0) {
            const SkinStyle& style = painter_->style();
            icon_width = (std::max)(1, static_cast<int>(std::lround(
                                           style.preedit_icon_width * dpi_scale_)));
            icon_height = (std::max)(1, static_cast<int>(std::lround(
                                            style.preedit_icon_height * dpi_scale_)));
            icon_space = icon_width + static_cast<int>(std::lround(
                                          style.preedit_icon_gap * dpi_scale_));
        }
        const int text_left = cfg.margin_x + icon_space;
        const int content_height =
            (std::max)((std::max)(text_height, row_h), icon_height);
        const int text_top = cfg.margin_y + (content_height - text_height) / 2;
        int x = text_left;
        if (icon_space > 0) {
            const int icon_top = cfg.margin_y + (content_height - icon_height) / 2;
            render_ctx_.preedit_icon_rect = {cfg.margin_x, icon_top, cfg.margin_x + icon_width,
                                             icon_top + icon_height};
        }

        const std::size_t converted = (std::min)(converted_prefix_, preedit_text_.size());
        const std::size_t focused_start =
            (std::max)(converted, (std::min)(focused_preedit_start_, preedit_text_.size()));
        const std::size_t focused_end =
            (std::max)(focused_start, (std::min)(focused_preedit_end_, preedit_text_.size()));
        const std::string converted_text = preedit_text_.substr(0, converted);
        if (!converted_text.empty()) {
            append_preedit_runs(render_ctx_, hdc, hf, converted_text,
                                PreeditRunKind::Converted, preedit_has_syllable_boundaries_, false,
                                text_top, text_height, x);
            x += converted_active_gap;
        }

        const std::string before_focus = preedit_text_.substr(converted, focused_start - converted);
        append_preedit_runs(render_ctx_, hdc, hf, before_focus, PreeditRunKind::Active,
                            preedit_has_syllable_boundaries_, false, text_top, text_height, x);
        const std::string focused_text =
            preedit_text_.substr(focused_start, focused_end - focused_start);
        if (!focused_text.empty()) {
            if (!before_focus.empty()) x += focused_boundary_gap;
            append_preedit_runs(render_ctx_, hdc, hf, focused_text, PreeditRunKind::Active,
                                preedit_has_syllable_boundaries_, true, text_top, text_height, x);
            if (focused_end < preedit_text_.size()) x += focused_boundary_gap;
        }
        const std::string after_focus = preedit_text_.substr(focused_end);
        append_preedit_runs(render_ctx_, hdc, hf, after_focus, PreeditRunKind::Active,
                            preedit_has_syllable_boundaries_, false, text_top, text_height, x);
        const std::size_t aux_suffix =
            aux_suffix_bytes_ <= preedit_text_.size() - converted ? aux_suffix_bytes_ : 0;
        if (converted <= corrected_start_ && corrected_start_ < corrected_end_ &&
            corrected_end_ <= preedit_text_.size() - aux_suffix) {
            mark_preedit_runs(render_ctx_, hdc, hf, corrected_start_, corrected_end_,
                              PreeditRunKind::Corrected);
        }
        if (aux_suffix != 0) {
            mark_preedit_runs(render_ctx_, hdc, hf, preedit_text_.size() - aux_suffix,
                              preedit_text_.size(),
                              aux_error_ ? PreeditRunKind::AuxError : PreeditRunKind::AuxSuffix);
            if (aux_error_ && render_ctx_.high_contrast) {
                append_aux_error_mark(render_ctx_, hdc, hf);
            }
        }

        auto cursor_x = [&](std::size_t cursor) {
            cursor = (std::min)(cursor, preedit_text_.size());
            int position = text_left;
            if (cursor < converted) {
                return position + measure_text_width(hdc, hf, preedit_text_.substr(0, cursor));
            }
            position += measure_text_width(hdc, hf, converted_text);
            if (!converted_text.empty()) {
                position += converted_active_gap;
            }
            if (cursor < focused_start) {
                return position + measure_text_width(
                                      hdc, hf, preedit_text_.substr(converted, cursor - converted));
            }
            position += measure_text_width(hdc, hf, before_focus);
            if (!before_focus.empty() && !focused_text.empty()) position += focused_boundary_gap;
            if (cursor <= focused_end) {
                return position + measure_text_width(
                    hdc, hf, preedit_text_.substr(focused_start, cursor - focused_start));
            }
            if (!focused_text.empty()) {
                position += measure_text_width(hdc, hf, focused_text) + focused_boundary_gap;
            }
            return position + measure_text_width(
                                  hdc, hf, preedit_text_.substr(focused_end, cursor - focused_end));
        };
        const bool draw_preedit_cursor = preedit_cursor_ < preedit_text_.size();
        int cursor_slot_right = -1;  // the right edge of the cursor's slot, when it is drawn
        if (draw_preedit_cursor) {
            const int caret_x = cursor_x(preedit_cursor_);
            cursor_slot_right = caret_x + preedit_cursor_slot_width;
            render_ctx_.preedit_cursor_in_focus =
                !focused_text.empty() && preedit_cursor_ >= focused_start &&
                preedit_cursor_ <= focused_end;
            const int cursor_height =
                (std::max)(1, (text_height * kPreeditCursorHeightPercent + 50) / 100);
            const int cursor_top = text_top + (text_height - cursor_height) / 2;
            const int cursor_left = caret_x + preedit_cursor_text_gap;
            render_ctx_.preedit_cursor_rect = {cursor_left, cursor_top,
                                               cursor_left + preedit_cursor_width_,
                                               cursor_top + cursor_height};
            insert_preedit_cursor_slot(render_ctx_, hdc, hf, preedit_cursor_, caret_x,
                                      preedit_cursor_slot_width);
            x += preedit_cursor_slot_width;
        }

        const int preedit_h = content_height + cfg.spacing;
        move_list_down(preedit_h);
        // GDI clips each run to its drawing bounds, including the last glyph's overhang: the
        // window is wide enough for it, and a scrolled line (below) keeps it in view too.
        const LONG ink_right = render_ctx_.preedit_runs.empty()
                                   ? x
                                   : render_ctx_.preedit_runs.back().rect.right;
        const LONG line_right = (std::max)(static_cast<LONG>(x), ink_right);
        int preedit_w = line_right + cfg.margin_x;
        if (cfg.max_width > 0) {
            preedit_w = (std::min)(preedit_w, cfg.max_width);
        }
        if (preedit_w > lr.width) {
            lr.width = preedit_w;
        }
        LONG preedit_clip_left = static_cast<LONG>(text_left);
        const LONG preedit_clip_right = (std::max)(
            preedit_clip_left, static_cast<LONG>(lr.width - cfg.margin_x));
        auto clip_preedit_rect = [&](RECT& rect) {
            rect.left = (std::clamp)(rect.left, preedit_clip_left, preedit_clip_right);
            rect.right = (std::clamp)(rect.right, rect.left, preedit_clip_right);
        };
        // A line wider than the window (a long sentence typed with the pinyin line on, #61)
        // scrolls so its end, or the cursor, stays in view: everything moves left, runs left of
        // the line drop off, the first one kept loses its leading characters, and an ellipsis at
        // the left says the line goes on. Before, the end (where one types) was cut off.
        std::optional<PreeditTextRun> preedit_ellipsis;
        const LONG preedit_keep_right =
            cursor_slot_right >= 0
                ? (std::min)(static_cast<LONG>(x), static_cast<LONG>(cursor_slot_right))
                : line_right;  // the end with its last glyph's overhang
        if (preedit_keep_right > preedit_clip_right) {
            const std::string ellipsis = "\xE2\x80\xA6";  // U+2026
            const int ellipsis_width = measure_text_width(hdc, hf, ellipsis) +
                                       (std::max)(2, text_height / 4);
            const LONG runs_left =
                (std::min)(preedit_clip_right, preedit_clip_left + ellipsis_width);
            const LONG shift = preedit_keep_right - preedit_clip_right;
            auto move_left = [shift](RECT& rect) {
                if (rect.right > rect.left) {
                    rect.left -= shift;
                    rect.right -= shift;
                }
            };
            move_left(render_ctx_.preedit_cursor_rect);
            std::vector<PreeditTextRun> kept;
            kept.reserve(render_ctx_.preedit_runs.size());
            for (PreeditTextRun run : render_ctx_.preedit_runs) {
                run.rect.left -= shift;
                run.rect.right -= shift;
                if (run.rect.left < runs_left) {
                    const LONG text_right =
                        run.rect.left + measure_text_width(hdc, hf, run.text);
                    if (text_right <= runs_left) continue;
                    std::size_t cut = 0;
                    int rest_width = 0;
                    while (cut < run.text.size()) {
                        ++cut;
                        while (cut < run.text.size() &&
                               (static_cast<unsigned char>(run.text[cut]) & 0xc0) == 0x80) {
                            ++cut;
                        }
                        rest_width = measure_text_width(hdc, hf, run.text.substr(cut));
                        if (text_right - rest_width >= runs_left) break;
                    }
                    if (cut >= run.text.size()) continue;
                    run.text.erase(0, cut);
                    run.rect.left = text_right - rest_width;
                }
                kept.push_back(std::move(run));
            }
            render_ctx_.preedit_runs = std::move(kept);
            PreeditTextRun mark;
            mark.text = ellipsis;
            mark.kind = PreeditRunKind::Separator;
            mark.rect = {preedit_clip_left, text_top, runs_left, text_top + text_height};
            preedit_ellipsis = std::move(mark);
            preedit_clip_left = runs_left;
        }
        if (draw_preedit_cursor) {
            clip_preedit_rect(render_ctx_.preedit_cursor_rect);
            if (IsRectEmpty(&render_ctx_.preedit_cursor_rect)) render_ctx_.preedit_cursor_rect = {};
        }
        for (auto& run : render_ctx_.preedit_runs) {
            clip_preedit_rect(run.rect);
        }
        if (preedit_ellipsis) {
            render_ctx_.preedit_runs.insert(render_ctx_.preedit_runs.begin(),
                                            std::move(*preedit_ellipsis));
        }
        render_ctx_.preedit_rect = {cfg.margin_x, cfg.margin_y,
                                    lr.width - cfg.margin_x, cfg.margin_y + content_height};
        // Store preedit text height for separator positioning
        render_ctx_.preedit_text_height = content_height;
        lr.row_height = row_h;
        lr.height += preedit_h;
        if (hf) {
            DeleteObject(hf);
        }
    } else {
        render_ctx_.preedit_rect = {};
    }
    ReleaseDC(hwnd_, hdc);

    int border = cfg.border_width > 0 ? cfg.border_width : 0;
    if (expanded_open_) {
        // The panel just opened: as many grid rows as fit by the caret (at least two), then laid
        // out again with them. Its width stays from now on.
        expanded_panel_width_ = expanded.panel_width;
        if (expanded_grid_rows_ == 0) {
            expanded_grid_rows_ = fit_expanded_grid_rows(lr.height + border * 2, expanded);
            if (expanded_grid_rows_ != expanded.grid_rows) {
                update_content(page);
                return;
            }
        }
        expanded_first_row_ = expanded.first_row;
    }

    candidate_rects_ = std::move(lr.rects);
    row0_rect_count_ =
        expanded_open_ ? expanded.row0_count : static_cast<int>(candidate_rects_.size());
    visible_candidate_count_ = row0_rect_count_;
    rebuild_render_context(cfg, lr.width);
    if (expanded_open_) {
        // The panel: its own highlight (the snapshot's is row 0's), no page arrows, the close
        // button and the scroll bar.
        render_ctx_.highlighted = aux_error_ ? -1 : expanded.highlighted;
        render_ctx_.page_total = 1;
        render_ctx_.prev_button_rect = {};
        render_ctx_.next_button_rect = {};
        render_ctx_.nav_separator_x = 0;
        render_ctx_.expand_button_rect = expanded.expand_button;
        render_ctx_.expand_button_open = true;
        render_ctx_.scrollbar_track_rect = expanded.scrollbar_track;
        render_ctx_.scrollbar_thumb_rect = expanded.scrollbar_thumb;
        render_ctx_.scrollbar_solid = high_contrast_enabled();
    }
    if (render_ctx_.expand_button_rect.right > lr.width) {
        lr.width = render_ctx_.expand_button_rect.right +
                   (theme_.glass_style ? glass_layout.edge : cfg.margin_x);
    }
    // Extend width for page nav buttons if present
    const int glass_edge = theme_.glass_style ? glass_layout.edge : cfg.margin_x;
    if (page_total_ > 1 && render_ctx_.next_button_rect.right > lr.width)
        lr.width = render_ctx_.next_button_rect.right + glass_edge;
    // Vertical layout: extend height for nav buttons row below candidates. With a skin the row
    // is content like the candidates: the full bottom padding stays below it, so a picture's
    // frame drawn in the padding is never covered by the arrows. Without a skin the row may use
    // the padding, as it always has.
    if (layout_orientation_ == "vertical" && page_total_ > 1 && !candidate_rects_.empty()) {
        int nav_bottom = render_ctx_.next_button_rect.bottom +
                         (theme_.glass_style ? glass_edge
                          : skin_corners()   ? cfg.margin_y
                                             : cfg.hilite_padding_y);
        if (nav_bottom > lr.height) lr.height = nav_bottom;
    }
    if (mixed_view_.open) {
        set_mixed_width(&mixed_layout_, lr.width, cfg.margin_x);
        mixed_width_ = lr.width;
    }
    name_window();
    if (border > 0) {
        lr.width += border * 2;
        lr.height += border * 2;
    }
    if (per_pixel_window() && !offscreen_) {
        // Position, size and picture change in one call. A skin's layered window has no region;
        // the layered glass window's region keeps DWM's blur inside the rounded box.
        POINT target = {};
        const POINT* position = nullptr;
        if ((IsWindowVisible(hwnd_) || pending_move_) && has_last_caret_rect_ &&
            calculate_target_position(last_caret_rect_, lr.width, lr.height, target)) {
            position = &target;
        }
        pending_move_ = false;
        if (glass_layered_) {
            sync_glass_context();  // the region comes with the frame (shape_glass_region)
        } else {
            window_corner_ = cfg.round_corner_ex;
        }
        window_width_ = lr.width;
        window_height_ = lr.height;
        present_layered(position);
        sync_overlays();
        return;
    }
    if (lr.width != window_width_ || lr.height != window_height_) {
        POINT target = {};
        bool moved_with_resize = false;
        if (IsWindowVisible(hwnd_) && has_last_caret_rect_ &&
            calculate_target_position(last_caret_rect_, lr.width, lr.height, target)) {
            SetWindowPos(hwnd_, nullptr, target.x, target.y, lr.width, lr.height,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
            moved_with_resize = true;
        }
        if (!moved_with_resize) {
            SetWindowPos(hwnd_, nullptr, 0, 0, lr.width, lr.height,
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
        }
    }
    if (layered_) {  // offscreen: the size only
        window_width_ = lr.width;
        window_height_ = lr.height;
        window_corner_ = cfg.round_corner_ex;
        return;
    }
    if (glass_window_) {
        // A region only where the glass box's corners are drawn (opaque, no DWM rounding).
        sync_glass_context();
        const int radius = static_cast<int>(render_ctx_.glass_corner);
        update_window_region(lr.width, lr.height, radius > 0 ? radius * 2 : -1);
    } else {
        update_window_region(lr.width, lr.height,
                             skin_corners() ? cfg.round_corner_ex * 2 : cfg.round_corner_ex);
    }
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
    sync_overlays();
}

// --- WndProc ---
static POINT lp2pt(LPARAM lp) { POINT p; p.x = (short)LOWORD(lp); p.y = (short)HIWORD(lp); return p; }

LRESULT CALLBACK CandidateWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<CandidateWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC hdc = BeginPaint(hwnd, &ps); RECT rc; GetClientRect(hwnd, &rc);
        if (self && !self->per_pixel_window()) self->paint(hdc, rc);
        EndPaint(hwnd, &ps);
        if (self && self->per_pixel_window()) self->present_layered(nullptr);
        return 0;
    }
    case kRedrawMessage:
        if (self) {
            self->redraw_pending_ = false;
            self->present_layered(nullptr);
        }
        return 0;
    case kApplyMoveMessage:
        if (self) self->apply_pending_move();
        return 0;
    case WM_WINDOWPOSCHANGED: {
        // Hidden or minimized by someone else too: the windows around the box go with it.
        const auto* position = reinterpret_cast<const WINDOWPOS*>(lp);
        if (self && self->painter_ && ((position->flags & SWP_HIDEWINDOW) || IsIconic(hwnd))) {
            self->painter_->hide_overlays();
        }
        break;
    }
    case WM_EXITSIZEMOVE:
        if (self) self->sync_overlays();
        break;
    case WM_LBUTTONDOWN: {
        if (!self || self->page_.candidates.empty()) return 0;
        if (self->draggable_) {
            ReleaseCapture();
            SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
            return 0;
        }
        POINT pt = lp2pt(lp);
        // Issue #69: the expanded panel's button opens or closes it.
        if (PtInRect(&self->render_ctx_.expand_button_rect, pt)) {
            if (self->expanded_action_cb_) {
                self->expanded_action_cb_(self->render_ctx_.expand_button_open
                                              ? ExpandedPanelAction::kClose
                                              : ExpandedPanelAction::kOpen);
            }
            return 0;
        }
        if (PtInRect(&self->render_ctx_.prev_button_rect, pt) && self->page_current_ > 1) {
            if (self->page_cb_) {
                self->page_cb_(CandidatePageDirection::Previous);
            }
            return 0;
        }
        if (PtInRect(&self->render_ctx_.next_button_rect, pt) &&
            self->page_current_ < self->page_total_) {
            if (self->page_cb_) {
                self->page_cb_(CandidatePageDirection::Next);
            }
            return 0;
        }
        for (const auto& cr : self->candidate_rects_) {
            if (PtInRect(&cr.highlight_rect, pt)) {
                // A cell of the expanded panel by its global index; row 0 by its place.
                if (cr.global_index >= 0) {
                    if (self->expanded_selection_cb_) {
                        self->expanded_selection_cb_(static_cast<std::size_t>(cr.global_index));
                    }
                } else if (self->candidate_selection_cb_ && cr.index >= 0) {
                    self->candidate_selection_cb_(static_cast<std::size_t>(cr.index));
                }
                break;
            }
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (!self || self->page_.candidates.empty()) return 0;
        POINT pt = lp2pt(lp);
        CandidateHoverTarget hovered_target = CandidateHoverTarget::None;
        int hovered_candidate_index = -1;
        RECT old_r{}, new_r{};
        const CandidateHoverTarget old_target = self->render_ctx_.hovered_target;
        const int old_candidate_index = self->render_ctx_.hovered_candidate_index;
        // Find old hover rect for targeted invalidation
        auto find_rect = [&](CandidateHoverTarget target, int candidate_index) -> RECT {
            if (target == CandidateHoverTarget::Candidate) {
                for (const auto& cr : *self->render_ctx_.rects) {
                    if (cr.index == candidate_index) {
                        return cr.highlight_rect;
                    }
                }
            } else if (target == CandidateHoverTarget::PreviousPage) {
                return self->render_ctx_.prev_button_rect;
            } else if (target == CandidateHoverTarget::NextPage) {
                return self->render_ctx_.next_button_rect;
            } else if (target == CandidateHoverTarget::ExpandButton) {
                return self->render_ctx_.expand_button_rect;
            }
            return {};
        };
        old_r = find_rect(old_target, old_candidate_index);

        if (PtInRect(&self->render_ctx_.expand_button_rect, pt)) {
            hovered_target = CandidateHoverTarget::ExpandButton;
            new_r = self->render_ctx_.expand_button_rect;
        } else if (PtInRect(&self->render_ctx_.prev_button_rect, pt)) {
            hovered_target = CandidateHoverTarget::PreviousPage;
            new_r = self->render_ctx_.prev_button_rect;
        } else if (PtInRect(&self->render_ctx_.next_button_rect, pt)) {
            hovered_target = CandidateHoverTarget::NextPage;
            new_r = self->render_ctx_.next_button_rect;
        } else {
            for (const auto& cr : self->candidate_rects_) {
                if (PtInRect(&cr.highlight_rect, pt)) {
                    hovered_target = CandidateHoverTarget::Candidate;
                    hovered_candidate_index = cr.index;
                    new_r = cr.highlight_rect;
                    break;
                }
            }
        }

        if (hovered_target != old_target || hovered_candidate_index != old_candidate_index) {
            self->render_ctx_.hovered_target = hovered_target;
            self->render_ctx_.hovered_candidate_index = hovered_candidate_index;
            if (old_r.right > old_r.left) self->request_redraw(&old_r);
            if (new_r.right > new_r.left) self->request_redraw(&new_r);
        }
        TRACKMOUSEEVENT tme = {sizeof(tme), TME_LEAVE, hwnd, 0}; TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        // Issue #69: over the open panel the wheel steps the highlight one candidate a notch,
        // down to the next (along the row, then the next row's start), up back. Closed: as before.
        if (!self || !self->expanded_open_ || !self->expanded_action_cb_) break;
        self->wheel_remainder_ += GET_WHEEL_DELTA_WPARAM(wp);
        const ExpandedActionCallback step = self->expanded_action_cb_;
        while (self->wheel_remainder_ >= WHEEL_DELTA) {
            self->wheel_remainder_ -= WHEEL_DELTA;
            step(ExpandedPanelAction::kStepPrevious);
        }
        while (self->wheel_remainder_ <= -WHEEL_DELTA) {
            self->wheel_remainder_ += WHEEL_DELTA;
            step(ExpandedPanelAction::kStepNext);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (self) {
            self->render_ctx_.hovered_target = CandidateHoverTarget::None;
            self->render_ctx_.hovered_candidate_index = -1;
            self->request_redraw(nullptr);
        }
        return 0;
    case WM_SYSCOMMAND:
        if ((wp & 0xFFF0) == SC_MINIMIZE) return 0;  // the popup is never minimized
        break;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;  // prevent focus theft on click
    case WM_NCHITTEST: return HTCLIENT;  // prevent resize cursor at edges
    case WM_ERASEBKGND: return 1;
    case WM_TIMER:
        if (self && wp == kSparkleTimerId) {
            self->tick_sparkle();
            return 0;
        }
        if (self && wp == kMixedChangedTimerId) {
            KillTimer(hwnd, kMixedChangedTimerId);
            self->mixed_view_.changed.clear();
            self->update_content(self->page_);
            return 0;
        }
        if (self && wp == kPreeditCursorEmphasisTimerId) {
            const RECT cursor_rect = self->render_ctx_.preedit_cursor_rect;
            self->clear_preedit_cursor_emphasis();
            if (cursor_rect.right > cursor_rect.left) {
                self->request_redraw(&cursor_rect);
            }
        }
        return 0;
    case WM_DPICHANGED:
        if (self) {
            float next_scale = dpi_to_scale(HIWORD(wp));
            if (next_scale > 0.0f && std::fabs(next_scale - self->dpi_scale_) >= 0.01f) {
                self->dpi_scale_ = next_scale;
                RECT* suggested = reinterpret_cast<RECT*>(lp);
                SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                             suggested->right - suggested->left,
                             suggested->bottom - suggested->top,
                             SWP_NOZORDER | SWP_NOACTIVATE);
                self->recreate_renderers_for_dpi();
                // Issue #69: the open panel's width (its cells, expanded_unit_width) is measured
                // again at the new DPI.
                self->expanded_panel_width_ = 0;
                self->update_content(self->page_);
                if (self->has_last_caret_rect_) {
                    RECT window_rect = {};
                    if (GetWindowRect(hwnd, &window_rect)) {
                        POINT target = {};
                        if (self->calculate_target_position(
                                self->last_caret_rect_, window_rect.right - window_rect.left,
                                window_rect.bottom - window_rect.top, target)) {
                            self->move_window_now(target.x, target.y);
                        }
                    }
                }
                self->sync_overlays();
                if (self->layout_changed_cb_) {
                    self->layout_changed_cb_();
                }
            }
        }
        return 0;
    case WM_NCACTIVATE:
        // See show(): the system backdrop stays as on an active window.
        if (self && self->glass_window_ && self->backdrop_.translucent &&
            self->backdrop_.method == BackdropMethod::kSystem) {
            return DefWindowProcW(hwnd, msg, TRUE, lp);
        }
        break;
    case WM_DWMCOMPOSITIONCHANGED:
    case WM_THEMECHANGED:
    case WM_SYSCOLORCHANGE:
        if (self && (self->glass_window_ || (self->config_ && self->config_->skin_applied &&
                                             self->config_->skin_glass))) {
            self->refresh_system_appearance();
            self->update_content(self->page_);
        }
        break;
    case WM_SETTINGCHANGE:
        if (self) {
            // "ImmersiveColorSet": the app mode or transparency effects changed; high contrast
            // and power settings come as other names. Every change is read again (cheap).
            // A "glass" skin drawn without the backdrop (transparency was off) reads the facts
            // too, so that update_content below can make it the glass window again.
            if (self->glass_window_ ||
                (self->config_ && (self->config_->theme_follow_system ||
                                   (self->config_->skin_applied && self->config_->skin_glass)))) {
                self->refresh_system_appearance();
            }
            self->refresh_preedit_cursor_width();
            self->update_content(self->page_);
            self->sync_overlays();
            if (self->layout_changed_cb_) {
                self->layout_changed_cb_();
            }
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace cxxime
