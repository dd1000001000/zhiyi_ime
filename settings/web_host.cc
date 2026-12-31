// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The WebView2 settings window (web_host.h). Every WebView2 call is made on the window thread;
// the save runs on a thread of its own and comes back with a window message (DESIGN §5.1, §12.6).

#include "web_host.h"

#include "cxxime_resource_ids.h"

#include <algorithm>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <wrl.h>

#include <WebView2.h>
#include <WebView2EnvironmentOptions.h>

#include <json.hpp>

#include <cxxime/aux_code.h>
#include <cxxime/control_client.h>
#include <cxxime/data_path.h>
#include <cxxime/dictionary_manifest.h>
#include <cxxime/update.h>
#include <cxxime/utf8_path.h>
#include <cxxime/server_launcher.h>
#include <cxxime/settings_route.h>
#include <cxxime/version.h>

#include "aux_code_data.h"
#include "dev_hooks.h"
#include "i18n.h"
#include "scheme_choices.h"
#include "scheme_manager.h"
#include "settings_pages.h"
#include "settings_service.h"
#include "settings_theme.h"
#include "system_look.h"
#include "web_api.h"
#include "web_bridge.h"
#include "web_file_dialog.h"
#include "window_state.h"

#pragma comment(lib, "WebView2LoaderStatic.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shcore.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "version.lib")

namespace cxxime {
namespace settings {
namespace {

using Microsoft::WRL::Callback;
using Microsoft::WRL::ComPtr;

// A reserved name (RFC 2606): never resolved on the network. https, so ES modules load.
constexpr wchar_t kVirtualHost[] = L"zhiyi-settings.example";
constexpr wchar_t kOrigin[] = L"https://zhiyi-settings.example/";
// DESIGN §3.3: ZHIYI_SETTINGS_BACKDROP=system is Acrylic (DWMSBT_TRANSIENTWINDOW = 3); 4
// (DWMSBT_TABBEDWINDOW, Mica Alt) could be compared. 1 is DWMSBT_NONE. Not the default: Acrylic is
// nearly opaque on Windows 11 26300 (user 2026-12-09, "没有玻璃的那种半透明").
constexpr int kBackdropType = 3;
constexpr int kNoBackdrop = 1;
constexpr DWORD kSystemBackdropTypeAttribute = 38;  // DWMWA_SYSTEMBACKDROP_TYPE
constexpr DWORD kCaptionTextColorAttribute = 36;    // DWMWA_TEXT_COLOR (Windows 11)
constexpr DWORD kDwmColorDefault = 0xFFFFFFFF;      // DWMWA_COLOR_DEFAULT
constexpr DWORD kWindows11Build = 22000;
constexpr DWORD kCornerPreferenceAttribute = 33;  // DWMWA_WINDOW_CORNER_PREFERENCE (Windows 11)
constexpr int kCornerDefault = 0;                 // DWMWCP_DEFAULT
constexpr int kCornerRound = 2;                   // DWMWCP_ROUND
// The title of an inactive window, as Windows 11 draws it (the frame is told it is active, so the
// system backdrop stays: see WM_NCACTIVATE).
constexpr COLORREF kInactiveCaptionLight = RGB(0x8C, 0x8C, 0x8C);
constexpr COLORREF kInactiveCaptionDark = RGB(0x7A, 0x7A, 0x7A);
// SetWindowCompositionAttribute, not in the SDK: the default look (blur) and
// ZHIYI_SETTINGS_BACKDROP=accent (dev_hooks.h).
constexpr int kAccentDisabled = 0;
// ACCENT_ENABLE_BLURBEHIND: plain blur, no tint, noise or luminosity layer, no lag while moving. The
// default (user 2026-12-09, as the candidate window: dev/candidate_glass/NOTES.md §3): the page
// draws the tint itself (settings/web/style.css, light 70%, dark 75%).
constexpr int kAccentBlurBehind = 3;
constexpr int kAccentAcrylicBlurBehind = 4;  // ACCENT_ENABLE_ACRYLICBLURBEHIND
// The acrylic accent's own tint (0xAABBGGRR), ZHIYI_SETTINGS_BACKDROP=accent only: close to the
// system Acrylic's.
constexpr DWORD kAccentTintLight = 0xB8F3F3F3;
constexpr DWORD kAccentTintDark = 0xC0202020;
// The opaque look's window color (DESIGN §7.2): light #F3F3F3, dark #202020.
constexpr COLORREF kOpaqueLight = RGB(0xF3, 0xF3, 0xF3);
constexpr COLORREF kOpaqueDark = RGB(0x20, 0x20, 0x20);

constexpr UINT kSaveDoneMessage = WM_APP + 1;     // lparam: SaveResult*
constexpr UINT kCloseMessage = WM_APP + 2;        // close after the current WebView2 event
constexpr UINT kRunMessage = WM_APP + 4;           // lparam: std::function<void()>* (post_to_window)
constexpr UINT_PTR kShowTimer = 1;
constexpr UINT kShowTimeoutMs = 1500;  // shown even if the page has not drawn by then (DESIGN §3.1)
constexpr UINT_PTR kSelftestTimer = 2;
constexpr UINT kSelftestTimeoutMs = 30000;

// DESIGN §4.5 (user 2026-12-09): Microsoft's official page only; a ModelScope copy is added once
// someone asks for it and it is uploaded.
constexpr wchar_t kRuntimeDownloadUrl[] = L"https://developer.microsoft.com/microsoft-edge/webview2/";

std::wstring wide(const std::string& text) {
    if (text.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), length);
    return out;
}

std::string narrow(const std::wstring& text) {
    if (text.empty()) return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
                                           nullptr, nullptr);
    std::string out(static_cast<std::size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), length, nullptr,
                        nullptr);
    return out;
}

// A string WebView2 allocated, freed when it goes.
struct CoString {
    LPWSTR text = nullptr;
    ~CoString() { CoTaskMemFree(text); }
    std::wstring str() const { return text ? std::wstring(text) : std::wstring(); }
};

bool starts_with(const std::wstring& text, const wchar_t* prefix) {
    return text.compare(0, std::wcslen(prefix), prefix) == 0;
}

std::wstring exe_folder() {
    wchar_t path[MAX_PATH * 2] = {};
    const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH * 2);
    if (length == 0 || length >= MAX_PATH * 2) return {};
    std::wstring folder(path, length);
    const std::size_t slash = folder.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : folder.substr(0, slash);
}

bool file_exists(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

// <exe folder>\settings-web (installed and copied there after each build). A development build
// (CXXIME_PRODUCTION_BUILD off) also takes ZHIYI_SETTINGS_WEB_DIR, then the source folder.
std::wstring web_folder() {
#ifdef CXXIME_SETTINGS_WEB_SOURCE_DIR
    wchar_t override_dir[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"ZHIYI_SETTINGS_WEB_DIR", override_dir, MAX_PATH) > 0 &&
        file_exists(std::wstring(override_dir) + L"\\index.html")) {
        return override_dir;
    }
#endif
    const std::wstring installed = exe_folder() + L"\\settings-web";
    if (file_exists(installed + L"\\index.html")) return installed;
#ifdef CXXIME_SETTINGS_WEB_SOURCE_DIR
    std::wstring source = wide(CXXIME_SETTINGS_WEB_SOURCE_DIR);
    std::replace(source.begin(), source.end(), L'/', L'\\');
    if (file_exists(source + L"\\index.html")) return source;
#endif
    return installed;
}

nlohmann::json read_json_file(const std::string& path) {
    std::ifstream file(wide(path), std::ios::binary);
    if (!file) return nlohmann::json::object();
    std::stringstream buffer;
    buffer << file.rdbuf();
    nlohmann::json parsed = nlohmann::json::parse(buffer.str(), nullptr, false);
    return parsed.is_object() ? parsed : nlohmann::json::object();
}

