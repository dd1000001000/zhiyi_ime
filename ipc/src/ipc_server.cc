// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
//
// IOCP-based named pipe IPC server.
// Accept loop uses overlapped ConnectNamedPipe and hands connected clients to IOCP.
// All client I/O uses overlapped ReadFile/WriteFile serviced by an IOCP
// thread pool. A read_pending flag on the context distinguishes read vs.
// write completions so a single OVERLAPPED can be reused per client.
// No FlushFileBuffers — message-mode pipe preserves boundaries without it.

#include <cxxime/ipc_server.h>

#include <cxxime/context_wire.h>
#include <cxxime/view_wire.h>

#include <algorithm>
#include <cstring>

#include <windows.h>
#include <appmodel.h>
#include <bcrypt.h>

#include "security_attributes.h"

namespace cxxime {

std::string app_language_key(std::wstring_view app_id, std::wstring_view image) {
    // No PID, window title or user text in the key. Preserve version directories:
    // different installations with the same executable name may be different apps.
    std::wstring value;
    if (!app_id.empty()) {
        value = L"app:";
        value.append(app_id);
    } else {
        if (image.empty() || image.size() > 32768) return {};
        std::wstring path(image);
        std::replace(path.begin(), path.end(), L'/', L'\\');
        if (path.compare(0, 8, L"\\\\?\\UNC\\") == 0) path.replace(0, 8, L"\\\\");
        else if (path.compare(0, 4, L"\\\\?\\") == 0) path.erase(0, 4);
        if (path.compare(0, 2, L"\\\\") != 0 &&
            (path.size() < 4 || path[1] != L':' || path[2] != L'\\')) return {};
        const auto name = path.substr(path.find_last_of(L'\\') + 1);
        if (name.empty()) return {};
        // The pipe identifies the host, not the software using it. With no app
        // identity these hosts can only have a session-local language.
        for (const auto host : {L"ApplicationFrameHost.exe", L"TextInputHost.exe", L"RuntimeBroker.exe",
                                L"ctfmon.exe", L"WWAHost.exe", L"dllhost.exe", L"rundll32.exe",
                                L"msedgewebview2.exe", L"javaw.exe", L"java.exe"}) {
            if (CompareStringOrdinal(name.c_str(), -1, host, -1, TRUE) == CSTR_EQUAL) return {};
        }
        const int n = static_cast<int>(path.size());
        const int size = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, path.data(), n,
                                       nullptr, 0, nullptr, nullptr, 0);
        if (!size) return {};
        value = L"exe:";
        value.resize(4 + size);
        if (!LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, path.data(), n,
                           value.data() + 4, size, nullptr, nullptr, 0)) return {};
    }
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) return {};
    unsigned char digest[32] = {};
    const NTSTATUS status = BCryptHash(algorithm, nullptr, 0, reinterpret_cast<PUCHAR>(value.data()),
                                       static_cast<ULONG>(value.size() * sizeof(wchar_t)), digest, sizeof(digest));
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (!BCRYPT_SUCCESS(status)) return {};
    constexpr char hex[] = "0123456789abcdef";
    std::string key;
    key.reserve(64);
    for (unsigned char byte : digest) {
        key += hex[byte >> 4];
        key += hex[byte & 15];
    }
    return key;
}

namespace {

std::string client_app_key(HANDLE pipe) {
    ULONG pid = 0;
    if (!GetNamedPipeClientProcessId(pipe, &pid) || !pid) return {};
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    struct CloseProcess {
        HANDLE handle;
        ~CloseProcess() { CloseHandle(handle); }
    } close{process};

    UINT32 count = 0;
    const LONG result = GetApplicationUserModelId(process, &count, nullptr);
    if (result == ERROR_INSUFFICIENT_BUFFER && count > 1) {
        std::vector<wchar_t> id(count);
        if (GetApplicationUserModelId(process, &count, id.data()) != ERROR_SUCCESS) return {};
        return app_language_key(id.data(), {});
    }
    if (result != APPMODEL_ERROR_NO_APPLICATION && result != APPMODEL_ERROR_NO_PACKAGE) return {};
    std::vector<wchar_t> image(MAX_PATH);
    for (;;) {
        DWORD length = static_cast<DWORD>(image.size());
        if (QueryFullProcessImageNameW(process, 0, image.data(), &length)) {
            return app_language_key({}, std::wstring_view(image.data(), length));
        }
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || image.size() >= 32768) return {};
        image.resize((std::min)(image.size() * 2, size_t{32768}));
    }
}

