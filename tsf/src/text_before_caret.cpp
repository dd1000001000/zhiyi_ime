// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "text_before_caret.h"

#include <InputScope.h>

#include <algorithm>
#include <cwchar>
#include <iterator>
#include <new>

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

// The input scopes the app attached to the caret position.
bool range_is_private(ITfContext* context, TfEditCookie ec, ITfRange* range) {
    com_ptr<ITfReadOnlyProperty> property;
    if (FAILED(context->GetAppProperty(kInputScopeProperty, &property)) || !property) return false;
    VARIANT value;
    VariantInit(&value);
    bool hidden = false;
    if (SUCCEEDED(property->GetValue(ec, range, &value)) && value.vt == VT_UNKNOWN && value.punkVal) {
        com_ptr<ITfInputScope> input_scope;
        if (SUCCEEDED(value.punkVal->QueryInterface(IID_PPV_ARGS(&input_scope)))) {
            InputScope* scopes = nullptr;
            UINT count = 0;
            if (SUCCEEDED(input_scope->GetInputScopes(&scopes, &count)) && scopes) {
                hidden = std::any_of(scopes, scopes + count, is_private_scope);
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

// max_chars 0: only the input scope is asked (the result stays kUnavailable unless private).
class ReadSession : public ReadSessionBase {
public:
    ReadSession(ITfContext* context, size_t max_chars) : _context(context), _max(max_chars) {}

    STDMETHODIMP DoEditSession(TfEditCookie ec) override {
        TF_SELECTION selection = {};
        ULONG fetched = 0;
        if (FAILED(_context->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &selection, &fetched)) ||
            fetched == 0 || !selection.range) {
            return E_FAIL;
        }
        com_ptr<ITfRange> caret;
        caret.Attach(selection.range);
        if (range_is_private(_context, ec, caret.Get())) {
            result = TextBeforeCaret::kPrivate;
            return S_OK;
        }
        if (_max == 0) return S_OK;
        com_ptr<ITfRange> range;
        if (FAILED(caret->Clone(&range))) return E_FAIL;
        range->Collapse(ec, TF_ANCHOR_START);  // typing replaces a selection: read before it
        LONG shifted = 0;
        if (FAILED(range->ShiftStart(ec, -static_cast<LONG>(_max), &shifted, nullptr))) return E_FAIL;
        std::wstring buffer(_max, L'\0');
        ULONG length = 0;
        if (FAILED(range->GetText(ec, 0, buffer.data(), static_cast<ULONG>(buffer.size()), &length))) {
            return E_FAIL;
        }
        buffer.resize((std::min)(static_cast<size_t>(length), buffer.size()));
        // Embedded objects (TS_CHAR_EMBEDDED) and region markers (TS_CHAR_REGION, a NUL) carry no text.
        buffer.erase(std::remove_if(buffer.begin(), buffer.end(),
                                    [](wchar_t c) { return c == TS_CHAR_EMBEDDED || c == TS_CHAR_REGION; }),
                     buffer.end());
        // ShiftStart may stop inside a surrogate pair: its low half alone is no character.
        if (!buffer.empty() && buffer.front() >= 0xDC00 && buffer.front() <= 0xDFFF) buffer.erase(buffer.begin());
        text = std::move(buffer);
        result = TextBeforeCaret::kRead;
        return S_OK;
    }

    TextBeforeCaret result = TextBeforeCaret::kUnavailable;
    std::wstring text;

private:
    ITfContext* _context;
    size_t _max;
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
                                       std::wstring* text, bool check_private_imm, bool* asked) {
    if (asked) *asked = false;
    // max_chars 0 (F4: every context number 0) still asks: a chosen plugin must know of a private box.
    if (!context || client_id == TF_CLIENTID_NULL) return TextBeforeCaret::kUnavailable;
    // Classic Win32 edit boxes: a read "succeeds" with no text, so none is read. Only with a model
    // plugin on are they asked whether the box is private (a plugin must get nothing from one).
    const bool imm = context_is_imm_document(context);
    if (imm && !check_private_imm) return TextBeforeCaret::kUnavailable;
    ReadSession* session = new (std::nothrow) ReadSession(context, imm ? 0 : max_chars);
    if (!session) return TextBeforeCaret::kUnavailable;
    HRESULT session_hr = E_FAIL;
    const HRESULT hr = context->RequestEditSession(client_id, session, TF_ES_SYNC | TF_ES_READ, &session_hr);
    TextBeforeCaret result = TextBeforeCaret::kUnavailable;
    if (SUCCEEDED(hr) && SUCCEEDED(session_hr)) {
        result = session->result;
        if (asked) *asked = true;
        if (text) *text = std::move(session->text);
    }
    session->Release();
    return result;
}
