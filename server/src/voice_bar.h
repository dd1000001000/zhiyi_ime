// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The voice bar as a popup (popup_host.h): what voice input does, put into words (cxxime/popups/voice_popup.h draws it).
#ifndef CXXIME_SERVER_VOICE_BAR_H_
#define CXXIME_SERVER_VOICE_BAR_H_

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

#include "popup_host.h"
#include "voice_bar_text.h"
#include "voice_ui.h"

class VoiceBar : public VoiceUi {
public:
    explicit VoiceBar(PopupHost& host) : host_(host) {}
    void start(Clicked clicked) override { host_.on_click(cxxime::PopupId::kVoice, std::move(clicked)); }
    void stop() override { host_.on_click(cxxime::PopupId::kVoice, {}); }
    void update_config(const std::shared_ptr<const cxxime::Config>& config) override;

    void show_listening(std::uint32_t session, const std::wstring& plugin) override;
    void add_level(float level, bool speaking) override;
    void show_partial(const std::wstring& text) override;
    void show_time_left(int seconds) override;
    void show_recognizing(const std::wstring& plugin, int seconds) override;
    void show_recognizing_keeping_text(const std::wstring& plugin, int seconds) override;
    void show_message(std::uint32_t session, Message message, const std::wstring& trouble) override;
    void hide() override;

private:
    // With the lock.
    bool listening() const { return session_ != 0 && view_.mode == cxxime::VoiceView::Mode::kListening; }
    void recognizing(const std::wstring& plugin, int seconds);
    void show() { host_.show(session_, view_); }

    PopupHost& host_;
    std::mutex mutex_;  // the levels come from the recorder's thread, without the service's lock
    const VoiceBarText* words_ = nullptr;
    std::uint32_t message_ms_ = 0;
    std::uint32_t session_ = 0;  // 0: nothing is shown
    cxxime::VoiceView view_;
    bool names_plugin_ = false;  // view_.partial is the plugin's name, no text yet
};

#endif  // CXXIME_SERVER_VOICE_BAR_H_
