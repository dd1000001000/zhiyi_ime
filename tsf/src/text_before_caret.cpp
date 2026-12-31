// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "text_before_caret.h"

#include <InputScope.h>

#include <algorithm>
#include <cwchar>
#include <iterator>
#include <new>

#include <cxxime/native_edit.h>

namespace {

// GUID_PROP_INPUTSCOPE (InputScope.h declares it; no import library defines it).
constexpr GUID kInputScopeProperty = {0x1713dd5a, 0x68e7, 0x4a5b, {0x9a, 0xf6, 0x59, 0x2a, 0x59, 0x5c, 0x77, 0x8d}};

bool is_private_scope(InputScope scope) {
    switch (scope) {
    case IS_PASSWORD:
    case IS_PRIVATE:
    case IS_NUMERIC_PASSWORD:
    case IS_NUMERIC_PIN:
    case IS_ALPHANUMERIC_PIN:
    case IS_ALPHANUMERIC_PIN_SET:
        return true;
    default:
        return false;
    }
}

}  // namespace

// The input scopes the app attached to the caret position.
bool range_is_private(ITfContext* context, TfEditCookie ec, ITfRange* range, bool* ordinary) {
    if (ordinary) *ordinary = false;
    com_ptr<ITfReadOnlyProperty> property;
    if (FAILED(context->GetAppProperty(kInputScopeProperty, &property)) || !property) return false;
    VARIANT value;
    VariantInit(&value);
    bool hidden = false;
    if (property->GetValue(ec, range, &value) == S_OK && value.vt == VT_UNKNOWN && value.punkVal) {
        com_ptr<ITfInputScope> input_scope;
        if (SUCCEEDED(value.punkVal->QueryInterface(IID_PPV_ARGS(&input_scope)))) {
            InputScope* scopes = nullptr;
            UINT count = 0;
            if (input_scope->GetInputScopes(&scopes, &count) == S_OK && scopes) {
                hidden = std::any_of(scopes, scopes + count, is_private_scope);
                if (ordinary) *ordinary = count != 0 && !hidden;
                CoTaskMemFree(scopes);
            }
        }
    }
    VariantClear(&value);
    return hidden;
}

// Chromium (Chrome, Edge, Electron apps) marks its documents transitory, yet they hold the input
// box's text: an empty read there is an empty box, not an unreadable one.
bool is_chromium_document(ITfContext* context) {
    HWND window = nullptr;
    com_ptr<ITfContextView> view;
    if (SUCCEEDED(context->GetActiveView(&view)) && view) view->GetWnd(&window);
    if (!window) window = GetFocus();
    wchar_t name[64] = {};
    return window && GetClassNameW(window, name, static_cast<int>(std::size(name))) > 0 &&
           wcsncmp(name, L"Chrome_", 7) == 0;  // Chrome_RenderWidgetHostHWND, Chrome_WidgetWin_1
}

namespace {

// The IUnknown part of the read sessions below.
class ReadSessionBase : public ITfEditSession {
public:
    virtual ~ReadSessionBase() = default;

    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_INVALIDARG;
        if (riid == IID_IUnknown || riid == IID_ITfEditSession) {
            *ppv = static_cast<ITfEditSession*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&_ref); }
    STDMETHODIMP_(ULONG) Release() override {
        const LONG ref = InterlockedDecrement(&_ref);
        if (ref == 0) delete this;
        return ref;
    }

private:
    LONG _ref = 1;
};

// Up to `max` characters before the caret (or the selection), or after it with `forward`.
bool read_beside(TfEditCookie ec, ITfRange* caret, bool forward, size_t max, std::wstring* text) {
    com_ptr<ITfRange> range;
    if (FAILED(caret->Clone(&range)) || !range) return false;
    // Typing replaces a selection: what is read is outside it.
    range->Collapse(ec, forward ? TF_ANCHOR_END : TF_ANCHOR_START);
    LONG shifted = 0;
    const LONG units = static_cast<LONG>(max);
    if (FAILED(forward ? range->ShiftEnd(ec, units, &shifted, nullptr)
                       : range->ShiftStart(ec, -units, &shifted, nullptr))) {
        return false;
    }
    std::wstring buffer(max, L'\0');
    ULONG length = 0;
    if (FAILED(range->GetText(ec, 0, buffer.data(), static_cast<ULONG>(buffer.size()), &length))) {
        return false;
    }
    buffer.resize((std::min)(static_cast<size_t>(length), buffer.size()));
    // Embedded objects (TS_CHAR_EMBEDDED) and region markers (TS_CHAR_REGION, a NUL) carry no text.
    buffer.erase(std::remove_if(buffer.begin(), buffer.end(),
                                [](wchar_t c) { return c == TS_CHAR_EMBEDDED || c == TS_CHAR_REGION; }),
                 buffer.end());
    // Either end may be inside a surrogate pair (a selection too): half of one is no character.
    if (!buffer.empty() && IS_LOW_SURROGATE(buffer.front())) buffer.erase(buffer.begin());
    if (!buffer.empty() && IS_HIGH_SURROGATE(buffer.back())) buffer.pop_back();
    *text = std::move(buffer);
    return true;
}

