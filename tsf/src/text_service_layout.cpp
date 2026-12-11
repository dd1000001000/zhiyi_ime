// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "text_service.h"

#include <algorithm>
#include <cstdio>
#include <new>

#include "candidate_ui_element.h"
#include "edit_session.h"
#include "edit_target.h"

namespace cxxime_tsf {

bool is_valid_caret_rect(const RECT& rc) {
    return (rc.left != 0 || rc.top != 0) &&
           rc.right >= rc.left && rc.bottom >= rc.top;
}

}  // namespace cxxime_tsf

namespace {

constexpr int kCandidatePendingFallbackDelayMs = 30;
constexpr LONG kUnknownCaretInsetPx = 8;
constexpr LONG kUnknownCaretHeightPx = 20;

void normalize_caret_rect_size(RECT* rc) {
    if (!rc)
        return;

    if (rc->right < rc->left)
        std::swap(rc->left, rc->right);
    if (rc->bottom < rc->top)
        std::swap(rc->top, rc->bottom);
    if (rc->right == rc->left)
        rc->right = rc->left + 1;
    if (rc->bottom - rc->top <= 2)
        rc->bottom = rc->top + 20;
}

bool is_top_level_window(HWND hwnd) {
    HWND root = hwnd ? GetAncestor(hwnd, GA_ROOT) : nullptr;
    return root && root == hwnd;
}

bool same_caret_position(const RECT& a, const RECT& b) {
    if (!cxxime_tsf::is_valid_caret_rect(a) ||
        !cxxime_tsf::is_valid_caret_rect(b)) {
        return false;
    }

    constexpr LONG kTolerancePx = 2;
    LONG dx = a.left - b.left;
    LONG dy = a.top - b.top;
    if (dx < 0)
        dx = -dx;
    if (dy < 0)
        dy = -dy;
    return dx <= kTolerancePx && dy <= kTolerancePx;
}

HWND context_view_window(ITfContext* context) {
    ITfContextView* view = nullptr;
    if (!context || FAILED(context->GetActiveView(&view)) || !view) {
        return nullptr;
    }
    HWND hwnd = nullptr;
    const HRESULT hr = view->GetWnd(&hwnd);
    view->Release();
    return SUCCEEDED(hr) ? hwnd : nullptr;
}

bool context_view_fallback_rect(ITfContext* context, RECT* out) {
    if (!context || !out) {
        return false;
    }

    ITfContextView* view = nullptr;
    if (FAILED(context->GetActiveView(&view)) || !view) {
        return false;
    }
    RECT view_rect = {};
    const HRESULT hr = view->GetScreenExt(&view_rect);
    view->Release();
    if (FAILED(hr) || view_rect.right <= view_rect.left || view_rect.bottom <= view_rect.top) {
        return false;
    }

    const LONG x = (std::min)(view_rect.left + kUnknownCaretInsetPx, view_rect.right - 1);
    const LONG y = (std::min)(view_rect.top + kUnknownCaretInsetPx, view_rect.bottom - 1);
    SetRect(out, x, y, x + 1, (std::min)(y + kUnknownCaretHeightPx, view_rect.bottom));
    normalize_caret_rect_size(out);
    return cxxime_tsf::is_valid_caret_rect(*out);
}

}  // namespace

