// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// onnxruntime.dll is delay-loaded: ask this before the first ONNX Runtime call.
#ifndef CXXIME_ENGINE_ONNX_RUNTIME_H_
#define CXXIME_ENGINE_ONNX_RUNTIME_H_

#include <filesystem>
#include <iterator>
#include <string>

#include <windows.h>

namespace cxxime {

// Loads the one beside the program; false when it is missing. Never by its name alone: Windows has an older one in
// System32, which knows nothing of this API version, and the first call would crash.
inline bool load_onnx_runtime() {
    if (GetModuleHandleW(L"onnxruntime.dll")) return true;
    wchar_t exe[MAX_PATH * 4];
    const DWORD length = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
    const std::filesystem::path dll = std::filesystem::path(std::wstring(exe, length)).parent_path() / L"onnxruntime.dll";
    return LoadLibraryExW(dll.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS) != nullptr;
}

}  // namespace cxxime

#endif  // CXXIME_ENGINE_ONNX_RUNTIME_H_
