// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
//
// Synchronous named pipe IPC client.
// Design reference: weasel PipeChannel (WeaselIPC).

#include <cxxime/ipc_client.h>

#include <cxxime/context_wire.h>
#include <cxxime/popup_views.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

#include <windows.h>

namespace cxxime {

namespace {

// How long a server may have no pipe instance at all: its accept thread has yet to make the next one.
constexpr std::chrono::milliseconds kPipeGap{100};

enum class IoResult { kDone, kFailed, kTimedOut };

IoResult overlapped_io(HANDLE pipe, bool write, void* buffer, DWORD size,
                       DWORD timeout_ms, DWORD& bytes_transferred) {
    bytes_transferred = 0;

    OVERLAPPED ol = {};
    ol.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ol.hEvent)
        return IoResult::kFailed;

    BOOL ok = write
        ? WriteFile(pipe, buffer, size, nullptr, &ol)
        : ReadFile(pipe, buffer, size, nullptr, &ol);

    if (!ok) {
        DWORD err = GetLastError();
        if (err != ERROR_IO_PENDING) {
            CloseHandle(ol.hEvent);
            return IoResult::kFailed;
        }

        DWORD wait = WaitForSingleObject(ol.hEvent, timeout_ms);
        if (wait != WAIT_OBJECT_0) {
            CancelIoEx(pipe, &ol);
            GetOverlappedResult(pipe, &ol, &bytes_transferred, TRUE);
            CloseHandle(ol.hEvent);
            return wait == WAIT_TIMEOUT ? IoResult::kTimedOut : IoResult::kFailed;
        }
    }

    ok = GetOverlappedResult(pipe, &ol, &bytes_transferred, FALSE);
    CloseHandle(ol.hEvent);
    return ok ? IoResult::kDone : IoResult::kFailed;
}

} // namespace

// ============================================================
// Lifecycle
// ============================================================
IpcClient::~IpcClient() {
    disconnect();
}

IpcClient::DeadlineScope::DeadlineScope(IpcClient& client, std::chrono::milliseconds time)
    : client_(client), outermost_(!client.deadline_) {
    if (outermost_) client_.deadline_ = std::chrono::steady_clock::now() + time;
}

IpcClient::DeadlineScope::~DeadlineScope() {
    if (outermost_) client_.deadline_.reset();
}

int IpcClient::within_deadline(int timeout_ms) const {
    if (!deadline_) return timeout_ms;
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                          *deadline_ - std::chrono::steady_clock::now())
                          .count();
    return static_cast<int>(std::clamp<long long>(left, 0, (std::max)(timeout_ms, 0)));
}

bool IpcClient::connect(const std::wstring& pipe_name, int timeout_ms, int reply_timeout_ms) {
    disconnect();
    session_lost_ = false;
    pipe_name_ = make_user_pipe_name(pipe_name);
    timeout_ms_ = timeout_ms;
    reply_timeout_ms_ = reply_timeout_ms > 0 ? reply_timeout_ms : timeout_ms;

    // Retry loop: WaitNamedPipeW returns TRUE for ALL waiting threads when
    // ONE pipe instance becomes available, but CreateFileW only succeeds for
    // one caller. On CreateFileW failure, re-enter the wait for the next instance.
    const auto start = std::chrono::steady_clock::now();
    const auto deadline = start + std::chrono::milliseconds(within_deadline(timeout_ms));
    // Only after a lost connection: a server that is not running must not delay every key.
    const auto gap_end = start + (std::exchange(had_pipe_, false) ? kPipeGap : kPipeGap.zero());
    while (true) {
        auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now()).count();
        if (remaining <= 0)
            break;

        if (!WaitNamedPipeW(pipe_name_.c_str(), (DWORD)remaining)) {
            if (GetLastError() == ERROR_FILE_NOT_FOUND && std::chrono::steady_clock::now() < gap_end) {
                Sleep(5);  // no instance: WaitNamedPipe does not wait for the first one
                continue;
            }
            break;  // pipe not available within timeout
        }

        pipe_handle_ = CreateFileW(pipe_name_.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                   OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (pipe_handle_ != INVALID_HANDLE_VALUE) {
            DWORD mode = PIPE_READMODE_MESSAGE;
            DWORD pipe_timeout = static_cast<DWORD>((std::max)(timeout_ms, 1));
            SetNamedPipeHandleState((HANDLE)pipe_handle_, &mode, nullptr, &pipe_timeout);
            had_pipe_ = true;
            return true;
        }
        // Instance consumed by another thread; retry WaitNamedPipeW for next instance.
    }

    pipe_handle_ = nullptr;
    return false;
}

