// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_TSF_EDIT_TARGET_H_
#define CXXIME_TSF_EDIT_TARGET_H_

#include <cstddef>
#include <cstdint>

#include <windows.h>
#include <msctf.h>

namespace cxxime_tsf {

struct TextExtRectTrace {
    RECT raw = {};
    RECT result = {};
    HWND view_hwnd = nullptr;
    HWND foreground_hwnd = nullptr;
    HWND caret_hwnd = nullptr;
    HWND focus_hwnd = nullptr;
    POINT caret_pos = {};
    HRESULT text_ext_hr = E_UNEXPECTED;
    const char* branch = "text_ext_failed";
    bool clipped = false;
    bool resolved = false;
    bool gui_info_ok = false;
    bool caret_pos_queried = false;
    bool caret_pos_ok = false;
    bool caret_map_ok = false;
    // Issue #24, a caret with no height: the other places tried (alternatives = they were).
    bool alternatives = false;
    HRESULT composition_hr = E_UNEXPECTED;  // GetTextExt of the whole composition
    RECT composition_rect = {};
    HWND foreground_caret_hwnd = nullptr;   // the foreground thread's caret and focus
    HWND foreground_focus_hwnd = nullptr;
    RECT foreground_caret = {};
    bool imm_context = false;
    // imm_candidate_caret_rect: the program's CANDIDATEFORM (read, its style, the caret used).
    bool imm_read = false;
    DWORD imm_style = 0;
    RECT imm_rect = {};
};

enum class CaretViewportFallback : uint8_t {
    None = 0,
    Anchor,
    Projected,
    Boundary,
};

class CaretViewportTracker {
public:
    bool remember(std::uint64_t target_generation,
                  const RECT& view_rect,
                  const RECT& caret_rect);
    CaretViewportFallback resolve(std::uint64_t target_generation,
                                  const RECT* view_rect,
                                  const RECT* logical_rect,
                                  bool clipped,
                                  RECT* caret_rect) const;

private:
    std::uint64_t target_generation_ = 0;
    RECT view_rect_ = {};
    RECT caret_rect_ = {};
    bool valid_ = false;
};

// Where a caret rectangle came from, best first. User decision A5 (2026-12-06): use the
// application's real caret whenever any source reports it; guess only when none does. The
// guesses (caret_source_is_guess) are not the application's caret, and the candidate
// window's skin decorations are not drawn next to them (kUiCaretGuessed).
enum class CaretSource : uint8_t {
    kTextExt = 0,       // TSF GetTextExt of the caret range (selection or composition)
    kCompositionText,   // TSF GetTextExt of the whole composed text
    kNativeCaret,       // the Win32 caret of a child window of the foreground window
    kRemembered,        // the last real caret of the same edit target
    kForegroundCaret,   // the foreground thread's system caret (GetGUIThreadInfo), any window
    // Guess: where the program asked IMM for the candidate window. Ahead of a caret with no
    // height (issue #24: Age of Empires II DE answers its window's bottom-right corner).
    kImmCandidateForm,
    kTextExtNoHeight,   // TSF GetTextExt with no height: real, but only after the above
    kRememberedGuess,   // guess: the last caret of the same target, itself a guess
    kViewport,          // guess: projected from an earlier caret or the view's edge
    kViewOrigin,        // guess: near the top-left of the context view
    kWindowOrigin,      // guess: near the top-left of the foreground window
    kCount,
};

constexpr std::size_t kCaretSourceCount = static_cast<std::size_t>(CaretSource::kCount);

bool caret_source_is_guess(CaretSource source);
const char* caret_source_name(CaretSource source);

// What each caret source returned; a source not tried, or with no answer, stays unset.
struct CaretSourceResults {
    bool found[kCaretSourceCount] = {};
    RECT rect[kCaretSourceCount] = {};