constexpr DWORD kAcceptWaitMs = 100;
constexpr size_t kMaxIpcMessage = 65536;

// `payload` / `payload_size`: the bytes after the wire header (the struct first, then e.g. a
// SET_CONTEXT head).
bool decode_request(const uint8_t* data, size_t size, IPCRequest* request,
                    const uint8_t** payload = nullptr, size_t* payload_size = nullptr) {
    if (!data || !request) {
        return false;
    }
    *request = {};

    if (size >= sizeof(IPCWireHeader) + IPC_REQUEST_BASELINE_SIZE) {
        IPCWireHeader header = {};
        memcpy(&header, data, sizeof(header));
        if (header.magic != IPC_WIRE_MAGIC ||
            header.version < IPC_WIRE_MIN_COMPATIBLE_VERSION ||
            header.header_size < sizeof(IPCWireHeader) || header.header_size > size ||
            header.payload_size < IPC_REQUEST_BASELINE_SIZE ||
            header.payload_size > size - header.header_size ||
            size != header.header_size + header.payload_size) {
            return false;
        }
        const size_t request_size =
            (std::min)(static_cast<size_t>(header.payload_size), sizeof(*request));
        memcpy(request, data + header.header_size, request_size);
        // An older client's SET_CONTEXT head where later fields would be: those read as 0.
        clear_fields_after_context_head(request, request_size);
        if (payload) *payload = data + header.header_size;
        if (payload_size) *payload_size = header.payload_size;
        return true;
    }

    return false;
}

// `view` goes after the struct; one no client could read is left out (encode_local_view keeps to the size).
void encode_response(IPCResponse response, const std::string& view, std::vector<uint8_t>* wire) {
    const size_t view_size = view.size() <= kMaxLocalViewBytes ? view.size() : 0;
    response.view_bytes = static_cast<uint32_t>(view_size);
    IPCWireHeader header = {};
    header.payload_size = static_cast<uint32_t>(sizeof(response) + view_size);
    wire->resize(sizeof(header) + header.payload_size);
    memcpy(wire->data(), &header, sizeof(header));
    memcpy(wire->data() + sizeof(header), &response, sizeof(response));
    memcpy(wire->data() + sizeof(header) + sizeof(response), view.data(), view_size);
}

HANDLE create_pipe_instance(const std::wstring& pipe_name, SecurityAttributes& sa) {
    return CreateNamedPipeW(
        pipe_name.c_str(),
        PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT |
            PIPE_REJECT_REMOTE_CLIENTS,
        PIPE_UNLIMITED_INSTANCES,
        kMaxIpcResponseWire, kMaxIpcMessage, 0,
        sa.get());
}

void unblock_accept_thread(const std::wstring& pipe_name) {
    for (int i = 0; i < 50; ++i) {
        HANDLE dummy = CreateFileW(pipe_name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                   OPEN_EXISTING, 0, nullptr);
        if (dummy != INVALID_HANDLE_VALUE) {
            CloseHandle(dummy);
            return;
        }
        Sleep(10);
    }
}

bool connect_pipe_instance(HANDLE pipe, const std::atomic<bool>& running) {
    OVERLAPPED ol = {};
    ol.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ol.hEvent)
        return false;

    bool connected = false;
    BOOL ok = ConnectNamedPipe(pipe, &ol);
    if (ok) {
        connected = true;
    } else {
        DWORD err = GetLastError();
        if (err == ERROR_PIPE_CONNECTED) {
            connected = true;
        } else if (err == ERROR_IO_PENDING) {
            while (running.load(std::memory_order_acquire)) {
                DWORD wait = WaitForSingleObject(ol.hEvent, kAcceptWaitMs);
                if (wait == WAIT_OBJECT_0) {
                    DWORD bytes = 0;
                    connected = GetOverlappedResult(pipe, &ol, &bytes, FALSE) != FALSE;
                    break;
                }
                if (wait != WAIT_TIMEOUT)
                    break;
            }
            if (!connected && !running.load(std::memory_order_acquire)) {
                CancelIoEx(pipe, &ol);
                DWORD bytes = 0;
                GetOverlappedResult(pipe, &ol, &bytes, TRUE);
            }
        }
    }

    CloseHandle(ol.hEvent);
    return connected;
}

} // namespace

// ============================================================
// Lifecycle
// ============================================================
IpcServer::~IpcServer() {
    stop();
}

