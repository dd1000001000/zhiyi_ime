// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Voice input's window (docs/voice-input.md): a small bar at the bottom of the screen the
// focused program is on. While recording it shows a microphone, a waveform that moves while
// someone speaks (a flat line otherwise) and a stop button, and with Qwen3-ASR (voice.model
// "qwen3-asr") the text recognized so far, its end when it is long; then that the speech is being
// turned into text; or a short message ("No speech detected") that goes away by itself. It never
// takes the focus. It runs on a thread of its own and follows the candidate window's theme.
#ifndef CXXIME_SERVER_VOICE_OVERLAY_H_
#define CXXIME_SERVER_VOICE_OVERLAY_H_

#include <windows.h>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include <cxxime/config.h>

#include "voice_ui.h"

class VoiceOverlay : public VoiceUi {
public:
    VoiceOverlay();
    ~VoiceOverlay() override;
    VoiceOverlay(const VoiceOverlay&) = delete;
    VoiceOverlay& operator=(const VoiceOverlay&) = delete;

    bool start(std::function<void()> stop_clicked) override;
    void stop() override;
    void update_config(const std::shared_ptr<const cxxime::Config>& config) override;

    // With a plugin its name follows the waveform (F3 8.1: the recording goes to it).
    void show_listening(const std::wstring& plugin = {}) override;
    void add_level(float level, bool speaking) override;
    void show_partial(const std::wstring& text) override;
    void show_time_left(int seconds) override;
    // With a plugin: its name and the seconds waited, and that Esc cancels.
    void show_recognizing(const std::wstring& plugin = {}, int seconds = -1) override;
    // F3 "stream": recognizing, the plugin's last text while speaking still shown (greyed).
    void show_recognizing_keeping_text(const std::wstring& plugin, int seconds) override;
    void show_message(Message message) override;
    void show_trouble(Message message, const std::wstring& trouble) override;
    void hide() override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

#endif  // CXXIME_SERVER_VOICE_OVERLAY_H_
