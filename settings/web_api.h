// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What the WebView2 settings page can ask for (dev/settings_web/DESIGN.md §5.2), on top of the
// bridge (web_bridge.h) and the ViewModel (settings_view_model.h). Everything that needs the
// window, the disk or the server goes through WebApiHost, so the handlers are tested without a
// window (test/settings/web_api_test.cc). This round (DESIGN §11 steps 1-3): the shell and the
// General page.
//
//   app.init            -> version, language, strings, first page, sidebar, platform, view
//   app.ready           the page has drawn itself: the window may be shown
//   app.setSidebar      {collapsed}            remembered with the window's size
//   app.openUrl         {url}                  only the allowed sites (allowed_url)
//   app.close           closes without saving (= Cancel)
//   config.view         -> view
//   config.set          {path, value} -> {view[, lang, strings]}; checked in C++
//   config.apply        -> {view}; config.ok: the same, then the window closes
//   config.cancel       closes without saving
//   app.searchStrings   -> {"zh-CN": {...}, "zh-TW": {...}, "en-US": {...}}  for the settings search
//   job.cancel          {job}                  a long task started by a page handler (start_job)
//   app.selftest        {report}               only in the hidden self-test (web_host.h)
//   events: config.changed {view}, app.language {lang, strings, view} (another program changed the
//           interface language), app.navigate {page}, app.system {...}, app.active {active},
//           job.progress {job, ...}, job.done {job, ok, result | error}
//
// The pages' own messages and settings are added by one file per page group (web_api_pages.h), so
// the groups are ported side by side without editing this file.

#ifndef CXXIME_SETTINGS_WEB_API_H_
#define CXXIME_SETTINGS_WEB_API_H_

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <json.hpp>

#include <cxxime/config.h>
#include <cxxime/release_file.h>
#include <cxxime/scheme_package.h>

#include "scheme_choices.h"
#include "settings_service.h"
#include "settings_tables.h"
#include "settings_view_model.h"
#include "web_bridge.h"

namespace cxxime {
struct DictionaryManifest;
namespace settings {

class WebApiHost {
public:
    virtual ~WebApiHost() = default;

    // ---- Interface language (data/ui.<code>.json, i18n.h)
    virtual std::string resolve_language(const std::string& setting) = 0;  // "auto" -> a code
    virtual std::string language() = 0;                                    // the code in use
    virtual void load_language(const std::string& code) = 0;
    virtual nlohmann::json strings() = 0;  // {key: text}: English, then the language in use over it
    virtual std::string text(const std::string& key) = 0;  // UTF-8, as tr()
    virtual std::vector<std::pair<std::string, std::string>> languages() = 0;  // {code, own name}

    // ---- Files and the server
    virtual bool read_config(Config& config) = 0;
    // save_user_config() off the window thread; `done` runs on the window thread.
    virtual void save_async(const std::string& user_json, std::function<void(const SaveResult&)> done) = 0;
    // #134: independent of Apply and of the draft, run off the window thread.
    virtual void clear_app_languages_async(std::function<void(bool)> done) { done(false); }
    // #139: the host resolves the installed manifest, helper and native file picker.
    virtual bool input_manifest(DictionaryManifest&, nlohmann::json&) { return false; }
    struct HantDownload {
        update::TranslatorFile archive;
        std::atomic<bool> cancel{false};
        // Window thread. A zero total marks the transition to installation.
        std::function<void(std::uint64_t, std::uint64_t)> progress;
    };
    enum class HantAction { kInstall, kUninstall };
    virtual void change_hant_async(HantAction, const std::wstring&, std::shared_ptr<HantDownload>,
                                   std::function<void(int)> done) { done(-1); }

    // ---- What is on disk for the General page
    virtual std::vector<schemes::Choice> scheme_choices(SchemeKind kind, const std::string& configured) = 0;
    // The aux scheme's data line as {key, args} (args may nest the same form).
    virtual nlohmann::json aux_status(const std::string& scheme) = 0;

    // ---- The window
    virtual nlohmann::json init_info() = 0;  // version, page, sidebar, platform
    virtual void page_ready() = 0;
    virtual void theme_changed(const std::string& settings_theme) = 0;
    virtual void language_changed() = 0;  // the window title
    virtual void set_sidebar_collapsed(bool collapsed) = 0;
    virtual bool open_url(const std::string& url) = 0;
    virtual void close_window() = 0;

