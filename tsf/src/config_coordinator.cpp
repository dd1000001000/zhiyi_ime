// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "config_coordinator.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include <json.hpp>

#include <cxxime/control_client.h>
#include <cxxime/diagnostics_config.h>
#include <cxxime/dictionary_manifest.h>
#include <cxxime/input_methods.h>
#include <cxxime/logging.h>

#include "local_skin.h"
#include "taskbar_theme_watcher.h"
#include "tsf_log_writer.h"

namespace cxxime_tsf {
namespace {

// Guarded by g_coordinator_mutex.
ConfigCoordinatorTestHooks g_test_hooks;

// Issue #62 / #76 S11: as the server and settings judge it, from the installed dictionary manifest.
void read_hant_data(bool* ready, std::vector<std::string>* not_installed) {
    cxxime::DictionaryManifest manifest;
    const bool read = cxxime::load_dictionary_manifest(cxxime::dictionary_manifest_default_path(), manifest);
    *ready = read && cxxime::hant_ready(manifest);
    *not_installed = read ? cxxime::hant_methods_not_installed(manifest) : std::vector<std::string>{};
}

struct Subscriber {
    HWND window = nullptr;
    std::uint32_t id = 0;
};

class ConfigCoordinator {
public:
    explicit ConfigCoordinator(const ConfigCoordinatorTestHooks& hooks)
        : control_pipe_name_(hooks.control_pipe_name),
          theme_source_factory_(hooks.theme_change_source) {
        auto config = std::make_shared<cxxime::Config>();
        snapshot_.config = std::move(config);
    }

    // Runs outside the loader lock (the last unsubscribe) and outside mutex_, which a running
    // theme callback may be waiting for.
    ~ConfigCoordinator() {
        if (theme_source_) {
            theme_source_->stop();
            theme_source_.reset();
        }
        client_.stop();
        std::unique_ptr<LocalSkin> skin;  // its thread may be in local_skin_loaded
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            skin = std::move(local_skin_);
        }
    }

    void use_local_skin() {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (local_skin_) return;
        local_skin_ = std::make_unique<LocalSkin>(control_pipe_name_, [this]() { local_skin_loaded(); });
        ask_for_skin();
    }

    ConfigSnapshot subscribe(HWND window, std::uint32_t id) {
        bool start_client = false;
        ConfigSnapshot snapshot;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            subscribers_.push_back({window, id});
            start_client = subscribers_.size() == 1;
            snapshot = snapshot_;
        }
        if (start_client) {
            client_.start(
                [this](cxxime::ConfigGeneration generation, const std::string& config_json) {
                    apply_snapshot(generation, config_json);
                },
                control_pipe_name_);
            start_theme_watch();
        }
        return snapshot;
    }

    bool unsubscribe(HWND window, std::uint32_t id) {
        std::lock_guard<std::mutex> lock(mutex_);
        subscribers_.erase(std::remove_if(subscribers_.begin(), subscribers_.end(),
                                           [window, id](const Subscriber& subscriber) {
                                               return subscriber.window == window &&
                                                      subscriber.id == id;
                                           }),
                            subscribers_.end());
        return subscribers_.empty();
    }

    ConfigSnapshot snapshot() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return snapshot_;
    }

    void patch(const std::string& merge_patch_json) { client_.patch_user_config(merge_patch_json); }