std::string utf8_of(const wchar_t* text) {
    return narrow(text ? std::wstring(text) : std::wstring());
}

std::wstring fill_in(std::wstring text, const std::wstring& value) {
    const std::size_t mark = text.find(L"{0}");
    if (mark != std::wstring::npos) text.replace(mark, 3, value);
    return text;
}

std::wstring hresult_text(HRESULT hr) {
    wchar_t text[16] = {};
    swprintf_s(text, L"0x%08X", static_cast<unsigned>(hr));
    return text;
}

HRESULT CALLBACK runtime_dialog_callback(HWND, UINT notification, WPARAM, LPARAM lparam, LONG_PTR) {
    if (notification == TDN_HYPERLINK_CLICKED && lparam &&
        std::wcscmp(reinterpret_cast<const wchar_t*>(lparam), kRuntimeDownloadUrl) == 0) {
        ShellExecuteW(nullptr, L"open", kRuntimeDownloadUrl, nullptr, nullptr, SW_SHOWNORMAL);
    }
    return S_OK;
}

enum class RuntimeProblem {
    kMissing,    // not installed, or too old
    kNotStarted  // installed, but it did not start: installing it again would not help
};

// DESIGN §4.5: the window has no WebView2 to show its page with; the IME itself is not affected.
// A task dialog, as the update reminder, with a link to Microsoft's page when the runtime is missing.
void show_runtime_problem(RuntimeProblem problem, HRESULT hr) {
    const bool missing = problem == RuntimeProblem::kMissing;
    std::wstring content = tr(missing ? "web.runtime_text" : "web.runtime_not_started");
    if (FAILED(hr)) content += L"\n\n" + fill_in(tr("web.runtime_error"), hresult_text(hr));
    const std::wstring footer =
        L"<a href=\"" + std::wstring(kRuntimeDownloadUrl) + L"\">" + tr("web.runtime_link") + L"</a>";
    TASKDIALOGCONFIG config = {sizeof(config)};
    config.dwFlags = TDF_ENABLE_HYPERLINKS | TDF_ALLOW_DIALOG_CANCELLATION;
    config.dwCommonButtons = TDCBF_CLOSE_BUTTON;
    config.pszWindowTitle = tr("window.title");
    config.pszMainIcon = TD_ERROR_ICON;
    config.pszMainInstruction = tr("web.runtime_title");
    config.pszContent = content.c_str();
    if (missing) config.pszFooter = footer.c_str();
    config.pfCallback = runtime_dialog_callback;
    TaskDialogIndirect(&config, nullptr, nullptr, nullptr);
}

// Issue #133: the IME's server, and so this window, may have been started from another program, with
// that program's environment. Its WEBVIEW2_* variables would take the place of what create_webview()
// asks for: with its data folder (WEBVIEW2_USER_DATA_FOLDER) the browser does not start while that
// program runs.
void forget_inherited_webview_settings() {
    constexpr std::wstring_view kPrefix = L"WEBVIEW2_";
    std::vector<std::wstring> names;
    wchar_t* const block = GetEnvironmentStringsW();
    if (!block) return;
    for (const wchar_t* entry = block; *entry; entry += std::wcslen(entry) + 1) {
        const std::wstring_view line(entry);
        if (_wcsnicmp(entry, kPrefix.data(), kPrefix.size()) == 0) names.emplace_back(line.substr(0, line.find(L'=')));
    }
    FreeEnvironmentStringsW(block);
    for (const std::wstring& name : names) SetEnvironmentVariableW(name.c_str(), nullptr);
}

struct AccentPolicy {
    int state;
    DWORD flags;
    DWORD gradient_color;  // 0xAABBGGRR
    DWORD animation_id;
};
struct CompositionAttributeData {
    DWORD attribute;  // 19 = WCA_ACCENT_POLICY
    PVOID data;
    SIZE_T size;
};
using SetWindowCompositionAttributeFn = BOOL(WINAPI*)(HWND, CompositionAttributeData*);

SetWindowCompositionAttributeFn composition_attribute_function() {
    static const auto function = reinterpret_cast<SetWindowCompositionAttributeFn>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute"));
    return function;
}

void set_accent(HWND window, int state, DWORD tint) {
    const SetWindowCompositionAttributeFn set_attribute = composition_attribute_function();
    if (!set_attribute) return;
    // AccentFlags 2 only for the acrylic (its tint): with the plain blur it puts a ~95% black layer
    // under the blur on Windows 11 26300, an opaque grey slab (dev/candidate_glass/NOTES.md §3;
    // measured on the settings window 2026-12-09: the same grey over black and white backdrops).
    AccentPolicy policy = {state, state == kAccentAcrylicBlurBehind ? 2u : 0u, tint, 0};
    CompositionAttributeData data = {19, &policy, sizeof(policy)};
    set_attribute(window, &data);
}

UINT navigate_message() {
    static const UINT message = RegisterWindowMessageW(kSettingsNavigateMessage);
    return message;
}

// Issue #62: zhiyi-server switched the language or a method (settings_route.h).
UINT input_state_message() {
    static const UINT message = RegisterWindowMessageW(kSettingsInputStateMessage);
    return message;
}

class WebSettingsWindow final : public WebApiHost {
public:
    WebSettingsWindow(HINSTANCE instance, const WebRunOptions& options)
        : instance_(instance),
          options_(options),
          selftest_(!options.selftest_output.empty()),
          test_mode_(!selftest_ && dev_hooks().test_mode),
          bridge_([this](const std::string& json) { post_to_page(json); }),
          api_(bridge_, *this) {}

    int run();

    // ---- WebApiHost
    std::string resolve_language(const std::string& setting) override { return resolve_ui_language(setting); }
    std::string language() override { return language_; }
    void load_language(const std::string& code) override;
    nlohmann::json strings() override { return strings_; }
    std::string text(const std::string& key) override { return utf8_of(tr(key.c_str())); }
    std::vector<std::pair<std::string, std::string>> languages() override;
    bool read_config(Config& config) override { return read_config_files(config, &failed_path_); }
    void save_async(const std::string& user_json, std::function<void(const SaveResult&)> done) override;
    void clear_app_languages_async(std::function<void(bool)> done) override;
    bool input_manifest(DictionaryManifest& manifest, nlohmann::json& lock) override;
    void change_hant_async(HantAction action, const std::wstring& archive, std::shared_ptr<HantDownload> download,
                           std::function<void(int)> done) override;
    std::vector<schemes::Choice> scheme_choices(SchemeKind kind, const std::string& configured) override {
        return schemes::list_choices(kind, configured, user_data_path("schemes"), chinese());
    }
    nlohmann::json aux_status(const std::string& scheme) override;
    nlohmann::json init_info() override;
    void page_ready() override { show_now(); }
    void theme_changed(const std::string&) override { apply_look(); }
    void language_changed() override {
        if (hwnd_) SetWindowTextW(hwnd_, tr("window.title"));
    }
    void set_sidebar_collapsed(bool collapsed) override { state_.sidebar_collapsed = collapsed; }
    bool open_url(const std::string& url) override;
    void close_window() override {
        if (hwnd_) PostMessageW(hwnd_, kCloseMessage, 0, 0);
    }
    bool test_mode() override { return selftest_ || test_mode_; }
    void post_to_window(std::function<void()> task) override;
    void* native_window() override { return hwnd_; }
    void pick_file(const FilePick& request, std::function<void(bool, const std::wstring&)> done) override;
    nlohmann::json strings_for(const std::string& code) override;

private:
    static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
    LRESULT handle(UINT message, WPARAM wparam, LPARAM lparam);
    bool create_window();
    void place_window();
    void create_webview();
    void on_controller(ICoreWebView2Controller* controller);
    bool configure_webview();
    void fail_startup(HRESULT hr, RuntimeProblem problem = RuntimeProblem::kNotStarted);
    void resize_webview();
    void remember_normal_rect();
    void apply_look();
    void set_caption_active(bool active);
    nlohmann::json platform();
    void show_now();
    void post_to_page(const std::string& json);
    std::wstring start_url();
    bool dark_now() const;
    bool chinese() const { return language_.rfind("en", 0) != 0; }
    void write_selftest(const std::string& report);

