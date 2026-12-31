// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#ifndef CXXIME_NATIVE_EDIT_H_
#define CXXIME_NATIVE_EDIT_H_

#include <windows.h>

#include <cwchar>

namespace cxxime {

enum class NativeEditScope { kUnknown, kOrdinary, kPassword };

// Some classic editors provide no TSF input scope. Check only the actual
// focused control on this thread. Never ask it for text or query a parent.
inline NativeEditScope native_edit_scope(HWND window) {
    DWORD process = 0;
    wchar_t name[64] = {};
    if (!window || window != GetFocus() ||
        GetWindowThreadProcessId(window, &process) != GetCurrentThreadId() ||
        process != GetCurrentProcessId() || !GetClassNameW(window, name, ARRAYSIZE(name))) {
        return NativeEditScope::kUnknown;
    }
    if (_wcsicmp(name, L"Edit") && _wcsicmp(name, L"RichEdit") && _wcsicmp(name, L"RichEdit20A") &&
        _wcsicmp(name, L"RichEdit20W") && _wcsicmp(name, L"RICHEDIT50W")) return NativeEditScope::kUnknown;

    const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
    if (!style) return NativeEditScope::kUnknown;
    if ((style & ES_PASSWORD) || SendMessageW(window, EM_GETPASSWORDCHAR, 0, 0) != 0) {
        return NativeEditScope::kPassword;
    }
    return GetFocus() == window ? NativeEditScope::kOrdinary : NativeEditScope::kUnknown;
}

}  // namespace cxxime

#endif  // CXXIME_NATIVE_EDIT_H_