bool IpcClient::try_reconnect() {
    disconnect();
    if (pipe_name_.empty())
        return false;
    if (!connect(pipe_name_, timeout_ms_, reply_timeout_ms_))
        return false;
    session_lost_ = true;  // connect() by the caller is followed by its start_session, this is not
    return true;
}

void IpcClient::disconnect() {
    if (pipe_handle_) {
        CloseHandle((HANDLE)pipe_handle_);
        pipe_handle_ = nullptr;
    }
}

bool IpcClient::is_connected() const {
    return pipe_handle_ != nullptr;
}

bool IpcClient::ensure_connected() {
    return is_connected() || try_reconnect();
}

// ============================================================
// Core send/recv
// Reference: weasel PipeChannel::_Send / _ReceiveResponse
// ============================================================
bool IpcClient::send_request(const IPCRequest& request, IPCResponse& response, std::string_view tail) {
    auto start = std::chrono::steady_clock::now();
    response_view_.clear();

    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!is_connected()) {
            if (!try_reconnect())
                return false;
        }
        if (request.session_id != 0 && session_lost_) {
            response = {};
            response.status = IPCStatus::ERR_INVALID_SESSION;
            return true;
        }

        HANDLE pipe = (HANDLE)pipe_handle_;

        IPCWireHeader request_header = {};
        request_header.payload_size = static_cast<uint32_t>(sizeof(IPCRequest) + tail.size());
        std::vector<uint8_t> request_wire(sizeof(request_header) + sizeof(request) + tail.size());
        memcpy(request_wire.data(), &request_header, sizeof(request_header));
        memcpy(request_wire.data() + sizeof(request_header), &request, sizeof(request));
        if (!tail.empty()) {
            memcpy(request_wire.data() + sizeof(request_header) + sizeof(request), tail.data(), tail.size());
        }

        // No FlushFileBuffers needed for message-mode pipe.
        DWORD bytes_written = 0;
        const IoResult written = overlapped_io(pipe, true, request_wire.data(),
                                               static_cast<DWORD>(request_wire.size()),
                                               static_cast<DWORD>(within_deadline(reply_timeout_ms_)),
                                               bytes_written);
        if (written != IoResult::kDone || bytes_written != static_cast<DWORD>(request_wire.size())) {
            disconnect();
            if (written == IoResult::kTimedOut) return false;
            continue;
        }

        std::vector<uint8_t> response_wire(kMaxIpcResponseWire);
        DWORD bytes_read = 0;
        const IoResult read = overlapped_io(pipe, false, response_wire.data(),
                                            static_cast<DWORD>(response_wire.size()),
                                            static_cast<DWORD>(within_deadline(reply_timeout_ms_)),
                                            bytes_read);
        if (read != IoResult::kDone) {
            disconnect();
            if (read == IoResult::kTimedOut) return false;
            continue;
        }

        response = {};
        if (bytes_read >= sizeof(IPCWireHeader) + IPC_RESPONSE_BASELINE_SIZE) {
            IPCWireHeader response_header = {};
            memcpy(&response_header, response_wire.data(), sizeof(response_header));
            if (response_header.magic != IPC_WIRE_MAGIC ||
                response_header.version < IPC_WIRE_MIN_COMPATIBLE_VERSION ||
                response_header.header_size < sizeof(IPCWireHeader) ||
                response_header.header_size > bytes_read ||
                response_header.payload_size < IPC_RESPONSE_BASELINE_SIZE ||
                response_header.payload_size > bytes_read - response_header.header_size ||
                bytes_read != response_header.header_size + response_header.payload_size) {
                disconnect();
                continue;
            }
            const uint8_t* payload = response_wire.data() + response_header.header_size;
            size_t response_size = (std::min)(static_cast<size_t>(response_header.payload_size), sizeof(response));
            memcpy(&response, payload, response_size);
            // The payload's last bytes are the LocalView: an older server's struct is shorter than the one known here,
            // a newer one's may be longer.
            if (response.view_bytes != 0 && response_size >= kIpcResponseBeforeMoreCorrectedKeys &&
                response.view_bytes <= response_header.payload_size - kIpcResponseBeforeMoreCorrectedKeys) {
                const uint8_t* end = response_wire.data() + bytes_read;
                response_view_.assign(end - response.view_bytes, end);
                const size_t struct_size = response_header.payload_size - response.view_bytes;
                if (struct_size < response_size) {
                    memset(reinterpret_cast<uint8_t*>(&response) + struct_size, 0, response_size - struct_size);
                    response_size = struct_size;
                }
            }
            constexpr size_t kCandidateExtentPayloadSize =
                offsetof(IPCResponse, candidate_extent_complete) + sizeof(uint32_t);
            const uint64_t returned_end = static_cast<uint64_t>(response.candidate_offset) +
                                          response.candidate_count;
            if (returned_end > (std::numeric_limits<uint32_t>::max)()) {
                disconnect();
                continue;
            }
            if (response_header.payload_size < kCandidateExtentPayloadSize) {
                response.candidate_known_count = (std::max)(
                    response.candidate_total, static_cast<uint32_t>(returned_end));
                response.candidate_extent_state = response.candidate_total > returned_end
                        ? CandidateExtentState::kHasMore
                        : CandidateExtentState::kExhausted;
                response.candidate_extent_complete = 1;
            } else if ((response.candidate_extent_state != CandidateExtentState::kExhausted &&
                        response.candidate_extent_state != CandidateExtentState::kHasMore &&
                        response.candidate_extent_state != CandidateExtentState::kIndeterminate) ||
                       response.candidate_extent_complete > 1 ||
                       response.candidate_known_count < returned_end) {
                disconnect();
                continue;
            }
        } else {
            disconnect();
            continue;
        }

        if (request.session_id != 0 && response.status == IPCStatus::ERR_INVALID_SESSION) {
            session_lost_ = true;
        }

        // Record IPC round-trip time
        auto end = std::chrono::steady_clock::now();
        last_ipc_us_ = std::chrono::duration_cast<std::chrono::microseconds>(end - start).count();

        return true;
    }
    return false;
}

