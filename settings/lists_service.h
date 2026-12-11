// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What the list pages of the WebView2 settings window (web_api_lists.cc) need from Windows and
// zhiyi-server: config patches the server applies at once (a skin chosen, a scheme deleted), the
// word list control pipe (WordListControlClient, 5 s like the Win32 pages), opening a folder, and
// a worker thread for what may take seconds. Three implementations:
//   - the program's (make_windows_lists_services): the real pipe, ShellExecute, a detached thread;
//   - test mode (make_test_lists_services; dev_hooks.h, dev/settings_web/cdp.py): never asks the
//     user's real zhiyi-server and never opens a window; patches go into the sandbox's
//     default.json and the word lists live in memory, so the pages can be driven end to end;
//   - unit tests: their own subclass (test/settings/web_api_lists_test.cc).
// Skins, schemes and phrases.ini are files under the user data folder (data_path.h): those are
// read and written by the handlers themselves with the libraries of the Win32 pages.

#ifndef CXXIME_SETTINGS_LISTS_SERVICE_H_
#define CXXIME_SETTINGS_LISTS_SERVICE_H_

#include <functional>
#include <memory>
#include <string>

#include <cxxime/word_list_control.h>

namespace cxxime {
namespace settings {

class ListsServices {
public:
    virtual ~ListsServices() = default;

    // Runs `task` off the window thread; the default (tests) runs it at once.
    virtual void run_worker(std::function<void()> task) { task(); }
    // zhiyi-server is running (started and waited for when it was not); false: the page says so.
    virtual bool ensure_server() { return true; }
    // A merge patch over the user's settings, applied by the server before it answers
    // (patch_user_config); "{}" makes it read the settings (and a skin, a scheme) again.
    virtual bool patch_config(const std::string& merge_patch, unsigned long* error_code) {
        (void)merge_patch;
        if (error_code) *error_code = 0;
        return true;
    }
    // A word list control request (word_list_control.h); false when the server did not answer or
    // refused (result->error_code).
    virtual bool word_lists(const WordListControlRequest& request, WordListControlResult* result) {
        (void)request;
        (void)result;
        return false;
    }
    // How a skin or scheme folder that goes is moved away (skin_manage.h, scheme_manager.h); empty:
    // the Recycle Bin (recycle_path). Test mode and tests remove their own test data for good.
    virtual std::function<bool(const std::wstring&)> recycler() { return {}; }
    // Windows' app mode is dark (system_look.h): the skin list's switch keeps that mode's look when
    // it is turned off. The default (tests) is light.
    virtual bool system_dark() { return false; }
    // Opens an existing folder in Explorer; test mode only says it would.
    virtual bool open_folder(const std::wstring& folder) {
        (void)folder;
        return false;
    }
};

std::shared_ptr<ListsServices> make_windows_lists_services();
std::shared_ptr<ListsServices> make_test_lists_services();

// What register_lists_handlers uses: set by a unit test before WebApi is made; else the program's
// (or test mode's, when the host is in test mode).
std::shared_ptr<ListsServices> lists_services_override();
void set_lists_services(std::shared_ptr<ListsServices> services);

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_LISTS_SERVICE_H_
