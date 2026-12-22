// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_SERVER_CONFIG_WRITE_COORDINATOR_H_
#define CXXIME_SERVER_CONFIG_WRITE_COORDINATOR_H_

#include <functional>
#include <memory>
#include <string>

#include <cxxime/config.h>
#include <cxxime/control_protocol.h>

class ConfigStore;

class ConfigWriteCoordinator {
public:
    using ApplyHandler = std::function<void(const std::shared_ptr<const cxxime::Config>& config)>;
    using PrepareHandler = std::function<bool(
        const std::shared_ptr<const cxxime::Config>& config, unsigned long* error_code)>;
    using CancelHandler = std::function<void()>;
    // Gets the user's settings as saved now; the merge patch to save, "" for nothing.
    using EditFunction = std::function<std::string(const std::string& user_config_json)>;

    ConfigWriteCoordinator();
    ~ConfigWriteCoordinator();

    ConfigWriteCoordinator(const ConfigWriteCoordinator&) = delete;
    ConfigWriteCoordinator& operator=(const ConfigWriteCoordinator&) = delete;

    bool start(ConfigStore* store, ApplyHandler apply_handler,
               PrepareHandler prepare_handler = {}, CancelHandler cancel_handler = {});
    void stop();

    bool submit(cxxime::UserConfigMutationKind kind, const std::string& payload,
                std::string* config_json, unsigned long* error_code);
    // Reads, changes and saves in one turn of the writer's thread, so no other change comes between.
    // `edit` runs there: it must not call this class. True when it was saved or there was nothing to save.
    bool update(EditFunction edit, unsigned long* error_code);
    bool enqueue_patch(const std::string& merge_patch_json);
    // Runs `task` on the writer's thread once every change asked for before is written.
    bool run_after_writes(std::function<void()> task);
    bool snapshot_user_config(std::string* user_config_json, unsigned long* error_code);

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

#endif // CXXIME_SERVER_CONFIG_WRITE_COORDINATOR_H_
