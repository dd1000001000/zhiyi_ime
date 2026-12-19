// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Offline translation for the learning mode (docs/learning-mode.md): candidates on the page
// the language pack has no translation for are translated by the downloaded model in the
// background (machine_translation.h). The page shows at once; the translations are added when
// they arrive (the callback updates the candidate window) and remembered for the next pages.
// Only the latest page is translated; the model is loaded on the first request and unloaded
// after learning.translator_idle_seconds without one, so nothing is loaded while the
// translations or this option are off. A model updated in Settings is loaded on the next page
// that needs translating, and the old model's translations are forgotten.
//
// F3 phase 1: a translate plugin chosen in Settings (plugins.translate) replaces the model (never both,
// no fallback): the page goes to the plugin host (plugin_host.h) after it has been the same for 150 ms,
// a newer page abandons the one with the plugin, the model's server is stopped at once. What a plugin
// answered is kept apart from the model's (the plugin's id and the host's epoch: a reload forgets it); a
// failed page is not kept (asked again next time) and a plugin's "no translation" only for 10 minutes.
#ifndef CXXIME_SERVER_MACHINE_TRANSLATOR_H_
#define CXXIME_SERVER_MACHINE_TRANSLATOR_H_

#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include <cxxime/machine_translation.h>

namespace cxxime::plugin {
class Host;
}

class MachineTranslator {
public:
    // Who translates a page: the downloaded model on a graphics card, or a translate plugin.
    struct Provider {
        std::string device;     // the model: learning.translator_device
        int idle_seconds = 60;  // the model: unloaded after this long without a page
        std::string plugin;     // not empty: this plugin (plugins.translate), never the model
        int timeout_ms = 0;     // the plugin: 0 = its manifest's translate.timeout_ms
        bool profile = false;   // the model's time counts for the Profile page (issue #78; not a private box's)
    };

    // text -> translation, for the candidates just translated.
    using Callback = std::function<void(const std::vector<std::pair<std::string, std::string>>&)>;

    static MachineTranslator& instance();

    void set_callback(Callback callback);
    // The plugins (F3), set by the server before the first page; nullptr = none (pages for a plugin are
    // then not translated).
    void set_plugin_host(cxxime::plugin::Host* host);

    // The translation remembered for (target, context, text) as the candidate window shows it,
    // with `labels` of its parts of speech (cxxime::mt::labelled_translation); false when it was
    // never asked. The context (the text before the caret) picks the meaning and the part of
    // speech.
    // `plugin`: the translate plugin chosen, empty = the model (a provider's answers only count for it).
    bool cached(const std::string& target, const std::string& context, const std::string& text,
                const cxxime::mt::PosLabels& labels, const std::string& plugin, std::string* translation);

    // Translates these candidates (the current page) with `provider`; replaces a page still waiting.
    // The callback gets them with `labels`.
    void request(std::vector<cxxime::mt::Item> items, std::string context, Provider provider,
                 cxxime::mt::PosLabels labels);

    void stop();  // at server exit

private:
    MachineTranslator() = default;
    ~MachineTranslator();
    void run();

    struct Page {
        std::vector<cxxime::mt::Item> items;
        std::string context;
        Provider provider;
        std::string key;  // provider_key() when it was asked
        cxxime::mt::PosLabels labels;
    };
    // A remembered translation: the model's one, or a plugin's senses (none = it has none; a plugin's
    // "none" expires).
    struct Cached {
        std::vector<cxxime::mt::Translation> senses;
        long long expires_ms = 0;  // 0 = never
    };
    // "" for the model; "plugin:<id>:<epoch>" for a plugin. Under mutex_.
    std::string provider_key(const std::string& plugin) const;
    // F3: the page with the plugin; returns when it is answered, abandoned or the translator stops.
    void translate_with_plugin(Page& page);

    std::mutex mutex_;
    std::condition_variable wake_;
    std::thread thread_;
    bool stopping_ = false;
    bool have_page_ = false;
    Page page_;
    Callback callback_;
    std::unordered_map<std::string, Cached> cache_;  // target \x1F context \x1F text
    std::string cache_provider_;  // provider_key() of what cache_ holds
    cxxime::plugin::Host* plugin_host_ = nullptr;
    std::wstring model_;  // run() only: the .gguf the cached translations came from
    std::string failed_device_;  // the model could not start there; not tried again for a while
    long long failed_at_ms_ = 0;
};

#endif  // CXXIME_SERVER_MACHINE_TRANSLATOR_H_
