// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "window_state.h"

#include <fstream>
#include <sstream>

#include <windows.h>

#include <json.hpp>

#include <cxxime/data_path.h>

namespace cxxime {
namespace settings {
namespace {

std::wstring wide(const std::string& text) {
    if (text.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), length);
    return out;
}

bool read_int(const nlohmann::json& j, const char* key, int* out) {
    if (!j.contains(key) || !j[key].is_number_integer()) return false;
    const long long value = j[key].get<long long>();
    if (value < -1000000 || value > 1000000) return false;
    *out = static_cast<int>(value);
    return true;
}

}  // namespace

WindowState parse_window_state(const std::string& text) {
    WindowState state;
    const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (!j.is_object()) return state;
    if (j.contains("maximized") && j["maximized"].is_boolean()) state.maximized = j["maximized"].get<bool>();
    if (j.contains("sidebar") && j["sidebar"].is_string()) {
        state.sidebar_collapsed = j["sidebar"].get<std::string>() == "collapsed";
    }
    int left = 0, top = 0, width = 0, height = 0, dpi = 96;
    if (read_int(j, "dpi", &dpi) && (dpi < 48 || dpi > 960)) dpi = 96;
    if (read_int(j, "left", &left) && read_int(j, "top", &top) && read_int(j, "width", &width) &&
        read_int(j, "height", &height)) {
        // At least the minimum size at that DPI (one pixel less for rounding), at most 16k.
        const int min_width = kMinWindowWidthDip * dpi / 96 - 1;
        const int min_height = kMinWindowHeightDip * dpi / 96 - 1;
        if (width >= min_width && height >= min_height && width <= 16384 && height <= 16384) {
            state.has_rect = true;
            state.left = left;
            state.top = top;
            state.width = width;
            state.height = height;
            state.dpi = dpi;
        }
    }
    return state;
}

std::string window_state_json(const WindowState& state) {
    nlohmann::json j = nlohmann::json::object();
    if (state.has_rect) {
        j["left"] = state.left;
        j["top"] = state.top;
        j["width"] = state.width;
        j["height"] = state.height;
        j["dpi"] = state.dpi;
    }
    j["maximized"] = state.maximized;
    j["sidebar"] = state.sidebar_collapsed ? "collapsed" : "expanded";
    return j.dump(2);
}

std::string window_state_path() {
    return local_data_path("settings-window.json");
}

WindowState load_window_state() {
    std::ifstream file(wide(window_state_path()), std::ios::binary);
    if (!file) return {};
    std::stringstream buffer;
    buffer << file.rdbuf();
    return parse_window_state(buffer.str());
}

bool save_window_state(const WindowState& state) {
    // Written whole to a temporary file first, so a crash never leaves half a file.
    const std::wstring path = wide(window_state_path());
    const std::wstring temporary = path + L".tmp";
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        if (!file) return false;
        file << window_state_json(state) << '\n';
        if (!file) return false;
    }
    return MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

}  // namespace settings
}  // namespace cxxime
