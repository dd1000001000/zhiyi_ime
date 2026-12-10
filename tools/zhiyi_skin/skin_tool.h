// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The commands of zhiyi-skin (docs/skins.md): new, validate, preview, apply, import, remove,
// rename, reset, list, where. All text is UTF-8; messages are in Chinese and English. Only apply,
// import, remove, rename, reset and "new <id>" write to the user's data; validate, preview and
// "new <path>" work on any folder.
#ifndef CXXIME_SKIN_TOOL_H_
#define CXXIME_SKIN_TOOL_H_

#include <functional>
#include <string>
#include <vector>

namespace cxxime {
namespace skin_tool {

// Exit codes.
constexpr int kExitOk = 0;        // warnings allowed
constexpr int kExitWarnings = 1;  // --strict and there are warnings
constexpr int kExitError = 2;

struct Environment {
    std::function<void(const std::string&)> out;  // a piece of standard output
    std::function<void(const std::string&)> err;
    std::wstring pipe_name;  // the control pipe; empty: the running server's (tests set one)
    // What moves a folder to the Recycle Bin (import --replace, remove); empty: the real one.
    std::function<bool(const std::wstring&)> recycle;
};

// `args` without the program name.
int run(const std::vector<std::string>& args, const Environment& environment);

}  // namespace skin_tool
}  // namespace cxxime

#endif  // CXXIME_SKIN_TOOL_H_