    HINSTANCE instance_;
    WebRunOptions options_;
    bool selftest_;
    bool test_mode_;  // dev_hooks.h: driven by dev/settings_web/cdp.py, sandboxed
    HWND hwnd_ = nullptr;
    ComPtr<ICoreWebView2Environment> environment_;
    ComPtr<ICoreWebView2Controller> controller_;
    ComPtr<ICoreWebView2> webview_;
    WebBridge bridge_;
    WebApi api_;
    WindowState state_;
    RECT normal_rect_ = {};
    std::string language_;
    nlohmann::json strings_ = nlohmann::json::object();
    std::string failed_path_;
    bool backdrop_ = false;  // translucent: the page is drawn over the backdrop
    BackdropMode backdrop_method_ = BackdropMode::kOpaque;  // what apply_look() chose
    bool active_ = false;    // the window really is the active one (WM_NCACTIVATE is told otherwise)
    bool moving_ = false;    // between WM_ENTERSIZEMOVE and WM_EXITSIZEMOVE
    bool shown_ = false;
    // place_window() is moving the hidden window to its remembered screen: the size there is
    // already right for that screen's DPI, so WM_DPICHANGED must not scale it again.
    bool placing_ = false;
    bool selftest_written_ = false;
    int process_failures_ = 0;
    int exit_code_ = 0;
    std::function<void(const SaveResult&)> save_done_;
};

WebSettingsWindow* g_window = nullptr;

void WebSettingsWindow::load_language(const std::string& code) {
    load_ui_strings(code);
    language_ = code;
    // English first, the language over it (missing keys fall back as tr() does).
    strings_ = read_json_file(data_path("ui.en-US.json"));
    if (code != kFallbackUiLanguage) {
        // Kept in a variable: items() of a temporary would dangle in the loop.
        const nlohmann::json language = read_json_file(data_path(("ui." + code + ".json").c_str()));
        for (const auto& [key, value] : language.items()) {
            if (value.is_string()) strings_[key] = value;
        }
    }
}

std::vector<std::pair<std::string, std::string>> WebSettingsWindow::languages() {
    std::vector<std::pair<std::string, std::string>> out;
    for (const UiLanguage& language : available_ui_languages()) out.emplace_back(language.code, narrow(language.name));
    return out;
}

nlohmann::json WebSettingsWindow::strings_for(const std::string& code) {
    nlohmann::json out = read_json_file(data_path("ui.en-US.json"));
    if (code != kFallbackUiLanguage) {
        const nlohmann::json language = read_json_file(data_path(("ui." + code + ".json").c_str()));
        for (const auto& [key, value] : language.items()) {
            if (value.is_string()) out[key] = value;
        }
    }
    return out;
}

void post_window_task(HWND window, std::function<void()> task) {
    if (!task) return;
    auto* heap = new std::function<void()>(std::move(task));
    if (!window || !PostMessageW(window, kRunMessage, 0, reinterpret_cast<LPARAM>(heap))) delete heap;
}

void WebSettingsWindow::post_to_window(std::function<void()> task) {
    post_window_task(hwnd_, std::move(task));
}

void WebSettingsWindow::clear_app_languages_async(std::function<void(bool)> done) {
    if (test_mode()) return done(false);
    std::thread([window = hwnd_, done = std::move(done)] {
        const bool ok = start_server_and_wait() && clear_app_languages();
        post_window_task(window, [done, ok] { done(ok); });
    }).detach();
}

bool WebSettingsWindow::input_manifest(DictionaryManifest& manifest, nlohmann::json& lock) {
    if (test_mode() || !load_dictionary_manifest(dictionary_manifest_default_path(), manifest)) return false;
    const auto folder = exe_folder();
    if (!manifest.hant_content_id.empty() && !folder.empty() &&
        file_exists(folder + L"\\zhiyi-installer-helper.exe")) {
        std::string contents;
        const auto lock_path = folder + L"\\data\\hant-pack.lock.json";
        if (read_text_file_utf8(utf8_of(lock_path.c_str()), &contents, 64 * 1024)) {
            lock = nlohmann::json::parse(contents, nullptr, false);
        }
    }
    return true;
}

// Called only after confirmation. The helper validates the registered install and its own lock.
int run_hant_helper(HWND owner, WebApiHost::HantAction action, const std::wstring& archive) {
    const auto folder = exe_folder();
    const auto helper = folder + L"\\zhiyi-installer-helper.exe";
    if (folder.empty() || !file_exists(helper)) return 10;
    const bool remove = action == WebApiHost::HantAction::kUninstall;
    std::wstring args = remove ? L"--uninstall-hant" : L"--install-hant";
    if (!archive.empty()) {
        if (remove) return 10;
        // Only the native picker or our download supplies this path.
        if (!std::filesystem::path(archive).is_absolute() || archive.find(L'"') != std::wstring::npos ||
            !file_exists(archive) ||
            archive.size() < 5 || _wcsicmp(archive.c_str() + archive.size() - 4, L".zip") != 0) return 12;
        args += L" \"" + archive + L"\"";
    }
    SHELLEXECUTEINFOW launch = {};
    launch.cbSize = sizeof(launch);
    launch.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    launch.hwnd = owner;
    launch.lpVerb = L"runas";
    launch.lpFile = helper.c_str();
    launch.lpDirectory = folder.c_str();
    launch.lpParameters = args.c_str();
    launch.nShow = SW_HIDE;
    if (!ShellExecuteExW(&launch)) {
        const DWORD error = GetLastError();
        return error == ERROR_CANCELLED || error == ERROR_TIMEOUT ? -2 : -1;
    }
    if (!launch.hProcess) return -1;
    DWORD code = 0;
    const bool ended = WaitForSingleObject(launch.hProcess, INFINITE) == WAIT_OBJECT_0 &&
                       GetExitCodeProcess(launch.hProcess, &code);
    CloseHandle(launch.hProcess);
    return ended ? static_cast<int>(code) : -1;
}

// Download without elevation. The installer copies the ZIP into protected staging and
// independently checks it against the lock of the registered version before publishing.
int download_hant(HWND window, const std::shared_ptr<WebApiHost::HantDownload>& request) try {
    namespace fs = std::filesystem;
    // The validated name includes the pack content ID. A later attempt reuses
    // the verified ZIP, or the downloader resumes the adjacent .part file.
    const auto& archive = request->archive;
    const fs::path folder = wide(default_local_data_dir() + "updates");
    if (!folder.is_absolute()) return 14;
    fs::create_directories(folder);
    const auto path = folder / archive.file;
    std::uint64_t last = 0;
    auto progress = [window, request, &last](std::uint64_t done, std::uint64_t total) {
        if (done && done != total && done / 1000000 == last / 1000000) return;
        last = done;
        post_window_task(window, [request, done, total] { request->progress(done, total); });
    };
    std::error_code ec;
    std::string hash;
    if (fs::file_size(path, ec) != archive.size || ec ||
        !update::sha256_file(path.wstring(), &hash) || hash != archive.sha256) {
        const auto status = update::download_translator_file(archive, path.wstring(), progress, &request->cancel);
        if (request->cancel || status == update::Status::kCancelled) return -2;
        if (status != update::Status::kOk) return status == update::Status::kDisk ? 14 : 13;
    }
    post_window_task(window, [request] { request->progress(0, 0); });
    if (request->cancel || !IsWindow(window)) return -2;
    const int code = run_hant_helper(window, WebApiHost::HantAction::kInstall, path.wstring());
    if (code == 0 || code == 12) fs::remove(path, ec);
    return code == -2 ? 16 : code;  // UAC declined, distinct from cancelling the download
} catch (...) {
    return 14;
}

