// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Gives the files of the skin in use to the programs that draw their own candidate window (skin_control.h): only those
// the package was loaded from, by the names it has for them, and only while they have not changed.
#ifndef CXXIME_SERVER_SKIN_CONTROL_HANDLER_H_
#define CXXIME_SERVER_SKIN_CONTROL_HANDLER_H_

#include <memory>
#include <mutex>
#include <string>

#include <cxxime/config.h>

class SkinControlHandler {
public:
    // Before the configuration that names its version is published.
    void update_config(std::shared_ptr<const cxxime::Config> config);
    // A kSkinRequest payload -> the kSkinPart payload; false: another version, no such file, or it has changed.
    // Any thread.
    bool handle_request(const std::string& payload, std::string* response);

private:
    std::mutex mutex_;
    std::shared_ptr<const cxxime::Config> config_;
};

#endif  // CXXIME_SERVER_SKIN_CONTROL_HANDLER_H_
