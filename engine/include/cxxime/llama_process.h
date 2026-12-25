// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// llama.cpp's llama-server.exe as a child process, asked over HTTP on 127.0.0.1 with a random key: for the
// offline translator (machine_translation.h) and 高级模型 (uni_model.h). What is asked is theirs.
#ifndef CXXIME_LLAMA_PROCESS_H_
#define CXXIME_LLAMA_PROCESS_H_

#include <atomic>
#include <functional>
#include <memory>
#include <string>

namespace cxxime {

// One llama-server.exe on 127.0.0.1, ended with this process (a job object). request(), stream() and running() may run
// on several threads at once; start() and stop() never while another call is running (the owner sees to it).
class LlamaProcess {
public:
    struct Launch {
        std::wstring server;           // its folder is the working folder
        std::wstring model;
        std::string device;            // "cpu", or a card key (gpu_adapters.h)
        int threads = 4;               // on the processor
        std::wstring arguments;        // after -ngl/-t, starting with a space
        int start_timeout_ms = 60000;
        const std::atomic<bool>* cancel = nullptr;  // looked at while it starts
    };
    LlamaProcess();
    ~LlamaProcess();
    LlamaProcess(const LlamaProcess&) = delete;
    LlamaProcess& operator=(const LlamaProcess&) = delete;

    bool start(const Launch& launch, std::string* error);  // until /health answers; no warm-up
    void stop();
    bool running() const;
    bool crashed() const;  // gone by itself; Settings ends one with exit code 0 (end_model_servers)
    const std::string& device() const;
    // The answer's body; *status 0 when there was none after timeout_ms in all. body nullptr: GET.
    std::string request(const wchar_t* path, const std::string* body, int timeout_ms, int* status) const;
    // The same, line by line. Ends early when *cancel is set (also while it waits), after timeout_ms in all, or when
    // on_line returns false: the connection is closed by this thread and llama-server stops writing. While it reads a
    // long prompt it only notices that afterwards (seconds on a slow processor), and the slot stays taken so long.
    void stream(const wchar_t* path, const std::string& body, int timeout_ms, const std::atomic<bool>* cancel,
                const std::function<bool(const std::string& line)>& on_line, int* status) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace cxxime

#endif  // CXXIME_LLAMA_PROCESS_H_
