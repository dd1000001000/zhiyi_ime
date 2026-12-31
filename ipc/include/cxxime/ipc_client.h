// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_IPC_CLIENT_H_
#define CXXIME_IPC_CLIENT_H_

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include <cxxime/correction_wire.h>
#include <cxxime/ipc_protocol.h>
#include <cxxime/pipe_names.h>
#include <cxxime/settings_route.h>

namespace cxxime {

enum class PopupId : std::uint32_t;  // popup_views.h
struct PopupHit;

struct CandidateSelectionCallResult {
    bool transport_success = false;
    IPCStatus status = IPCStatus::ERR_ENGINE_PROCESS_FAILED;
    IPCResponse response = {};
};

class IpcClient {
public:
    IpcClient() = default;
    ~IpcClient();

    // timeout_ms: how long to wait for a free pipe; reply_timeout_ms: how long one request may take
    // (0: the same).
    bool connect(const std::wstring& pipe_name = IPC_PIPE_BASE_NAME, int timeout_ms = 3000,
                 int reply_timeout_ms = 0);
    void disconnect();
    bool is_connected() const;
    bool ensure_connected();

    // `tail`: bytes sent after the struct in the same message (SET_CONTEXT's head); payload_size counts
    // them. Empty for every other request.
    // A broken pipe is reconnected and the request sent once more. A timeout is not: the server may
    // still carry the request out, and a key sent twice would be typed twice.
    // A request of a session is not sent either while session_lost(): the answer is ERR_INVALID_SESSION.
    bool send_request(const IPCRequest& request, IPCResponse& response, std::string_view tail = {});
    // What followed the last answer (view_wire.h, popup_wire.h); empty after a failure, for a client without
    // kClientCapabilityLocalView, and once taken: it can hold the user's text.
    std::string take_response_view() { return std::exchange(response_view_, {}); }

    // The session ended with its pipe (or the server no longer knows it), and start_session has not
    // succeeded since. A restarted server counts its sessions from 1 again: the old number may be
    // another program's.
    bool session_lost() const { return !is_connected() || session_lost_; }

    // While it lives, everything the client waits for (connecting, requests) ends within `time` in
    // all, besides each request's own limit. Inside another one it changes nothing.
    class DeadlineScope {
    public:
        DeadlineScope(IpcClient& client, std::chrono::milliseconds time);
        ~DeadlineScope();
        DeadlineScope(const DeadlineScope&) = delete;
        DeadlineScope& operator=(const DeadlineScope&) = delete;

    private:
        IpcClient& client_;
        const bool outermost_;
    };

    // High-level methods
    bool start_session(uint32_t& session_id, uint64_t client_capabilities = 0);
    bool end_session(uint32_t session_id);
    // caret: the text around the caret, for pairing symbols (issue #63); not read by default.
    // typed_may_be_logged: kKeyTypedMayBeLogged.
    bool process_key(uint32_t session_id, uint32_t key_code, uint32_t modifiers,
                     IPCResponse& response, bool is_key_up = false,
                     CandidateUiContext candidate_ui = {}, const CaretText& caret = {},
                     bool typed_may_be_logged = false, uint64_t language_flags = 0);
    bool select_candidate(uint32_t session_id, int index, IPCResponse& response);
    CandidateSelectionCallResult select_candidate_with_revision(uint32_t session_id, int index,
                                                                uint64_t candidate_revision);
    // Issue #69: SELECT_GLOBAL_CANDIDATE, a cell of the expanded panel by its global index.
    CandidateSelectionCallResult select_global_candidate_with_revision(
        uint32_t session_id, uint32_t global_index, uint64_t candidate_revision);
    // Issue #69: EXPANDED_PANEL (the panel's button, the wheel).
    bool expanded_panel(uint32_t session_id, ExpandedPanelAction action, IPCResponse& response,
                        CandidateUiContext candidate_ui = {});
    bool commit_composition(uint32_t session_id, IPCResponse& response);
    bool refresh_candidates(uint32_t session_id, IPCResponse& response,
                            CandidateUiContext candidate_ui = {});
    bool clear_composition(uint32_t session_id);
    // Voice input: where it is (response.voice_state / voice_text), and dropping it.
    // text_in_box: the text while speaking is shown in the input box (kVoiceStatusTextInBox).
    bool voice_status(uint32_t session_id, IPCResponse& response, bool text_in_box = false);
    bool voice_cancel(uint32_t session_id);
    bool focus_in(uint32_t session_id, ImeStatus* status = nullptr);
    bool set_input_target(uint32_t session_id, const std::string& app,
                          const std::string& window_title);
    bool focus_out(uint32_t session_id);
    // SET_CONTEXT: the last ~510 bytes of `text` in the struct and up to 4096 older bytes after it
    // (cxxime/context_wire.h), all cut on character boundaries.
    bool set_context(uint32_t session_id, const std::string& text, uint32_t flags);
    // SET_TEXT_AFTER_CARET: the first ~510 bytes of `text`, cut on a character boundary.
    bool set_text_after_caret(uint32_t session_id, const std::string& text);
    // 改错 (correction_wire.h). False: no answer, or a server without it.
    bool correction(uint32_t session_id, CorrectionAction action, uint32_t argument, std::string_view tail,
                    IPCResponse& response);
    // POPUP: what the mouse did on a popup drawn here, or nothing; the answer carries the popups (popup_wire.h).
    bool popup(uint32_t session_id, PopupId id, const PopupHit& hit, IPCResponse& response);