bool IpcServer::start(const std::wstring& pipe_name) {
    pipe_name_ = make_user_pipe_name(pipe_name);

    iocp_ = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 0);
    if (!iocp_)
        return false;

    running_ = true;

    // Worker pool: 2–4 threads, scaled to hardware
    unsigned int n = std::thread::hardware_concurrency();
    unsigned int num_workers = (std::max)(2u, (std::min)(n, 4u));
    for (unsigned int i = 0; i < num_workers; ++i) {
        workers_.emplace_back(&IpcServer::worker_loop, this);
    }

    // The first instance exists before start() returns: a client connecting right after it (the
    // TSF after the server starts, tests) would otherwise find no pipe, and WaitNamedPipe fails at
    // once instead of waiting, until the accept thread got to run.
    SecurityAttributes sa;
    HANDLE first_pipe = create_pipe_instance(pipe_name_, sa);
    accept_thread_ = std::thread(&IpcServer::accept_loop, this, first_pipe);
    return true;
}

void IpcServer::stop() {
    if (!running_.exchange(false))
        return;

    // 1. Unblock accept thread's pending ConnectNamedPipe wait.
    if (accept_thread_.joinable()) {
        unblock_accept_thread(pipe_name_);
        accept_thread_.join();
    }

    // 2. Cancel all pending client I/O (pending overlapped reads)
    {
        std::lock_guard<std::mutex> lk(contexts_mutex_);
        for (auto* ctx : contexts_) {
            CancelIoEx(ctx->pipe, &ctx->ol);
        }
    }

    // 3. Post sentinels to wake every worker
    for (size_t i = 0; i < workers_.size(); ++i) {
        PostQueuedCompletionStatus(iocp_, 0, 0, nullptr);
    }

    // 4. Workers process cancelled completions + sentinels, then exit
    for (auto& t : workers_) {
        if (t.joinable())
            t.join();
    }
    workers_.clear();

    // 5. Clean up any remaining contexts
    std::vector<ClientContext*> remaining_contexts;
    {
        std::lock_guard<std::mutex> lk(contexts_mutex_);
        remaining_contexts.swap(contexts_);
    }
    for (auto* ctx : remaining_contexts) {
        cleanup_client(ctx);
    }

    // 6. Release IOCP
    if (iocp_) {
        CloseHandle(iocp_);
        iocp_ = nullptr;
    }
}

void IpcServer::set_handler(RequestHandler handler) {
    handler_ = std::move(handler);
}

void IpcServer::set_handler_ex(RequestHandlerEx handler) {
    handler_ex_ = std::move(handler);
}

void IpcServer::set_disconnect_handler(DisconnectHandler handler) {
    disconnect_handler_ = std::move(handler);
}

// ============================================================
// Accept loop — synchronous accept (infrequent, simple)
// ============================================================
void IpcServer::accept_loop(HANDLE first_pipe) {
    SecurityAttributes sa;

    while (running_.load()) {
        HANDLE pipe = first_pipe != INVALID_HANDLE_VALUE ? first_pipe
                                                         : create_pipe_instance(pipe_name_, sa);
        first_pipe = INVALID_HANDLE_VALUE;

        if (pipe == INVALID_HANDLE_VALUE) {
            if (!running_.load()) break;
            Sleep(100);
            continue;
        }

        if (!connect_pipe_instance(pipe, running_)) {
            CloseHandle(pipe);
            if (!running_.load()) break;
            Sleep(10);
            continue;
        }

        if (!running_.load()) {
            CloseHandle(pipe);
            break;
        }

        // Bind to IOCP
        if (!CreateIoCompletionPort(pipe, iocp_, 0, 0)) {
            DisconnectNamedPipe(pipe);
            CloseHandle(pipe);
            continue;
        }

        auto* ctx = new ClientContext{};
        ctx->pipe = pipe;
        ctx->read_buffer.resize(kMaxIpcMessage);

        add_context(ctx);

        // Post initial overlapped read
        DWORD bytes = 0;
        if (!ReadFile(pipe, ctx->read_buffer.data(),
                      static_cast<DWORD>(ctx->read_buffer.size()), &bytes, &ctx->ol)) {
            if (GetLastError() != ERROR_IO_PENDING) {
                cleanup_client(ctx);
            }
        }
    }
    if (first_pipe != INVALID_HANDLE_VALUE) {
        CloseHandle(first_pipe);  // stopped before the loop ran
    }
}

