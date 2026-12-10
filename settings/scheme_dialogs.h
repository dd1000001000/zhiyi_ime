// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The native dialogs of the General page's scheme rows (F8 design §5.2, §5.3): "Import..." (a
// .zip, the questions and the result in message boxes) and "Manage..." (the modal scheme manager,
// editor_scheme_manager.cc). Both windows use them: the Win32 page (editor_schemes.cc) and, until
// it has its own drawers, the WebView2 page (web_host.cc; user 2026-12-09: these may stay native
// for now). What they need from the page comes through SchemePageHost.

#ifndef CXXIME_SETTINGS_SCHEME_DIALOGS_H_
#define CXXIME_SETTINGS_SCHEME_DIALOGS_H_

#include <functional>
#include <string>

#include <windows.h>

#include <cxxime/scheme_package.h>

namespace cxxime {
namespace settings {

struct SchemePageHost {
    HWND owner = nullptr;  // disabled while the dialog is open
    bool chinese = true;   // the names of built-in schemes (scheme_manager.h)
    // The scheme of a kind in the files, and as chosen on the page now.
    std::function<std::string(SchemeKind)> saved;
    std::function<std::string(SchemeKind)> on_page;
    // The page's choice of a kind is now `value` (an imported pack, or the default after the scheme
    // in use was deleted); `saved_too`: the files hold it already (it is not an unapplied edit).
    std::function<void(SchemeKind, const std::string& value, bool saved_too)> choose;
    // The packs on disk changed (deleted, checked again): the dropdowns list them again.
    std::function<void()> lists_changed;
    // zhiyi-server runs (started when needed); false after telling the user.
    std::function<bool()> ensure_server;
};

// File dialog, import, questions, result: settings/scheme_choices.h does the work.
void run_scheme_import(const SchemePageHost& host);
// Modal until closed; opens on `kind`'s tab.
void run_scheme_manager(const SchemePageHost& host, SchemeKind kind);

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_SCHEME_DIALOGS_H_
