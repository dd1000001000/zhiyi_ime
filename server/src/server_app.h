// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_SERVER_APP_H_
#define CXXIME_SERVER_APP_H_

#include <memory>
#include <string>
#include <string_view>

#include <windows.h>

#include <cxxime/control_server.h>
#include <cxxime/dictionary_monitor.h>
#include <cxxime/ipc_protocol.h>
#include <cxxime/ipc_server.h>

#include "aux_code_service.h"
#include "phrase_service.h"
#include "config_store.h"
#include "config_write_coordinator.h"
#include "candidate_preference_save_worker.h"
#include "correction_panel.h"
#include "correction_service.h"
#include "diagnostic_log_maintenance_worker.h"
#include "input_method_hotkey.h"
#include "mcp_service.h"
#include "own_model.h"
#include "plugin_host.h"
#include "popup_host.h"
#include "session_manager.h"
#include "skin_control_handler.h"
#include "system_lifecycle_monitor.h"
#include "ui_presentation_controller.h"
#include "ui_presentation_router.h"
#include "voice_service.h"

// 改错 asks the queue all functions share, or the user's own model (`own` is filled before the first text comes); the
// sessions' dictionaries read the notes of 记忆 for it.
CorrectionModel correction_model(SessionManager& sessions, const std::unique_ptr<OwnModel>& own,
                                 const std::unique_ptr<cxxime::plugin::Host>& host);

class ServerApp {
public:
    // pipe_suffix: ends the names of the three pipes; only tests give one (main.cc).
    bool initialize(const std::string& dict_path = "", const std::string& config_path = "",
                    const std::wstring& pipe_suffix = L"");
    void run();
    void finalize();

private:
    // tail: what the request carried after the struct (SET_CONTEXT's head, F4); valid during the call only.
    // view: what goes after the answer (view_wire.h).
    cxxime::IPCResponse handle_request(const cxxime::IPCRequest& request, std::string_view tail, std::string* view,
                                      const std::string& app_key);
    // Whether the program's own window draws the candidates and gets the expanded panel for it.
    bool draws_views(const cxxime::IPCRequest& request);
    bool has_capability(uint32_t session_id, uint64_t capability);
    void notify_session(uint32_t session_id, cxxime::UiCommandType type);  // UiPresentationRouter::notify_session
    void prepare_user_data_shutdown();
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    // User model plugins; before session_mgr_, whose workers may be waiting on it.
    std::unique_ptr<cxxime::plugin::Host> plugin_host_;
    std::unique_ptr<OwnModel> own_model_;  // 混输, 改错, 自动记忆 with one of them
    SessionManager session_mgr_;
    ConfigStore config_store_;
    ConfigWriteCoordinator config_writer_;
    std::unique_ptr<McpService> mcp_;
    SkinControlHandler skin_files_;
    CandidatePreferenceSaveWorker candidate_preference_saver_;
    cxxime::IpcServer ipc_server_;
    cxxime::ControlServer control_server_;
    cxxime::DictionaryMonitor dictionary_monitor_;
    PhraseService phrases_;
    AuxCodeService aux_codes_;  // the aux-code tables (F1) of the schemes in use
    DiagnosticLogMaintenanceWorker diagnostic_log_maintenance_;
    InputMethodHotkey input_method_hotkey_;
    SystemLifecycleMonitor system_lifecycle_monitor_;
    UiPresentationController ui_presentation_controller_;
    UiPresentationRouter ui_presentation_router_;
    PopupHost popup_host_;  // before the services that show something in it
    VoiceService voice_{popup_host_};
    CorrectionService correction_{std::make_unique<CorrectionPanel>(popup_host_), correction_model(session_mgr_, own_model_, plugin_host_)};  // 改错
    HWND hwnd_ = nullptr;
    bool user_data_shutdown_prepared_ = false;
    std::string config_path_;
};

#endif // CXXIME_SERVER_APP_H_
