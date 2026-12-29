// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "voice_bar.h"

#include <algorithm>
#include <cmath>

#include <cxxime/ui_language.h>

namespace {

using cxxime::VoiceView;
using Mode = VoiceView::Mode;

constexpr std::size_t kLongestPluginName = 40;

}  // namespace

void VoiceBar::update_config(const std::shared_ptr<const cxxime::Config>& config) {
    const VoiceBarText& words = voice_bar_text(cxxime::ime_ui_table(config->ui_language));
    const std::lock_guard<std::mutex> lock(mutex_);
    words_ = &words;
    message_ms_ = static_cast<std::uint32_t>(config->voice_message_ms);
}

void VoiceBar::show_listening(std::uint32_t session, const std::wstring& plugin) {
    const std::lock_guard<std::mutex> lock(mutex_);
    session_ = session;
    view_ = {};
    view_.mode = Mode::kListening;
    // The recording goes to a plugin: its name where the text while speaking would be.
    names_plugin_ = !plugin.empty();
    if (names_plugin_) view_.partial = L"\u2192 " + plugin;
    show();
}

void VoiceBar::add_level(float level, bool speaking) {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (!listening()) return;
    if (view_.levels.size() == VoiceView::kMostLevels) view_.levels.erase(view_.levels.begin());
    view_.levels.push_back(static_cast<std::uint8_t>(speaking ? std::lround(std::clamp(level, 0.0f, 1.0f) * 255.0f) : 0));
    ++view_.level_count;
    show();
}

void VoiceBar::show_partial(const std::wstring& text) {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (!listening() || view_.partial == text) return;
    view_.partial = text;
    names_plugin_ = false;
    show();
}

void VoiceBar::show_time_left(int seconds) {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (!listening()) return;
    view_.time = voice_bar_wait(words_->time_left, seconds);
    view_.time_widest = voice_bar_wait(words_->time_left, 10);
    show();
}

void VoiceBar::show_recognizing(const std::wstring& plugin, int seconds) {
    const std::lock_guard<std::mutex> lock(mutex_);
    view_.partial.clear();
    recognizing(plugin, seconds);
}

void VoiceBar::show_recognizing_keeping_text(const std::wstring& plugin, int seconds) {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (names_plugin_) view_.partial.clear();
    recognizing(plugin, seconds);
}

void VoiceBar::recognizing(const std::wstring& plugin, int seconds) {
    if (session_ == 0) return;
    VoiceView view;
    view.mode = Mode::kRecognizing;
    view.label = words_->recognizing;
    // The seconds waited and the plugin's name.
    if (!plugin.empty()) view.label += voice_bar_wait(words_->plugin_wait, (std::max)(seconds, 0), plugin.substr(0, kLongestPluginName));
    view.partial = std::move(view_.partial);
    view_ = std::move(view);
    show();
}

void VoiceBar::show_message(std::uint32_t session, Message message, const std::wstring& trouble) {
    const std::lock_guard<std::mutex> lock(mutex_);
    session_ = session;
    view_ = {};
    view_.label = trouble.empty() ? words_->messages[static_cast<int>(message)] : trouble;
    view_.close_after_ms = message_ms_;
    show();
}

void VoiceBar::hide() {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (session_ == 0) return;
    host_.hide(session_, cxxime::PopupId::kVoice);
    session_ = 0;
    view_ = {};
}
