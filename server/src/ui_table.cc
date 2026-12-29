// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "ui_table.h"

#include <windows.h>

#include <fstream>
#include <iterator>

#include <json.hpp>

#include <cxxime/data_path.h>

namespace {

std::wstring wide(const std::string& text) {
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring result(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), length);
    return result;
}

}  // namespace

UiTable::UiTable(const std::string& json_text) {
    const nlohmann::json table = nlohmann::json::parse(json_text, nullptr, false);
    if (!table.is_object()) return;
    for (const auto& [key, value] : table.items()) {
        if (value.is_string()) words_.emplace(key, wide(value.get_ref<const std::string&>()));
    }
}

std::wstring UiTable::word(const char* key, const std::wstring& fallback) const {
    const auto found = words_.find(key);
    return found != words_.end() && !found->second.empty() ? found->second : fallback;
}

std::string UiTable::read(const std::string& code) {
    std::ifstream file(wide(cxxime::data_path(("ui." + code + ".json").c_str())), std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(file), {});
}
