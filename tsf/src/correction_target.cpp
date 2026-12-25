// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "correction_target.h"

#include <algorithm>
#include <new>

#include <cxxime/text_correction.h>

#include "text_before_caret.h"

using cxxime::CorrectionRead;
using cxxime::CorrectionStart;
using cxxime::CorrectionWrite;

namespace {

std::string utf8(const std::wstring& text) {
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), length, nullptr, nullptr);
    return out;
}

std::wstring wide(const std::string& text) {
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), length);
    return out;
}

bool text_of(ITfRange* range, TfEditCookie ec, std::size_t most, std::wstring* text) {
    text->assign(most, L'\0');
    ULONG length = 0;
    if (FAILED(range->GetText(ec, 0, text->data(), static_cast<ULONG>(most), &length))) return false;
    text->resize((std::min)(static_cast<std::size_t>(length), most));
    return true;
}

bool holds(ITfRange* range, TfEditCookie ec, const std::wstring& text) {
    std::wstring now;
    return text_of(range, ec, text.size() + 1, &now) && now == text;
}

bool ends_with(const std::wstring& text, const std::wstring& end) {
    return !end.empty() && text.size() >= end.size() && text.compare(text.size() - end.size(), end.size(), end) == 0;
}

bool blank(const std::wstring& text) {
    return std::all_of(text.begin(), text.end(), [](wchar_t c) { return iswspace(c) || c == TS_CHAR_EMBEDDED; });
}

// The IUnknown part of the two sessions below.
class Session : public ITfEditSession {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void** object) override {
        if (!object) return E_INVALIDARG;
        *object = riid == IID_IUnknown || riid == IID_ITfEditSession ? static_cast<ITfEditSession*>(this) : nullptr;
        if (*object) AddRef();
        return *object ? S_OK : E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&_ref); }
    STDMETHODIMP_(ULONG) Release() override {
        const LONG ref = InterlockedDecrement(&_ref);
        if (ref == 0) delete this;
        return ref;
    }

protected:
    virtual ~Session() = default;

private:
    LONG _ref = 1;
};

// False when the program refused the session.
bool run(ITfContext* context, TfClientId client, ITfEditSession* session, DWORD access) {
    HRESULT result = E_FAIL;
    return SUCCEEDED(context->RequestEditSession(client, session, TF_ES_SYNC | access, &result)) && SUCCEEDED(result);
}

}  // namespace

class CorrectionReadSession : public Session {
public:
    CorrectionReadSession(CorrectionTarget& target, std::size_t max_chars, std::size_t sentence_chars, std::size_t before_chars,
                          const std::wstring& voice, CorrectionStart& start)
        : _target(target), _max(max_chars), _sentence(sentence_chars), _before(before_chars), _voice(voice), _start(start) {}

