// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The voice bar's words (F3 design 11.4): read from the UI string tables data/ui.zh-CN.json,
// data/ui.zh-TW.json and data/ui.en-US.json, the same files Settings reads, so a translator edits them in one place. A key that is
// missing or not a string falls back to English: the bar never shows nothing.
#ifndef CXXIME_SERVER_VOICE_BAR_TEXT_H_
#define CXXIME_SERVER_VOICE_BAR_TEXT_H_

#include <string>

#include "voice_ui.h"

// The number of VoiceUi::Message values (kNoSpeech .. kShortened).
constexpr int kVoiceMessageCount = static_cast<int>(VoiceUi::Message::kShortened) + 1;

struct VoiceBarText {
    std::wstring recognizing;                  // "正在识别"
    std::wstring messages[kVoiceMessageCount];  // VoiceUi::Message order
    std::wstring plugin_wait;                  // while a plugin recognizes: {0} seconds waited, {1} its name
    std::wstring time_left;                    // the recording ends by itself in {0} seconds
};

// "voice.bar_no_speech", ...: the table key of `message`.
const char* voice_bar_key(VoiceUi::Message message);

// The words in the UI table `json_text` (the text of a ui.<language>.json); English for what it lacks.
VoiceBarText voice_bar_text_from(const std::string& json_text);

// The bar's words in the table `code` ("zh-CN", "zh-TW", "en-US"; cxxime::ime_ui_table), read
// from the data folder once per table.
const VoiceBarText& voice_bar_text(const std::string& code);

// `pattern` with {0} the seconds and {1} the plugin's name (if it has one), in one pass (a name with braces stays as it is).
std::wstring voice_bar_wait(const std::wstring& pattern, int seconds, const std::wstring& plugin = {});

#endif  // CXXIME_SERVER_VOICE_BAR_TEXT_H_
