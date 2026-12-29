// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "display_attribute.h"
#include "globals.h"
#include "resource_loader.h"

#include <iterator>

namespace {

// Never TF_ATTR_TARGET_*: Qt programs (WeChat) invert such text, black in a light window (issue #127).
constexpr struct {
    const GUID* guid;
    TF_DA_ATTR_INFO attribute;
} kAttributes[] = {
    {&c_guidDisplayAttribute, TF_ATTR_INPUT},
    {&c_guidConvertedDisplayAttribute, TF_ATTR_CONVERTED},
    {&c_guidFocusedDisplayAttribute, TF_ATTR_INPUT},
    {&c_guidFocusedConvertedDisplayAttribute, TF_ATTR_CONVERTED},
    {&c_guidAuxErrorDisplayAttribute, TF_ATTR_INPUT_ERROR},
    {&c_guidCorrectedDisplayAttribute, TF_ATTR_INPUT},
};

}  // namespace

DisplayAttributeInfo* create_display_attribute_info(REFGUID guid) {
    for (const auto& known : kAttributes) {
        if (IsEqualGUID(guid, *known.guid)) return new (std::nothrow) DisplayAttributeInfo(guid, known.attribute);
    }
    return nullptr;
}

// DisplayAttributeInfo
DisplayAttributeInfo::DisplayAttributeInfo(REFGUID guid, TF_DA_ATTR_INFO attribute)
    : _guid(guid), _attribute(attribute) {
    DllAddRef();
}

DisplayAttributeInfo::~DisplayAttributeInfo() {
    DllRelease();
}

STDMETHODIMP DisplayAttributeInfo::QueryInterface(REFIID riid, void** ppvObj) {
    if (!ppvObj)
        return E_INVALIDARG;
    *ppvObj = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfDisplayAttributeInfo)) {
        *ppvObj = static_cast<ITfDisplayAttributeInfo*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) DisplayAttributeInfo::AddRef() {
    return InterlockedIncrement(&_cRef);
}

STDMETHODIMP_(ULONG) DisplayAttributeInfo::Release() {
    LONG cr = InterlockedDecrement(&_cRef);
    if (cr == 0)
        delete this;
    return cr;
}

STDMETHODIMP DisplayAttributeInfo::GetGUID(GUID* pguid) {
    if (pguid)
        *pguid = _guid;
    return S_OK;
}

STDMETHODIMP DisplayAttributeInfo::GetDescription(BSTR* pbstrDesc) {
    if (pbstrDesc)
        *pbstrDesc = SysAllocString(cxxime_tsf::localized_display_name());
    return S_OK;
}

STDMETHODIMP DisplayAttributeInfo::GetAttributeInfo(TF_DISPLAYATTRIBUTE* pda) {
    if (!pda)
        return E_INVALIDARG;

    *pda = {};
    pda->crText.type = TF_CT_NONE;
    pda->crBk.type = TF_CT_NONE;
    pda->lsStyle = _attribute == TF_ATTR_INPUT_ERROR ? TF_LS_SQUIGGLE : TF_LS_DOT;
    pda->fBoldLine = FALSE;
    pda->crLine.type = TF_CT_NONE;
    pda->bAttr = _attribute;
    // Issue #64: the keys read as other letters in the grey of disabled text. A COLORREF, not a
    // system colour index: Chromium reads crText.cr as a colour whatever the type.
    if (IsEqualGUID(_guid, c_guidCorrectedDisplayAttribute)) {
        pda->crText.type = TF_CT_COLORREF;
        pda->crText.cr = GetSysColor(COLOR_GRAYTEXT);
    }
    return S_OK;
}

STDMETHODIMP DisplayAttributeInfo::SetAttributeInfo(const TF_DISPLAYATTRIBUTE* pda) {
    return S_OK;
}

STDMETHODIMP DisplayAttributeInfo::Reset() {
    return S_OK;
}

// EnumDisplayAttributeInfo
EnumDisplayAttributeInfo::EnumDisplayAttributeInfo() {
    DllAddRef();
}

EnumDisplayAttributeInfo::~EnumDisplayAttributeInfo() {
    DllRelease();
}

STDMETHODIMP EnumDisplayAttributeInfo::QueryInterface(REFIID riid, void** ppvObj) {
    if (!ppvObj)
        return E_INVALIDARG;
    *ppvObj = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IEnumTfDisplayAttributeInfo)) {
        *ppvObj = static_cast<IEnumTfDisplayAttributeInfo*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) EnumDisplayAttributeInfo::AddRef() {
    return InterlockedIncrement(&_cRef);
}

STDMETHODIMP_(ULONG) EnumDisplayAttributeInfo::Release() {
    LONG cr = InterlockedDecrement(&_cRef);
    if (cr == 0)
        delete this;
    return cr;
}

STDMETHODIMP EnumDisplayAttributeInfo::Clone(IEnumTfDisplayAttributeInfo** ppEnum) {
    if (!ppEnum)
        return E_INVALIDARG;
    auto* pEnum = new (std::nothrow) EnumDisplayAttributeInfo();
    if (!pEnum)
        return E_OUTOFMEMORY;
    pEnum->_index = _index;
    *ppEnum = pEnum;
    return S_OK;
}

STDMETHODIMP EnumDisplayAttributeInfo::Next(ULONG ulCount, ITfDisplayAttributeInfo** rgInfo,
                                            ULONG* pcFetched) {
    if (pcFetched)
        *pcFetched = 0;
    if (!rgInfo || ulCount == 0)
        return E_INVALIDARG;

    ULONG fetched = 0;
    while (_index < std::size(kAttributes) && fetched < ulCount) {
        auto* info = create_display_attribute_info(*kAttributes[_index].guid);
        if (!info) {
            break;
        }
        rgInfo[fetched++] = info;
        ++_index;
    }

    if (pcFetched)
        *pcFetched = fetched;
    return fetched == ulCount ? S_OK : S_FALSE;
}

STDMETHODIMP EnumDisplayAttributeInfo::Reset() {
    _index = 0;
    return S_OK;
}

STDMETHODIMP EnumDisplayAttributeInfo::Skip(ULONG ulCount) {
    _index += ulCount;
    return S_OK;
}
