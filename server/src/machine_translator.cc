// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "machine_translator.h"

#include <algorithm>
#include <chrono>

#include <windows.h>

#include <cxxime/logging.h>
#include <cxxime/profile_stats.h>

#include "plugin_host.h"
#include "plugin_translation.h"

namespace {

constexpr size_t kMaxCached = 20000;
constexpr long long kRetryAfterFailureMs = 5 * 60 * 1000;
// F3 (5.1, 5.3): a page goes to a plugin once it has been the same this long (not at every key), and a
// plugin's "no translation" is believed this long (a temporary failure answered as null by mistake).
constexpr auto kPluginSettle = std::chrono::milliseconds(150);
constexpr long long kPluginNoneMs = 10 * 60 * 1000;

// F4: the context as a 64-bit hash with its length, not a copy of the text before the caret (cxxime::mt::cache_key;
// up to kMaxCached keys, and the context may now be 256 characters).
std::string cache_key(const std::string& target, const std::string& context, const std::string& text) {
    return cxxime::mt::cache_key(target, context, text);
}

long long now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// As the candidate window takes it; "" for no translation.
std::string gloss_of(const std::vector<cxxime::mt::Translation>& senses, const cxxime::mt::PosLabels& labels) {
    return senses.size() == 1 ? cxxime::mt::labelled_translation(senses.front(), labels)
                              : cxxime::plugin::joined_gloss(senses, labels);
}

// The language pack's translation of `text`, "" without one.
std::string pack_gloss(const std::optional<MachineTranslator::Glosses>& packs, const std::string& text) {
    if (!packs) return {};
    const auto found = std::find_if(packs->begin(), packs->end(), [&](const auto& pack) { return pack.first == text; });
    return found == packs->end() ? std::string() : found->second;
}

}  // namespace

MachineTranslator& MachineTranslator::instance() {
    static MachineTranslator translator;
    return translator;
}

MachineTranslator::~MachineTranslator() { stop(); }

void MachineTranslator::set_callback(Callback callback) {
    std::lock_guard<std::mutex> lock(mutex_);
    callback_ = std::move(callback);
}

void MachineTranslator::set_plugin_host(cxxime::plugin::Host* host) {
    std::lock_guard<std::mutex> lock(mutex_);
    plugin_host_ = host;
}

std::string MachineTranslator::provider_key(const std::string& plugin) const {
    if (plugin.empty()) return {};
    return "plugin:" + plugin + ":" + std::to_string(plugin_host_ ? plugin_host_->epoch() : 0);
}

bool MachineTranslator::cached(const std::string& target, const std::string& context,
                               const std::string& text, const cxxime::mt::PosLabels& labels,
                               const std::string& plugin, std::string* translation) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (provider_key(plugin) != cache_provider_) return false;  // another provider's
    const auto found = cache_.find(cache_key(target, context, text));
    if (found == cache_.end()) return false;
    *translation = gloss_of(found->second.senses, labels);
    return true;
}

std::string MachineTranslator::shown_gloss(const Page& page, const cxxime::mt::Item& item,
                                           const std::vector<cxxime::mt::Translation>& senses) {
    std::string gloss = gloss_of(senses, page.labels);
    return gloss.empty() ? pack_gloss(page.packs, item.text) : gloss;
}

void MachineTranslator::forget_expired() {
    std::lock_guard<std::mutex> lock(mutex_);
    const long long now = now_ms();
    if (next_expiry_ms_ == 0 || now < next_expiry_ms_) return;
    next_expiry_ms_ = 0;
    for (auto it = cache_.begin(); it != cache_.end();) {
        const long long expires = it->second.expires_ms;
        if (expires != 0 && now >= expires) {
            it = cache_.erase(it);
            continue;
        }
        if (expires != 0 && (next_expiry_ms_ == 0 || expires < next_expiry_ms_)) next_expiry_ms_ = expires;
        ++it;
    }
}

void MachineTranslator::remember(const cxxime::mt::Item& item, const std::string& context,
                                 std::vector<cxxime::mt::Translation> senses, long long expires_ms) {
    cache_[cache_key(item.target, context, item.text)] = Cached{std::move(senses), expires_ms};
    if (expires_ms != 0 && (next_expiry_ms_ == 0 || expires_ms < next_expiry_ms_)) next_expiry_ms_ = expires_ms;
}

void MachineTranslator::use_provider(const std::string& key) {
    if (key == cache_provider_) return;
    cache_.clear();
    cache_provider_ = key;
}

bool MachineTranslator::ready(const Provider& provider) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!provider.plugin.empty()) return plugin_host_ && plugin_host_->usable(cxxime::plugin::Capability::kTranslate);
    return !ready_device_.empty() && ready_device_ == provider.device;
}

