// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "voice_bar_text.h"

#include "ui_table.h"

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
    "voice.bar_own_voice_not_found",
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
    L"Your voice was not heard",
    L"Too long, only the beginning was typed",
};

}  // namespace

const char* voice_bar_key(VoiceUi::Message message) {
    const int index = static_cast<int>(message);
    return index >= 0 && index < kVoiceMessageCount ? kKeys[index] : kKeys[0];
}

VoiceBarText voice_bar_text_from(const std::string& json_text) {
    const UiTable table(json_text);
    VoiceBarText text;
    text.recognizing = table.word("voice.bar_recognizing", L"Recognizing");
    for (int i = 0; i < kVoiceMessageCount; ++i) text.messages[i] = table.word(kKeys[i], kFallback[i]);
    text.plugin_wait = table.word("voice.bar_plugin_wait", L" {0} s · {1} · Esc cancels");
    text.time_left = table.word("voice.bar_time_left", L"{0} s left");
    return text;
}

const VoiceBarText& voice_bar_text(const std::string& code) { return words_of_table(code, voice_bar_text_from); }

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