void WebSettingsWindow::change_hant_async(HantAction action, const std::wstring& archive,
                                          std::shared_ptr<HantDownload> download, std::function<void(int)> done) {
    if (test_mode() || (action == HantAction::kUninstall && download)) return done(-1);
    std::thread([window = hwnd_, action, archive, download = std::move(download), done = std::move(done)] {
        const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        const int code = FAILED(init) ? -1 : download ? download_hant(window, download) : run_hant_helper(window, action, archive);
        if (SUCCEEDED(init)) CoUninitialize();
        post_window_task(window, [done, code] { done(code); });
    }).detach();
}

void WebSettingsWindow::pick_file(const FilePick& request, std::function<void(bool, const std::wstring&)> done) {
    post_to_window([this, request, done = std::move(done)] {
        if (selftest_ || test_mode_) {
            // Never a dialog nobody can answer (a hidden desktop): ZHIYI_SETTINGS_TEST_PICK, else cancel.
            const std::wstring& path = dev_hooks().pick_path;
            done(!selftest_ && !path.empty(), selftest_ ? std::wstring() : path);
            return;
        }
        FileDialogRequest dialog;
        dialog.kind = request.kind == FilePick::Kind::kSave     ? FileDialogRequest::Kind::kSave
                      : request.kind == FilePick::Kind::kFolder ? FileDialogRequest::Kind::kFolder
                                                                : FileDialogRequest::Kind::kOpen;
        if (!request.title_key.empty()) dialog.title = tr(request.title_key.c_str());
        for (const auto& filter : request.filters) dialog.filters.emplace_back(tr(filter.first.c_str()), filter.second);
        dialog.file_name = request.file_name;
        dialog.default_extension = request.default_extension;
        dialog.start_in_downloads = request.start_in_downloads;
        dialog.start_folder = request.start_folder;
        std::wstring path;
        const bool ok = run_file_dialog(hwnd_, dialog, &path);
        done(ok, ok ? path : std::wstring());
    });
}

void WebSettingsWindow::save_async(const std::string& user_json, std::function<void(const SaveResult&)> done) {
    if (selftest_) {  // the self-test never writes the settings
        SaveResult result;
        result.error_key = "error.save";
        done(result);
        return;
    }
    if (test_mode_) {
        // Never the real zhiyi-server (its pipe is the user's): the sandbox's user file directly.
        SaveResult result;
        std::ofstream file(wide(user_data_path("default.json")), std::ios::binary | std::ios::trunc);
        file << user_json;
        result.ok = static_cast<bool>(file);
        if (!result.ok) result.error_key = "error.save";
        done(result);
        return;
    }
    save_done_ = std::move(done);
    const HWND window = hwnd_;
    std::thread([window, user_json] {
        auto* result = new SaveResult(save_user_config(user_json));
        if (!PostMessageW(window, kSaveDoneMessage, 0, reinterpret_cast<LPARAM>(result))) delete result;
    }).detach();
}

// The aux scheme's data line, as the Win32 page shows it (EditorApp::show_aux_scheme_status).
nlohmann::json WebSettingsWindow::aux_status(const std::string& scheme) {
    AuxScheme parsed = AuxScheme::kComponents;
    const bool known = parse_aux_scheme(scheme, &parsed);
    const scheme_manager::Entry entry = scheme_manager::find_entry(
        SchemeKind::kAuxCode,
        aux_data::uses_builtin_data(scheme) && !known ? scheme_manager::default_ref(SchemeKind::kAuxCode) : scheme,
        scheme_manager::default_places(), chinese());
    aux_data::PackState pack;
    pack.present = !(entry.state == scheme_manager::State::kFailed && entry.error == "scheme.err_not_found") &&
                   entry.state != scheme_manager::State::kNoData;
    pack.failed = entry.state == scheme_manager::State::kFailed;
    pack.changed = entry.state == scheme_manager::State::kChanged;
    pack.error = entry.error;
    const aux_data::StatusLine line = aux_data::status_line(scheme, pack);
    const auto error_json = [](const std::string& error) {
        const std::size_t colon = error.find(':');
        nlohmann::json args = nlohmann::json::array();
        if (colon != std::string::npos && colon + 2 <= error.size()) args.push_back(error.substr(colon + 2));
        return nlohmann::json{{"key", error.substr(0, colon)}, {"args", args}};
    };
    nlohmann::json inner;
    switch (line.kind) {
    case aux_data::LineKind::kBuiltinReady:
        inner = {{"key", "scheme.data_builtin_ready"}};
        break;
    case aux_data::LineKind::kBuiltinMissing:
        inner = {{"key", "scheme.data_builtin_missing"}};
        break;
    case aux_data::LineKind::kBuiltinFailed:
        inner = {{"key", "scheme.data_builtin_failed"}, {"args", {error_json(line.error)}}};
        break;
    case aux_data::LineKind::kUserReady:
        inner = {{"key", "scheme.data_user_ready"}};
        break;
    case aux_data::LineKind::kUserMissing:
        inner = {{"key", "scheme.data_user_missing"}};
        break;
    case aux_data::LineKind::kImportedReady:
        inner = {{"key", "scheme.data_imported_ready"}};
        break;
    case aux_data::LineKind::kImportedChanged:
        inner = {{"key", "scheme.changed"}};
        break;
    case aux_data::LineKind::kImportedFailed:
        inner = {{"key", "scheme.data_imported_failed"}, {"args", {error_json(line.error)}}};
        break;
    case aux_data::LineKind::kImportedMissing:
        inner = {{"key", "scheme.data_imported_missing"}};
        break;
    }
    return {{"key", "scheme.data_line"}, {"args", {inner}}};
}

nlohmann::json WebSettingsWindow::platform() {
    return {
        {"backdrop", backdrop_},
        {"backdropMode", backdrop_mode_name(backdrop_method_)},
        {"testMode", test_mode_},
        {"transparency", system_transparency_enabled()},
        {"remoteSession", system_remote_session()},
        {"batterySaver", system_battery_saver()},
        {"highContrast", system_high_contrast()},
        {"systemDark", system_prefers_dark()},
        {"build", static_cast<unsigned>(windows_build())},
    };
}

nlohmann::json WebSettingsWindow::init_info() {
    return {
        {"version", CXXIME_VERSION_STRING},
        {"page", web_page_id(options_.initial_page)},
        {"sidebar", state_.sidebar_collapsed ? "collapsed" : "expanded"},
        {"platform", platform()},
        {"selftest", selftest_},
    };
}