void MachineTranslator::leave_to_pack(const std::vector<cxxime::mt::Item>& items, const std::string& context,
                                      Provider provider) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_) return;
    std::string key = provider_key(provider.plugin);
    use_provider(key);
    const long long now = now_ms();
    for (const cxxime::mt::Item& item : items) remember(item, context, {}, now);
    if (!provider.plugin.empty()) return;
    if (provider.device == failed_device_ && now - failed_at_ms_ < kRetryAfterFailureMs) return;
    page_ = Page{};
    page_.provider = std::move(provider);
    page_.key = std::move(key);
    page_.load_only = true;
    have_page_ = true;
    if (!thread_.joinable()) thread_ = std::thread([this] { run(); });
    wake_.notify_one();
}

void MachineTranslator::give_up(const Page& page) {
    Glosses done = page.known;
    if (page.packs) done.insert(done.end(), page.packs->begin(), page.packs->end());
    Callback callback;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (page.key != cache_provider_) return;  // the provider changed meanwhile
        const long long again = now_ms() + kRetryAfterFailureMs;
        if (page.packs) {
            for (const cxxime::mt::Item& item : page.items) remember(item, page.context, {}, again);
        }
        callback = callback_;
    }
    if (callback && !done.empty()) callback(done, page.shown);
}

void MachineTranslator::request(std::vector<cxxime::mt::Item> items, std::string context,
                                Provider provider, cxxime::mt::PosLabels labels, std::optional<Glosses> packs,
                                Shown shown) {
    if (items.empty() || (provider.device.empty() && provider.plugin.empty())) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_) return;
    if (provider.plugin.empty() && provider.device == failed_device_ &&
        now_ms() - failed_at_ms_ < kRetryAfterFailureMs) {
        return;
    }
    // Another provider (or a reload): what the last one answered no longer counts.
    std::string key = provider_key(provider.plugin);
    use_provider(key);
    page_ = Page{std::move(items), std::move(context), std::move(provider), std::move(key), labels, std::move(packs), shown};
    have_page_ = true;
    if (!thread_.joinable()) thread_ = std::thread([this] { run(); });
    wake_.notify_one();
}

void MachineTranslator::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_one();
    if (thread_.joinable()) thread_.join();
}

void MachineTranslator::run() {
    cxxime::mt::LlamaServer server;
    int idle_seconds = 60;
    const auto set_ready = [this](const std::string& device) {
        std::lock_guard<std::mutex> lock(mutex_);
        ready_device_ = device;
    };
    for (;;) {
        Page page;
        Callback callback;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            const bool woken = wake_.wait_for(lock, std::chrono::seconds(idle_seconds),
                                              [this] { return stopping_ || have_page_; });
            if (stopping_) break;
            if (!woken) {  // nothing to translate for a while: free the graphics card
                if (server.running()) {
                    CXXIME_LOG(L"%s", L"MachineTranslator: idle, model unloaded");
                    ready_device_.clear();
                    server.stop();
                }
                continue;
            }
            page = std::move(page_);
            have_page_ = false;
            if (page.key != cache_provider_) continue;  // asked of a provider no longer used
            // Translated meanwhile (an earlier page with the same words): the page still waits for them.
            std::vector<cxxime::mt::Item> left;
            for (auto& item : page.items) {
                const auto found = cache_.find(cache_key(item.target, page.context, item.text));
                if (found == cache_.end()) {
                    left.push_back(std::move(item));
                } else if (std::string gloss = shown_gloss(page, item, found->second.senses); !gloss.empty()) {
                    page.known.emplace_back(item.text, std::move(gloss));
                }
            }
            page.items = std::move(left);
            callback = callback_;
        }
        if (page.items.empty() && !page.load_only) {
            if (callback && !page.known.empty()) callback(page.known, page.shown);
            continue;
        }
        if (!page.provider.plugin.empty()) {
            // F3: a plugin replaces the model, which is not kept loaded meanwhile.
            if (server.running()) {
                CXXIME_LOG(L"%s", L"MachineTranslator: a translate plugin is chosen, model unloaded");
                set_ready({});
                server.stop();
            }
            translate_with_plugin(page);
            continue;
        }
        idle_seconds = page.provider.idle_seconds;
        // Settings > Learning may have installed another version meanwhile (an update): it
        // replaces the running model, and what the old one answered is forgotten.
        cxxime::mt::InstalledModel installed;
        const bool have = cxxime::mt::find_installed(&installed);
        if (have && installed.model != model_) {
            if (server.running()) {
                CXXIME_LOG(L"%s", L"MachineTranslator: another model installed, reloading");
                server.stop();
            }
            if (!model_.empty()) {
                std::lock_guard<std::mutex> lock(mutex_);
                cache_.clear();
            }
            model_ = installed.model;
        }
        const std::string& device = page.provider.device;
        if (!server.running() || server.device() != device) {
            std::string error = "the model is not installed";
            const auto started = now_ms();
            if (!have || !server.start(installed, device, &error)) {
                CXXIME_LOG(L"MachineTranslator: cannot start on %S: %S", device.c_str(), error.c_str());
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    ready_device_.clear();
                    failed_device_ = device;
                    failed_at_ms_ = now_ms();
                }
                give_up(page);
                continue;
            }
            set_ready(device);
            CXXIME_LOG(L"MachineTranslator: model loaded on %S in %lld ms", device.c_str(),
                       now_ms() - started);
        }
        if (page.load_only) continue;
        const auto asked_at = now_ms();
        std::vector<cxxime::mt::Translation> translations = server.translate(page.items, page.context);
        if (!server.running()) {  // it died: nothing is remembered, started again on the next page
            set_ready({});
            server.stop();
            give_up(page);
            continue;
        }
        if (page.provider.profile) {  // issue #78: the model's time for this page (not its loading)
            cxxime::ProfileStats::instance().count_latency(cxxime::ProfileStats::provider_key(false, "translator"),
                                                           cxxime::ProfileStats::Scene::kTranslate,
                                                           static_cast<std::uint32_t>(now_ms() - asked_at));
        }
        Glosses done = std::move(page.known);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (page.key != cache_provider_) continue;  // the provider changed meanwhile
            if (cache_.size() > kMaxCached) cache_.clear();
            for (size_t i = 0; i < page.items.size(); ++i) {
                // No answer is also what a timeout gives: with the pack in its place, asked again later.
                const bool again = page.packs && translations[i].text.empty();
                std::vector<cxxime::mt::Translation> senses = {std::move(translations[i])};
                std::string gloss = shown_gloss(page, page.items[i], senses);
                if (!gloss.empty()) done.emplace_back(page.items[i].text, std::move(gloss));
                remember(page.items[i], page.context, std::move(senses), again ? now_ms() + kRetryAfterFailureMs : 0);
            }
            callback = callback_;
        }
        if (callback && !done.empty()) callback(done, page.shown);
    }
    server.stop();
}