    STDMETHODIMP DoEditSession(TfEditCookie ec) override {
        ITfContext* context = _target._context.Get();
        TF_SELECTION selection = {};
        ULONG fetched = 0;
        if (FAILED(context->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &selection, &fetched)) || fetched == 0 || !selection.range) return E_FAIL;
        com_ptr<ITfRange> selected;
        selected.Attach(selection.range);
        if (range_is_private(context, ec, selected.Get())) {
            _start.read = CorrectionRead::kPrivate;
            return S_OK;
        }
        TF_STATUS status = {};
        if (context_is_imm_document(context) || (SUCCEEDED(context->GetStatus(&status)) && (status.dwDynamicFlags & TF_SD_READONLY))) return S_OK;
        com_ptr<ITfRange> range;
        BOOL empty = FALSE;
        std::wstring text;
        if (FAILED(selected->Clone(&range)) || FAILED(selected->IsEmpty(ec, &empty))) return E_FAIL;
        if (!empty) {
            if (!text_of(range.Get(), ec, _max + 1, &text)) return E_FAIL;
            if (text.size() > _max) {
                _start.read = CorrectionRead::kTooLong;
                return S_OK;
            }
        } else {
            LONG shifted = 0;
            const std::size_t most = (std::min)(_max, (std::max)(_sentence, _voice.size()));
            if (FAILED(range->ShiftStart(ec, -static_cast<LONG>(most), &shifted, nullptr)) || !text_of(range.Get(), ec, most, &text)) return E_FAIL;
            std::size_t begin = ends_with(text, _voice) ? text.size() - _voice.size() : cxxime::last_sentence(text);
            if (begin < text.size() && text[begin] >= 0xDC00 && text[begin] <= 0xDFFF) ++begin;  // half a character
            if (FAILED(range->ShiftStart(ec, static_cast<LONG>(begin), &shifted, nullptr))) return E_FAIL;
            text.erase(0, begin);
        }
        // The program must give the same text again, and no region marks: else a change could go to a wrong place.
        if (text.find(static_cast<wchar_t>(TS_CHAR_REGION)) != std::wstring::npos || !holds(range.Get(), ec, text)) return S_OK;
        if (blank(text)) {
            _start.read = CorrectionRead::kNothing;
            return S_OK;
        }
        _start.read = CorrectionRead::kText;
        _start.text = utf8(text);
        _start.before = utf8(text_before(ec, range.Get()));
        com_ptr<ITfContextView> view;
        if (SUCCEEDED(context->GetActiveView(&view)) && view) {
            HWND window = nullptr;
            RECT rect = {};
            BOOL clipped = FALSE;
            view->GetWnd(&window);
            _start.window = reinterpret_cast<std::uintptr_t>(window);
            if (SUCCEEDED(view->GetTextExt(ec, range.Get(), &rect, &clipped)) && rect.bottom > rect.top) {
                _start.left = rect.left;
                _start.top = rect.top;
                _start.right = rect.right;
                _start.bottom = rect.bottom;
            }
        }
        _target._range = range;
        _target._selection = selected;
        _target._text = std::move(text);
        return S_OK;
    }

private:
    // Empty too when the program does not give it: the text can be corrected without it.
    std::wstring text_before(TfEditCookie ec, ITfRange* range) const {
        com_ptr<ITfRange> side;
        LONG shifted = 0;
        std::wstring text;
        if (_before == 0 || FAILED(range->Clone(&side)) || FAILED(side->Collapse(ec, TF_ANCHOR_START)) ||
            FAILED(side->ShiftStart(ec, -static_cast<LONG>(_before + 1), &shifted, nullptr)) || !text_of(side.Get(), ec, _before + 1, &text)) {
            return {};
        }
        text.erase(0, text.rfind(static_cast<wchar_t>(TS_CHAR_REGION)) + 1);  // npos + 1 is 0
        if (!text.empty() && IS_LOW_SURROGATE(text.front())) text.erase(0, 1);
        return text;
    }

    CorrectionTarget& _target;
    const std::size_t _max, _sentence, _before;
    const std::wstring& _voice;
    CorrectionStart& _start;
};

class CorrectionWriteSession : public Session {
public:
    CorrectionWriteSession(const CorrectionTarget& target, const std::vector<cxxime::TextEdit>& edits) : _target(target), _edits(edits) {}

    STDMETHODIMP DoEditSession(TfEditCookie ec) override {
        const std::wstring& text = _target._text;
        if (!holds(_target._range.Get(), ec, text)) return S_OK;
        std::vector<Place> places;
        for (const cxxime::TextEdit& edit : _edits) {
            if (edit.start > text.size() || edit.length > text.size() - edit.start) return S_OK;
            places.push_back({edit.start, text.substr(edit.start, edit.length), wide(edit.text), nullptr});
        }
        if (!places.empty() && is_chromium_document(_target._context.Get())) {
            BOOL caret = FALSE;
            if (!selection_stands(ec) || FAILED(_target._selection->IsEmpty(ec, &caret))) return S_OK;
            places.assign(1, one_replacement(places, caret ? places.front().start : 0));
        }
        // Every place first, before anything is written.
        for (Place& place : places) {
            LONG shifted = 0;
            if (FAILED(_target._range->Clone(&place.range)) || FAILED(place.range->Collapse(ec, TF_ANCHOR_START)) ||
                FAILED(place.range->ShiftEnd(ec, static_cast<LONG>(place.start + place.before.size()), &shifted, nullptr)) ||
                FAILED(place.range->ShiftStart(ec, static_cast<LONG>(place.start), &shifted, nullptr)) || !holds(place.range.Get(), ec, place.before)) {
                return S_OK;
            }
        }
        result = CorrectionWrite::kFailed;
        // A change at the very end belongs to the range too: the caret goes behind it.
        _target._range->SetGravity(ec, TF_GRAVITY_BACKWARD, TF_GRAVITY_FORWARD);
        for (std::size_t i = places.size(); i-- > 0;) {  // the last first: those before stay where they are
            if (SUCCEEDED(put(ec, places[i].range.Get(), places[i].after))) continue;
            for (std::size_t done = i + 1; done < places.size(); ++done) put(ec, places[done].range.Get(), places[done].before);
            return S_OK;
        }
        result = CorrectionWrite::kDone;
        com_ptr<ITfRange> caret;
        if (SUCCEEDED(_target._range->Clone(&caret)) && SUCCEEDED(caret->Collapse(ec, TF_ANCHOR_END))) {
            TF_SELECTION selection = {caret.Get(), {TF_AE_NONE, FALSE}};
            _target._context->SetSelection(ec, 1, &selection);
        }
        return S_OK;
    }

