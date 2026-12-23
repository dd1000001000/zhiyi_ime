// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What AI apps may see and change through zhiyi-mcp.exe: the answers to kMcpRequest (its forms:
// mcp_control.h and docs/settings-mcp.md). The switches are config.playground.mcp, checked at every
// call; the settings are those of data/settings_catalog.json. A change is made whole or not at all,
// and kept in ai_changes.json in the user's folder.
#ifndef CXXIME_SERVER_MCP_SERVICE_H_
#define CXXIME_SERVER_MCP_SERVICE_H_

#include <atomic>
#include <chrono>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <json.hpp>

#include <cxxime/config.h>
#include <cxxime/skin_package.h>

#include "settings_catalog.h"

class ConfigWriteCoordinator;

// A plugin that gets what the user types or says, and the setting that lets it.
struct McpTextReceiver {
    std::string setting;  // "laya.rank"
    std::string row;      // where the plugin is chosen: "plugins.rank"
    std::string plugin;
    std::string source;  // "zh", "en": the candidates it translates; else ""
};
std::vector<McpTextReceiver> mcp_text_receivers(const cxxime::Config& config);

class McpService {
public:
    // What the service needs of the program; tests give their own.
    struct Environment {
        std::string default_config;  // the package's default.json
        std::string history_file;    // ai_changes.json
        std::string schemes_folder;  // the user's imported schemes
        std::string plugins_folder;
        std::string plugin_consents;  // plugin_consent.json
        cxxime::SkinRoots skins;
        std::function<cxxime::settings::models_page::ModelFacts()> models;  // the built-in ones, without cards
        std::function<std::vector<cxxime::GpuAdapter>(int min_memory_mb)> voice_cards;
        std::function<std::vector<cxxime::GpuAdapter>(int min_memory_mb)> translator_cards;
        // Its file (installed_models.h), the card, the model's id.
        std::function<void(const std::string&, const cxxime::GpuAdapter&, const std::string&)> remember_used_card;
        std::function<bool(const std::string& source, const std::string& target)> glossary_installed;
        std::function<cxxime::Language()> typing_language;
        std::function<bool()> windows_light;    // Windows' app mode
        std::function<void()> settings_changed;  // after a change is saved
        std::function<std::chrono::steady_clock::time_point()> now;
    };

    McpService(ConfigWriteCoordinator* writer, Environment environment);
    ~McpService();

    // A kMcpRequest payload -> the kMcpResult payload; false: not a request. From any thread.
    bool handle_request(const std::string& payload, std::string* response);
    // The record of changes for a backup, as ai_changes.json; "" when there is none. False: it cannot
    // be read now.
    bool backup_changes(std::string* contents);
    // Adds a backup's record to this computer's, in time order. *changed: something was new. Returns why
    // it could not (kBackupBroken, kBackupNotWritten: user_backup_control.h), else null.
    const char* merge_changes(const std::string& contents, bool* changed);
    // The server exits: a request that is reading a plugin's folder gives up.
    void stop() { stopping_ = true; }

private:
    using Json = nlohmann::json;
    class Texts;
    struct Look;      // the settings as saved now, for one request
    struct Edit;      // one change being made
    struct Checked;   // what takes long to find out, before the change waits for its turn
    struct Refusal;   // an error answer, thrown

    bool prepare();   // the files read once, at the first request
    std::unique_ptr<Look> look(const std::string& user_config_json) const;
    std::unique_ptr<Look> look_now() const;

    Json tools(const Json& request);
    Json call(const Json& request);
    Json history(const Json& request);

    Json list_settings(const Look& look, const Json& arguments) const;
    Json list_skins(const Look& look) const;
    Json list_changes(const Look& look, const Json& arguments);
    Json change(const std::string& method, const std::string& client, const Json& arguments);

    void check_switches(const cxxime::Config& config, const std::string& method, const Look& look) const;
    void count_call(const cxxime::Config::McpConfig& limits, bool write);
    Checked check_first(const std::string& method, const Json& changes) const;
    std::vector<cxxime::GpuAdapter> cards_now(const cxxime::Config& config, const std::string& device) const;
    std::vector<cxxime::GpuAdapter> other_tried_cards(const Look& look, const std::string& device) const;
    bool translator_card_gone(const cxxime::Config& config) const;
    void check_choice(const Look& look, const cxxime::settings::CatalogItem& item, const std::string& value,
                      const Checked& checked) const;
    std::string confirmed_hash(const std::string& id) const;
    std::string edit_settings(const std::string& method, const Json& changes, const std::string& user,
                              const Checked& checked, Edit* edit) const;
    std::string edit_skin(const std::string& id, const std::string& mode, const std::string& user, Edit* edit) const;
    bool record(const std::string& method, const std::string& client, const Json& items, std::size_t keep);
    bool write_changes() const;  // under mutex_
    Json described(const Look& look, const Json& item) const;

    ConfigWriteCoordinator* writer_;
    Environment environment_;

    std::atomic<bool> stopping_{false};

    std::once_flag prepared_once_;
    bool prepared_ = false;
    std::unique_ptr<Texts> texts_;
    cxxime::settings::SettingsCatalog catalog_;
    cxxime::Config defaults_;
    std::shared_ptr<const cxxime::PunctMapping> punctuation_;

    std::mutex change_mutex_;  // one change at a time, so the record keeps their order
    std::mutex mutex_;         // the members below
    std::deque<std::chrono::steady_clock::time_point> calls_, writes_;
    std::vector<Json> changes_;  // oldest first
    Json last_connection_;
};

#endif  // CXXIME_SERVER_MCP_SERVICE_H_