bool WebSettingsWindow::open_url(const std::string& url) {
    if (!allowed_url(url) || selftest_) return false;  // web_api.cc checked it too
    if (test_mode_) return true;  // no browser from a test (it would open on the user's screen)
    const HINSTANCE result = ShellExecuteW(hwnd_, L"open", wide(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(result) > 32;
}

bool WebSettingsWindow::dark_now() const {
    return settings_theme_is_dark(stored_settings_theme(api_.draft().draft().settings_theme), system_prefers_dark());
}

void WebSettingsWindow::apply_look() {
    if (!hwnd_) return;
    const bool dark = dark_now();
    set_title_bar_dark(hwnd_, dark);
    // DESIGN §3.3: the glass only on Windows 11, with transparency effects on, no high contrast, no
    // Remote Desktop and no battery saver; everything else is opaque (user 2026-12-09: Windows 10
    // opaque only). ZHIYI_SETTINGS_BACKDROP (dev_hooks.h) picks how: blur (the default), system,
    // accent or opaque.
    const bool wanted = !selftest_ && windows_build() >= kWindows11Build && system_transparency_enabled() &&
                        !system_high_contrast() && !system_remote_session() && !system_battery_saver();
    const BackdropMode mode = dev_hooks().backdrop;
    backdrop_method_ = BackdropMode::kOpaque;
    if (wanted && mode == BackdropMode::kBlur && composition_attribute_function()) {
        backdrop_method_ = BackdropMode::kBlur;
    } else if (wanted && mode == BackdropMode::kSystem && system_backdrop_supported()) {
        backdrop_method_ = BackdropMode::kSystem;
    } else if (wanted && mode == BackdropMode::kAccent && composition_attribute_function()) {
        backdrop_method_ = BackdropMode::kAccent;
    }
    backdrop_ = backdrop_method_ != BackdropMode::kOpaque;
    // System: the frame over the whole client area, the backdrop shows where the page is
    // transparent. Blur and accent: the accent is under the client area itself (a normal framed
    // window, no window region: DWM keeps the rounded corners, the border and the shadow).
    const MARGINS margins =
        backdrop_method_ == BackdropMode::kSystem ? MARGINS{-1, -1, -1, -1} : MARGINS{0, 0, 0, 0};
    DwmExtendFrameIntoClientArea(hwnd_, &margins);
    if (system_backdrop_supported()) {
        const int type = backdrop_method_ == BackdropMode::kSystem ? kBackdropType : kNoBackdrop;
        DwmSetWindowAttribute(hwnd_, kSystemBackdropTypeAttribute, &type, sizeof(type));
    }
    if (windows_build() >= kWindows11Build) {
        const int corner = backdrop_method_ == BackdropMode::kOpaque ? kCornerDefault : kCornerRound;
        DwmSetWindowAttribute(hwnd_, kCornerPreferenceAttribute, &corner, sizeof(corner));
    }
    if (backdrop_method_ == BackdropMode::kBlur) {
        // No gradient: the page's --window-bg is the tint. Stays the same whether the window is
        // active or not (no WM_NCACTIVATE trick needed).
        set_accent(hwnd_, kAccentBlurBehind, 0);
    } else if (backdrop_method_ == BackdropMode::kAccent) {
        // Acrylic lags behind the mouse while the window is dragged or sized (a known trait of this
        // call): plain blur meanwhile (WM_ENTERSIZEMOVE / WM_EXITSIZEMOVE).
        set_accent(hwnd_, moving_ ? kAccentBlurBehind : kAccentAcrylicBlurBehind,
                   dark ? kAccentTintDark : kAccentTintLight);
    } else if (composition_attribute_function()) {
        set_accent(hwnd_, kAccentDisabled, 0);
    }
    set_caption_active(active_);
    ComPtr<ICoreWebView2Controller2> controller2;
    if (controller_ && SUCCEEDED(controller_.As(&controller2))) {
        const COLORREF opaque = dark ? kOpaqueDark : kOpaqueLight;
        COREWEBVIEW2_COLOR color = {0, 0, 0, 0};  // transparent: the backdrop shows through the page
        if (!backdrop_) color = {255, GetRValue(opaque), GetGValue(opaque), GetBValue(opaque)};
        controller2->put_DefaultBackgroundColor(color);
    }
    InvalidateRect(hwnd_, nullptr, TRUE);
}

// The system backdrop of an inactive window turns solid (user 2026-12-09: keep it translucent):
// WM_NCACTIVATE tells the frame it is always active, and the title's colour is set by hand to the
// inactive grey instead (the caption buttons keep the active look). Only for the system backdrop:
// the accent stays as it is whatever the activation.
void WebSettingsWindow::set_caption_active(bool active) {
    if (!hwnd_ || windows_build() < kWindows11Build) return;
    DWORD color = kDwmColorDefault;
    if (!active && backdrop_method_ == BackdropMode::kSystem) {
        color = dark_now() ? kInactiveCaptionDark : kInactiveCaptionLight;
    }
    DwmSetWindowAttribute(hwnd_, kCaptionTextColorAttribute, &color, sizeof(color));
}

namespace {

// Brings the window forward. Windows refuses when the right to come forward was lost (the user
// clicked or typed elsewhere while settings started): flash the taskbar button then, rather than
// stay behind without a sign. Not in test mode: the user works elsewhere while a test drives it.
void come_forward(HWND hwnd, bool flash_if_refused) {
    if (SetForegroundWindow(hwnd) && GetForegroundWindow() == hwnd) return;
    if (!flash_if_refused) return;
    FLASHWINFO flash = {sizeof(flash)};
    flash.hwnd = hwnd;
    flash.dwFlags = FLASHW_TRAY | FLASHW_TIMERNOFG;  // until the user brings it forward
    FlashWindowEx(&flash);
}

}  // namespace

void WebSettingsWindow::show_now() {
    if (shown_ || selftest_ || !hwnd_) return;
    shown_ = true;
    KillTimer(hwnd_, kShowTimer);
    ShowWindow(hwnd_, state_.maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL);
    // Started by the server for a menu click: the IME passed it the right to come forward.
    come_forward(hwnd_, !test_mode_);
    if (controller_) controller_->put_IsVisible(TRUE);
}

void WebSettingsWindow::post_to_page(const std::string& json) {
    if (webview_) webview_->PostWebMessageAsJson(wide(json).c_str());
}

std::wstring WebSettingsWindow::start_url() {
    // boot.js sets the look from these before the first paint (no inline script: CSP).
    std::wstring url = std::wstring(kOrigin) + L"index.html?theme=" +
                       wide(stored_settings_theme(api_.draft().draft().settings_theme)) +
                       L"&sidebar=" + (state_.sidebar_collapsed ? L"collapsed" : L"expanded") +
                       L"&lang=" + wide(language_);
    if (!backdrop_) url += L"&opaque=1";
    if (selftest_) url += L"&selftest=1";
    return url;
}

void WebSettingsWindow::write_selftest(const std::string& report) {
    if (selftest_written_) return;
    selftest_written_ = true;
    const std::wstring& output = options_.selftest_output;  // a wide path (issue #55)
    std::ofstream file(output, std::ios::binary | std::ios::trunc);
    file << report << '\n';
}

bool WebSettingsWindow::create_window() {
    const wchar_t* class_name = selftest_ ? kWebSelftestWindowClass : kSettingsWindowClass;
    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = window_proc;
    wc.hInstance = instance_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    // The Zhiyi icon in both sizes: resource 1 is not an icon
    // here, so the title bar showed the generic program icon (user 2026-12-09).
    wc.hIcon = reinterpret_cast<HICON>(
        LoadImageW(instance_, MAKEINTRESOURCEW(IDI_CXXIME), IMAGE_ICON,
                   GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_SHARED));
    wc.hIconSm = reinterpret_cast<HICON>(
        LoadImageW(instance_, MAKEINTRESOURCEW(IDI_CXXIME), IMAGE_ICON,
                   GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    wc.lpszClassName = class_name;
    RegisterClassExW(&wc);
    // Hidden until the page has drawn itself (DESIGN §3.1); the self-test's window never shows, is
    // off the screens and has no taskbar button.
    const DWORD ex_style = selftest_ ? (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE) : 0;
    hwnd_ = CreateWindowExW(ex_style, class_name, kSettingsWindowTitle, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                            selftest_ ? -32000 : CW_USEDEFAULT, selftest_ ? -32000 : CW_USEDEFAULT, 960, 680,
                            nullptr, nullptr, instance_, nullptr);
    if (!hwnd_) return false;
    SetWindowTextW(hwnd_, tr("window.title"));
    if (!selftest_) place_window();
    apply_look();
    return true;
}

// The remembered rectangle when it is still on a screen (scaled if that screen's DPI changed),
// else 960 x 680 DIP in the middle of the primary screen's work area.
void WebSettingsWindow::place_window() {
    if (state_.has_rect) {
        RECT rect = {state_.left, state_.top, state_.left + state_.width, state_.top + state_.height};
        if (HMONITOR monitor = MonitorFromRect(&rect, MONITOR_DEFAULTTONULL)) {
            UINT dpi_x = 96, dpi_y = 96;
            GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y);
            const int width = MulDiv(state_.width, static_cast<int>(dpi_x), state_.dpi);
            const int height = MulDiv(state_.height, static_cast<int>(dpi_x), state_.dpi);
            // Created on the primary screen: moving it to a screen of another DPI sends WM_DPICHANGED,
            // whose suggested size would scale it a second time (120 -> 96 DPI: 0.8x on each start).
            placing_ = true;
            SetWindowPos(hwnd_, nullptr, state_.left, state_.top, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
            placing_ = false;
            remember_normal_rect();
            return;
        }
        state_.maximized = false;  // the screen it was maximized on is gone
    }
    const HMONITOR monitor = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info = {sizeof(info)};
    GetMonitorInfoW(monitor, &info);
    UINT dpi_x = 96, dpi_y = 96;
    GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y);
    const RECT& work = info.rcWork;
    const int width = (std::min)(MulDiv(kDefaultWindowWidthDip, static_cast<int>(dpi_x), 96),
                                 static_cast<int>(work.right - work.left));
    const int height = (std::min)(MulDiv(kDefaultWindowHeightDip, static_cast<int>(dpi_x), 96),
                                  static_cast<int>(work.bottom - work.top));
    SetWindowPos(hwnd_, nullptr, work.left + (work.right - work.left - width) / 2,
                 work.top + (work.bottom - work.top - height) / 2, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
    remember_normal_rect();
}

void WebSettingsWindow::remember_normal_rect() {
    if (hwnd_ && !IsZoomed(hwnd_) && !IsIconic(hwnd_)) GetWindowRect(hwnd_, &normal_rect_);
}

void WebSettingsWindow::fail_startup(HRESULT hr, RuntimeProblem problem) {
    if (selftest_) {
        write_selftest(nlohmann::json{{"ok", false}, {"error", "webview2: " + narrow(hresult_text(hr))}}.dump());
    } else {
        show_runtime_problem(problem, hr);
    }
    exit_code_ = 3;
    if (hwnd_) DestroyWindow(hwnd_);
}

void WebSettingsWindow::create_webview() {
    // DESIGN §4.2: the browser's own data in local_data_dir()\webview2 (the program folder is not
    // writable), the browser's own texts (context menu) in the interface language.
    // (The self-test's user data folder is in %TEMP%: run() set it.)
    const std::wstring user_data = wide(local_data_path("webview2"));
    auto environment_options = Microsoft::WRL::Make<CoreWebView2EnvironmentOptions>();
    environment_options->put_Language(wide(language_).c_str());
    // The self-test and test mode run beside other work (a training owns the graphics card): no
    // GPU. Test mode may add the DevTools port (dev_hooks.h; development builds, 127.0.0.1 only).
    const std::wstring arguments =
        browser_arguments(selftest_ || test_mode_, selftest_ ? 0 : dev_hooks().debug_port);
    if (!arguments.empty()) environment_options->put_AdditionalBrowserArguments(arguments.c_str());
    const HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(
        nullptr, user_data.c_str(), environment_options.Get(),
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>(
            [this](HRESULT result, ICoreWebView2Environment* environment) -> HRESULT {
                if (FAILED(result) || !environment || !hwnd_) {
                    fail_startup(FAILED(result) ? result : E_FAIL);
                    return S_OK;
                }
                environment_ = environment;
                const HRESULT created = environment_->CreateCoreWebView2Controller(
                    hwnd_, Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                               [this](HRESULT result, ICoreWebView2Controller* controller) -> HRESULT {
                                   if (FAILED(result) || !controller || !hwnd_) {
                                       fail_startup(FAILED(result) ? result : E_FAIL);
                                       return S_OK;
                                   }
                                   on_controller(controller);
                                   return S_OK;
                               })
                               .Get());
                if (FAILED(created)) fail_startup(created);
                return S_OK;
            })
            .Get());
    if (FAILED(hr)) fail_startup(hr);
}

void WebSettingsWindow::on_controller(ICoreWebView2Controller* controller) {
    controller_ = controller;
    if (FAILED(controller_->get_CoreWebView2(&webview_)) || !configure_webview()) {
        fail_startup(E_NOINTERFACE, RuntimeProblem::kMissing);  // a runtime too old for what DESIGN §4.2 needs
        return;
    }
    apply_look();
    resize_webview();
    webview_->Navigate(start_url().c_str());
    SetTimer(hwnd_, selftest_ ? kSelftestTimer : kShowTimer, selftest_ ? kSelftestTimeoutMs : kShowTimeoutMs,
             nullptr);
}

// DESIGN §4.4, every item.
bool WebSettingsWindow::configure_webview() {
    ComPtr<ICoreWebView2_3> webview3;
    ComPtr<ICoreWebView2_4> webview4;
    if (FAILED(webview_.As(&webview3)) || FAILED(webview_.As(&webview4))) return false;
    const std::wstring folder = web_folder();
    if (FAILED(webview3->SetVirtualHostNameToFolderMapping(kVirtualHost, folder.c_str(),
                                                           COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_DENY_CORS))) {
        return false;
    }

    ComPtr<ICoreWebView2Settings> settings;
    if (FAILED(webview_->get_Settings(&settings))) return false;
#ifdef NDEBUG
    settings->put_AreDevToolsEnabled(FALSE);
#else
    settings->put_AreDevToolsEnabled(TRUE);
#endif
    settings->put_IsStatusBarEnabled(FALSE);
    settings->put_AreDefaultScriptDialogsEnabled(FALSE);
    settings->put_AreHostObjectsAllowed(FALSE);
    settings->put_IsWebMessageEnabled(TRUE);
    settings->put_IsScriptEnabled(TRUE);
    settings->put_IsZoomControlEnabled(TRUE);  // DESIGN §8: Ctrl + wheel stays
    settings->put_IsBuiltInErrorPageEnabled(FALSE);
    settings->put_AreDefaultContextMenusEnabled(TRUE);  // trimmed in ContextMenuRequested
    ComPtr<ICoreWebView2Settings3> settings3;
    if (SUCCEEDED(settings.As(&settings3))) settings3->put_AreBrowserAcceleratorKeysEnabled(FALSE);
    ComPtr<ICoreWebView2Settings4> settings4;
    if (SUCCEEDED(settings.As(&settings4))) {
        settings4->put_IsPasswordAutosaveEnabled(FALSE);
        settings4->put_IsGeneralAutofillEnabled(FALSE);
    }
    ComPtr<ICoreWebView2Settings6> settings6;
    if (SUCCEEDED(settings.As(&settings6))) settings6->put_IsSwipeNavigationEnabled(FALSE);

    EventRegistrationToken token = {};
    // Only our own pages.
    webview_->add_NavigationStarting(
        Callback<ICoreWebView2NavigationStartingEventHandler>(
            [](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* args) -> HRESULT {
                CoString uri;
                args->get_Uri(&uri.text);
                if (!starts_with(uri.str(), kOrigin)) args->put_Cancel(TRUE);
                return S_OK;
            })
            .Get(),
        &token);
    // No new windows: links go through app.openUrl.
    webview_->add_NewWindowRequested(
        Callback<ICoreWebView2NewWindowRequestedEventHandler>(
            [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                args->put_Handled(TRUE);
                return S_OK;
            })
            .Get(),
        &token);
    // Nothing from the network: anything not from our host is answered 403 here.
    webview_->AddWebResourceRequestedFilter(L"*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
    webview_->add_WebResourceRequested(
        Callback<ICoreWebView2WebResourceRequestedEventHandler>(
            [this](ICoreWebView2*, ICoreWebView2WebResourceRequestedEventArgs* args) -> HRESULT {
                ComPtr<ICoreWebView2WebResourceRequest> request;
                CoString uri;
                if (FAILED(args->get_Request(&request)) || FAILED(request->get_Uri(&uri.text)) ||
                    !starts_with(uri.str(), kOrigin)) {
                    ComPtr<ICoreWebView2WebResourceResponse> response;
                    if (environment_ &&
                        SUCCEEDED(environment_->CreateWebResourceResponse(nullptr, 403, L"Forbidden", L"", &response))) {
                        args->put_Response(response.Get());
                    }
                }
                return S_OK;
            })
            .Get(),
        &token);
    webview4->add_DownloadStarting(
        Callback<ICoreWebView2DownloadStartingEventHandler>(
            [](ICoreWebView2*, ICoreWebView2DownloadStartingEventArgs* args) -> HRESULT {
                args->put_Cancel(TRUE);
                return S_OK;
            })
            .Get(),
        &token);
    webview_->add_PermissionRequested(
        Callback<ICoreWebView2PermissionRequestedEventHandler>(
            [](ICoreWebView2*, ICoreWebView2PermissionRequestedEventArgs* args) -> HRESULT {
                args->put_State(COREWEBVIEW2_PERMISSION_STATE_DENY);
                return S_OK;
            })
            .Get(),
        &token);
    // Messages only from our own page.
    webview_->add_WebMessageReceived(
        Callback<ICoreWebView2WebMessageReceivedEventHandler>(
            [this](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                CoString source;
                if (FAILED(args->get_Source(&source.text)) || !starts_with(source.str(), kOrigin)) return S_OK;
                CoString json;
                if (SUCCEEDED(args->get_WebMessageAsJson(&json.text))) bridge_.receive(narrow(json.str()));
                return S_OK;
            })
            .Get(),
        &token);
    webview_->add_NavigationCompleted(
        Callback<ICoreWebView2NavigationCompletedEventHandler>(
            [this](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
                BOOL success = FALSE;
                args->get_IsSuccess(&success);
                if (!success && selftest_) {
                    write_selftest(R"({"ok":false,"error":"navigation failed"})");
                    DestroyWindow(hwnd_);
                }
                return S_OK;
            })
            .Get(),
        &token);
    // The page's process died: load it again once; a second time, tell the user and close (the IME
    // is not affected).
    webview_->add_ProcessFailed(
        Callback<ICoreWebView2ProcessFailedEventHandler>(
            [this](ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs* args) -> HRESULT {
                COREWEBVIEW2_PROCESS_FAILED_KIND kind = COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED;
                args->get_ProcessFailedKind(&kind);
                const bool page_only = kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED ||
                                       kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_UNRESPONSIVE;
                if (page_only && ++process_failures_ == 1 && webview_) {
                    webview_->Navigate(start_url().c_str());
                    return S_OK;
                }
                if (page_only || kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED) {
                    if (selftest_) {
                        write_selftest(R"({"ok":false,"error":"process failed"})");
                    } else {
                        exit_code_ = 4;
                        // 1: tell the user first (not in test mode: nobody would close the box)
                        PostMessageW(hwnd_, kCloseMessage, test_mode_ ? 0 : 1, 0);
                    }
                }
                return S_OK;
            })
            .Get(),
        &token);
    // Only cut / copy / paste / select all, in text boxes.
    ComPtr<ICoreWebView2_11> webview11;
    if (SUCCEEDED(webview_.As(&webview11))) {
        webview11->add_ContextMenuRequested(
            Callback<ICoreWebView2ContextMenuRequestedEventHandler>(
                [](ICoreWebView2*, ICoreWebView2ContextMenuRequestedEventArgs* args) -> HRESULT {
                    ComPtr<ICoreWebView2ContextMenuItemCollection> items;
                    if (FAILED(args->get_MenuItems(&items))) return S_OK;
                    UINT32 count = 0;
                    items->get_Count(&count);
                    for (UINT32 i = count; i-- > 0;) {
                        ComPtr<ICoreWebView2ContextMenuItem> item;
                        CoString name;
                        if (FAILED(items->GetValueAtIndex(i, &item)) || FAILED(item->get_Name(&name.text))) continue;
                        const std::wstring id = name.str();
                        if (id != L"cut" && id != L"copy" && id != L"paste" && id != L"selectAll") {
                            items->RemoveValueAtIndex(i);
                        }
                    }
                    return S_OK;
                })
                .Get(),
            &token);
    }
    if (selftest_) {
        bridge_.on("app.selftest", [this](const nlohmann::json& args, const WebBridge::Reply& reply) {
            reply.ok();
            write_selftest(args.value("report", nlohmann::json::object()).dump());
            PostMessageW(hwnd_, kCloseMessage, 0, 0);
        });
    }
    return true;
}

void WebSettingsWindow::resize_webview() {
    if (!controller_ || !hwnd_) return;
    RECT client = {};
    GetClientRect(hwnd_, &client);
    controller_->put_Bounds(client);
}

int WebSettingsWindow::run() {
    if (selftest_ || test_mode_) {
        // Never the user's own settings or folders: %TEMP%\zhiyi-settings-selftest\ (or
        // -test\ in test mode; the registry's data folder is not read) is the user data folder.
        // A default.json put there is read; the self-test saves nothing, test mode saves there.
        wchar_t temp[MAX_PATH] = {};
        const DWORD length = GetTempPathW(MAX_PATH, temp);
        if (length == 0 || length >= MAX_PATH) {
            if (selftest_) write_selftest(R"({"ok":false,"error":"no temp folder"})");
            return 1;
        }
        const std::wstring folder = std::wstring(temp) + (selftest_ ? L"zhiyi-settings-selftest" : L"zhiyi-settings-test");
        CreateDirectoryW(folder.c_str(), nullptr);
        set_user_data_dir(narrow(folder));
    }
    // Messages before the settings are read (and the runtime check) in the Windows language.
    load_language(resolve_language(kAutoUiLanguage));
    forget_inherited_webview_settings();
    LPWSTR version = nullptr;
    const HRESULT hr = GetAvailableCoreWebView2BrowserVersionString(nullptr, &version);
    const bool have_runtime = SUCCEEDED(hr) && version && *version;
    CoTaskMemFree(version);
    if (!have_runtime) {
        if (selftest_) {
            write_selftest(R"({"ok":false,"error":"no WebView2 runtime"})");
        } else {
            show_runtime_problem(RuntimeProblem::kMissing, FAILED(hr) ? hr : S_OK);
        }
        return 3;
    }
    if (!file_exists(web_folder() + L"\\index.html")) {
        const std::wstring message = fill_in(tr("web.files_missing"), web_folder());
        if (selftest_) {
            write_selftest(R"({"ok":false,"error":"settings-web missing"})");
        } else {
            MessageBoxW(nullptr, message.c_str(), tr("window.title"), MB_OK | MB_ICONERROR);
        }
        return 1;
    }
    if (!api_.load()) {
        if (selftest_) {
            write_selftest(R"({"ok":false,"error":"settings files"})");
        } else {
            std::wstring message = tr("error.load");
            message += L"\n\n" + wide(failed_path_);
            MessageBoxW(nullptr, message.c_str(), tr("window.title"), MB_OK | MB_ICONERROR);
        }
        return 1;
    }
    load_language(resolve_language(api_.draft().draft().ui_language));
    // Saving goes through zhiyi-server; start it while the page loads (as the Win32 window does).
    // Test mode never touches the user's server.
    if (!selftest_) {
        if (!test_mode_) start_server_on_demand();
        state_ = load_window_state();
    }
    g_window = this;
    if (!create_window()) return 1;
    create_webview();
    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    g_window = nullptr;
    if (selftest_ && !selftest_written_) write_selftest(R"({"ok":false,"error":"closed"})");
    return exit_code_;
}

LRESULT CALLBACK WebSettingsWindow::window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (g_window && (g_window->hwnd_ == window || !g_window->hwnd_)) {
        if (!g_window->hwnd_) g_window->hwnd_ = window;
        return g_window->handle(message, wparam, lparam);
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

LRESULT WebSettingsWindow::handle(UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == navigate_message() && message != 0) {  // opened again from the IME
        if (api_.refresh_input_manifest) api_.refresh_input_manifest();
        api_.refresh_from_disk();
        // Also the page app.init opens, for a request that comes while the page is still loading
        // (the event below would find no page to listen).
        options_.initial_page = web_page_for_route(static_cast<SettingsPanel>(wparam));
        api_.navigate(web_page_id(options_.initial_page));
        if (IsIconic(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
        show_now();
        come_forward(hwnd_, !test_mode_);
        return 0;
    }
    if (message == input_state_message() && message != 0) {  // the panel follows the switch key
        if (webview_ && !selftest_) {
            if (wparam == 1 && api_.refresh_input_manifest) api_.refresh_input_manifest();
            api_.input_state_changed();
        }
        return 0;
    }
    switch (message) {
    case WM_GETMINMAXINFO: {
        const int dpi = static_cast<int>(GetDpiForWindow(hwnd_));
        auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
        info->ptMinTrackSize.x = MulDiv(kMinWindowWidthDip, dpi, 96);
        info->ptMinTrackSize.y = MulDiv(kMinWindowHeightDip, dpi, 96);
        return 0;
    }
    case WM_DPICHANGED: {
        // The page follows the screen's scale by itself; the window takes the suggested rectangle
        // (not while place_window() puts it where it was: that size is already for this DPI).
        if (placing_) return 0;
        const RECT* rect = reinterpret_cast<const RECT*>(lparam);
        SetWindowPos(hwnd_, nullptr, rect->left, rect->top, rect->right - rect->left, rect->bottom - rect->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_SIZE:
        resize_webview();
        remember_normal_rect();
        return 0;
    case WM_SETFOCUS:
        // The keyboard into the page: activating the window (Alt+Tab, the taskbar, a native dialog
        // closing) gives the focus to this window, and Tab, Enter and Ctrl+F would not reach the
        // page until it is clicked.
        if (controller_) controller_->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
        return 0;
    case WM_MOVE:
        if (controller_) controller_->NotifyParentWindowPositionChanged();
        remember_normal_rect();
        return 0;
    case WM_ERASEBKGND: {
        // Black is the extended frame's and the accent's "transparent" (GDI writes alpha 0: the
        // backdrop shows); else the opaque color.
        RECT rect = {};
        GetClientRect(hwnd_, &rect);
        HBRUSH brush = CreateSolidBrush(backdrop_ ? RGB(0, 0, 0) : (dark_now() ? kOpaqueDark : kOpaqueLight));
        FillRect(reinterpret_cast<HDC>(wparam), &rect, brush);
        DeleteObject(brush);
        return 1;
    }
    case WM_NCACTIVATE:
        // See set_caption_active(): the system backdrop stays as on an active window.
        active_ = wparam != FALSE;
        if (backdrop_method_ == BackdropMode::kSystem) {
            set_caption_active(active_);
            if (webview_) bridge_.emit("app.active", {{"active", active_}});
            return DefWindowProcW(hwnd_, WM_NCACTIVATE, TRUE, lparam);
        }
        if (webview_) bridge_.emit("app.active", {{"active", active_}});
        break;
    case WM_ENTERSIZEMOVE:
    case WM_EXITSIZEMOVE:
        moving_ = message == WM_ENTERSIZEMOVE;
        if (backdrop_method_ == BackdropMode::kAccent) {
            set_accent(hwnd_, moving_ ? kAccentBlurBehind : kAccentAcrylicBlurBehind,
                       dark_now() ? kAccentTintDark : kAccentTintLight);
        }
        break;
    case WM_ACTIVATE: {
        // Back from the taskbar menu or another program: show what changed there (not when one of
        // this window's own dialogs closes).
        DWORD other_process = 0;
        if (lparam) GetWindowThreadProcessId(reinterpret_cast<HWND>(lparam), &other_process);
        if (LOWORD(wparam) != WA_INACTIVE && webview_ && !selftest_ && other_process != GetCurrentProcessId()) {
            if (api_.refresh_input_manifest) api_.refresh_input_manifest();
            api_.refresh_from_disk();
        }
        break;
    }
    case WM_SETTINGCHANGE: {
        const wchar_t* area = reinterpret_cast<const wchar_t*>(lparam);
        if ((area && std::wcscmp(area, L"ImmersiveColorSet") == 0) || wparam == SPI_SETHIGHCONTRAST) {
            apply_look();
            bridge_.emit("app.system", platform());
        }
        break;
    }
    case WM_POWERBROADCAST:
        // Battery saver turned on or off: opaque while it is on (apply_look()).
        if (wparam == PBT_APMPOWERSTATUSCHANGE) {
            const bool was = backdrop_;
            apply_look();
            if (was != backdrop_) bridge_.emit("app.system", platform());
        }
        break;
    case WM_TIMER:
        if (wparam == kShowTimer) {
            show_now();
        } else if (wparam == kSelftestTimer) {
            KillTimer(hwnd_, kSelftestTimer);
            write_selftest(R"({"ok":false,"error":"timeout"})");
            DestroyWindow(hwnd_);
        }
        return 0;
    case kSaveDoneMessage: {
        std::unique_ptr<SaveResult> result(reinterpret_cast<SaveResult*>(lparam));
        if (save_done_) {
            auto done = std::move(save_done_);
            save_done_ = nullptr;
            done(*result);
        }
        return 0;
    }
    case kRunMessage: {
        std::unique_ptr<std::function<void()>> task(reinterpret_cast<std::function<void()>*>(lparam));
        if (task && *task) (*task)();
        return 0;
    }
    case kCloseMessage:
        if (wparam == 1) MessageBoxW(hwnd_, tr("web.crashed"), tr("window.title"), MB_OK | MB_ICONERROR);
        DestroyWindow(hwnd_);
        return 0;
    case WM_CLOSE:
        // The title bar's X is Cancel, as in the Win32 window; not while a save is running.
        if (api_.saving()) return 0;
        DestroyWindow(hwnd_);
        return 0;
    case WM_DESTROY:
        if (!selftest_) {
            // Closed while minimized (taskbar): maximized is what it comes back as.
            WINDOWPLACEMENT placement = {sizeof(placement)};
            const bool restores_maximized = IsIconic(hwnd_) && GetWindowPlacement(hwnd_, &placement) &&
                                            (placement.flags & WPF_RESTORETOMAXIMIZED);
            state_.maximized = IsZoomed(hwnd_) != FALSE || restores_maximized;
            if (normal_rect_.right > normal_rect_.left) {
                state_.has_rect = true;
                state_.left = normal_rect_.left;
                state_.top = normal_rect_.top;
                state_.width = normal_rect_.right - normal_rect_.left;
                state_.height = normal_rect_.bottom - normal_rect_.top;
                state_.dpi = static_cast<int>(GetDpiForWindow(hwnd_));
            }
            save_window_state(state_);
        }
        if (controller_) controller_->Close();
        webview_.Reset();
        controller_.Reset();
        PostQuitMessage(exit_code_);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd_, message, wparam, lparam);
}

}  // namespace

int run_web_settings(HINSTANCE instance, const WebRunOptions& options) {
    WebSettingsWindow window(instance, options);
    return window.run();
}

}  // namespace settings
}  // namespace cxxime
