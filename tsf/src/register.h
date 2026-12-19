// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_TSF_REGISTER_H_
#define CXXIME_TSF_REGISTER_H_

#include "pch.h"

HRESULT register_server();
HRESULT unregister_server();
HRESULT register_profiles();
HRESULT unregister_profiles();
HRESULT register_categories();
HRESULT unregister_categories();

// Writes "Layout Text" and the localized "Layout Display Name" (from resource_dll) of a legacy
// IMM layout key under HKLM\SYSTEM\...\Keyboard Layouts. Exposed for tests.
LONG write_legacy_layout_names(HKEY layout_key, LANGID langid, const wchar_t* resource_dll);

#endif // CXXIME_TSF_REGISTER_H_
