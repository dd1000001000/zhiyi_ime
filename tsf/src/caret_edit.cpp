// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "caret_edit.h"

#include <cstdlib>

namespace {

// The selection's range (the caret when nothing is selected).
HRESULT get_caret(ITfContext* context, TfEditCookie ec, com_ptr<ITfRange>* caret) {
    TF_SELECTION selection = {};
    ULONG fetched = 0;
    const HRESULT hr = context->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &selection, &fetched);
    if (FAILED(hr)) return hr;
    if (fetched == 0 || !selection.range) return E_FAIL;
    caret->Attach(selection.range);
    return S_OK;
}

HRESULT set_caret(ITfContext* context, TfEditCookie ec, ITfRange* range) {
    TF_SELECTION selection = {};
    selection.range = range;
    selection.style.ase = TF_AE_NONE;
    selection.style.fInterimChar = FALSE;
    return context->SetSelection(ec, 1, &selection);
}

}  // namespace

HRESULT shift_caret(ITfContext* context, TfEditCookie ec, LONG units) {
    if (!context) return E_INVALIDARG;
    if (units == 0) return S_OK;
    com_ptr<ITfRange> caret;
    HRESULT hr = get_caret(context, ec, &caret);
    if (FAILED(hr)) return hr;
    const TfAnchor anchor = units < 0 ? TF_ANCHOR_START : TF_ANCHOR_END;
    LONG shifted = 0;
    hr = caret->Collapse(ec, anchor);
    if (SUCCEEDED(hr)) {
        hr = units < 0 ? caret->ShiftStart(ec, units, &shifted, nullptr)
                       : caret->ShiftEnd(ec, units, &shifted, nullptr);
    }
    if (SUCCEEDED(hr)) hr = caret->Collapse(ec, anchor);
    if (FAILED(hr)) return hr;
    if (std::labs(shifted) != std::labs(units)) return S_FALSE;  // the sign of `shifted` is not relied on
    return set_caret(context, ec, caret.Get());
}

HRESULT delete_pair_around_caret(ITfContext* context, TfEditCookie ec, wchar_t open, wchar_t close) {
    if (!context) return E_INVALIDARG;
    com_ptr<ITfRange> range;
    HRESULT hr = get_caret(context, ec, &range);
    if (FAILED(hr)) return hr;
    BOOL empty = FALSE;
    if (FAILED(range->IsEmpty(ec, &empty)) || !empty) return S_FALSE;
    LONG before = 0;
    LONG after = 0;
    if (FAILED(range->ShiftStart(ec, -1, &before, nullptr)) || FAILED(range->ShiftEnd(ec, 1, &after, nullptr)) ||
        std::labs(before) != 1 || std::labs(after) != 1) {
        return S_FALSE;
    }
    WCHAR text[2] = {};
    ULONG fetched = 0;
    if (FAILED(range->GetText(ec, 0, text, 2, &fetched)) || fetched != 2 || text[0] != open || text[1] != close) {
        return S_FALSE;
    }
    hr = range->SetText(ec, 0, L"", 0);
    if (FAILED(hr)) return hr;
    return set_caret(context, ec, range.Get());
}
