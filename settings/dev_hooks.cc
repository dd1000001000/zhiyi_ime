// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "dev_hooks.h"

#include <cctype>

#include <windows.h>

namespace cxxime {
namespace settings {
namespace {

std::string lower(std::string text) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

std::wstring environment(const wchar_t* name) {
    wchar_t value[1024] = {};
    const DWORD length = GetEnvironmentVariableW(name, value, 1024);
    return length > 0 && length < 1024 ? std::wstring(value, length) : std::wstring();
}

std::string ascii(const std::wstring& text) {
    std::string out;
    for (const wchar_t c : text) out.push_back(c < 0x80 ? static_cast<char>(c) : '?');
    return out;
}

DevHooks read_hooks() {
    DevHooks hooks;
    hooks.backdrop = parse_backdrop_mode(ascii(environment(L"ZHIYI_SETTINGS_BACKDROP")));
#ifdef CXXIME_SETTINGS_DEV_HOOKS
    hooks.debug_port = parse_debug_port(ascii(environment(L"ZHIYI_SETTINGS_REMOTE_DEBUG_PORT")));
    hooks.test_mode = hooks.debug_port != 0 || environment(L"ZHIYI_SETTINGS_TEST") == L"1";
    if (hooks.test_mode) {
        hooks.pick_path = environment(L"ZHIYI_SETTINGS_TEST_PICK");
        hooks.test_network = environment(L"ZHIYI_SETTINGS_TEST_NET") == L"1";
    }
#endif
    return hooks;
}

}  // namespace

BackdropMode parse_backdrop_mode(const std::string& text) {
    const std::string value = lower(text);
    if (value == "accent") return BackdropMode::kAccent;
    if (value == "system") return BackdropMode::kSystem;
    if (value == "opaque") return BackdropMode::kOpaque;
    return BackdropMode::kBlur;
}

const char* backdrop_mode_name(BackdropMode mode) {
    switch (mode) {
    case BackdropMode::kAccent:
        return "accent";
    case BackdropMode::kOpaque:
        return "opaque";
    case BackdropMode::kSystem:
        return "system";
    default:
        return "blur";
    }
}

int parse_debug_port(const std::string& text) {
    if (text.empty() || text.size() > 5) return 0;
    int port = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') return 0;
        port = port * 10 + (c - '0');
    }
    return port >= 1024 && port <= 65535 ? port : 0;
}

std::wstring browser_arguments(bool no_gpu, int debug_port) {
    std::wstring out;
    if (no_gpu) out = L"--disable-gpu --disable-gpu-compositing";
    if (debug_port > 0) {
        if (!out.empty()) out += L' ';
        out += L"--remote-debugging-port=" + std::to_wstring(debug_port);
    }
    return out;
}

const DevHooks& dev_hooks() {
    static const DevHooks hooks = read_hooks();
    return hooks;
}

bool dev_hooks_compiled() {
#ifdef CXXIME_SETTINGS_DEV_HOOKS
    return true;
#else
    return false;
#endif
}

}  // namespace settings
}  // namespace cxxime
