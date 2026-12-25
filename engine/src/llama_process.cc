// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/llama_process.h>

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <regex>

#include "laya/text_util.h"

namespace cxxime {
namespace {

using Clock = std::chrono::steady_clock;

constexpr char kCpuDevice[] = "cpu";

std::wstring wide(const std::string& s) { return laya::utf8_to_wide(s); }

std::string random_key() {
    unsigned char bytes[16] = {};
    BCryptGenRandom(nullptr, bytes, sizeof(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    std::string key;
    char hex[3] = {};
    for (unsigned char b : bytes) {
        std::snprintf(hex, sizeof(hex), "%02x", b);
        key += hex;
    }
    return key;
}

// A port nobody listens on now (the OS picks it).
int free_port() {
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return 0;
    int port = 0;
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s != INVALID_SOCKET) {
        sockaddr_in address = {};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int length = sizeof(address);
        if (bind(s, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0 &&
            getsockname(s, reinterpret_cast<sockaddr*>(&address), &length) == 0) {
            port = ntohs(address.sin_port);
        }
        closesocket(s);
    }
    WSACleanup();
    return port;
}

// CreateProcessW for `command`. A program that cannot run (a DLL missing or damaged) gives an error code, not a system
// dialog on the user's desktop.
bool create_process(std::wstring command, const std::wstring& directory, bool inherit, DWORD flags, STARTUPINFOW& startup,
                    PROCESS_INFORMATION* process) {
    DWORD previous = 0;
    const bool set = SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX, &previous) != 0;
    const bool created = CreateProcessW(nullptr, command.data(), nullptr, nullptr, inherit, CREATE_NO_WINDOW | flags, nullptr,
                                        directory.c_str(), &startup, process) != 0;
    const DWORD error = GetLastError();
    if (set) SetThreadErrorMode(previous, nullptr);
    SetLastError(error);
    return created;
}

// Runs `command` without a window and returns what it printed (stdout and stderr).
std::string run_and_capture(const std::wstring& command, const std::wstring& directory, int timeout_ms) {
    SECURITY_ATTRIBUTES inherit = {sizeof(inherit), nullptr, TRUE};
    HANDLE read = nullptr, write = nullptr;
    if (!CreatePipe(&read, &write, &inherit, 0)) return {};
    SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW startup = {sizeof(startup)};
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = write;
    startup.hStdError = write;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION process = {};
    const bool started = create_process(command, directory, true, 0, startup, &process);
    CloseHandle(write);
    std::string out;
    if (started) {
        char buf[4096];
        DWORD n = 0;
        while (ReadFile(read, buf, sizeof(buf), &n, nullptr) && n > 0) out.append(buf, n);
        if (WaitForSingleObject(process.hProcess, static_cast<DWORD>(timeout_ms)) != WAIT_OBJECT_0) {
            TerminateProcess(process.hProcess, 1);
        }
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
    CloseHandle(read);
    return out;
}

// "Vulkan1" for the card `device_key` (its name, or "<name> #2" for the second of a model),
// matched by name against llama-server --list-devices.
std::string vulkan_device(const std::wstring& server, const std::wstring& directory, const std::string& device_key,
                          std::string* error) {
    std::string name = device_key;
    int nth = 1;
    const std::regex numbered(R"((.*) #(\d+))");
    std::smatch m;
    if (std::regex_match(device_key, m, numbered)) {
        name = m[1];
        nth = std::stoi(m[2]);
    }
    const std::string listing = run_and_capture(L"\"" + server + L"\" --list-devices", directory, 30000);
    const std::regex device_line(R"(^\s*(Vulkan\d+):\s*(.+?)\s*\(\d+ MiB)");
    int seen = 0;
    size_t start = 0;
    while (start < listing.size()) {
        size_t end = listing.find('\n', start);
        if (end == std::string::npos) end = listing.size();
        const std::string line = listing.substr(start, end - start);
        start = end + 1;
        if (std::regex_search(line, m, device_line) && m[2] == name && ++seen == nth) return m[1];
    }
    if (error) *error = "graphics card not found by Vulkan: " + device_key;
    return {};
}

struct Http {
    HINTERNET session = nullptr;
    int port = 0;
    std::wstring headers;  // with the key
};

// One request. WinHTTP works on threads of its own and the waiting is done here, because its own time limits are
// only looked at every four seconds (measured), and a wait must end when *cancel is set.
class Exchange {
public:
    Exchange(int timeout_ms, const std::atomic<bool>* cancel)
        : deadline_(Clock::now() + std::chrono::milliseconds(timeout_ms)), cancel_(cancel) {}

    ~Exchange() {
        if (request_) {
            // Ends what is under way and, when the answer is not complete, the connection. WinHTTP uses this object
            // until it says that the handle is closed.
            WinHttpCloseHandle(request_);
            WaitForSingleObject(closed_, INFINITE);
        }
        if (connection_) WinHttpCloseHandle(connection_);
        CloseHandle(done_);
        CloseHandle(closed_);
    }

    Exchange(const Exchange&) = delete;
    Exchange& operator=(const Exchange&) = delete;

    // POST (or GET when body is null) on 127.0.0.1, until the headers of the answer are there: its status, or 0 when
    // none came. `body` stays the caller's until this object is gone.
    int send(const Http& http, const wchar_t* path, const std::string* body) {
        connection_ = WinHttpConnect(http.session, L"127.0.0.1", static_cast<INTERNET_PORT>(http.port), 0);
        if (!connection_) return 0;
        HINTERNET request = WinHttpOpenRequest(connection_, body ? L"POST" : L"GET", path, nullptr,
                                               WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0);
        if (!request) return 0;
        // A connection of its own: on a kept one about one request in 500 failed at once (12152, no valid answer).
        DWORD no_keep_alive = WINHTTP_DISABLE_KEEP_ALIVE;
        WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &no_keep_alive, sizeof(no_keep_alive));
        DWORD_PTR self = reinterpret_cast<DWORD_PTR>(this);
        if (!WinHttpSetOption(request, WINHTTP_OPTION_CONTEXT_VALUE, &self, sizeof(self)) ||
            WinHttpSetStatusCallback(request, on_status,
                                     WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES, 0) ==
                WINHTTP_INVALID_STATUS_CALLBACK) {
            WinHttpCloseHandle(request);
            return 0;
        }
        request_ = request;
        WinHttpSetTimeouts(request_, 0, 0, 0, 0);  // none: wait_for() has the limit
        const DWORD size = body ? static_cast<DWORD>(body->size()) : 0;
        if (!wait_for(WinHttpSendRequest(request_, http.headers.c_str(), static_cast<DWORD>(-1),
                                         body ? const_cast<char*>(body->data()) : WINHTTP_NO_REQUEST_DATA, size, size, 0)) ||
            !wait_for(WinHttpReceiveResponse(request_, nullptr))) {
            return 0;
        }
        DWORD status = 0;
        DWORD status_size = sizeof(status);
        WinHttpQueryHeaders(request_, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX);
        return static_cast<int>(status);
    }

    // The next piece of the answer; empty at its end, and when the time is over or *cancel is set.
    std::string read() {
        if (!wait_for(WinHttpQueryDataAvailable(request_, nullptr)) || count_ == 0) return {};
        buffer_.resize(count_);
        if (!wait_for(WinHttpReadData(request_, buffer_.data(), count_, nullptr))) return {};
        return buffer_.substr(0, count_);
    }

private:
    // On a thread of WinHTTP: a step is done, or the handle is closed.
    static void CALLBACK on_status(HINTERNET, DWORD_PTR context, DWORD status, LPVOID info, DWORD length) {
        Exchange* self = reinterpret_cast<Exchange*>(context);
        if (!self) return;
        switch (status) {
            case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
                SetEvent(self->closed_);
                return;
            case WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE:
                self->count_ = *static_cast<DWORD*>(info);
                break;
            case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
                self->count_ = length;
                break;
            case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
                self->failed_ = true;
                break;
            case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
            case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
                break;
            default:
                return;
        }
        SetEvent(self->done_);
    }

    // Waits for the step just begun.
    bool wait_for(BOOL begun) {
        constexpr long long kCancelLookMs = 20;
        while (begun) {
            // Rounded up: given up a moment early, the caller would not see that its time is over.
            const long long left = std::chrono::ceil<std::chrono::milliseconds>(deadline_ - Clock::now()).count();
            if (left <= 0 || (cancel_ && *cancel_)) return false;
            if (WaitForSingleObject(done_, static_cast<DWORD>((std::min)(left, kCancelLookMs))) == WAIT_OBJECT_0) {
                return !failed_;
            }
        }
        return false;
    }

    const Clock::time_point deadline_;
    const std::atomic<bool>* const cancel_;
    HINTERNET connection_ = nullptr;
    HINTERNET request_ = nullptr;
    HANDLE done_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE closed_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::atomic<bool> failed_{false};
    std::atomic<DWORD> count_{0};  // the bytes of the step: there to read, then read
    std::string buffer_;
};

}  // namespace

struct LlamaProcess::Impl {
    HANDLE job = nullptr;
    HANDLE process = nullptr;
    Http http;
    std::string device;
};

LlamaProcess::LlamaProcess() : impl_(new Impl) {
    impl_->http.session = WinHttpOpen(L"ZhiyiIME", WINHTTP_ACCESS_TYPE_NO_PROXY,
                                      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
}

LlamaProcess::~LlamaProcess() {
    stop();
    if (impl_->http.session) WinHttpCloseHandle(impl_->http.session);
}

bool LlamaProcess::running() const {
    return impl_->process && WaitForSingleObject(impl_->process, 0) == WAIT_TIMEOUT;
}

bool LlamaProcess::crashed() const {
    DWORD code = 0;
    return impl_->process && !running() && GetExitCodeProcess(impl_->process, &code) && code != 0;
}

const std::string& LlamaProcess::device() const { return impl_->device; }

void LlamaProcess::stop() {
    if (impl_->job) {
        TerminateJobObject(impl_->job, 0);
        CloseHandle(impl_->job);
        impl_->job = nullptr;
    }
    if (impl_->process) {
        WaitForSingleObject(impl_->process, 5000);
        CloseHandle(impl_->process);
        impl_->process = nullptr;
    }
    impl_->device.clear();
}

bool LlamaProcess::start(const Launch& launch, std::string* error) {
    stop();
    const std::wstring dir = launch.server.substr(0, launch.server.find_last_of(L'\\'));
    const bool cpu = launch.device == kCpuDevice;
    const std::string device = cpu ? "none" : vulkan_device(launch.server, dir, launch.device, error);
    if (device.empty()) return false;
    const int port = free_port();
    if (port == 0) {
        if (error) *error = "no free port";
        return false;
    }
    impl_->http.port = port;
    const std::wstring key = wide(random_key());
    impl_->http.headers = L"Content-Type: application/json\r\nAuthorization: Bearer " + key;

    // A job that ends the model server with this process, whatever happens to it.
    impl_->job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(impl_->job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));

    // --cache-ram 0: no prompt cache in memory. Its default (8 GB) grew the server to several GB
    // over a long session; the prompts are short, so it saves nothing.
    std::wstring command = L"\"" + launch.server + L"\" -m \"" + launch.model + L"\" --device " + wide(device) +
                           (cpu ? L" -ngl 0 -t " + std::to_wstring(launch.threads) : L" -ngl 99") + launch.arguments +
                           L" --cache-ram 0 --host 127.0.0.1 --port " + std::to_wstring(port) +
                           L" --api-key " + key + L" --no-webui --offline --log-disable";
    STARTUPINFOW startup = {sizeof(startup)};
    PROCESS_INFORMATION process = {};
    if (!create_process(command, dir, false, CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS, startup, &process)) {
        if (error) *error = "cannot start llama-server: " + std::to_string(GetLastError());
        stop();
        return false;
    }
    AssignProcessToJobObject(impl_->job, process.hProcess);
    ResumeThread(process.hThread);
    CloseHandle(process.hThread);
    impl_->process = process.hProcess;

    const auto deadline = Clock::now() + std::chrono::milliseconds(launch.start_timeout_ms);
    for (;;) {
        int status = 0;
        request(L"/health", nullptr, 1000, &status);
        if (status == 200) break;
        const bool cancelled = launch.cancel && *launch.cancel;
        if (cancelled || !running() || Clock::now() > deadline) {
            if (error) {
                *error = cancelled ? "cancelled" : running() ? "llama-server did not get ready" : "llama-server exited";
            }
            stop();
            return false;
        }
        Sleep(100);
    }
    impl_->device = launch.device;
    return true;
}

std::string LlamaProcess::request(const wchar_t* path, const std::string* body, int timeout_ms, int* status) const {
    std::string response;
    Exchange exchange(timeout_ms, nullptr);
    *status = exchange.send(impl_->http, path, body);
    if (*status == 0) return response;
    for (std::string chunk = exchange.read(); !chunk.empty(); chunk = exchange.read()) response += chunk;
    return response;
}

void LlamaProcess::stream(const wchar_t* path, const std::string& body, int timeout_ms,
                          const std::atomic<bool>* cancel,
                          const std::function<bool(const std::string& line)>& on_line, int* status) const {
    Exchange exchange(timeout_ms, cancel);
    *status = exchange.send(impl_->http, path, &body);
    if (*status == 0) return;
    std::string pending;  // the start of a line whose end has not come yet
    for (std::string chunk = exchange.read(); !chunk.empty(); chunk = exchange.read()) {
        pending += chunk;
        size_t start = 0;
        for (size_t end; (end = pending.find('\n', start)) != std::string::npos; start = end + 1) {
            if (cancel && *cancel) return;
            const size_t length = end - start - (end > start && pending[end - 1] == '\r' ? 1 : 0);
            if (!on_line(pending.substr(start, length))) return;
        }
        pending.erase(0, start);
    }
}

}  // namespace cxxime
