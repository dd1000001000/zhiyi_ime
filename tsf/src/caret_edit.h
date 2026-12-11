// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Pairing symbols (issue #63, docs/punctuation.md): moving the caret after a pair or over a closing
// symbol, and Backspace right after a pair deleting both halves. Called inside a read-write edit
// session (edit_session.cpp).

#ifndef ZHIYI_TSF_CARET_EDIT_H_
#define ZHIYI_TSF_CARET_EDIT_H_

#include "pch.h"

// Moves the caret `units` UTF-16 units: to the left when negative (back between a pair just
// typed), to the right when positive (over a closer). S_FALSE when the text does not reach that
// far: the caret stays.
HRESULT shift_caret(ITfContext* context, TfEditCookie ec, LONG units);

// Deletes `open` right before the caret and `close` right after it, the caret staying between.
// S_FALSE, nothing done, when they are not both there or text is selected.
HRESULT delete_pair_around_caret(ITfContext* context, TfEditCookie ec, wchar_t open, wchar_t close);

#endif  // ZHIYI_TSF_CARET_EDIT_H_