// ============================================================
// High-level commands
// ============================================================
bool IpcClient::start_session(uint32_t& session_id, uint64_t client_capabilities) {
    IPCRequest req = {};
    req.command = IPCCommand::START_SESSION;
    req.client_capabilities = client_capabilities;

    IPCResponse resp = {};
    if (!send_request(req, resp))
        return false;

    if (resp.status != IPCStatus::OK)
        return false;

    session_id = resp.highlighted;
    session_lost_ = false;
    return true;
}

bool IpcClient::end_session(uint32_t session_id) {
    IPCRequest req = {};
    req.command = IPCCommand::END_SESSION;
    req.session_id = session_id;

    IPCResponse resp = {};
    return send_request(req, resp) && resp.status == IPCStatus::OK;
}

bool IpcClient::process_key(uint32_t session_id, uint32_t key_code, uint32_t modifiers,
                            IPCResponse& response, bool is_key_up,
                            CandidateUiContext candidate_ui, const CaretText& caret,
                            bool typed_may_be_logged, uint64_t language_flags) {
    IPCRequest req = {};
    req.command = IPCCommand::PROCESS_KEY;
    req.client_capabilities = language_flags;
    req.session_id = session_id;
    req.key_code = key_code;
    req.modifiers = modifiers;
    req.is_key_up = is_key_up;
    req.candidate_ui = candidate_ui;
    set_caret_text(req, caret);
    if (typed_may_be_logged) req.key_flags |= kKeyTypedMayBeLogged;
    return send_request(req, response);
}

