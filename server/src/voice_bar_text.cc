// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "voice_bar_text.h"

#include <windows.h>

#include <fstream>
#include <mutex>
#include <sstream>

#include <json.hpp>

#include <cxxime/data_path.h>

namespace {

constexpr const char* kKeys[kVoiceMessageCount] = {
    "voice.bar_no_speech",
    "voice.bar_no_text",
    "voice.bar_no_microphone",
    "voice.bar_microphone_denied",
    "voice.bar_microphone_failed",
    "voice.bar_no_model",
    "voice.bar_disabled",
    "voice.bar_restart_program",
    "voice.bar_failed",
    "voice.bar_plugin_not_ready",
    "voice.bar_plugin_loading",
    "voice.bar_plugin_failed",
    "voice.bar_plugin_timeout",
    "voice.bar_plugin_private",
    "voice.bar_plugin_settings_changed",
    "voice.bar_plugin_language",
    "voice.bar_shortened",
};

// Only when a table lacks a key (a damaged install): the message's subject in plain English.
constexpr const wchar_t* kFallback[kVoiceMessageCount] = {
    L"No speech detected",
    L"No text recognized",
    L"No microphone found",
    L"Microphone access is off",
    L"The microphone cannot be used",
    L"Download the voice model first",
    L"Voice input is off",
    L"Restart this program for voice input",
    L"Speech recognition failed",
    L"Voice plugin not ready",
    L"Voice plugin still loading",
    L"Voice plugin error",
    L"Voice plugin too slow",
    L"No voice plugin here",
    L"Voice plugin settings changed",
    L"Language not supported by the plugin",
    L"Too long, only the beginning was typed",
};

std::wstring wide(const std::string& text) {
    if (text.empty()) return std::wstring();
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring result(static_cast<std::size_t>(length > 0 ? length : 0), L'\0');
    if (length > 0) {
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &result[0], length);
    }
    return result;
}

std::wstring string_or(const nlohmann::json& table, const char* key, const wchar_t* fallback) {
    if (table.is_object()) {
        const auto found = table.find(key);
        if (found != table.end() && found->is_string()) {
            const std::wstring text = wide(found->get<std::string>());
            if (!text.empty()) return text;
        }
    }
    return fallback;
}

std::string read_file(const std::string& path) {
    std::ifstream file(wide(path), std::ios::binary);
    if (!file) return std::string();
    std::stringstream text;
    text << file.rdbuf();
    return text.str();
}

}  // namespace

const char* voice_bar_key(VoiceUi::Message message) {
    const int index = static_cast<int>(message);
    return index >= 0 && index < kVoiceMessageCount ? kKeys[index] : kKeys[0];
}

VoiceBarText voice_bar_text_from(const std::string& json_text) {
    const nlohmann::json table = nlohmann::json::parse(json_text, nullptr, false);
    VoiceBarText text;
    text.recognizing = string_or(table, "voice.bar_recognizing", L"Recognizing");
    for (int i = 0; i < kVoiceMessageCount; ++i) text.messages[i] = string_or(table, kKeys[i], kFallback[i]);
    text.plugin_wait = string_or(table, "voice.bar_plugin_wait", L" {0} s · {1} · Esc cancels");
    text.time_left = string_or(table, "voice.bar_time_left", L"{0} s left");
    return text;
}

const VoiceBarText& voice_bar_text(const std::string& code) {
    static const char* const kCodes[] = {"zh-CN", "zh-TW", "en-US"};
    static std::once_flag once[3];
    static VoiceBarText texts[3];
    int index = 2;  // English for an unknown code
    for (int i = 0; i < 3; ++i) {
        if (code == kCodes[i]) index = i;
    }
    std::call_once(once[index], [index] {
        const std::string file = std::string("ui.") + kCodes[index] + ".json";
        texts[index] = voice_bar_text_from(read_file(cxxime::data_path(file.c_str())));
    });
    return texts[index];
}

std::wstring voice_bar_wait(const std::wstring& pattern, int seconds, const std::wstring& plugin) {
    std::wstring result;
    for (std::size_t i = 0; i < pattern.size(); ++i) {
        if (pattern.compare(i, 3, L"{0}") == 0) {
            result += std::to_wstring(seconds);
            i += 2;
        } else if (pattern.compare(i, 3, L"{1}") == 0) {
            result += plugin;
            i += 2;
        } else {
            result += pattern[i];
        }
    }
    return result;
}
