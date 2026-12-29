// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_TSF_EDIT_SESSION_H_
#define CXXIME_TSF_EDIT_SESSION_H_

#include "pch.h"

#include <cstdint>
#include <optional>

#include "edit_target.h"
#include "preedit_mode.h"

class TextService;

class EditSession : public ITfEditSession {
public:
    EditSession(TextService* service, ITfContext* context);
    ~EditSession();

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // ITfEditSession
    STDMETHODIMP DoEditSession(TfEditCookie ec) override;

    enum class Action {
        INSERT_TEXT,
        END_COMPOSITION,
        UPDATE_COMPOSITION,
        ENSURE_COMPOSITION_TEXT,
        COMMIT_AND_RESTART_COMPOSITION,
        COMMIT_COMPOSITION,
        QUERY_CARET,
        UPDATE_CANDIDATE_POSITION,
        // Issue #63 (caret_edit.h): the caret over a closing symbol, or Backspace deleting a pair.
        SHIFT_CARET,
        DELETE_PAIR
    };
    void set_action(Action action, const std::wstring& text = L"");
    void set_end_composition_action(ITfComposition* composition);
    // END_COMPOSITION then leaves this text in place of the composition's.
    void set_kept_text(const std::wstring& text) { _keptText = text; }
    void set_composition_action(Action action,
                                const std::wstring& text,
                                size_t selection_offset,
                                size_t converted_prefix_utf16 = 0,
                                size_t focused_start_utf16 = 0,
                                size_t focused_end_utf16 = 0,
                                bool focused_converted = false,
                                const std::optional<std::wstring>& host_termination_text =
                                    std::nullopt);
    void set_position_update_from_layout_change(bool from_layout_change) {
        _positionUpdateFromLayoutChange = from_layout_change;
    }
    void set_candidate_presentation_request(uint64_t generation, uintptr_t context_identity) {
        _candidatePresentationGeneration = generation;
        _candidatePresentationContextIdentity = context_identity;
    }
    void set_composition_edit_request(uint64_t generation, uintptr_t context_identity) {
        _compositionEditGeneration = generation;
        _compositionEditContextIdentity = context_identity;
    }
    void set_commit_before_preedit(const std::wstring& text) { _commitBeforePreedit = text; }
    // Issue #63: INSERT_TEXT / COMMIT_COMPOSITION then move the caret this many UTF-16 units (a
    // failed move leaves it after the text); SHIFT_CARET only moves it.
    void set_caret_shift(LONG units) { _caretShift = units; }
    // DELETE_PAIR: the halves around the caret (action_result S_FALSE when they are not there).
    void set_pair(wchar_t open, wchar_t close) {
        _pairOpen = open;
        _pairClose = close;
    }
    // The marks on the composition text: the F1 aux suffix (the input-error display attribute when
    // it matches nothing) and issue #64's faded keys.
    void set_marks(const cxxime_tsf::CompositionMarks& marks) { _marks = marks; }
    bool get_caret_rect(RECT& out) const {
        if (_resultValid) {
            out = _resultRect;
            return true;
        }
        return false;
    }
    bool caret_uses_viewport_fallback() const { return _resultUsesViewportFallback; }
    // The caret is the composition's first character the host has not laid out yet.
    bool caret_is_unlaid_composition_start() const { return _resultUnlaidCompositionStart; }
    cxxime_tsf::CaretSource caret_source() const { return _resultSource; }  // QUERY_CARET only
    HRESULT action_result() const { return _actionResult; }
    bool composition_start_attempted() const { return _compositionStartAttempted; }
    HRESULT composition_start_result() const { return _compositionStartResult; }
    bool composition_returned() const { return _compositionReturned; }
    uint64_t composition_edit_generation() const { return _compositionEditGeneration; }
    uintptr_t composition_edit_context_identity() const { return _compositionEditContextIdentity; }

private:
    LONG _cRef = 1;
    TextService* _service;
    ITfContext* _context;
    ITfComposition* _expectedComposition = nullptr;
    Action _action = Action::INSERT_TEXT;
    bool _registeredWrite = false;
    std::wstring _text;
    std::wstring _commitBeforePreedit;
    std::optional<std::wstring> _keptText;
    size_t _selectionOffset = 0;
    bool _hasSelectionOffset = false;
    size_t _convertedPrefixUtf16 = 0;
    size_t _focusedStartUtf16 = 0;
    size_t _focusedEndUtf16 = 0;
    bool _focusedConverted = false;
    cxxime_tsf::CompositionMarks _marks;
    LONG _caretShift = 0;
    wchar_t _pairOpen = 0;
    wchar_t _pairClose = 0;
    std::optional<std::wstring> _hostTerminationText;
    RECT _resultRect = {};
    bool _resultValid = false;
    bool _resultUsesViewportFallback = false;
    bool _resultUnlaidCompositionStart = false;
    cxxime_tsf::CaretSource _resultSource = cxxime_tsf::CaretSource::kCount;
    bool _positionUpdateFromLayoutChange = false;
    uint64_t _candidatePresentationGeneration = 0;
    uintptr_t _candidatePresentationContextIdentity = 0;
    uint64_t _compositionEditGeneration = 0;
    uintptr_t _compositionEditContextIdentity = 0;
    HRESULT _actionResult = E_PENDING;
    bool _compositionStartAttempted = false;
    HRESULT _compositionStartResult = E_PENDING;
    bool _compositionReturned = false;
};

#endif // CXXIME_TSF_EDIT_SESSION_H_
