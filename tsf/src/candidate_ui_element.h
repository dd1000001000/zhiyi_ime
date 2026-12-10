// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_TSF_CANDIDATE_UI_ELEMENT_H_
#define CXXIME_TSF_CANDIDATE_UI_ELEMENT_H_

#include "pch.h"

#include <cstdint>
#include <string>
#include <vector>

#include <cxxime/candidate_presentation.h>

class TextService;

class CandidateUIElement : public ITfCandidateListUIElementBehavior,
                           public ITfIntegratableCandidateListUIElement {
public:
    explicit CandidateUIElement(TextService* service);

    static constexpr DWORD kPublishedUpdatedFlags =
        TF_CLUIE_DOCUMENTMGR | TF_CLUIE_COUNT | TF_CLUIE_SELECTION | TF_CLUIE_STRING |
        TF_CLUIE_PAGEINDEX | TF_CLUIE_CURRENTPAGE;

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // ITfUIElement
    STDMETHODIMP GetDescription(BSTR* pbstrDescription) override;
    STDMETHODIMP GetGUID(GUID* pguid) override;
    STDMETHODIMP Show(BOOL show) override;
    STDMETHODIMP IsShown(BOOL* show) override;

    // ITfCandidateListUIElement
    STDMETHODIMP GetUpdatedFlags(DWORD* flags) override;
    STDMETHODIMP GetDocumentMgr(ITfDocumentMgr** doc_mgr) override;
    STDMETHODIMP GetCount(UINT* count) override;
    STDMETHODIMP GetSelection(UINT* index) override;
    STDMETHODIMP GetString(UINT index, BSTR* text) override;
    STDMETHODIMP GetPageIndex(UINT* index, UINT size, UINT* page_count) override;
    STDMETHODIMP SetPageIndex(UINT* index, UINT page_count) override;
    STDMETHODIMP GetCurrentPage(UINT* page) override;

    // ITfCandidateListUIElementBehavior
    STDMETHODIMP SetSelection(UINT index) override;
    STDMETHODIMP Finalize() override;
    STDMETHODIMP Abort() override;

    // ITfIntegratableCandidateListUIElement
    STDMETHODIMP SetIntegrationStyle(GUID guidIntegrationStyle) override;
    STDMETHODIMP
    GetSelectionStyle(TfIntegratableCandidateListSelectionStyle* selection_style) override;
    STDMETHODIMP OnKeyDown(WPARAM wParam, LPARAM lParam, BOOL* eaten) override;
    STDMETHODIMP ShowCandidateNumbers(BOOL* show) override;
    STDMETHODIMP FinalizeExactCompositionString() override;

    void set_page(const cxxime::CandidatePresentationPage& page,
                  std::uint64_t candidate_revision,
                  int page_current,
                  int page_total,
                  bool aux_error = false);
    void clear_page();
    // F1 aux codes: the program chose a candidate with SetSelection since the last page.
    bool selection_explicit() const { return _selection_explicit; }
    // The aux codes match nothing (the list is greyed, nothing highlighted) and the program chose
    // none: Finalize commits the typed text, as Enter does, not the first candidate.
    bool finalize_commits_typed_text() const { return _aux_error && !_selection_explicit; }
    bool begin(ITfThreadMgr* thread_mgr, ITfDocumentMgr* document_mgr = nullptr);
    void notify_update(ITfThreadMgr* thread_mgr);
    void end(ITfThreadMgr* thread_mgr);
    bool wants_external_window() const;
    bool is_active() const { return _active; }
    ITfDocumentMgr* bound_document_mgr() const { return _document_mgr; }

private:
    ~CandidateUIElement();

    HRESULT query_ui_element_mgr(ITfThreadMgr* thread_mgr, ITfUIElementMgr** ui_mgr) const;
    void capture_document_mgr(ITfThreadMgr* thread_mgr, ITfDocumentMgr* document_mgr);
    void release_document_mgr();

    LONG _cRef = 1;
    TextService* _service = nullptr;
    bool _active = false;
    BOOL _show_external = TRUE;
    BOOL _shown = FALSE;
    DWORD _ui_element_id = TF_INVALID_UIELEMENTID;
    ITfDocumentMgr* _document_mgr = nullptr;
    std::vector<std::wstring> _candidates;
    std::uint64_t _candidateRevision = 0;
    UINT _selection = 0;
    bool _selection_explicit = false;
    bool _aux_error = false;
};

#endif // CXXIME_TSF_CANDIDATE_UI_ELEMENT_H_
