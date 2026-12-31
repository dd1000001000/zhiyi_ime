// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "edit_target.h"

#include <algorithm>
#include <cstdlib>

#include <imm.h>

namespace {

bool is_valid_rect(const RECT& rc) {
    return (rc.left != 0 || rc.top != 0) && rc.right >= rc.left && rc.bottom >= rc.top;
}

void normalize_rect_size(RECT* rc) {
    if (rc->right < rc->left) {
        std::swap(rc->left, rc->right);
    }
    if (rc->bottom < rc->top) {
        std::swap(rc->top, rc->bottom);
    }
    if (rc->right == rc->left) {
        rc->right = rc->left + 1;
    }
    if (rc->bottom - rc->top <= 2) {
        rc->bottom = rc->top + 20;
    }
}

bool rect_primary_point_in_rect(const RECT& outer, const RECT& inner) {
    return inner.left >= outer.left && inner.left <= outer.right && inner.top >= outer.top &&
           inner.top <= outer.bottom;
}

bool rect_has_area(const RECT& rect) {
    return rect.right > rect.left && rect.bottom > rect.top;
}

bool caret_origin_in_view(const RECT& view_rect, const RECT& caret_rect) {
    return rect_has_area(view_rect) && is_valid_rect(caret_rect) &&
           caret_rect.left >= view_rect.left && caret_rect.left < view_rect.right &&
           caret_rect.top >= view_rect.top && caret_rect.top < view_rect.bottom;
}

bool same_root_window(HWND a, HWND b) {
    if (!a || !b) {
        return false;
    }
    if (a == b || IsChild(a, b) || IsChild(b, a)) {
        return true;
    }
    HWND root_a = GetAncestor(a, GA_ROOT);
    HWND root_b = GetAncestor(b, GA_ROOT);
    return root_a && root_a == root_b;
}

bool map_client_rect_to_screen(HWND hwnd, const RECT& raw, RECT* mapped) {
    if (!hwnd || !mapped) {
        return false;
    }
    RECT client = {};
    if (!GetClientRect(hwnd, &client)) {
        return false;
    }
    if (raw.left < client.left || raw.left > client.right || raw.top < client.top ||
        raw.top > client.bottom) {
        return false;
    }
    POINT points[2] = {
        {raw.left, raw.top},
        {raw.right, raw.bottom}
    };
    if (!MapWindowPoints(hwnd, nullptr, points, 2)) {
        return false;
    }
    SetRect(mapped, points[0].x, points[0].y, points[1].x, points[1].y);
    normalize_rect_size(mapped);
    return is_valid_rect(*mapped);
}

} // namespace