void TextService::update_candidate_position(const RECT& rc,
                                            ITfContext* context,
                                            bool from_layout_change,
                                            uint64_t expected_generation,
                                            bool viewport_fallback,
                                            bool unlaid_composition_start) {
    if (expected_generation != 0 &&
        (!_candidatePresentation.generation_matches(expected_generation) ||
         !_context_matches_effective_edit_target(context))) {
        trace_caret_event("move", "stale_presentation", false, &rc, S_FALSE, true);
        return;
    }
    if (_candidatePresentation.waiting_for_caret() &&
        !_candidatePresentation.caret_resolution_allowed()) {
        trace_caret_event("move", "composition_restart_pending", false, &rc, S_FALSE, true);
        return;
    }
    // Not the caret (edit_session.cpp, RangeCaretResult): keep waiting for the first layout (its
    // timeout still shows the provisional position), or stay at a known real position, for
    // kCaretSampleMaxWait at most. A guessed position or a longer dwell moves to the composition
    // start, so a host that never lays it out does not hold the window there.
    if (unlaid_composition_start) {
        if (_candidatePresentation.initial_layout_pending() ||
            (_caretRectTargetGeneration == _uiTargetGeneration &&
             cxxime_tsf::is_valid_caret_rect(_caretRect) && !_caret_is_guess() &&
             _unlaid_dwell_continues())) {
            trace_caret_event("move", "unlaid_composition_start", false, &rc, S_FALSE);
            return;
        }
        // Manual checks (Edge, VS Code) look for this: the window leaves its position for the
        // composition start (dwell over, a guessed position, or none known).
        trace_caret_event("move", "unlaid_composition_start_taken", true, &rc, S_FALSE, true);
    } else {
        _end_unlaid_dwell();  // a laid-out answer
    }

    RECT final_rect = rc;
    bool resolved = cxxime_tsf::is_valid_caret_rect(final_rect);
    bool used_trusted_caret = viewport_fallback;
    if (!resolved) {
        trace_caret_event("move", "invalid", false, &rc, E_INVALIDARG, true);
        if (context && _resolve_context_native_caret_rect(context, &final_rect)) {
            used_trusted_caret = true;
        } else if (!_resolve_native_caret_rect(&final_rect)) {
            return;
        }
        resolved = true;
        trace_caret_event("move", "native_fallback", true, &final_rect, S_FALSE, true);
    } else {
        RECT native_rect = {};
        if (context && _resolve_context_native_caret_rect(context, &native_rect)) {
            final_rect = native_rect;
            used_trusted_caret = true;
        }
    }

    normalize_caret_rect_size(&final_rect);
    set_caret_rect(final_rect);
    const bool ui_element_only = (_activateFlags & TF_TMF_UIELEMENTENABLEDONLY) != 0;
    const bool original_ui_allowed =
        _candidatePresentation.ownership() != cxxime_tsf::CandidateOwnership::kHost;
    if (ui_element_only && !original_ui_allowed) {
        trace_caret_event("move", "ui_element_only", false, &final_rect);
        return;
    }
    if (_candidatePresentation.waiting_for_caret()) {
        if (_candidatePresentation.should_keep_waiting_for_caret(
                final_rect, from_layout_change, used_trusted_caret,
                cxxime_tsf::CandidatePresentation::Clock::now(),
                kCandidatePendingFallbackDelayMs,
                cxxime_tsf::CandidatePresentation::kRepositionFallbackDelayMs)) {
            return;
        }
        uint64_t generation = _candidatePresentation.generation();
        if (expected_generation != 0) {
            generation = expected_generation;
        }
        if (!_candidatePresentation.accept_caret(generation)) {
            return;
        }
    }

    trace_caret_event("move", "ui_presentation", resolved, &final_rect);
    _publish_ui_presentation();
}

void TextService::_follow_native_caret() {
    ITfContext* context = _current_edit_context_for_composition();
    if (!context) {
        return;
    }

    RECT native_rect = {};
    bool resolved = _resolve_context_native_caret_rect(context, &native_rect);
    if (!resolved || same_caret_position(native_rect, _caretRect)) {
        context->Release();
        return;
    }

    trace_caret_event("follow", "native_caret", true, &native_rect);
    update_candidate_position(native_rect, context);
    context->Release();
}

bool TextService::_bind_text_layout_sink(ITfContext* context) {
    _unadvise_text_layout_sink();
    if (!context) {
        return true;
    }

    ITfSource* source = nullptr;
    if (FAILED(context->QueryInterface(IID_ITfSource, reinterpret_cast<void**>(&source))) ||
        !source) {
        return false;
    }

    DWORD cookie = TF_INVALID_COOKIE;
    HRESULT hr =
        source->AdviseSink(IID_ITfTextLayoutSink, static_cast<ITfTextLayoutSink*>(this), &cookie);
    source->Release();
    if (FAILED(hr)) {
        return false;
    }

    context->AddRef();
    _textLayoutSinkContext = context;
    _dwTextLayoutSinkCookie = cookie;
    return true;
}

void TextService::_unadvise_text_layout_sink() {
    if (_textLayoutSinkContext) {
        ITfSource* source = nullptr;
        if (_dwTextLayoutSinkCookie != TF_INVALID_COOKIE &&
            SUCCEEDED(_textLayoutSinkContext->QueryInterface(IID_ITfSource,
                reinterpret_cast<void**>(&source))) &&
            source) {
            source->UnadviseSink(_dwTextLayoutSinkCookie);
            source->Release();
        }
        _textLayoutSinkContext->Release();
        _textLayoutSinkContext = nullptr;
    }
    _dwTextLayoutSinkCookie = TF_INVALID_COOKIE;
}

