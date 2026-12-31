// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_IPC_SERVER_H_
#define CXXIME_IPC_SERVER_H_

#include <atomic>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <windows.h>

#include <cxxime/ipc_protocol.h>
#include <cxxime/pipe_names.h>

namespace cxxime {

// #134. A local, stable digest for a packaged app or a full Win32 process image.
// An empty result must never be used as a shared key.
std::string app_language_key(std::wstring_view app_id, std::wstring_view image);

class IpcServer {
public:
    using RequestHandler = std::function<IPCResponse(const IPCRequest&)>;
    // Only valid for the duration of this request. Empty unless starting a session
    // or addressing one on this pipe. false forgets the key without looking it up.
    using AppKey = std::function<std::string(bool enabled)>;
    // F4: also gets what the request carries after the struct (SET_CONTEXT's head, validated by
    // context_head_of; empty otherwise). `tail` points into the read buffer and is valid only during
    // the call: copy it before handing it to anything asynchronous.
    // `view` (empty): the bytes to send after the answer (view_wire.h).
    using RequestHandlerEx =
        std::function<IPCResponse(const IPCRequest&, std::string_view tail, std::string* view, const AppKey&)>;
    using DisconnectHandler = std::function<void(uint32_t)>;

    IpcServer() = default;
    ~IpcServer();

    IpcServer(const IpcServer&) = delete;
    IpcServer& operator=(const IpcServer&) = delete;

    bool start(const std::wstring& pipe_name = IPC_PIPE_BASE_NAME);
    void stop();
    void set_handler(RequestHandler handler);
    // Preferred over set_handler's handler when both are set.
    void set_handler_ex(RequestHandlerEx handler);
    void set_disconnect_handler(DisconnectHandler handler);

private:
    struct ClientContext {
        HANDLE pipe = nullptr;
        OVERLAPPED ol = {};
        std::vector<uint8_t> read_buffer;
        std::vector<uint8_t> write_buffer;
        IPCRequest request = {};
        IPCResponse response = {};
        std::string view;
        std::vector<uint32_t> session_ids;
        std::optional<std::string> app_key;  // cache failures too, until disconnect or disabled
        bool read_pending = true;
    };

    // `first_pipe`: the instance start() made (INVALID_HANDLE_VALUE when that failed).
    void accept_loop(HANDLE first_pipe);
    void worker_loop();
    void add_context(ClientContext* ctx);
    void remove_context(ClientContext* ctx);
    void cleanup_client(ClientContext* ctx);

    std::wstring pipe_name_;
    RequestHandler handler_;
    RequestHandlerEx handler_ex_;
    DisconnectHandler disconnect_handler_;

    HANDLE iocp_ = nullptr;
    std::thread accept_thread_;
    std::vector<std::thread> workers_;
    std::atomic<bool> running_{false};

    std::mutex contexts_mutex_;
    std::vector<ClientContext*> contexts_;
};

} // namespace cxxime

#endif // CXXIME_IPC_SERVER_H_
