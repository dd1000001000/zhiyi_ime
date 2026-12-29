// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What voice input shows (F3 design 8.8, 11.4): the bar at the bottom of the screen (VoiceBar), a recorder of calls in
// tests. All calls return at once; any thread. The service holds its lock during those that show or hide something, so a
// session never hears that its recording is over while the bar still shows it.
#ifndef CXXIME_SERVER_VOICE_UI_H_
#define CXXIME_SERVER_VOICE_UI_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include <cxxime/config.h>
#include <cxxime/popup_views.h>

class VoiceUi {
public:
    enum class Message {
        kNoSpeech,        // nothing was said
        kNoText,          // speech, but no text came out
        kNoMicrophone,
        kMicrophoneDenied,
        kMicrophoneFailed,
        kNoModel,         // the model is not downloaded
        kDisabled,        // voice input is off in Settings
        kRestartProgram,  // the program still has the text service from before voice input
        kFailed,          // the model failed
        // F3: a voice plugin (11.4).
        kPluginNotReady,         // not confirmed, invalid, disabled
        kPluginLoading,          // not ready in time (load_timeout_ms)
        kPluginFailed,           // an error, a crash
        kPluginTimeout,          // no answer by the deadline
        kPluginPrivate,          // a private box, or one not known, and the user did not allow plugins there
        kPluginSettingsChanged,  // the plugin settings changed during the recording
        kPluginLanguage,         // the plugin does not take the recognition language set (and not "auto")
        kOwnVoiceNotFound,       // issue #118: someone spoke, but not the user of the voice sample
        kShortened,              // the text was longer than an input takes: its beginning is typed
    };

    virtual ~VoiceUi() = default;

    using Clicked = std::function<void(std::uint32_t session, cxxime::PopupHit hit)>;  // on any thread, no lock held
    virtual void start(Clicked clicked) = 0;
    virtual void stop() = 0;  // `clicked` is not called any more when it returns
    virtual void update_config(const std::shared_ptr<const cxxime::Config>& config) = 0;

    // Session `session` records; `plugin`: the voice plugin's name ("" = the built-in model).
    virtual void show_listening(std::uint32_t session, const std::wstring& plugin) = 0;
    // The level of the last 32 ms (0..1) and whether someone is speaking.
    virtual void add_level(float level, bool speaking) = 0;
    // The text recognized so far while recording ("" none); cleared by show_listening().
    virtual void show_partial(const std::wstring& text) = 0;
    // The recording ends by itself in so many seconds (the last ones only); cleared by show_listening().
    virtual void show_time_left(int /*seconds*/) {}
    // Turning the speech into text; with a plugin its name and the seconds waited so far (-1: none).
    virtual void show_recognizing(const std::wstring& plugin = {}, int seconds = -1) = 0;
    // F3 "stream" (8.1): the same, the last text while speaking kept on the bar (greyed) until the final one.
    virtual void show_recognizing_keeping_text(const std::wstring& plugin, int seconds) {
        show_recognizing(plugin, seconds);
    }
    // `trouble` (plugin_trouble.h), if any, in the words' place. It goes away by itself.
    virtual void show_message(std::uint32_t session, Message message, const std::wstring& trouble) = 0;
    virtual void hide() = 0;
};

#endif  // CXXIME_SERVER_VOICE_UI_H_