void TextService::_request_candidate_position_update(ITfContext* pic,
                                                     const char* reason,
                                                     bool from_layout_change) {
    const bool candidate_active =
        (_candidatePresentation.external_window_expected() &&
        _candidatePresentation.waiting_for_caret()) ||
        _candidatePresentation.should_show_external_window(_composing);
    if (!pic || !candidate_active)
        return;
    if (_candidatePresentation.waiting_for_caret() &&
        !_candidatePresentation.caret_resolution_allowed()) {
        trace_caret_event("request_update", "composition_restart_pending", false, nullptr,
                          S_FALSE, true);
        return;
    }
    const bool ui_element_only = (_activateFlags & TF_TMF_UIELEMENTENABLEDONLY) != 0;
    const bool original_ui_allowed =
        _candidatePresentation.ownership() != cxxime_tsf::CandidateOwnership::kHost;
    if (ui_element_only && !original_ui_allowed) {
        trace_caret_event("request_update", "ui_element_only", false, nullptr);
        return;
    }

    EditSession* session = new (std::nothrow) EditSession(this, pic);
    if (!session) {
        trace_caret_event("request_update", "alloc_failed", false, nullptr, E_OUTOFMEMORY, true);
        return;
    }

    session->set_action(EditSession::Action::UPDATE_CANDIDATE_POSITION);
    session->set_position_update_from_layout_change(from_layout_change);
    session->set_candidate_presentation_request(
        _candidatePresentation.generation(), _effectiveEditTarget.context_identity);
    HRESULT hr = E_FAIL;
    HRESULT request_hr =
        pic->RequestEditSession(_clientId, session, TF_ES_READ | TF_ES_ASYNCDONTCARE, &hr);
    trace_caret_event("request_update", reason ? reason : "async",
                      SUCCEEDED(request_hr) && SUCCEEDED(hr), nullptr,
                      FAILED(request_hr) ? request_hr : hr,
                      FAILED(request_hr) || FAILED(hr));
    session->Release();
}

STDMETHODIMP TextService::OnLayoutChange(ITfContext* pic,
                                          TfLayoutCode lcode,
                                          ITfContextView* view) {
    UNREFERENCED_PARAMETER(view);
    if (lcode != TF_LC_CHANGE)
        return S_OK;
    if (_textLayoutSinkContext && pic != _textLayoutSinkContext)
        return S_OK;

    if (_composing && _candidatePresentation.should_show_external_window(_composing)) {
        char detail[96] = {};
        snprintf(detail, sizeof(detail), "code=%d context_match=%d",
                 static_cast<int>(lcode), (_textLayoutSinkContext == pic) ? 1 : 0);
        _enqueue_event_trace("layout_change", detail);
    }
    _request_candidate_position_update(pic, "layout_change", true);
    return S_OK;
}

bool TextService::_resolve_native_caret_rect(RECT* out) const {
    return cxxime_tsf::resolve_native_caret_rect(GetForegroundWindow(), out);
}

bool TextService::_resolve_context_native_caret_rect(ITfContext* context,
                                                     RECT* out,
                                                     HWND* context_window) const {
    if (context_window) {
        *context_window = nullptr;
    }
    if (!context || !out)
        return false;

    ITfContextView* view = nullptr;
    if (FAILED(context->GetActiveView(&view)) || !view)
        return false;

    HWND context_hwnd = nullptr;
    HRESULT hr = view->GetWnd(&context_hwnd);
    view->Release();
    if (context_window) {
        *context_window = SUCCEEDED(hr) ? context_hwnd : nullptr;
    }
    if (FAILED(hr) || !context_hwnd)
        return false;
    if (is_top_level_window(context_hwnd))
        return false;

    GUITHREADINFO gti = { sizeof(gti) };
    DWORD context_thread = GetWindowThreadProcessId(context_hwnd, nullptr);
    if (!context_thread || !GetGUIThreadInfo(context_thread, &gti) || !gti.hwndCaret)
        return false;

    // Classic HWND-backed editors can expose a fresher Win32 caret than TSF GetTextExt
    // immediately after Enter/newline. TSF-only framework hosts can report a fake caret
    // elsewhere in the same top-level window; only trust a caret owned by the active
    // context view itself or one of its descendants.
    if (!cxxime_tsf::trusted_context_caret_window(context_hwnd, gti.hwndCaret))
        return false;

    RECT rc = gti.rcCaret;
    POINT points[2] = {
        { rc.left, rc.top },
        { rc.right, rc.bottom },
    };
    MapWindowPoints(gti.hwndCaret, nullptr, points, 2);
    SetRect(&rc, points[0].x, points[0].y, points[1].x, points[1].y);
    normalize_caret_rect_size(&rc);
    if (!cxxime_tsf::is_valid_caret_rect(rc)) {
        return false;
    }

    *out = rc;
    return true;
}

