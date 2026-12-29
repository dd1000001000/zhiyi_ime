// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#ifndef CXXIME_WINDOW_MODULE_H_
#define CXXIME_WINDOW_MODULE_H_

#include <windows.h>

namespace cxxime {

// The program or DLL this code is linked into. Window classes are registered with it, not with the program: the TSF DLL
// can be unloaded and loaded again in one program, and must not find a class whose window procedure is gone.
inline HINSTANCE own_module() {
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&own_module), &module);
    return module;
}

}  // namespace cxxime

#endif  // CXXIME_WINDOW_MODULE_H_