// max_chars 0: nothing before the caret is read (the result stays kUnavailable unless private).
class ReadSession : public ReadSessionBase {
public:
    ReadSession(ITfContext* context, size_t max_chars, size_t max_after)
        : _context(context), _max(max_chars), _max_after(max_after) {}

    STDMETHODIMP DoEditSession(TfEditCookie ec) override {
        TF_SELECTION selection = {};
        ULONG fetched = 0;
        if (FAILED(_context->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &selection, &fetched)) ||
            fetched == 0 || !selection.range) {
            return E_FAIL;
        }
        com_ptr<ITfRange> caret;
        caret.Attach(selection.range);
        if (range_is_private(_context, ec, caret.Get(), &ordinary)) {
            result = TextBeforeCaret::kPrivate;
            return S_OK;
        }
        if (_max != 0) {
            if (!read_beside(ec, caret.Get(), false, _max, &text)) return E_FAIL;
            result = TextBeforeCaret::kRead;
        }
        if (_max_after != 0) read_beside(ec, caret.Get(), true, _max_after, &after);
        return S_OK;
    }

    TextBeforeCaret result = TextBeforeCaret::kUnavailable;
    bool ordinary = false;
    std::wstring text;
    std::wstring after;

private:
    ITfContext* _context;
    size_t _max;
    size_t _max_after;
};

// The UTF-16 unit just before `range` (forward false) or just after it; 0 at the start or end of
// the text, or for a character that is no text (an embedded object).
bool unit_beside(TfEditCookie ec, ITfRange* range, bool forward, uint32_t* unit) {
    com_ptr<ITfRange> side;
    if (FAILED(range->Clone(&side)) || !side) return false;
    LONG shifted = 0;
    const HRESULT hr = forward ? side->Collapse(ec, TF_ANCHOR_END) : side->Collapse(ec, TF_ANCHOR_START);
    if (FAILED(hr)) return false;
    if (FAILED(forward ? side->ShiftEnd(ec, 1, &shifted, nullptr) : side->ShiftStart(ec, -1, &shifted, nullptr))) {
        return false;
    }
    WCHAR character = 0;
    ULONG fetched = 0;
    if (shifted != 0 && FAILED(side->GetText(ec, 0, &character, 1, &fetched))) return false;
    *unit = fetched == 1 && character != TS_CHAR_EMBEDDED ? character : 0;
    return true;
}

// Issue #63: the characters on either side of the caret, or of `composition`.
class NeighborSession : public ReadSessionBase {
public:
    NeighborSession(ITfContext* context, ITfComposition* composition)
        : _context(context), _composition(composition) {}

    STDMETHODIMP DoEditSession(TfEditCookie ec) override {
        com_ptr<ITfRange> range;
        if (_composition) {
            if (FAILED(_composition->GetRange(&range)) || !range) return E_FAIL;
        } else {
            TF_SELECTION selection = {};
            ULONG fetched = 0;
            if (FAILED(_context->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &selection, &fetched)) ||
                fetched == 0 || !selection.range) {
                return E_FAIL;
            }
            range.Attach(selection.range);
            BOOL empty = FALSE;
            if (FAILED(range->IsEmpty(ec, &empty)) || !empty) return S_OK;  // a selection: as before
        }
        if (range_is_private(_context, ec, range.Get())) return S_OK;
        caret.readable = unit_beside(ec, range.Get(), false, &caret.before) &&
                         unit_beside(ec, range.Get(), true, &caret.after);
        return S_OK;
    }

    cxxime::CaretText caret;

private:
    ITfContext* _context;
    ITfComposition* _composition;
};

class LiveTextSession : public ReadSessionBase {
public:
    explicit LiveTextSession(ITfContext* context) : _context(context) {}

    STDMETHODIMP DoEditSession(TfEditCookie ec) override {
        TF_SELECTION selection = {};
        ULONG fetched = 0;
        if (FAILED(_context->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &selection, &fetched)) ||
            fetched == 0 || !selection.range) {
            return E_FAIL;
        }
        com_ptr<ITfRange> range;
        range.Attach(selection.range);
        BOOL empty = FALSE;
        takes = SUCCEEDED(range->IsEmpty(ec, &empty)) && empty && !range_is_private(_context, ec, range.Get());
        return S_OK;
    }

    bool takes = false;

private:
    ITfContext* _context;
};

}  // namespace

bool context_is_imm_document(ITfContext* context) {
    TF_STATUS status = {};
    return context && SUCCEEDED(context->GetStatus(&status)) &&
           (status.dwStaticFlags & TF_SS_TRANSITORY) != 0 && !is_chromium_document(context);
}