void TextService::note_caret_guess(const RECT& rc, bool guessed) {
    RECT normalized = rc;
    normalize_caret_rect_size(&normalized);
    if (guessed) {
        _guessedCaretRect = normalized;
    } else if (EqualRect(&normalized, &_guessedCaretRect)) {
        _guessedCaretRect = {};
    }
}

bool TextService::_unlaid_dwell_continues() {
    const auto now = cxxime_tsf::CandidatePresentation::Clock::now();
    if (!_unlaidDwellSince) {
        _unlaidDwellSince = now;
        _unlaidDwellTimeoutRequested = false;
        _update_state_poll_timer();  // the 30 ms poll ends the dwell if nothing else does
        return true;
    }
    return now - *_unlaidDwellSince < cxxime_tsf::CandidatePresentation::kCaretSampleMaxWait;
}

// style.candidate_at_composition_start: while composing, the box's left edge is the composition
// start's x; y stays the caret line's, so a composition wrapped onto the next line is not covered.
// Until the start is measured, and after the commit (next words), the box follows the caret.
RECT TextService::_anchored_caret_rect() const {
    RECT rc = _caretRect;
    if (!candidate_at_composition_start() ||
        !cxxime_tsf::is_valid_caret_rect(_compositionStartRect) ||
        !cxxime_tsf::is_valid_caret_rect(rc))
        return rc;
    const LONG width = rc.right - rc.left;
    rc.left = _compositionStartRect.left;
    rc.right = rc.left + width;
    return rc;
}

bool TextService::_caret_is_guess() const {
    RECT normalized = _caretRect;
    normalize_caret_rect_size(&normalized);
    return !IsRectEmpty(&_guessedCaretRect) && EqualRect(&normalized, &_guessedCaretRect);
}

// User decision A5 (2026-12-06): the application's real caret from any source first; a guess
// (the view's or the window's corner, an earlier guess) only when no source reports one. The
// order is cxxime_tsf::CaretSource's; each source is asked only when the ones before it gave
// nothing that would be chosen. The foreground thread's caret obeys the native-caret guard
// (trusted_context_caret_window): with no TSF answer here, a fake caret of a TSF-only host on
// the top-level window or another child window must not count as the real caret.
RECT TextService::_resolve_caret_rect(ITfContext* pic) {
    using cxxime_tsf::CaretSource;
    cxxime_tsf::CaretSourceResults sources;
    RECT rc = {};
    HWND foreground = GetForegroundWindow();

    if (_resolve_native_caret_rect(&rc)) {
        sources.set(CaretSource::kNativeCaret, rc);
    } else {
        const bool remembered = _caretRectTargetGeneration == _uiTargetGeneration &&
                                cxxime_tsf::is_valid_caret_rect(_caretRect);
        const bool remembered_guess = remembered && _caret_is_guess();
        if (remembered) {
            sources.set(remembered_guess ? CaretSource::kRememberedGuess : CaretSource::kRemembered,
                        _caretRect);
        }
        if (!remembered || remembered_guess) {
            HWND focus = nullptr;
            if (cxxime_tsf::context_foreground_caret_rect(foreground, context_view_window(pic),
                                                          &rc, &focus)) {
                sources.set(CaretSource::kForegroundCaret, rc);
            } else if (cxxime_tsf::imm_candidate_caret_rect(focus ? focus : foreground, &rc)) {
                sources.set(CaretSource::kImmCandidateForm, rc);
            }
        }
        if (!remembered && !sources.has(CaretSource::kForegroundCaret) &&
            !sources.has(CaretSource::kImmCandidateForm)) {
            if (resolve_viewport_caret(nullptr, nullptr, false, &rc) !=
                cxxime_tsf::CaretViewportFallback::None) {
                sources.set(CaretSource::kViewport, rc);
            } else if (context_view_fallback_rect(pic, &rc)) {
                sources.set(CaretSource::kViewOrigin, rc);
            } else if (foreground && GetWindowRect(foreground, &rc)) {
                LONG x = rc.left + 24;
                LONG y = rc.top + 24;
                SetRect(&rc, x, y, x + 1, y + kUnknownCaretHeightPx);
                sources.set(CaretSource::kWindowOrigin, rc);
            }
        }
    }

    const cxxime_tsf::CaretChoice choice = cxxime_tsf::choose_caret_source(sources);
    if (!choice.found) {
        return RECT{};
    }
    note_caret_guess(choice.rect, choice.guessed);
    if (choice.source != CaretSource::kNativeCaret && choice.source != CaretSource::kRemembered) {
        trace_caret_event("fallback_source", cxxime_tsf::caret_source_name(choice.source), true,
                          &choice.rect, choice.guessed ? S_FALSE : S_OK, choice.guessed);
    }
    return choice.rect;
}
