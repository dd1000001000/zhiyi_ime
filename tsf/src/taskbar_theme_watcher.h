// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Issue #56: tells the process when the taskbar theme may have changed, so the 中/英/A icon is
// redrawn at once (design dev/skin_model_plugin_design/v4/F6_issue56_indicator_theme.md §2.5).
// One per process, owned by the ConfigCoordinator; no window and no thread of its own.

#ifndef CXXIME_TSF_TASKBAR_THEME_WATCHER_H_
#define CXXIME_TSF_TASKBAR_THEME_WATCHER_H_

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace cxxime_tsf {

class ThemeChangeSource {
public:
    virtual ~ThemeChangeSource() = default;
    // Starts watching; `on_change` may run on any thread, more than once per change. False when
    // nothing could be watched (the focus and poll fallbacks still refresh the icon).
    virtual bool start(std::function<void()> on_change) = 0;
    // Stops; when it returns no `on_change` call is running and none will start.
    virtual void stop() = 0;
};

// The HKCU keys the real watch covers: ...\Themes\Personalize (light / dark, ColorPrevalence),
// Control Panel\Accessibility\HighContrast (the switch), Control Panel\Colors (the system and
// high-contrast colours) and ...\Explorer\Accent (the accent colour).
std::vector<std::wstring> taskbar_theme_watch_keys();
// The real one: RegNotifyChangeKeyValue on taskbar_theme_watch_keys(), waited on by the system
// thread pool (RegisterWaitForSingleObject).
//
// Loader lock: stop() (and the destructor) waits for a running callback
// (UnregisterWaitEx(INVALID_HANDLE_VALUE)), so it must not run inside DllMain or a CRT static
// destructor. Its only owner is the ConfigCoordinator, deleted by the last
// unsubscribe_config_updates (TextService::Deactivate, outside the loader lock); a coordinator
// still alive at process exit is leaked on purpose and never stopped. A host that releases the
// last TextService from its own DllMain would block there, as ControlClient::stop's join already
// would on that path.
std::unique_ptr<ThemeChangeSource> make_taskbar_theme_watcher();
// The same watch on other keys under HKCU (tests use a private temporary key). A key that
// cannot be opened is skipped; start() is false when none could be watched.
std::unique_ptr<ThemeChangeSource> make_taskbar_theme_watcher(
    std::vector<std::wstring> hkcu_key_paths);

} // namespace cxxime_tsf

#endif // CXXIME_TSF_TASKBAR_THEME_WATCHER_H_