private:
    // Issue #56: one registry watch per process tells every thread's message window.
    void start_theme_watch() {
        theme_source_ =
            theme_source_factory_ ? theme_source_factory_() : make_taskbar_theme_watcher();
        if (theme_source_ && !theme_source_->start([this]() { post_theme_changed(); })) {
            // Nothing half-armed stays for the life of the process; the focus callbacks and the
            // state poll still refresh the icon.
            theme_source_->stop();
            theme_source_.reset();
            CXXIME_LOG(L"%s", L"theme_watch event=unavailable");
        }
    }

    void post_theme_changed() { post(WM_CXXIME_THEME_CHANGED); }

    void post(UINT message) {
        std::vector<Subscriber> subscribers;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            subscribers = subscribers_;
        }
        for (const auto& subscriber : subscribers) {
            PostMessageW(subscriber.window, message, static_cast<WPARAM>(subscriber.id), 0);
        }
    }

    // With mutex_: the snapshot's skin, now or when local_skin_loaded is called.
    void ask_for_skin() {
        if (!local_skin_) return;
        const cxxime::Config& config = *snapshot_.config;
        std::shared_ptr<const cxxime::SkinPackage> package =
            local_skin_->want(config.skin_version, std::uint64_t(config.local_skin_max_kb) * 1024, config.local_skin_retries);
        if (package == config.skin_package) return;
        auto skinned = std::make_shared<cxxime::Config>(config);
        skinned->skin_package = std::move(package);
        snapshot_.config = std::move(skinned);
    }

    void local_skin_loaded() {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            ask_for_skin();
        }
        post(WM_CXXIME_LOCAL_SKIN);
    }

    void apply_snapshot(cxxime::ConfigGeneration generation, const std::string& config_json) {
        auto config = std::make_shared<cxxime::Config>();
        if (!config->load_runtime_json(config_json)) {
            CXXIME_LOG(L"ControlChannel: rejected invalid config snapshot");
            return;
        }
        // A successful package reload republishes the same JSON at a newer
        // revision. Re-check the files here on the control thread on each revision.
        bool hant_ready = false;
        std::vector<std::string> hant_not_installed;
        read_hant_data(&hant_ready, &hant_not_installed);

        std::vector<Subscriber> subscribers;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (generation.server_epoch == snapshot_.generation.server_epoch &&
                generation.revision <= snapshot_.generation.revision) {
                return;
            }
            snapshot_.generation = generation;
            snapshot_.config = config;
            snapshot_.hant_ready = hant_ready;
            snapshot_.hant_not_installed = std::move(hant_not_installed);
            ask_for_skin();
            subscribers = subscribers_;
        }

        cxxime::set_diagnostics_config(config->diagnostics);
        set_tsf_log_writer_enabled(config->diagnostics.trace_mode !=
                                   cxxime::DiagnosticTraceMode::kOff);
        CXXIME_LOG(L"control event=apply epoch=%llu revision=%llu subscribers=%zu",
                   static_cast<unsigned long long>(generation.server_epoch),
                   static_cast<unsigned long long>(generation.revision), subscribers.size());
        for (const auto& subscriber : subscribers) {
            PostMessageW(subscriber.window, WM_CXXIME_CONFIG_CHANGED,
                         static_cast<WPARAM>(subscriber.id), 0);
        }
    }

    mutable std::mutex mutex_;
    ConfigSnapshot snapshot_;
    std::vector<Subscriber> subscribers_;
    std::wstring control_pipe_name_;  // empty: the real one
    std::function<std::unique_ptr<ThemeChangeSource>()> theme_source_factory_;
    std::unique_ptr<ThemeChangeSource> theme_source_;
    std::unique_ptr<LocalSkin> local_skin_;  // only in a program whose candidate window is drawn here
    cxxime::ControlClient client_;
};

std::mutex g_coordinator_mutex;
// Normal unsubscribe deletes the coordinator outside the lock. Avoid a static owner that could
// join the client thread from CRT teardown while the Windows loader lock is held.
ConfigCoordinator* g_coordinator = nullptr;
std::atomic<std::uint32_t> g_next_subscription_id{1};

} // namespace

std::uint32_t allocate_config_subscription_id() {
    std::uint32_t id = g_next_subscription_id.fetch_add(1, std::memory_order_relaxed);
    return id == 0 ? g_next_subscription_id.fetch_add(1, std::memory_order_relaxed) : id;
}

ConfigSnapshot subscribe_config_updates(HWND window, std::uint32_t subscription_id) {
    std::lock_guard<std::mutex> lock(g_coordinator_mutex);
    if (!g_coordinator) {
        g_coordinator = new ConfigCoordinator(g_test_hooks);
    }
    return g_coordinator->subscribe(window, subscription_id);
}

void unsubscribe_config_updates(HWND window, std::uint32_t subscription_id) {
    std::unique_ptr<ConfigCoordinator> retired;
    {
        std::lock_guard<std::mutex> lock(g_coordinator_mutex);
        if (g_coordinator && g_coordinator->unsubscribe(window, subscription_id)) {
            retired.reset(g_coordinator);
            g_coordinator = nullptr;
        }
    }
    if (retired) {
        retired.reset();
        shutdown_tsf_log_writer_if_no_config_subscribers();
    }
}

void shutdown_tsf_log_writer_if_no_config_subscribers() {
    std::lock_guard<std::mutex> lock(g_coordinator_mutex);
    if (!g_coordinator) {
        shutdown_tsf_log_writer();
    }
}

void set_config_coordinator_test_hooks(ConfigCoordinatorTestHooks hooks) {
    std::lock_guard<std::mutex> lock(g_coordinator_mutex);
    g_test_hooks = std::move(hooks);
}

void use_local_skin() {
    std::lock_guard<std::mutex> lock(g_coordinator_mutex);
    if (g_coordinator) g_coordinator->use_local_skin();
}

ConfigSnapshot current_config_snapshot() {
    std::lock_guard<std::mutex> lock(g_coordinator_mutex);
    return g_coordinator ? g_coordinator->snapshot() : ConfigSnapshot{};
}

} // namespace cxxime_tsf