void MachineTranslator::translate_with_plugin(Page& page) {
    cxxime::plugin::Host* host = nullptr;
    {
        std::unique_lock<std::mutex> lock(mutex_);
        // Only a page that stays: a newer one (the next key) takes its place, unasked.
        if (wake_.wait_for(lock, kPluginSettle, [this] { return stopping_ || have_page_; })) return;
        host = plugin_host_;
    }
    if (!host) return give_up(page);
    struct Answer {
        bool done = false;
        cxxime::plugin::TranslateResult result;
    };
    auto answer = std::make_shared<Answer>();
    cxxime::plugin::Ticket ticket = 0;
    cxxime::plugin::TranslateRequest request = cxxime::plugin::translate_request(page.items, page.context);
    request.profile = page.provider.profile;
    // The answer comes on the host's thread, which holds no lock of its own then (plugin_host.h).
    const bool sent = host->translate(
        std::move(request),
        std::chrono::milliseconds(page.provider.timeout_ms),
        [this, answer](cxxime::plugin::TranslateResult result) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                answer->result = std::move(result);
                answer->done = true;
            }
            wake_.notify_all();
        },
        &ticket);
    if (!sent) return give_up(page);  // not usable now: nothing kept, asked again on a later page
    {
        std::unique_lock<std::mutex> lock(mutex_);
        wake_.wait(lock, [&] { return answer->done || stopping_ || have_page_; });
        if (!answer->done) {
            // A newer page, or the end: the plugin gets "cancel" when it has the page already.
            lock.unlock();
            host->abandon(ticket);
            return;
        }
    }
    const cxxime::plugin::TranslateResult& result = answer->result;
    if (result.outcome.status != cxxime::plugin::Status::kOk) {
        // 5.3: a failure is not remembered, so the page is asked again later.
        CXXIME_LOG(L"MachineTranslator: the plugin's page ended with status %d (code %d)",
                   static_cast<int>(result.outcome.status), result.outcome.code);
        return give_up(page);
    }
    const auto senses = cxxime::plugin::translation_senses(page.items, result.translations);
    Glosses done = std::move(page.known);
    Callback callback;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (page.key != cache_provider_) return;  // the provider changed meanwhile
        if (cache_.size() > kMaxCached) cache_.clear();
        const long long now = now_ms();
        for (size_t i = 0; i < page.items.size(); ++i) {
            std::string gloss = shown_gloss(page, page.items[i], senses[i]);
            if (!gloss.empty()) done.emplace_back(page.items[i].text, std::move(gloss));
            remember(page.items[i], page.context, senses[i], senses[i].empty() ? now + kPluginNoneMs : 0);
        }
        callback = callback_;
    }
    if (callback && !done.empty()) callback(done, page.shown);
}
