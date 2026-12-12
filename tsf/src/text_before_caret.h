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

// A synchronous read-only edit session; call it while handling a key. check_private_imm: also
// ask an IMM document whether it is private (its text is never read). asked (optional): true when
// the box was asked (the read session ran), so a kUnavailable with asked true is a box known not to
// be private (an IMM box, or max_chars 0) and with asked false one that could not be asked at all.
TextBeforeCaret read_text_before_caret(ITfContext* context, TfClientId client_id, size_t max_chars,
                                       std::wstring* text, bool check_private_imm = false,
                                       bool* asked = nullptr);

// Issue #63 (pairing symbols): the characters on either side of the caret, or of `composition` when
// one is given, in a synchronous read-only edit session. Not readable (readable false) in an IMM
// document, a password / private box, with text selected, or when the app does not let us read.
cxxime::CaretText read_caret_neighbors(ITfContext* context, TfClientId client_id, ITfComposition* composition);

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
