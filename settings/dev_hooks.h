// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Switches of the WebView2 settings window read from the environment (dev/settings_web/DESIGN.md
// §3.3, §10):
//
//   ZHIYI_SETTINGS_BACKDROP=blur|system|accent|opaque   how the glass is made (every build; default
//       blur: SetWindowCompositionAttribute ACCENT_ENABLE_BLURBEHIND, plain blur, the page draws the
//       tint; system: DWMWA_SYSTEMBACKDROP_TYPE Acrylic, kept as on an active window while another
//       has the focus; accent: ACCENT_ENABLE_ACRYLICBLURBEHIND. Acrylic is nearly opaque on Windows
//       11 26300 (user 2026-12-09), so system and accent are for comparing only)
//   ZHIYI_SETTINGS_REMOTE_DEBUG_PORT=<1024-65535>  the Chrome DevTools Protocol on 127.0.0.1:<port>
//       for dev/settings_web/cdp.py; turns test mode on (development builds only)
//   ZHIYI_SETTINGS_TEST=1                          test mode without the port (development builds only)
//   ZHIYI_SETTINGS_TEST_PICK=<path>                what the file dialogs answer in test mode ("" or
//       unset: cancelled)
//   ZHIYI_SETTINGS_TEST_NET=1                      test mode downloads for real (the translator,
//       voice models, the update installer); else such a download ends at once as cancelled, so a
//       script clicking Download does not fetch hundreds of MB into its sandbox
//
// Test mode is for driving the window from a script on a hidden desktop with a sandboxed profile
// (LOWRUN_SANDBOX): no single-instance lock, zhiyi-server is never started or asked (a save writes
// the sandbox's user file itself; page handlers check WebApiHost::test_mode() before any other IPC),
// no browser or other window is opened, no native dialog is shown (file dialogs answer
// ZHIYI_SETTINGS_TEST_PICK), and WebView2 runs without the graphics card. A production build
// (CXXIME_PRODUCTION_BUILD) has none of it: the port would let any local process, also another
// user's, drive the page.

#ifndef CXXIME_SETTINGS_DEV_HOOKS_H_
#define CXXIME_SETTINGS_DEV_HOOKS_H_

#include <string>

namespace cxxime {
namespace settings {

enum class BackdropMode { kBlur, kSystem, kAccent, kOpaque };

// "blur", "system", "accent" or "opaque" in any case; anything else (also "") is the default, blur.
BackdropMode parse_backdrop_mode(const std::string& text);
const char* backdrop_mode_name(BackdropMode mode);
// A port of 1024..65535 written in digits only; else 0 (no port).
int parse_debug_port(const std::string& text);
// WebView2's AdditionalBrowserArguments: no graphics card (the self-test and test mode: a training
// owns it), the DevTools port (Chromium listens on 127.0.0.1 only). "" when neither.
std::wstring browser_arguments(bool no_gpu, int debug_port);

struct DevHooks {
    BackdropMode backdrop = BackdropMode::kBlur;
    int debug_port = 0;
    bool test_mode = false;
    bool test_network = false;  // ZHIYI_SETTINGS_TEST_NET=1 (test mode only)
    std::wstring pick_path;
};

// Read once from the environment; in a production build only `backdrop` can be set.
const DevHooks& dev_hooks();
// The development-only switches are compiled in (not CXXIME_PRODUCTION_BUILD).
bool dev_hooks_compiled();

}  // namespace settings
}  // namespace cxxime

#endif  // CXXIME_SETTINGS_DEV_HOOKS_H_
