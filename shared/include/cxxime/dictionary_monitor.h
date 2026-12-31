// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_DICTIONARY_MONITOR_H_
#define CXXIME_DICTIONARY_MONITOR_H_

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include <windows.h>

namespace cxxime {

struct DictionaryMonitorOptions {
    uint32_t debounce_ms = 500;
    uint32_t poll_ms = 1000;
    uint32_t retry_ms = 1000;
    uint32_t max_retries = 5;
};

// Watches dictionary_manifest.json and optional package markers. A marker can
// live in a directory created only when the package is first installed.
// Dictionary publishers must stage large files first, then atomically replace
// the manifest as the final step. A false callback return keeps old resources
// alive and lets the monitor retry a few times.
class DictionaryMonitor {
public:
    using ChangeCallback = std::function<bool()>;
    enum class ReloadResult { kApplied, kDeferred, kFailed };
    using ReloadCallback = std::function<ReloadResult()>;

    DictionaryMonitor();
    ~DictionaryMonitor();

    DictionaryMonitor(const DictionaryMonitor&) = delete;
    DictionaryMonitor& operator=(const DictionaryMonitor&) = delete;

    bool start(const std::vector<std::string>& paths,
               ChangeCallback on_change,
               DictionaryMonitorOptions options = {});
    // An open composition defers the update without spending the error retry budget.
    bool start(const std::vector<std::string>& paths,
               ReloadCallback on_change,
               DictionaryMonitorOptions options = {});
    // Sample before loading the first dictionary. Start the worker only once
    // the server is ready for callbacks, keeping any intervening publication.
    void prepare(const std::vector<std::string>& paths);
    bool start_prepared(ReloadCallback on_change, DictionaryMonitorOptions options = {});
    void stop();
    bool running() const;

private:
    struct WatchState;
    void watcher_func(WatchState state);

    std::unique_ptr<WatchState> baseline_;
    ReloadCallback on_change_;
    DictionaryMonitorOptions options_;
    HANDLE stop_event_ = nullptr;
    std::thread watcher_thread_;
    std::atomic<bool> running_{false};
};

} // namespace cxxime

#endif // CXXIME_DICTIONARY_MONITOR_H_
