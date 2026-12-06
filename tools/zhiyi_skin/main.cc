// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// zhiyi-skin.exe (skin_tool.h).

#include <windows.h>

#include <string>
#include <vector>

#include <cxxime/problem_log.h>

#include "skin_tool.h"

namespace {

std::string narrow(const wchar_t* text) {
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    std::string result(size > 1 ? size - 1 : 0, '\0');
    if (!result.empty()) {
        WideCharToMultiByte(CP_UTF8, 0, text, -1, &result[0], size, nullptr, nullptr);
    }
    return result;
}

// To a console as text of any language; to a pipe or a file as UTF-8.
void write(DWORD which, const std::string& text) {
    const HANDLE handle = GetStdHandle(which);
    if (handle == nullptr || handle == INVALID_HANDLE_VALUE || text.empty()) return;
    DWORD mode = 0, written = 0;
    if (!GetConsoleMode(handle, &mode)) {
        WriteFile(handle, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
        return;
    }
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                         nullptr, 0);
    std::wstring wide(size > 0 ? size : 0, L'\0');
    if (wide.empty()) return;
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &wide[0], size);
    WriteConsoleW(handle, wide.data(), static_cast<DWORD>(wide.size()), &written, nullptr);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    // The preview draws at DPIs of its own, as the input method does.
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    cxxime::disable_problem_log();  // the tool's problems are not the input method's
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) args.push_back(narrow(argv[i]));
    cxxime::skin_tool::Environment environment;
    environment.out = [](const std::string& text) { write(STD_OUTPUT_HANDLE, text); };
    environment.err = [](const std::string& text) { write(STD_ERROR_HANDLE, text); };
    return cxxime::skin_tool::run(args, environment);
}