cxxime::CaretText read_caret_neighbors(ITfContext* context, TfClientId client_id, ITfComposition* composition) {
    // Classic Win32 edit boxes (IMM): their document holds only the composition, nothing to read.
    if (!context || client_id == TF_CLIENTID_NULL || context_is_imm_document(context)) return {};
    NeighborSession* session = new (std::nothrow) NeighborSession(context, composition);
    if (!session) return {};
    HRESULT session_hr = E_FAIL;
    const HRESULT hr = context->RequestEditSession(client_id, session, TF_ES_SYNC | TF_ES_READ, &session_hr);
    cxxime::CaretText caret;
    if (SUCCEEDED(hr) && SUCCEEDED(session_hr)) caret = session->caret;
    session->Release();
    return caret;
}

bool caret_takes_live_text(ITfContext* context, TfClientId client_id) {
    if (!context) return false;
    LiveTextSession* session = new (std::nothrow) LiveTextSession(context);
    if (!session) return false;
    HRESULT session_hr = E_FAIL;
    const HRESULT hr = context->RequestEditSession(client_id, session, TF_ES_SYNC | TF_ES_READ, &session_hr);
    const bool takes = SUCCEEDED(hr) && SUCCEEDED(session_hr) && session->takes;
    session->Release();
    return takes;
}

uint32_t last_code_point(const std::wstring& text) {
    if (text.empty()) return 0;
    const auto high = [](wchar_t c) { return c >= 0xD800 && c <= 0xDBFF; };
    const auto low = [](wchar_t c) { return c >= 0xDC00 && c <= 0xDFFF; };
    const wchar_t last = text.back();
    if (low(last)) {
        if (text.size() < 2 || !high(text[text.size() - 2])) return 0;
        return 0x10000u + ((static_cast<uint32_t>(text[text.size() - 2]) - 0xD800u) << 10) +
               (static_cast<uint32_t>(last) - 0xDC00u);
    }
    return high(last) ? 0 : static_cast<uint32_t>(last);
}

cxxime::CaretText caret_before_for_spacing(ITfContext* context, TfClientId client_id, TextBeforeCaret read,
                                           const std::wstring& text) {
    if (read == TextBeforeCaret::kPrivate) return {};
    if (read == TextBeforeCaret::kRead) {
        cxxime::CaretText caret;
        caret.before_only = true;
        caret.before = last_code_point(text);
        return caret;
    }
    // Read now; only the character before goes (never a pairing read: this key types no symbol).
    cxxime::CaretText caret = read_caret_neighbors(context, client_id, nullptr);
    caret.before_only = caret.readable;
    caret.readable = false;
    caret.after = 0;
    return caret;
}

TextBeforeCaret read_text_before_caret(ITfContext* context, TfClientId client_id, size_t max_chars,
                                       std::wstring* text, bool* asked, size_t max_after,
                                       std::wstring* after, bool* ordinary) {
    if (asked) *asked = false;
    if (ordinary) *ordinary = false;
    // max_chars 0 (every context number 0, or no model on) still asks whether the box is private.
    if (!context || client_id == TF_CLIENTID_NULL) return TextBeforeCaret::kUnavailable;
    // A classic editor may expose no InputScope. Use the native control only
    // when this very view has keyboard focus. Its password flag overrides even
    // a generic IS_DEFAULT. Conversely an explicit private TSF scope wins below.
    HWND editor = nullptr;
    if (ordinary) {
        com_ptr<ITfContextView> view;
        HWND window = nullptr;
        if (SUCCEEDED(context->GetActiveView(&view)) && view && view->GetWnd(&window) == S_OK) {
            const auto scope = cxxime::native_edit_scope(window);
            if (scope == cxxime::NativeEditScope::kPassword) {
                if (asked) *asked = true;
                return TextBeforeCaret::kPrivate;
            }
            if (scope == cxxime::NativeEditScope::kOrdinary) editor = window;
        }
    }
    // Classic Win32 edit boxes: a read "succeeds" with no text, so none is read. They
    // are only asked whether the box is private.
    const bool imm = context_is_imm_document(context);
    ReadSession* session = new (std::nothrow) ReadSession(context, imm ? 0 : max_chars, imm ? 0 : max_after);
    if (!session) return TextBeforeCaret::kUnavailable;
    HRESULT session_hr = E_FAIL;
    const HRESULT hr = context->RequestEditSession(client_id, session, TF_ES_SYNC | TF_ES_READ, &session_hr);
    TextBeforeCaret result = TextBeforeCaret::kUnavailable;
    if (SUCCEEDED(hr) && SUCCEEDED(session_hr)) {
        result = session->result;
        if (asked) *asked = true;
        if (ordinary && hr == S_OK && session_hr == S_OK && result != TextBeforeCaret::kPrivate) {
            *ordinary = editor ? GetFocus() == editor : session->ordinary;
        }
        if (text) *text = std::move(session->text);
        if (after) *after = std::move(session->after);
    }
    session->Release();
    return result;
}