bool IpcClient::select_candidate(uint32_t session_id, int index, IPCResponse& response) {
    IPCRequest req = {};
    req.command = IPCCommand::SELECT_CANDIDATE;
    req.session_id = session_id;
    req.candidate_index = static_cast<uint32_t>(index);
    return send_request(req, response) && response.status == IPCStatus::OK;
}

CandidateSelectionCallResult IpcClient::select_candidate_with_revision(
    uint32_t session_id, int index, uint64_t candidate_revision) {
    IPCRequest request = {};
    request.command = IPCCommand::SELECT_CANDIDATE;
    request.session_id = session_id;
    request.candidate_index = static_cast<uint32_t>(index);
    request.candidate_revision = candidate_revision;

    CandidateSelectionCallResult result;
    result.transport_success = send_request(request, result.response);
    if (result.transport_success) {
        result.status = result.response.status;
    }
    return result;
}

CandidateSelectionCallResult IpcClient::select_global_candidate_with_revision(
    uint32_t session_id, uint32_t global_index, uint64_t candidate_revision) {
    IPCRequest request = {};
    request.command = IPCCommand::SELECT_GLOBAL_CANDIDATE;
    request.session_id = session_id;
    request.candidate_index = global_index;
    request.candidate_revision = candidate_revision;

    CandidateSelectionCallResult result;
    result.transport_success = send_request(request, result.response);
    if (result.transport_success) {
        result.status = result.response.status;
    }
    return result;
}

bool IpcClient::expanded_panel(uint32_t session_id, ExpandedPanelAction action,
                               IPCResponse& response, CandidateUiContext candidate_ui) {
    IPCRequest req = {};
    req.command = IPCCommand::EXPANDED_PANEL;
    req.session_id = session_id;
    req.candidate_index = static_cast<uint32_t>(action);
    req.candidate_ui = candidate_ui;
    return send_request(req, response) && response.status == IPCStatus::OK;
}

bool IpcClient::commit_composition(uint32_t session_id, IPCResponse& response) {
    IPCRequest req = {};
    req.command = IPCCommand::COMMIT_COMPOSITION;
    req.session_id = session_id;
    return send_request(req, response) && response.status == IPCStatus::OK;
}

bool IpcClient::refresh_candidates(uint32_t session_id, IPCResponse& response,
                                   CandidateUiContext candidate_ui) {
    IPCRequest req = {};
    req.command = IPCCommand::REFRESH_CANDIDATES;
    req.session_id = session_id;
    req.candidate_ui = candidate_ui;
    return send_request(req, response) && response.status == IPCStatus::OK;
}

bool IpcClient::voice_status(uint32_t session_id, IPCResponse& response, bool text_in_box) {
    IPCRequest req = {};
    req.command = IPCCommand::VOICE_STATUS;
    req.session_id = session_id;
    req.candidate_index = text_in_box ? kVoiceStatusTextInBox : 0;
    return send_request(req, response) && response.status == IPCStatus::OK;
}

bool IpcClient::voice_cancel(uint32_t session_id) {
    IPCRequest req = {};
    req.command = IPCCommand::VOICE_CANCEL;
    req.session_id = session_id;
    IPCResponse resp = {};
    return send_request(req, resp) && resp.status == IPCStatus::OK;
}

bool IpcClient::clear_composition(uint32_t session_id) {
    IPCRequest req = {};
    req.command = IPCCommand::CLEAR_COMPOSITION;
    req.session_id = session_id;

    IPCResponse resp = {};
    return send_request(req, resp) && resp.status == IPCStatus::OK;
}