    // ---- For the page groups (web_api_pages.h); the defaults are what a test without a window gets.
    // The self-test or test mode (dev_hooks.h): never start or ask zhiyi-server, never open a native
    // dialog, a browser or another window; answer as if the user cancelled, or with test data.
    virtual bool test_mode() { return false; }
    // Runs `task` on the window thread from the window procedure, after the current WebView2 event:
    // results of worker threads come back this way, and modal native UI (file dialogs, the plugin
    // consent) must start this way (a nested message loop inside a WebView2 event is not allowed).
    // Safe to call from any thread.
    virtual void post_to_window(std::function<void()> task) { task(); }
    // The window as an HWND for the native dialogs that stay native (DESIGN §5.3); nullptr in tests.
    virtual void* native_window() { return nullptr; }
    // A file or folder dialog owned by the window (DESIGN §5.2: the page never names a path).
    // `done(true, path)`, or `done(false, {})` when cancelled; on the window thread, after the call
    // returned. Test mode answers ZHIYI_SETTINGS_TEST_PICK without a dialog.
    struct FilePick {
        enum class Kind { kOpen, kSave, kFolder };
        Kind kind = Kind::kOpen;
        std::string title_key;  // ui.*.json key of the dialog's title ("" = the system's)
        // {ui.*.json key of the type's name, patterns}, e.g. {<key of "skin package">, L"*.zip"}
        std::vector<std::pair<std::string, std::wstring>> filters;
        std::wstring file_name;          // kSave: the name offered
        std::wstring default_extension;  // kSave: added when the user types none ("zip")
        bool start_in_downloads = false;
        std::wstring start_folder;  // the folder it opens in ("" = the system's choice)
    };
    virtual void pick_file(const FilePick& request, std::function<void(bool ok, const std::wstring& path)> done) {
        (void)request;
        done(false, {});
    }
    // data/ui.<code>.json over ui.en-US.json, whatever language is in use (the search matches all).
    virtual nlohmann::json strings_for(const std::string& code) {
        (void)code;
        return strings();
    }
};

// A scheme dropdown's items for the page: [{v, key? | name?, imported?, missing?}].
nlohmann::json scheme_choices_json(const std::vector<schemes::Choice>& choices);

// The sites the page may open in the browser (DESIGN §4.4): the project on GitHub, ModelScope, and
// Microsoft's WebView2 page. Only https, no user info, no other host.
bool allowed_url(const std::string& url);

// The pages of the settings window (settings_pages.h kWebPageIds; app.init "ported").
const std::vector<std::string>& ported_pages();

class WebApi {
public:
    WebApi(WebBridge& bridge, WebApiHost& host);

    // Read the files (false: they could not be read; the caller tells the user).
    bool load();
    SettingsDraft& draft() { return draft_; }
    const SettingsDraft& draft() const { return draft_; }

    // {values, enabled, dirty, dirtyAny, options, saving, ...}: every table and view part.
    nlohmann::json view();
    // The window came back to the front (another program may have changed the settings) or the IME
    // asked for a page: the files are read again, page edits kept, and the page told.
    void refresh_from_disk();
    // Issue #62: zhiyi-server switched the language or a method (kSettingsInputStateMessage): the
    // files are read again as above, then the event input.now {language, method} (view.input.now)
    // tells the Languages & input page which panel to show.
    void input_state_changed();
    void navigate(const std::string& page);
    bool saving() const { return saving_; }

    // ---- What a page group file (web_api_pages.h) uses
    WebBridge& bridge() { return bridge_; }
    WebApiHost& host() { return host_; }
    // A message of the page (the type is "<group>.<action>", DESIGN §5.2).
    void on(const std::string& type, WebBridge::Handler handler) { bridge_.on(type, std::move(handler)); }
    std::size_t add_table(SettingsTable table);
    void replace_table(std::size_t index, SettingsTable table) { tables_.at(index) = std::move(table); }
    // A shared Traditional pack can appear while the user is editing unrelated settings.
    std::function<void()> refresh_input_manifest;
    std::function<void(bool)> traditional_changed;
    // Save only the language cycle before elevation, rolling it back on failure.
    void uninstall_hant(std::function<void(int, const std::string&)> done);
    // Sets `path` in the draft through its table, as config.set does (kUnknownPath: no table has it).
    general::SetError set(const std::string& path, const nlohmann::json& value);
    // Adds to each view: view["options"][path] for list items, or a key of the group's own
    // ("skin": {...}). Runs on every view(), so keep it cheap (cache what reads the disk).
    void add_view_part(std::function<void(nlohmann::json& view)> part);
    // Long tasks (DESIGN §5.1 job mode): the handler answers {job: id} at once, then reports with
    // job_progress / job_done on the window thread (host().post_to_window from a worker). `cancel`
    // runs on the window thread when the page asks (job.cancel); the job still ends with job_done.
    std::string start_job(std::function<void()> cancel = {});
    void job_progress(const std::string& job, nlohmann::json data);  // event job.progress {job, ...data}
    void job_done(const std::string& job, nlohmann::json result);    // event job.done {job, ok: true, result}
    void job_failed(const std::string& job, const std::string& code, const std::string& text,
                    nlohmann::json more = nlohmann::json::object());  // {ok: false, error: {code, text, ...more}}
    bool job_running(const std::string& job) const { return jobs_.count(job) != 0; }
    // 2026-12-10: the language packs' import of a file already picked (web_api_data_pages.cc sets it); the
    // Learning page's one "import from file" (web_api_models.cc) hands a language pack package to it. Empty
    // without that group.
    std::function<void(const std::wstring& path, const WebBridge::Reply& reply)> import_packs_from;
    // The Learning page's part of choosing another translation plugin or the built-in translator (web_api_data_pages.cc
    // sets it, web_api_models.cc calls it): `config` keeps no target language that only the one before offered.
    std::function<void(Config& config)> translator_chosen;
    // 高级模型's functions (web_api_uni.cc sets both, web_api_models.cc calls them): `row` (models_util.h) of `config`
    // has just got another model; a plugin was taken away from the draft (`had`: before), the loaded copy and the file.
    std::function<void(Config& config, int row)> own_model_chosen;
    std::function<void(const Config& had)> own_model_gone;

private:
    void register_handlers();
    void apply(const WebBridge::Reply& reply, bool close_after);
    bool load_draft_language();  // true when the window's language changed
    std::string save_error_text(const SaveResult& result);

    WebBridge& bridge_;
    WebApiHost& host_;
    SettingsDraft draft_;
    std::vector<SettingsTable> tables_;
    std::vector<std::function<void(nlohmann::json&)>> view_parts_;
    std::map<std::string, std::function<void()>> jobs_;  // running job -> cancel
    int next_job_ = 1;
    bool saving_ = false;
};

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_WEB_API_H_
