// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_SERVER_CONFIG_STORE_H_
#define CXXIME_SERVER_CONFIG_STORE_H_

#include <memory>
#include <string>
#include <vector>

#include <cxxime/config.h>
#include <cxxime/control_protocol.h>

#include "skin_loader.h"

enum class ConfigStoreFailure {
    kNone,
    kBaseConfig,
    kUserConfig,
    kThemes,
};

struct ConfigMutation {
    cxxime::UserConfigMutationKind kind = cxxime::UserConfigMutationKind::kMergePatch;
    std::string payload;
};

struct PreparedConfigUpdate {
    std::shared_ptr<const cxxime::Config> config;
    std::string user_config_json;
};

// Takes the chosen plugins that are not on this computer (their folder under plugins\ is not there) out
// of `config`, so that the built-in models serve in their place. Their ids.
std::vector<std::string> take_out_missing_plugins(cxxime::Config* config);

class ConfigStore {
public:
    // How the skin's images are checked (skin_loader.h); set before initialize.
    void set_skin_image_check(SkinLoader::ImageCheck check) {
        skin_loader_.set_image_check(std::move(check));
    }
    // Windows' app mode for skin_light / skin_dark (skin_loader.h); set before initialize.
    void set_skin_light_mode(SkinLoader::LightMode light) { skin_loader_.set_light_mode(std::move(light)); }

    bool initialize(const std::string& base_config_path, const std::string& user_config_path,
                    const std::string& themes_path, std::shared_ptr<const cxxime::Config>* config,
                    unsigned long* error_code = nullptr,
                    ConfigStoreFailure* failure = nullptr);

    // Takes over what was changed in the user's file by hand since it was read or written here, so the
    // next save does not undo it. A file that does not read as settings is left out (and logged).
    void read_hand_edits();
    bool prepare_update(const std::vector<ConfigMutation>& mutations, PreparedConfigUpdate* update,
                        unsigned long* error_code);
    bool commit_update(const PreparedConfigUpdate& update, unsigned long* error_code);
    const std::string& user_config_json() const { return user_config_json_; }
    // The skin was chosen by Windows' app mode, which has changed since (SkinLoader).
    bool skin_mode_outdated() const { return skin_loader_.mode_outdated(); }

private:
    bool build_effective_config(const std::string& user_config_json,
                                std::shared_ptr<const cxxime::Config>* config,
                                unsigned long* error_code,
                                ConfigStoreFailure* failure = nullptr) const;

    std::string base_config_path_;
    std::string user_config_path_;
    std::string themes_path_;
    std::string user_config_json_;
    // Applies the configured skin to each effective configuration (display only: the user's
    // settings are written from the user's JSON, never from an effective configuration).
    mutable SkinLoader skin_loader_;
};

#endif // CXXIME_SERVER_CONFIG_STORE_H_