    CorrectionWrite result = CorrectionWrite::kChanged;

private:
    struct Place {
        std::size_t start = 0;
        std::wstring before, after;
        com_ptr<ITfRange> range;
    };
    // Chromium looks at the document after the session: it deletes the selection, or everything between the beginning of
    // what was replaced and the caret, and puts in only the text of the replacement (TSFTextStore::RequestLock,
    // CommitTextAndEndCompositionIfAny). So there is one replacement: all that was selected, or up to the caret, where the
    // text read ends.
    Place one_replacement(const std::vector<Place>& places, std::size_t start) const {
        Place all;
        all.start = start;
        all.before = _target._text.substr(start);
        for (const Place& place : places) {
            all.after += _target._text.substr(start, place.start - start) + place.after;
            start = place.start + place.before.size();
        }
        all.after += _target._text.substr(start);
        return all;
    }
    bool selection_stands(TfEditCookie ec) const {
        TF_SELECTION now = {};
        ULONG fetched = 0;
        if (FAILED(_target._context->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &now, &fetched)) || fetched == 0 || !now.range) return false;
        com_ptr<ITfRange> range;
        range.Attach(now.range);
        return _target.same_selection(ec, range.Get());
    }
    static HRESULT put(TfEditCookie ec, ITfRange* range, const std::wstring& text) {
        return range->SetText(ec, TF_ST_CORRECTION, text.data(), static_cast<LONG>(text.size()));
    }
    const CorrectionTarget& _target;
    const std::vector<cxxime::TextEdit>& _edits;
};

CorrectionStart CorrectionTarget::read(ITfContext* context, TfClientId client, std::size_t max_chars, std::size_t sentence_chars,
                                       std::size_t before_chars, const std::wstring& voice) {
    clear();
    CorrectionStart start;
    start.read = CorrectionRead::kUnreadable;
    _context = context;
    com_ptr<Session> session;
    session.Attach(new (std::nothrow) CorrectionReadSession(*this, max_chars, sentence_chars, before_chars, voice, start));
    if (!session || !run(context, client, session.Get(), TF_ES_READ) || start.read != CorrectionRead::kText) clear();
    return start;
}

CorrectionWrite CorrectionTarget::write(TfClientId client, const std::vector<cxxime::TextEdit>& edits) {
    if (!_range) return CorrectionWrite::kChanged;
    com_ptr<CorrectionWriteSession> session;
    session.Attach(new (std::nothrow) CorrectionWriteSession(*this, edits));
    if (!session || !run(_context.Get(), client, session.Get(), TF_ES_READWRITE)) return CorrectionWrite::kFailed;
    return session->result;
}

bool CorrectionTarget::same_selection(TfEditCookie ec, ITfRange* now) const {
    BOOL start = FALSE, end = FALSE;
    return _selection && SUCCEEDED(now->IsEqualStart(ec, _selection.Get(), TF_ANCHOR_START, &start)) && start &&
           SUCCEEDED(now->IsEqualEnd(ec, _selection.Get(), TF_ANCHOR_END, &end)) && end;
}

void CorrectionTarget::clear() {
    _range.Reset();
    _selection.Reset();
    _context.Reset();
    _text.clear();
}
