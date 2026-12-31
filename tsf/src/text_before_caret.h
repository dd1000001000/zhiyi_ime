// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Reads the text before the caret of an input box, for the context the recommendation model
// uses (sent to the server with SET_CONTEXT when a composition starts), and the characters on
// either side of the caret for pairing symbols (issue #63).

#ifndef ZHIYI_TSF_TEXT_BEFORE_CARET_H_
#define ZHIYI_TSF_TEXT_BEFORE_CARET_H_

#include "pch.h"

#include <cstddef>
#include <string>

#include <cxxime/ipc_protocol.h>

enum class TextBeforeCaret {
    kRead,         // `text` holds up to max_chars characters before the caret (or the selection)
    kPrivate,      // a password / private field: never read
    kUnavailable,  // the app did not let us read it, or its document is transitory (classic
                   // Win32 edit boxes; not Chromium's): the remembered context is used instead
};

// A classic Win32 program reaching TSF through the IMM compatibility layer: its transitory
// document holds only the composition (Chromium's transitory documents are real ones).
bool context_is_imm_document(ITfContext* context);
// Chrome, Edge, Electron apps.
bool is_chromium_document(ITfContext* context);
// The program marked the box as a password or private one (inside an edit session).
bool range_is_private(ITfContext* context, TfEditCookie ec, ITfRange* range, bool* ordinary = nullptr);

// A synchronous read-only edit session; call it while handling a key. An IMM
// document is only asked whether it is private (its text is never read). asked (optional): true when
// the box was asked (the read session ran), so a kUnavailable with asked true is a box known not to
// be private (an IMM box, or max_chars 0) and with asked false one that could not be asked at all.
// after (optional): up to max_after characters after the caret (or the selection), read in the same session, also with
// max_chars 0; empty in a private box or an IMM document, or when the app gives none.
// ordinary (optional): stricter than asked. An explicit non-private input scope
// or the focused native editor itself establishes this after a successful query.
// A private indication from either source always wins.
TextBeforeCaret read_text_before_caret(ITfContext* context, TfClientId client_id, size_t max_chars,
                                       std::wstring* text, bool* asked = nullptr, size_t max_after = 0,
                                       std::wstring* after = nullptr, bool* ordinary = nullptr);

// Issue #63 (pairing symbols): the characters on either side of the caret, or of `composition` when
// one is given, in a synchronous read-only edit session. Not readable (readable false) in an IMM
// document, a password / private box, with text selected, or when the app does not let us read.
cxxime::CaretText read_caret_neighbors(ITfContext* context, TfClientId client_id, ITfComposition* composition);

// Voice text may be shown at the caret while the user speaks: nothing is selected there and the box
// is no private one. False when the app does not let us read.
bool caret_takes_live_text(ITfContext* context, TfClientId client_id);

// The last character of text read before the caret (a surrogate pair joined into one code point); 0 for none
// (an empty text, a lone surrogate half).
uint32_t last_code_point(const std::wstring& text);

// engine.auto_space (word_gap.h): the character before the caret for the key that starts a composition. `read` /
// `text`: what read_text_before_caret found with this key (kUnavailable when it was not asked). From that text; a
// private box gives nothing; otherwise the box is read now (read_caret_neighbors: nothing in an IMM document or
// with text selected either). Always before_only: never a pairing read (review v2 item 6).
cxxime::CaretText caret_before_for_spacing(ITfContext* context, TfClientId client_id, TextBeforeCaret read,
                                           const std::wstring& text);

#endif  // ZHIYI_TSF_TEXT_BEFORE_CARET_H_