    void set(CaretSource source, const RECT& value);
    bool has(CaretSource source) const;
};

struct CaretChoice {
    bool found = false;
    CaretSource source = CaretSource::kCount;
    RECT rect = {};
    bool guessed = false;
};

// The first source in CaretSource order with a usable rectangle (a nonzero origin, not
// inverted); found is false when none has one.
CaretChoice choose_caret_source(const CaretSourceResults& results);
// Across several places asked in order (the selection's end, the composition's end and start):
// the first real caret, else the first guess; `index` gets its position (count: none).
CaretChoice choose_first_real_caret(const CaretChoice* choices, std::size_t count,
                                    std::size_t* index = nullptr);

// The rect the candidate window is placed against while composing: x from the composition
// start, y from the caret. When the caret's top and bottom are each within 2 px of the start's,
// y comes from the start too. Issue #81: Firefox answers some keys with TS_E_NOLAYOUT, and the
// foreground thread's caret it falls back to is a pixel shorter than its TSF rect, so the window
// moved up and down by a pixel at every key. A composition wrapped onto the next line, or a caret
// of another height (a bigger font), still follows the caret.
RECT candidate_anchor_rect(const RECT& caret, const RECT& composition_start);
// Issue #100: a Qt program (WeChat 4) gives IMM the bottom of the caret's line, where a candidate window under
// the line goes, so one above it covered the text. Its answers change between a point and a 20 px box, and
// the line's real height cannot always be read, so for every answer `rect` becomes a usual line that ends at
// the answer's top: the window does not move between them, and one below is right under the line.
void clear_line_of_qt_program(HWND focus, RECT* rect);
// The system caret of a classic program (context_is_imm_document) with the focus on `focus`, as a line that a window
// can go below. A Qt program keeps an invisible caret of 2 pixels at the top of its line: it becomes a usual line.
bool imm_program_caret_rect(HWND focus, RECT* rect);
// Some Qt controls draw their own caret. Ask the control for geometry only. A recent
// composition position must already have been checked against the current focus.
bool qt_input_caret_rect(HWND focus, const RECT* recent_composition, RECT* rect);

bool text_rect_is_outside_view(HRESULT screen_rect_hr, const RECT& screen_rect,
    HRESULT text_rect_hr, const RECT& text_rect, bool text_clipped);
bool text_rect_requires_composition_refresh(const RECT& view_rect, const RECT& text_rect);
bool map_fallback_caret_rect(HWND caret_window, POINT caret, RECT* rect);
bool map_current_thread_caret_rect(HWND foreground, RECT* rect,
                                   TextExtRectTrace* trace = nullptr);
bool resolve_native_caret_rect(HWND foreground, RECT* rect);
bool normalize_text_ext_rect(HWND view_hwnd, HWND foreground, RECT* rect,
                             TextExtRectTrace* trace = nullptr);
// Where an IMM program asked for the candidate window (ImmSetCandidateWindow: a position, or
// the text the window must not cover), as a screen caret rect the window goes below. False
// when the program set none (most do not) or it lies outside `hwnd`'s top-level window.
// Issue #24: Age of Empires II DE gives TSF a caret with no height at its window's bottom-right
// corner and its chat box only this way.
bool imm_candidate_caret_rect(HWND hwnd, RECT* rect, TextExtRectTrace* trace = nullptr);
// The system caret of `foreground`'s thread, on any of its windows (a game's single top-level
// window too), in screen coordinates; false when it has none inside the window. `focus` gets
// that thread's focus window when given.
bool foreground_caret_rect(HWND foreground, RECT* rect, HWND* focus = nullptr,
                           TextExtRectTrace* trace = nullptr);
// The guard on a Win32 caret taken without a TSF answer to check it against (QQLive, 58220eb):
// TSF-only framework hosts report a fake caret elsewhere in the same top-level window, so only a
// caret on the context view window or one of its descendants counts, and neither may be a
// top-level window.
bool trusted_context_caret_window(HWND context_window, HWND caret_window);
// foreground_caret_rect held to trusted_context_caret_window against `context_window` (the
// context view's window): TextService::_resolve_caret_rect's source outside an edit session.
// `focus` is given even when the caret is refused.
bool context_foreground_caret_rect(HWND foreground, HWND context_window, RECT* rect,
                                   HWND* focus = nullptr);

} // namespace cxxime_tsf

#endif // CXXIME_TSF_EDIT_TARGET_H_