bool IpcClient::focus_in(uint32_t session_id, ImeStatus* status) {
    IPCRequest req = {};
    req.command = IPCCommand::FOCUS_IN;
    req.session_id = session_id;

    IPCResponse resp = {};
    if (!send_request(req, resp) || resp.status != IPCStatus::OK) return false;
    if (status) *status = resp.ime_status;
    return true;
}

bool IpcClient::set_input_target(uint32_t session_id, const std::string& app,
                                 const std::string& window_title) {
    IPCRequest req = {};
    req.command = IPCCommand::SET_INPUT_TARGET;
    req.session_id = session_id;
    // Truncated at a UTF-8 character boundary, NUL-terminated.
    auto copy = [](char* dst, size_t size, const std::string& src) {
        size_t n = (std::min)(src.size(), size - 1);
        while (n > 0 && n < src.size() && (static_cast<unsigned char>(src[n]) & 0xC0) == 0x80) {
            --n;
        }
        std::memcpy(dst, src.data(), n);
        dst[n] = '\0';
    };
    copy(req.search_query, sizeof(req.search_query), app);
    copy(req.search_result, sizeof(req.search_result), window_title);
    IPCResponse resp = {};
    return send_request(req, resp);
}

bool IpcClient::set_context(uint32_t session_id, const std::string& text, uint32_t flags) {
    IPCRequest req = {};
    req.command = IPCCommand::SET_CONTEXT;
    req.session_id = session_id;
    req.candidate_index = flags;
    // F4: cut from the end (the most recent text matters), each part on a UTF-8 character: the last
    // ~255 bytes in search_result, the ~255 before them in search_query (an older server joins the
    // two), the older part after the struct.
    const ContextWireParts parts = split_context_text(text);
    std::memcpy(req.search_query, parts.query.data(), parts.query.size());
    std::memcpy(req.search_result, parts.result.data(), parts.result.size());
    if (!parts.head.empty()) {
        req.context_head_offset = static_cast<uint32_t>(sizeof(IPCRequest));
        req.context_head_bytes = static_cast<uint32_t>(parts.head.size());
    }
    IPCResponse resp = {};
    return send_request(req, resp, parts.head) && resp.status == IPCStatus::OK;
}

bool IpcClient::set_text_after_caret(uint32_t session_id, const std::string& text) {
    IPCRequest req = {};
    req.command = IPCCommand::SET_TEXT_AFTER_CARET;
    req.session_id = session_id;
    // The text next to the caret matters: its start, each part ending on a UTF-8 character.
    const auto part_end = [&text](std::size_t start) {
        std::size_t end = (std::min)(text.size(), start + sizeof(req.search_query) - 1);
        while (end > start && end < text.size() && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) --end;
        return end;
    };
    const std::size_t first = part_end(0);
    const std::size_t second = part_end(first);
    std::memcpy(req.search_query, text.data(), first);
    std::memcpy(req.search_result, text.data() + first, second - first);
    IPCResponse resp = {};
    return send_request(req, resp) && resp.status == IPCStatus::OK;
}

bool IpcClient::correction(uint32_t session_id, CorrectionAction action, uint32_t argument, std::string_view tail,
                           IPCResponse& response) {
    IPCRequest req = {};
    req.command = IPCCommand::CORRECTION;
    req.session_id = session_id;
    req.candidate_index = static_cast<uint32_t>(action);
    req.key_code = argument;
    if (tail.size() > kMaxContextHeadBytes) return false;
    if (!tail.empty()) {
        req.context_head_offset = static_cast<uint32_t>(sizeof(IPCRequest));
        req.context_head_bytes = static_cast<uint32_t>(tail.size());
    }
    return send_request(req, response, tail) && response.status == IPCStatus::OK;
}