    bool toggle_chinese(uint32_t session_id, IPCResponse& response);
    bool set_chinese_mode(uint32_t session_id, bool chinese_mode, IPCResponse& response);
    // Issue #62: SET_LANGUAGE (a language, or LanguageCommand::kNext the next ticked one).
    bool set_language(uint32_t session_id, LanguageCommand language, IPCResponse& response,
                      uint64_t language_flags = 0);
    bool toggle_shape(uint32_t session_id, IPCResponse& response, uint64_t language_flags = 0);
    bool toggle_punct(uint32_t session_id, IPCResponse& response, uint64_t language_flags = 0);
    bool switch_input_mode(uint32_t session_id, InputMode mode, IPCResponse& response, uint64_t language_flags = 0);
    // The pinyin style (english_style false: initials on/off) or the English style
    // (english_style true: word completion on/off).
    // Pinyin style: full pinyin, initials or shuangpin (SET_INPUT_STYLE bits 1 and 2).
    bool set_pinyin_style(uint32_t session_id, PinyinStyle style, IPCResponse& response, uint64_t language_flags = 0);
    // Issue #62: Traditional's zhuyin (else its 粵拼), SET_INPUT_STYLE bit 3 / bit 4.
    bool set_traditional_method(uint32_t session_id, bool zhuyin, IPCResponse& response, uint64_t language_flags = 0);
    // Issue #76 S11: Traditional's table method kStatusTableMethods[table], SET_INPUT_STYLE bit 5.
    bool set_traditional_table(uint32_t session_id, uint32_t table, IPCResponse& response, uint64_t language_flags = 0);
    bool set_input_style(uint32_t session_id, bool english_style, bool value,
                         IPCResponse& response, uint64_t language_flags = 0);
    bool get_status(uint32_t session_id, IPCResponse& response);
    // F8: the short names of the imported shuangpin scheme loaded (GET_SCHEME_NAME); false when
    // the server does not know the command or gives no name.
    bool get_scheme_name(uint32_t session_id, std::wstring* chinese, std::wstring* english);
    bool sync_caps_lock(uint32_t session_id, bool caps_lock, IPCResponse& response);
    bool ping(IPCResponse* response = nullptr);
    bool search_candidates(const std::string& query, IPCResponse& response);
    bool set_search_result(const std::string& query, const std::string& result);
    bool open_settings(uint32_t session_id, SettingsPanel panel);
    bool exit_server(uint32_t session_id);

    int64_t last_ipc_us() const { return last_ipc_us_; }

private:
    bool try_reconnect();
    // `timeout_ms`, or what is left of the DeadlineScope's time when that is less (not below 0).
    int within_deadline(int timeout_ms) const;

    void* pipe_handle_ = nullptr;
    bool had_pipe_ = false;      // connected before: connect() waits out the gap between two pipes, once
    bool session_lost_ = false;  // see session_lost()
    std::wstring pipe_name_;
    int timeout_ms_ = 3000;
    int reply_timeout_ms_ = 3000;
    std::optional<std::chrono::steady_clock::time_point> deadline_;

    int64_t last_ipc_us_ = 0;
    std::string response_view_;
};

} // namespace cxxime

#endif // CXXIME_IPC_CLIENT_H_
