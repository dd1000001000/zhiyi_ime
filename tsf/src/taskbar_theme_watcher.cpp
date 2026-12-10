// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "taskbar_theme_watcher.h"

#include <utility>

#include <windows.h>

#include <cxxime/logging.h>

#include "indicator_theme.h"

#ifndef REG_NOTIFY_THREAD_AGNOSTIC
#define REG_NOTIFY_THREAD_AGNOSTIC 0x10000000L
#endif

namespace cxxime_tsf {
namespace {

class TaskbarThemeWatcher : public ThemeChangeSource {
public:
    explicit TaskbarThemeWatcher(std::vector<std::wstring> key_paths)
        : key_paths_(std::move(key_paths)) {}
    ~TaskbarThemeWatcher() override { stop(); }

    bool start(std::function<void()> on_change) override {
        stop();
        on_change_ = std::move(on_change);
        for (const std::wstring& path : key_paths_) {
            auto w = std::make_unique<Watch>();
            if (watch(*w, path.c_str())) {
                watches_.push_back(std::move(w));
            }
        }
        CXXIME_LOG(L"theme_watch event=start keys=%zu", watches_.size());
        return !watches_.empty();
    }

    void stop() override {
        // Wait for running callbacks first: they re-arm the key and call on_change_. A blocking
        // wait: never call this under the loader lock (see make_taskbar_theme_watcher).
        for (auto& w : watches_) {
            if (w->wait) {
                UnregisterWaitEx(w->wait, INVALID_HANDLE_VALUE);
                w->wait = nullptr;
            }
        }
        for (auto& w : watches_) {
            if (w->key) {
                RegCloseKey(w->key);  // ends its pending notification
                w->key = nullptr;
            }
            if (w->event) {
                CloseHandle(w->event);
                w->event = nullptr;
            }
        }
        watches_.clear();
    }

private:
    // Its address is the wait's context: kept in a unique_ptr so it never moves.
    struct Watch {
        TaskbarThemeWatcher* owner = nullptr;
        HKEY key = nullptr;
        HANDLE event = nullptr;
        HANDLE wait = nullptr;
    };

    // A notification fires once: armed again on every change. THREAD_AGNOSTIC keeps it alive
    // when the thread that armed it (a pool thread, or the TSF thread) ends.
    // Returns the RegNotifyChangeKeyValue status (it does not set GetLastError).
    static LSTATUS arm(const Watch& w) {
        return RegNotifyChangeKeyValue(w.key, FALSE,
                                       REG_NOTIFY_CHANGE_LAST_SET | REG_NOTIFY_THREAD_AGNOSTIC,
                                       w.event, TRUE);
    }

    static VOID CALLBACK on_signal(PVOID context, BOOLEAN timed_out) {
        auto* w = static_cast<Watch*>(context);
        if (timed_out || !w || !w->owner) {
            return;
        }
        const LSTATUS status = arm(*w);
        if (status != ERROR_SUCCESS) {
            CXXIME_LOG(L"theme_watch event=rearm result=0 error=%ld", static_cast<long>(status));
        }
        if (w->owner->on_change_) {
            w->owner->on_change_();
        }
    }

    bool watch(Watch& w, const wchar_t* path) {
        w.owner = this;
        LSTATUS status = RegOpenKeyExW(HKEY_CURRENT_USER, path, 0, KEY_NOTIFY, &w.key);
        if (status != ERROR_SUCCESS) {
            w.key = nullptr;
            CXXIME_LOG(L"theme_watch event=open path=%s result=0 error=%ld", path,
                       static_cast<long>(status));
            return false;
        }
        // Each step logs its own error: GetLastError for the Win32 calls, the LSTATUS for the
        // registry call.
        w.event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!w.event) {
            CXXIME_LOG(L"theme_watch event=create_event path=%s result=0 error=%lu", path,
                       GetLastError());
        } else if ((status = arm(w)) != ERROR_SUCCESS) {
            CXXIME_LOG(L"theme_watch event=arm path=%s result=0 error=%ld", path,
                       static_cast<long>(status));
        } else if (!RegisterWaitForSingleObject(&w.wait, w.event, on_signal, &w, INFINITE,
                                                WT_EXECUTEDEFAULT)) {
            CXXIME_LOG(L"theme_watch event=register_wait path=%s result=0 error=%lu", path,
                       GetLastError());
        } else {
            return true;
        }
        w.wait = nullptr;
        if (w.event) {
            CloseHandle(w.event);
            w.event = nullptr;
        }
        RegCloseKey(w.key);
        w.key = nullptr;
        return false;
    }

    std::vector<std::wstring> key_paths_;
    std::function<void()> on_change_;
    std::vector<std::unique_ptr<Watch>> watches_;
};

} // namespace

std::vector<std::wstring> taskbar_theme_watch_keys() {
    return {kPersonalizeKeyPath, kHighContrastKeyPath, kSystemColorsKeyPath, kAccentKeyPath};
}

std::unique_ptr<ThemeChangeSource> make_taskbar_theme_watcher() {
    return make_taskbar_theme_watcher(taskbar_theme_watch_keys());
}

std::unique_ptr<ThemeChangeSource> make_taskbar_theme_watcher(
    std::vector<std::wstring> hkcu_key_paths) {
    return std::make_unique<TaskbarThemeWatcher>(std::move(hkcu_key_paths));
}

} // namespace cxxime_tsf