bool IpcClient::popup(uint32_t session_id, PopupId id, const PopupHit& hit, IPCResponse& response) {
    IPCRequest req = {};
    req.command = IPCCommand::POPUP;
    req.session_id = session_id;
    req.candidate_index = static_cast<uint32_t>(id);
    req.key_code = static_cast<uint32_t>(hit.target);
    req.modifiers = hit.item;
    return send_request(req, response) && response.status == IPCStatus::OK;
}

bool IpcClient::focus_out(uint32_t session_id) {
    IPCRequest req = {};
    req.command = IPCCommand::FOCUS_OUT;
    req.session_id = session_id;

    IPCResponse resp = {};
    return send_request(req, resp);
}

bool IpcClient::toggle_chinese(uint32_t session_id, IPCResponse& response) {
    IPCRequest req = {};
    req.command = IPCCommand::TOGGLE_CHINESE;
    req.session_id = session_id;
    return send_request(req, response);
}

bool IpcClient::set_chinese_mode(uint32_t session_id, bool chinese_mode,
                                  IPCResponse& response) {
    IPCRequest req = {};
    req.command = IPCCommand::SET_CHINESE_MODE;
    req.session_id = session_id;
    req.candidate_index = chinese_mode ? 1u : 0u;
    return send_request(req, response);
}

bool IpcClient::set_language(uint32_t session_id, LanguageCommand language,
                             IPCResponse& response, uint64_t language_flags) {
    IPCRequest req = {};
    req.command = IPCCommand::SET_LANGUAGE;
    req.client_capabilities = language_flags;
    req.session_id = session_id;
    req.candidate_index = static_cast<uint32_t>(language);
    return send_request(req, response);
}

bool IpcClient::set_input_style(uint32_t session_id, bool english_style, bool value,
                                IPCResponse& response, uint64_t language_flags) {
    IPCRequest req = {};
    req.client_capabilities = language_flags;
    req.command = IPCCommand::SET_INPUT_STYLE;
    req.session_id = session_id;
    req.candidate_index = (english_style ? 1u : 0u) | (value ? 2u : 0u);
    return send_request(req, response);
}

bool IpcClient::set_pinyin_style(uint32_t session_id, PinyinStyle style, IPCResponse& response, uint64_t language_flags) {
    IPCRequest req = {};
    req.client_capabilities = language_flags;
    req.command = IPCCommand::SET_INPUT_STYLE;
    req.session_id = session_id;
    req.candidate_index = (style == PinyinStyle::kInitials ? 2u : 0u) |
                          (style == PinyinStyle::kShuangpin ? 4u : 0u);
    return send_request(req, response);
}

bool IpcClient::set_traditional_method(uint32_t session_id, bool zhuyin, IPCResponse& response, uint64_t language_flags) {
    IPCRequest req = {};
    req.client_capabilities = language_flags;
    req.command = IPCCommand::SET_INPUT_STYLE;
    req.session_id = session_id;
    req.candidate_index = zhuyin ? 8u : 16u;
    return send_request(req, response);
}

bool IpcClient::set_traditional_table(uint32_t session_id, uint32_t table, IPCResponse& response, uint64_t language_flags) {
    IPCRequest req = {};
    req.client_capabilities = language_flags;
    req.command = IPCCommand::SET_INPUT_STYLE;
    req.session_id = session_id;
    req.candidate_index = 32u | (table << 8);
    return send_request(req, response);
}

bool IpcClient::toggle_shape(uint32_t session_id, IPCResponse& response, uint64_t language_flags) {
    IPCRequest req = {};
    req.client_capabilities = language_flags;
    req.command = IPCCommand::TOGGLE_SHAPE;
    req.session_id = session_id;
    return send_request(req, response);
}

bool IpcClient::toggle_punct(uint32_t session_id, IPCResponse& response, uint64_t language_flags) {
    IPCRequest req = {};
    req.command = IPCCommand::TOGGLE_PUNCT;
    req.client_capabilities = language_flags;
    req.session_id = session_id;
    return send_request(req, response);
}

