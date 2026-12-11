// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The server's side of user skins (shared skin_package.h): applies config->skin to each effective
// configuration (or, following Windows' app mode without one, skin_light / skin_dark by the
// mode), keeps the last good version while the files are broken, writes skin_status.json and
// honors the crash guard's marker. Used by one thread at a time, except mode_outdated.
#ifndef CXXIME_SERVER_SKIN_LOADER_H_
#define CXXIME_SERVER_SKIN_LOADER_H_

#include <atomic>
#include <functional>
#include <map>
#include <string>
#include <utility>

#include <cxxime/config.h>
#include <cxxime/skin_package.h>

class SkinLoader {
public:
    // Decodes the package's images (cxxime::prepare_skin_images in the server); false: the one
    // named by `failed` cannot be decoded.
    using ImageCheck = std::function<bool(const cxxime::SkinPackage& package, std::string* failed)>;
    // Without one, only the parser's checks. Set before the first apply.
    void set_image_check(ImageCheck check) { image_check_ = std::move(check); }
    // Windows' app mode is light (cxxime::system_apps_use_light_theme in the server); without one,
    // light. Set before the first apply.
    using LightMode = std::function<bool()>;
    void set_light_mode(LightMode light) { light_mode_ = std::move(light); }

    // Reads config->skin and applies it. Never fails: a missing or broken skin leaves the
    // theme, or the version of this skin loaded before in this run.
    void apply(cxxime::Config* config);
    // The last configuration chose its skin by Windows' app mode (skin_light / skin_dark), and the
    // mode has changed since: it has to be built again. Any thread (the server window's).
    bool mode_outdated() const;

private:
    void write_status(cxxime::SkinStatus status);
    bool light_mode() const { return !light_mode_ || light_mode_(); }

    ImageCheck image_check_;
    LightMode light_mode_;
    std::map<std::string, cxxime::SkinLoadResult> last_good_;  // by skin id
    bool applied_ = false;      // a configuration was seen in this run
    bool reported_ = false;     // skin_status.json describes a skin of this run
    std::string last_id_;       // the skin of the previous configuration
    std::string crashed_;       // the marker left by an earlier run
    std::string logged_;        // the last problem logged
    enum class Mode { kNone, kLight, kDark };
    std::atomic<Mode> mode_{Mode::kNone};  // the app mode the last skin was chosen by
};

#endif  // CXXIME_SERVER_SKIN_LOADER_H_
