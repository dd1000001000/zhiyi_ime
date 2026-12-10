// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// One model plugin's process and its three pipes. The program runs without a window, at below
// normal priority, in a job that ends it (and whatever it started) with this object or this
// process; it inherits nothing but its standard handles. Each pipe has a thread of its own, so
// write() never waits for the program: lines are queued for the writer, the lines of stdout are
// handed to `on_line`, and stderr is appended to a size-capped log file.
#ifndef CXXIME_SERVER_PLUGIN_PROCESS_H_
#define CXXIME_SERVER_PLUGIN_PROCESS_H_

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <windows.h>

namespace cxxime::plugin {

struct ProcessSpec {
    std::wstring program;       // the .exe's absolute path
    std::wstring command_line;  // quoted, the program first
    std::wstring folder;        // the current directory
    std::vector<std::pair<std::wstring, std::wstring>> env;  // over this process's, in order
    std::wstring log_path;                                   // stderr; empty = discarded
    std::size_t max_line = 1024 * 1024;                      // of stdout, without the line break
    std::size_t log_cap = 1024 * 1024;
    // F3 (6.4): called on the writer thread after each line was written (the host then hands over the next
    // packets of a voice stream). Empty = not called.
    std::function<void()> on_written;
};

class Process {
public:
    // Called on the reader thread with each non-empty line of stdout, without its "\n" or "\r\n".
    using LineHandler = std::function<void(std::string line)>;
    // Called on the reader thread once when a line is over max_line; nothing more is read.
    using FaultHandler = std::function<void()>;

    // nullptr when the program cannot be started (`error`: the Win32 code).
    static std::unique_ptr<Process> start(const ProcessSpec& spec, LineHandler on_line,
                                          FaultHandler on_fault, unsigned long* error);
    // Ends the program and joins the threads; never waits for the program to cooperate.
    ~Process();

    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;

    void write(std::string line);  // queued; "\n" is added
    // F3: the same with a tag (the request's id), so that a line not begun yet can be taken back
    // (drop_unwritten). Tag 0 = untagged.
    void write(std::string line, std::uint64_t tag);
    // F3 (6.3): one line in two parts, written one after the other and then "\n": a large body (a
    // recording) is neither copied into the head nor grown by the line break.
    void write(std::string head, std::string body, std::uint64_t tag);
    // F3 (8.7): ahead of every line still queued ("cancel"); never ahead of the line being written,
    // which has left the queue.
    void write_front(std::string line);
    // F3 (8.7 step 1): removes the queued line tagged `tag` that has not begun to be written; true when
    // one was removed (the program never sees any of it), false when it is being written, written or unknown.
    bool drop_unwritten(std::uint64_t tag);
    // F3 (6.4): the same for every queued line tagged `tag` (a voice stream's audio); how many were removed.
    std::size_t drop_all_unwritten(std::uint64_t tag);
    // The lines queued and not begun yet (tests); of them, those tagged `tag` (a voice stream's audio).
    std::size_t queued() const;
    std::size_t queued(std::uint64_t tag) const;
    void close_input();            // after what is queued
    HANDLE handle() const { return process_; }
    bool exited() const;
    // F3 (D11): normal priority while a voice session waits for the program, below normal otherwise.
    void set_priority(bool normal);
    unsigned long exit_code() const;
    // After the program exited: ends what it left behind and reads the rest of its output.
    void drain();

private:
    Process() = default;
    void write_loop();
    void read_loop();
    void error_loop();
    void append_log(HANDLE log, const char* data, std::size_t size);
    void join(std::thread& thread, DWORD grace_ms);

    HANDLE job_ = nullptr;
    HANDLE process_ = nullptr;
    HANDLE input_ = nullptr;  // our ends of the pipes
    HANDLE output_ = nullptr;
    HANDLE errors_ = nullptr;
    LineHandler on_line_;
    FaultHandler on_fault_;
    std::function<void()> on_written_;
    std::wstring log_path_;
    std::size_t max_line_ = 0;
    std::size_t log_cap_ = 0;

    // A queued line: head, body, then "\n" (a plain line is all head, its "\n" included).
    struct Line {
        std::string head;
        std::string body;
        std::uint64_t tag = 0;
    };
    void push(Line line, bool front);

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Line> queue_;
    bool closing_ = false;
    std::atomic<bool> stopping_{false};
    std::thread writer_;
    std::thread reader_;
    std::thread error_reader_;
};

}  // namespace cxxime::plugin

#endif  // CXXIME_SERVER_PLUGIN_PROCESS_H_