namespace cxxime_tsf {

bool CaretViewportTracker::remember(std::uint64_t target_generation, const RECT& view_rect,
                                    const RECT& caret_rect) {
    if (!caret_origin_in_view(view_rect, caret_rect)) {
        return false;
    }
    target_generation_ = target_generation;
    view_rect_ = view_rect;
    caret_rect_ = caret_rect;
    valid_ = true;
    return true;
}

CaretViewportFallback CaretViewportTracker::resolve(std::uint64_t target_generation,
                                                    const RECT* view_rect, const RECT* logical_rect,
                                                    bool clipped, RECT* caret_rect) const {
    if (!caret_rect) {
        return CaretViewportFallback::None;
    }

    const bool has_anchor = valid_ && target_generation_ == target_generation;
    RECT anchor = {};
    if (has_anchor) {
        anchor = caret_rect_;
        if (view_rect && rect_has_area(*view_rect) && rect_has_area(view_rect_)) {
            OffsetRect(&anchor, view_rect->left - view_rect_.left,
                       view_rect->top - view_rect_.top);
        }
    }

    if (view_rect && logical_rect && !clipped && rect_has_area(*view_rect) &&
        is_valid_rect(*logical_rect)) {
        const bool vertically_hidden =
            logical_rect->bottom <= view_rect->top || logical_rect->top >= view_rect->bottom;
        const bool horizontal_position_available =
            logical_rect->left >= view_rect->left && logical_rect->left < view_rect->right;
        if (vertically_hidden && horizontal_position_available) {
            if (has_anchor) {
                OffsetRect(&anchor, logical_rect->left - anchor.left, 0);
                *caret_rect = anchor;
                return CaretViewportFallback::Projected;
            }

            RECT boundary = *logical_rect;
            normalize_rect_size(&boundary);
            const LONG caret_height = boundary.bottom - boundary.top;
            const LONG view_height = view_rect->bottom - view_rect->top;
            if (caret_height <= view_height) {
                const LONG edge = logical_rect->top >= view_rect->bottom
                                      ? view_rect->bottom - boundary.bottom
                                      : view_rect->top - boundary.top;
                OffsetRect(&boundary, 0, edge);
                *caret_rect = boundary;
                return CaretViewportFallback::Boundary;
            }
        }
    }

    if (!has_anchor) {
        return CaretViewportFallback::None;
    }
    *caret_rect = anchor;
    return CaretViewportFallback::Anchor;
}

bool map_fallback_caret_rect(HWND caret_window, POINT caret, RECT* rect) {
    if (!caret_window || !rect || !ClientToScreen(caret_window, &caret)) {
        return false;
    }
    OffsetRect(rect, caret.x - rect->left, caret.y - rect->top);
    return true;
}

bool map_current_thread_caret_rect(HWND foreground, RECT* rect, TextExtRectTrace* trace) {
    if (!rect || !foreground) {
        return false;
    }
    GUITHREADINFO gui = {sizeof(gui)};
    const bool gui_ok = GetGUIThreadInfo(GetCurrentThreadId(), &gui) != FALSE;
    if (trace) {
        trace->gui_info_ok = gui_ok;
        trace->caret_hwnd = gui_ok ? gui.hwndCaret : nullptr;
    }
    if (!gui_ok || !gui.hwndCaret || !same_root_window(foreground, gui.hwndCaret)) {
        if (trace) {
            // The old fallback could use GetCaretPos even without a confirmed owner.
            trace->caret_pos_queried = true;
            trace->caret_pos_ok = GetCaretPos(&trace->caret_pos) != FALSE;
        }
        return false;
    }
    POINT caret = {};
    const bool caret_ok = GetCaretPos(&caret) != FALSE;
    if (trace) {
        trace->caret_pos_queried = true;
        trace->caret_pos_ok = caret_ok;
        trace->caret_pos = caret;
    }
    const bool mapped = caret_ok && map_fallback_caret_rect(gui.hwndCaret, caret, rect);
    if (trace) {
        trace->caret_map_ok = mapped;
    }
    return mapped;
}

bool resolve_native_caret_rect(HWND foreground, RECT* out) {
    if (!out) {
        return false;
    }
    GUITHREADINFO gti = {sizeof(gti)};
    DWORD foreground_thread = foreground ? GetWindowThreadProcessId(foreground, nullptr) : 0;
    if (foreground_thread && GetGUIThreadInfo(foreground_thread, &gti) && gti.hwndCaret &&
        GetAncestor(gti.hwndCaret, GA_ROOT) != gti.hwndCaret &&
        same_root_window(foreground, gti.hwndCaret)) {
        RECT rc = gti.rcCaret;
        POINT points[2] = {
            {rc.left, rc.top},
            {rc.right, rc.bottom}
        };
        MapWindowPoints(gti.hwndCaret, nullptr, points, 2);
        SetRect(&rc, points[0].x, points[0].y, points[1].x, points[1].y);
        normalize_rect_size(&rc);
        if (is_valid_rect(rc)) {
            *out = rc;
            return true;
        }
    }

    RECT rc = {0, 0, 1, 20};
    if (map_current_thread_caret_rect(foreground, &rc) && is_valid_rect(rc)) {
        *out = rc;
        return true;
    }
    return false;
}

bool normalize_text_ext_rect(HWND view_hwnd, HWND foreground, RECT* rc,
                             TextExtRectTrace* trace) {
    if (!rc || !is_valid_rect(*rc)) {
        if (trace) {
            trace->branch = "invalid_rect";
        }
        return false;
    }
    RECT foreground_rect = {};
    bool has_foreground_rect = foreground && GetWindowRect(foreground, &foreground_rect);
    normalize_rect_size(rc);

    if (has_foreground_rect && rect_primary_point_in_rect(foreground_rect, *rc)) {
        if (trace) {
            trace->branch = "foreground_screen";
        }
        return true;
    }
    RECT mapped = {};
    if (map_client_rect_to_screen(view_hwnd, *rc, &mapped)) {
        if (!has_foreground_rect || rect_primary_point_in_rect(foreground_rect, mapped)) {
            *rc = mapped;
            if (trace) {
                trace->branch = "view_client";
            }
            return true;
        }
    }
    if (has_foreground_rect && trace) {
        trace->focus_hwnd = GetFocus();
    }
    if (has_foreground_rect && map_current_thread_caret_rect(foreground, rc, trace)) {
        normalize_rect_size(rc);
        if (trace) {
            trace->branch = "native_caret";
        }
        return is_valid_rect(*rc);
    }
    const bool on_monitor = MonitorFromRect(rc, MONITOR_DEFAULTTONULL) != nullptr;
    if (trace) {
        trace->branch = on_monitor ? "monitor" : "unresolved";
    }
    return on_monitor;
}

bool imm_candidate_caret_rect(HWND hwnd, RECT* out, TextExtRectTrace* trace) {
    if (!hwnd || !out) {
        return false;
    }
    HIMC himc = ImmGetContext(hwnd);
    if (trace) {
        trace->imm_context = himc != nullptr;
    }
    if (!himc) {
        return false;
    }
    CANDIDATEFORM form = {};
    const bool read = ImmGetCandidateWindow(himc, 0, &form) != FALSE;
    ImmReleaseContext(hwnd, himc);
    if (trace) {
        trace->imm_read = read;
        trace->imm_style = read ? form.dwStyle : 0;
    }
    if (!read) {
        return false;
    }
    // In the client area of the window: the text to keep clear, else a caret just above the
    // point where the window's top-left goes.
    RECT client = {};
    if ((form.dwStyle & CFS_EXCLUDE) && rect_has_area(form.rcArea)) {
        client = form.rcArea;
    } else if (form.dwStyle & (CFS_EXCLUDE | CFS_CANDIDATEPOS)) {
        SetRect(&client, form.ptCurrentPos.x, form.ptCurrentPos.y - 20, form.ptCurrentPos.x + 1,
                form.ptCurrentPos.y);
    } else {
        return false;
    }
    POINT points[2] = {
        {client.left, client.top},
        {client.right, client.bottom}
    };
    MapWindowPoints(hwnd, nullptr, points, 2);
    RECT rect = {};
    SetRect(&rect, points[0].x, points[0].y, points[1].x, points[1].y);
    normalize_rect_size(&rect);
    RECT window = {};
    HWND root = GetAncestor(hwnd, GA_ROOT);
    if (!is_valid_rect(rect) || !GetWindowRect(root ? root : hwnd, &window) ||
        !rect_primary_point_in_rect(window, rect)) {
        return false;
    }
    if (trace) {
        trace->imm_rect = rect;
    }
    *out = rect;
    return true;
}

bool foreground_caret_rect(HWND foreground, RECT* out, HWND* focus, TextExtRectTrace* trace) {
    if (!foreground || !out) {
        return false;
    }
    GUITHREADINFO gui = {sizeof(gui)};
    const DWORD thread = GetWindowThreadProcessId(foreground, nullptr);
    if (!thread || !GetGUIThreadInfo(thread, &gui)) {
        return false;
    }
    if (focus) {
        *focus = gui.hwndFocus;
    }
    if (trace) {
        trace->foreground_caret_hwnd = gui.hwndCaret;
        trace->foreground_focus_hwnd = gui.hwndFocus;
        trace->foreground_caret = gui.rcCaret;
    }
    if (!gui.hwndCaret || !same_root_window(foreground, gui.hwndCaret)) {
        return false;
    }
    POINT points[2] = {
        {gui.rcCaret.left, gui.rcCaret.top},
        {gui.rcCaret.right, gui.rcCaret.bottom}
    };
    MapWindowPoints(gui.hwndCaret, nullptr, points, 2);
    RECT rect = {};
    SetRect(&rect, points[0].x, points[0].y, points[1].x, points[1].y);
    normalize_rect_size(&rect);
    RECT window = {};
    if (!is_valid_rect(rect) || !GetWindowRect(foreground, &window) ||
        !rect_primary_point_in_rect(window, rect)) {
        return false;
    }
    *out = rect;
    return true;
}

bool trusted_context_caret_window(HWND context_window, HWND caret_window) {
    if (!context_window || !caret_window || GetAncestor(context_window, GA_ROOT) == context_window ||
        GetAncestor(caret_window, GA_ROOT) == caret_window) {
        return false;
    }
    return caret_window == context_window || IsChild(context_window, caret_window) != FALSE;
}

bool context_foreground_caret_rect(HWND foreground, HWND context_window, RECT* out,
                                   HWND* focus) {
    if (!out) {
        return false;
    }
    TextExtRectTrace trace;
    RECT rect = {};
    if (!foreground_caret_rect(foreground, &rect, focus, &trace) ||
        !trusted_context_caret_window(context_window, trace.foreground_caret_hwnd)) {
        return false;
    }
    *out = rect;
    return true;
}

bool caret_source_is_guess(CaretSource source) {
    switch (source) {
    case CaretSource::kImmCandidateForm:
    case CaretSource::kRememberedGuess:
    case CaretSource::kViewport:
    case CaretSource::kViewOrigin:
    case CaretSource::kWindowOrigin:
        return true;
    default:
        return false;
    }
}

const char* caret_source_name(CaretSource source) {
    switch (source) {
    case CaretSource::kTextExt:
        return "text_ext";
    case CaretSource::kCompositionText:
        return "composition_text";
    case CaretSource::kNativeCaret:
        return "native_caret";
    case CaretSource::kRemembered:
        return "remembered";
    case CaretSource::kForegroundCaret:
        return "foreground_caret";
    case CaretSource::kImmCandidateForm:
        return "imm_candidate_form";
    case CaretSource::kTextExtNoHeight:
        return "text_ext_no_height";
    case CaretSource::kRememberedGuess:
        return "remembered_guess";
    case CaretSource::kViewport:
        return "viewport";
    case CaretSource::kViewOrigin:
        return "view_origin";
    case CaretSource::kWindowOrigin:
        return "window_origin";
    default:
        return "none";
    }
}

void CaretSourceResults::set(CaretSource source, const RECT& value) {
    const auto index = static_cast<std::size_t>(source);
    if (index < kCaretSourceCount) {
        found[index] = true;
        rect[index] = value;
    }
}

bool CaretSourceResults::has(CaretSource source) const {
    const auto index = static_cast<std::size_t>(source);
    return index < kCaretSourceCount && found[index];
}

CaretChoice choose_caret_source(const CaretSourceResults& results) {
    CaretChoice choice;
    for (std::size_t index = 0; index < kCaretSourceCount; ++index) {
        if (!results.found[index] || !is_valid_rect(results.rect[index])) {
            continue;
        }
        choice.found = true;
        choice.source = static_cast<CaretSource>(index);
        choice.rect = results.rect[index];
        choice.guessed = caret_source_is_guess(choice.source);
        return choice;
    }
    return choice;
}

CaretChoice choose_first_real_caret(const CaretChoice* choices, std::size_t count,
                                    std::size_t* index) {
    std::size_t first_guess = count;
    for (std::size_t i = 0; choices && i < count; ++i) {
        if (!choices[i].found) {
            continue;
        }
        if (!choices[i].guessed) {
            if (index) {
                *index = i;
            }
            return choices[i];
        }
        if (first_guess == count) {
            first_guess = i;
        }
    }
    if (index) {
        *index = first_guess;
    }
    return choices && first_guess < count ? choices[first_guess] : CaretChoice{};
}

bool text_rect_is_outside_view(HRESULT screen_rect_hr, const RECT& screen_rect,
    HRESULT text_rect_hr, const RECT& text_rect, bool text_clipped) {
    const bool screen_rect_valid = SUCCEEDED(screen_rect_hr) &&
                                   screen_rect.right > screen_rect.left &&
                                   screen_rect.bottom > screen_rect.top;
    return SUCCEEDED(text_rect_hr) && screen_rect_valid && !text_clipped &&
           (text_rect.right <= screen_rect.left || text_rect.left >= screen_rect.right ||
            text_rect.bottom <= screen_rect.top || text_rect.top >= screen_rect.bottom);
}

bool text_rect_requires_composition_refresh(const RECT& view_rect,
    const RECT& text_rect) {
    const bool valid_view =
        view_rect.right > view_rect.left && view_rect.bottom > view_rect.top;
    const bool valid_text =
        text_rect.right >= text_rect.left && text_rect.bottom >= text_rect.top;
    if (!valid_view || !valid_text || text_rect.right - text_rect.left > 2 ||
        view_rect.right - view_rect.left <= 100 ||
        view_rect.bottom - view_rect.top <= 100) {
        return false;
    }

    constexpr LONG kBoundaryTolerance = 2;
    const bool at_view_origin =
        text_rect.left >= view_rect.left - kBoundaryTolerance &&
        text_rect.left <= view_rect.left + kBoundaryTolerance &&
        text_rect.top >= view_rect.top - kBoundaryTolerance &&
        text_rect.top <= view_rect.top + kBoundaryTolerance;
    // Qt can expose an uninitialized selection just beyond a full-screen view's right edge.
    const bool outside_right_boundary =
        text_rect.left >= view_rect.right &&
        text_rect.left <= view_rect.right + kBoundaryTolerance &&
        text_rect.right > view_rect.right &&
        text_rect.top >= view_rect.top &&
        text_rect.top < view_rect.bottom;
    return at_view_origin || outside_right_boundary;
}

RECT candidate_anchor_rect(const RECT& caret, const RECT& composition_start) {
    RECT rc = caret;
    OffsetRect(&rc, composition_start.left - rc.left, 0);
    // Only a pixel or two apart: the same line, measured two ways.
    constexpr LONG kSameLine = 2;
    if (std::abs(caret.top - composition_start.top) <= kSameLine &&
        std::abs(caret.bottom - composition_start.bottom) <= kSameLine) {
        rc.top = composition_start.top;
        rc.bottom = composition_start.bottom;
    }
    return rc;
}

namespace {

bool is_qt_window(HWND window) {
    wchar_t name[64] = {};  // Qt51514QWindowIcon, Qt6QWindowIcon, ...
    return window && GetClassNameW(window, name, 64) >= 2 && name[0] == L'Q' && name[1] == L't';
}

int qt_line_height(HWND window) {
    constexpr int kLineDip = 28;  // a line of a chat box, with room for a larger font
    const UINT dpi = GetDpiForWindow(window);
    return MulDiv(kLineDip, dpi ? static_cast<int>(dpi) : 96, 96);
}

} // namespace

void clear_line_of_qt_program(HWND focus, RECT* rect) {
    if (!rect || !is_qt_window(focus)) {
        return;
    }
    rect->bottom = rect->top;
    rect->top -= qt_line_height(focus);
}

bool imm_program_caret_rect(HWND focus, RECT* rect) {
    if (!foreground_caret_rect(focus, rect)) {
        return false;
    }
    if (is_qt_window(focus)) {
        rect->bottom = rect->top + qt_line_height(focus);
    }
    return true;
}

bool qt_input_caret_rect(HWND focus, const RECT* recent_composition, RECT* rect) {
    if (!rect || !is_qt_window(focus) || GetWindowThreadProcessId(focus, nullptr) != GetCurrentThreadId() ||
        focus != GetFocus()) return false;
    RECT window = {};
    if (!GetWindowRect(focus, &window)) return false;

    // Ask for the insertion point (offset zero). A Qt control can handle this itself.
    // An unsupported request is common. Never start an empty composition to force an answer.
    IMECHARPOSITION pos = {};
    pos.dwSize = sizeof(pos);
    const LRESULT answered = SendMessageW(focus, WM_IME_REQUEST, IMR_QUERYCHARPOSITION,
                                         reinterpret_cast<LPARAM>(&pos));
    if (focus != GetFocus()) return false;
    if (answered && pos.cLineHeight && PtInRect(&window, pos.pt) && PtInRect(&pos.rcDocument, pos.pt) &&
        pos.cLineHeight <= static_cast<UINT>(window.bottom - pos.pt.y)) {
        SetRect(rect, pos.pt.x, pos.pt.y, pos.pt.x + 1, pos.pt.y + static_cast<LONG>(pos.cLineHeight));
        return true;
    }
    // WeChat may have no Win32 caret even when it provided a real line for the candidates.
    // The TSF extent starts at the bottom of that line (issue #100).
    if (!recent_composition || !is_valid_rect(*recent_composition) ||
        recent_composition->bottom <= recent_composition->top ||
        !PtInRect(&window, POINT{recent_composition->left, recent_composition->top})) return false;
    RECT line = *recent_composition;
    normalize_rect_size(&line);
    clear_line_of_qt_program(focus, &line);
    if (line.top < window.top) return false;
    *rect = line;
    return true;
}
} // namespace cxxime_tsf