// ============================================================
// Worker loop — services IOCP completions (reads and writes)
// ============================================================
void IpcServer::worker_loop() {
    while (true) {
        DWORD bytes = 0;
        ULONG_PTR key = 0;
        OVERLAPPED* ol = nullptr;

        BOOL ok = GetQueuedCompletionStatus(iocp_, &bytes, &key, &ol, INFINITE);

        if (!ol)
            break; // Sentinel — shutdown

        auto* ctx = reinterpret_cast<ClientContext*>(
            reinterpret_cast<char*>(ol) - offsetof(ClientContext, ol));

        if (!ok || (ctx->read_pending && bytes == 0)) {
            cleanup_client(ctx);
            continue;
        }

        if (ctx->read_pending) {
            // Read completed — dispatch to handler, post overlapped write
            const uint8_t* payload = nullptr;
            size_t payload_size = 0;
            if (!decode_request(ctx->read_buffer.data(), bytes, &ctx->request, &payload, &payload_size)) {
                cleanup_client(ctx);
                continue;
            }
            ctx->view.clear();
            if (handler_ex_) {
                bool malformed = false;
                const std::string head = context_head_of(ctx->request, payload, payload_size, &malformed);
                if (malformed) {
                    OutputDebugStringA("[ZhiyiIME] ipc: SET_CONTEXT head fields out of range, head dropped\n");
                }
                AppKey app_key;
                if (ctx->request.command == IPCCommand::START_SESSION ||
                    std::find(ctx->session_ids.begin(), ctx->session_ids.end(),
                              ctx->request.session_id) != ctx->session_ids.end()) {
                    // Only one operation is in flight on this connection. Do not
                    // query a process at all while language memory is global.
                    app_key = [ctx](bool enabled) -> std::string {
                        if (!enabled) {
                            ctx->app_key.reset();
                            return {};
                        }
                        if (!ctx->app_key) ctx->app_key = client_app_key(ctx->pipe);
                        return *ctx->app_key;
                    };
                }
                ctx->response = handler_ex_(ctx->request, head, &ctx->view, app_key);
            } else if (handler_) {
                ctx->response = handler_(ctx->request);
            } else {
                memset(&ctx->response, 0, sizeof(ctx->response));
                ctx->response.status = IPCStatus::ERR_ENGINE_NOT_INITIALIZED;
            }
            if (ctx->request.command == IPCCommand::START_SESSION &&
                ctx->response.status == IPCStatus::OK && ctx->response.highlighted != 0) {
                ctx->session_ids.push_back(ctx->response.highlighted);
            } else if (ctx->request.command == IPCCommand::END_SESSION) {
                const auto found = std::find(ctx->session_ids.begin(), ctx->session_ids.end(),
                                             ctx->request.session_id);
                if (found != ctx->session_ids.end()) {
                    ctx->session_ids.erase(found);
                }
            }

            ctx->read_pending = false;
            encode_response(ctx->response, ctx->view, &ctx->write_buffer);
            DWORD written = 0;
            if (!WriteFile(ctx->pipe, ctx->write_buffer.data(),
                           static_cast<DWORD>(ctx->write_buffer.size()), &written, &ctx->ol)) {
                if (GetLastError() != ERROR_IO_PENDING) {
                    cleanup_client(ctx);
                }
            }
        } else {
            // Write completed — post next overlapped read
            ctx->read_pending = true;
            DWORD bytes_read = 0;
            if (!ReadFile(ctx->pipe, ctx->read_buffer.data(),
                          static_cast<DWORD>(ctx->read_buffer.size()), &bytes_read, &ctx->ol)) {
                if (GetLastError() != ERROR_IO_PENDING) {
                    cleanup_client(ctx);
                }
            }
        }
    }
}

// ============================================================
// Context tracking — mutex-protected list
// ============================================================
void IpcServer::add_context(ClientContext* ctx) {
    std::lock_guard<std::mutex> lk(contexts_mutex_);
    contexts_.push_back(ctx);
}

void IpcServer::remove_context(ClientContext* ctx) {
    std::lock_guard<std::mutex> lk(contexts_mutex_);
    auto it = std::find(contexts_.begin(), contexts_.end(), ctx);
    if (it != contexts_.end())
        contexts_.erase(it);
}

void IpcServer::cleanup_client(ClientContext* ctx) {
    remove_context(ctx);
    if (ctx->pipe) {
        DisconnectNamedPipe(ctx->pipe);
        CloseHandle(ctx->pipe);
        ctx->pipe = nullptr;
    }
    if (disconnect_handler_) {
        for (uint32_t session_id : ctx->session_ids) {
            disconnect_handler_(session_id);
        }
    }
    delete ctx;
}

} // namespace cxxime