bool IpcClient::switch_input_mode(uint32_t session_id, InputMode mode, IPCResponse& response, uint64_t language_flags) {
    IPCRequest req = {};
    req.client_capabilities = language_flags;
    req.command = IPCCommand::SWITCH_INPUT_MODE;
    req.session_id = session_id;
    req.candidate_index = static_cast<uint32_t>(mode);
    return send_request(req, response);
}

bool IpcClient::get_status(uint32_t session_id, IPCResponse& response) {
    IPCRequest req = {};
    req.command = IPCCommand::GET_STATUS;
    req.session_id = session_id;
    return send_request(req, response);
}

bool IpcClient::get_scheme_name(uint32_t session_id, std::wstring* chinese, std::wstring* english) {
    IPCRequest req = {};
    req.command = IPCCommand::GET_SCHEME_NAME;
    req.session_id = session_id;
    auto response = std::make_unique<IPCResponse>();
    if (!send_request(req, *response) || response->status != IPCStatus::OK) return false;
    const auto wide = [](const char* text, std::size_t capacity) {
        const int bytes = static_cast<int>(strnlen(text, capacity));
        std::wstring out;
        if (bytes == 0) return out;
        const int n = MultiByteToWideChar(CP_UTF8, 0, text, bytes, nullptr, 0);
        if (n <= 0) return out;
        out.resize(static_cast<std::size_t>(n));
        MultiByteToWideChar(CP_UTF8, 0, text, bytes, out.data(), n);
        return out;
    };
    *chinese = wide(response->commit_text, sizeof(response->commit_text));
    *english = wide(response->preedit, sizeof(response->preedit));
    return !chinese->empty() || !english->empty();
}

bool IpcClient::sync_caps_lock(uint32_t session_id, bool caps_lock, IPCResponse& response) {
    IPCRequest req = {};
    req.command = IPCCommand::SYNC_CAPS_LOCK;
    req.session_id = session_id;
    if (caps_lock)
        req.modifiers |= 0x08;
    return send_request(req, response);
}

bool IpcClient::ping(IPCResponse* response) {
    IPCRequest req = {};
    req.command = IPCCommand::PING;

    IPCResponse local = {};
    IPCResponse& resp = response ? *response : local;
    return send_request(req, resp) && resp.status == IPCStatus::OK;
}

bool IpcClient::search_candidates(const std::string& query, IPCResponse& response) {
    if (query.size() >= sizeof(IPCRequest::search_query)) {
        return false;
    }

    IPCRequest req = {};
    req.command = IPCCommand::SEARCH_CANDIDATES;
    memcpy(req.search_query, query.data(), query.size());
    req.search_query[query.size()] = '\0';
    return send_request(req, response) && response.status == IPCStatus::OK;
}

bool IpcClient::set_search_result(const std::string& query, const std::string& result) {
    if (query.size() >= sizeof(IPCRequest::search_query) ||
        result.size() >= sizeof(IPCRequest::search_result)) {
        return false;
    }

    IPCRequest req = {};
    req.command = IPCCommand::SEARCH_CANDIDATE_RESULT;
    memcpy(req.search_query, query.data(), query.size());
    memcpy(req.search_result, result.data(), result.size());
    IPCResponse response = {};
    return send_request(req, response) && response.status == IPCStatus::OK;
}

bool IpcClient::open_settings(uint32_t session_id, SettingsPanel panel) {
    IPCRequest request = {};
    request.command = IPCCommand::OPEN_SETTINGS;
    request.session_id = session_id;
    request.candidate_index = static_cast<uint32_t>(panel);

    IPCResponse response = {};
    return send_request(request, response) && response.status == IPCStatus::OK;
}

bool IpcClient::exit_server(uint32_t session_id) {
    IPCRequest request = {};
    request.command = IPCCommand::EXIT_SERVER;
    request.session_id = session_id;

    IPCResponse response = {};
    return send_request(request, response) && response.status == IPCStatus::OK;
}

} // namespace cxxime
