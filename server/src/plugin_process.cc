// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "plugin_process.h"

#include <algorithm>
#include <cwchar>

namespace cxxime::plugin {

namespace {

constexpr DWORD kPipeBytes = 64 * 1024;

void close_handle(HANDLE& handle) {
    if (handle) CloseHandle(handle);
    handle = nullptr;
}

// A pipe whose `child` end alone can be inherited.
bool make_pipe(HANDLE* read, HANDLE* write, bool child_reads) {
    if (!CreatePipe(read, write, nullptr, kPipeBytes)) return false;
    return SetHandleInformation(child_reads ? *read : *write, HANDLE_FLAG_INHERIT,
                                HANDLE_FLAG_INHERIT) != FALSE;
}

std::wstring name_of(const std::wstring& entry) {
    // "=C:=C:\..." (a drive's current folder) has '=' as its first character.
    const std::size_t equals = entry.find(L'=', 1);
    return equals == std::wstring::npos ? entry : entry.substr(0, equals);
}

int compare_names(const std::wstring& a, const std::wstring& b) {
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE);
}

// This process's environment with `overrides` applied in order, as CreateProcessW takes it.
std::wstring environment_block(const std::vector<std::pair<std::wstring, std::wstring>>& overrides) {
    std::vector<std::wstring> entries;
    if (wchar_t* inherited = GetEnvironmentStringsW()) {
        for (const wchar_t* at = inherited; *at; at += std::wcslen(at) + 1) entries.emplace_back(at);
        FreeEnvironmentStringsW(inherited);
    }
    for (const auto& [name, value] : overrides) {
        const std::wstring entry = name + L"=" + value;
        auto it = std::find_if(entries.begin(), entries.end(), [&](const std::wstring& present) {
            return compare_names(name_of(present), name) == CSTR_EQUAL;
        });
        if (it == entries.end()) {
            entries.push_back(entry);
        } else {
            *it = entry;
        }
    }
    std::sort(entries.begin(), entries.end(), [](const std::wstring& a, const std::wstring& b) {
        return compare_names(name_of(a), name_of(b)) == CSTR_LESS_THAN;
    });
    std::wstring block;
    for (const std::wstring& entry : entries) {
        block += entry;
        block += L'\0';
    }
    block += L'\0';
    return block;
}

}  // namespace

std::unique_ptr<Process> Process::start(const ProcessSpec& spec, LineHandler on_line,
                                        FaultHandler on_fault, unsigned long* error) {
    std::unique_ptr<Process> self(new Process());
    self->on_line_ = std::move(on_line);
    self->on_fault_ = std::move(on_fault);
    self->on_written_ = spec.on_written;
    self->log_path_ = spec.log_path;
    self->max_line_ = spec.max_line;
    self->log_cap_ = spec.log_cap;

    HANDLE child_input = nullptr, child_output = nullptr, child_errors = nullptr;
    auto failed = [&](DWORD code) {
        if (error) *error = code;
        close_handle(child_input);
        close_handle(child_output);
        close_handle(child_errors);
        return std::unique_ptr<Process>();
    };
    if (!make_pipe(&child_input, &self->input_, true) ||
        !make_pipe(&self->output_, &child_output, false) ||
        !make_pipe(&self->errors_, &child_errors, false)) {
        return failed(GetLastError());
    }

    self->job_ = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!self->job_ || !SetInformationJobObject(self->job_, JobObjectExtendedLimitInformation,
                                                &limits, sizeof(limits))) {
        return failed(GetLastError());
    }

    // Only the three pipe ends, whatever else in this process can be inherited.
    HANDLE inherited[3] = {child_input, child_output, child_errors};
    SIZE_T attribute_size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attribute_size);
    std::vector<unsigned char> attribute_memory(attribute_size);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attribute_memory.data());
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &attribute_size)) {
        return failed(GetLastError());
    }
    PROCESS_INFORMATION process = {};
    BOOL created = UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                             inherited, sizeof(inherited), nullptr, nullptr);
    if (created) {
        STARTUPINFOEXW startup = {};
        startup.StartupInfo.cb = sizeof(startup);
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput = child_input;
        startup.StartupInfo.hStdOutput = child_output;
        startup.StartupInfo.hStdError = child_errors;
        startup.lpAttributeList = attributes;
        std::wstring line = spec.command_line;
        std::wstring environment = environment_block(spec.env);
        // A program Windows cannot run (damaged, 16-bit, wrong architecture) must come back as an
        // error code, not as a system dialog on the user's desktop that returns on every retry.
        DWORD previous_mode = 0;
        const bool mode_set = SetThreadErrorMode(SEM_FAILCRITICALERRORS, &previous_mode) != 0;
        // Suspended until it is in the job, so nothing it starts can leave it.
        created = CreateProcessW(spec.program.c_str(), &line[0], nullptr, nullptr, TRUE,
                                 CREATE_NO_WINDOW | CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS |
                                     CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT,
                                 &environment[0], spec.folder.c_str(), &startup.StartupInfo,
                                 &process);
        if (mode_set) {
            const DWORD create_failure = created ? ERROR_SUCCESS : GetLastError();
            SetThreadErrorMode(previous_mode, nullptr);
            if (!created) SetLastError(create_failure);
        }
    }
    const DWORD create_error = created ? ERROR_SUCCESS : GetLastError();
    DeleteProcThreadAttributeList(attributes);
    if (!created) return failed(create_error);

    self->process_ = process.hProcess;
    if (!AssignProcessToJobObject(self->job_, process.hProcess)) {
        const DWORD assign_error = GetLastError();
        TerminateProcess(process.hProcess, 1);
        CloseHandle(process.hThread);
        return failed(assign_error);
    }
    ResumeThread(process.hThread);
    CloseHandle(process.hThread);
    close_handle(child_input);
    close_handle(child_output);
    close_handle(child_errors);

    Process* raw = self.get();
    self->writer_ = std::thread([raw] { raw->write_loop(); });
    self->reader_ = std::thread([raw] { raw->read_loop(); });
    self->error_reader_ = std::thread([raw] { raw->error_loop(); });
    return self;
}

Process::~Process() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
        queue_.clear();
    }
    wake_.notify_all();
    if (job_) TerminateJobObject(job_, 1);  // breaks the pipes: blocked reads and writes return
    if (process_) WaitForSingleObject(process_, 2000);
    join(writer_, 200);
    join(reader_, 500);
    join(error_reader_, 500);
    close_handle(input_);
    close_handle(output_);
    close_handle(errors_);
    close_handle(process_);
    close_handle(job_);
}

void Process::join(std::thread& thread, DWORD grace_ms) {
    if (!thread.joinable()) return;
    HANDLE handle = static_cast<HANDLE>(thread.native_handle());
    if (WaitForSingleObject(handle, grace_ms) == WAIT_TIMEOUT) {
        stopping_ = true;
        // A pipe end held elsewhere would keep a blocked call waiting for ever.
        do {
            CancelSynchronousIo(handle);
        } while (WaitForSingleObject(handle, 20) == WAIT_TIMEOUT);
    }
    thread.join();
}

void Process::push(Line line, bool front) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (closing_ || stopping_) return;
        if (front) {
            queue_.push_front(std::move(line));
        } else {
            queue_.push_back(std::move(line));
        }
    }
    wake_.notify_all();
}

void Process::write(std::string line) { write(std::move(line), 0); }

void Process::write(std::string line, std::uint64_t tag) {
    line += '\n';
    push({std::move(line), std::string(), tag}, false);
}

void Process::write(std::string head, std::string body, std::uint64_t tag) {
    push({std::move(head), std::move(body), tag}, false);
}

void Process::write_front(std::string line) {
    line += '\n';
    push({std::move(line), std::string(), 0}, true);
}

bool Process::drop_unwritten(std::uint64_t tag) {
    if (tag == 0) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = queue_.begin(); it != queue_.end(); ++it) {
        if (it->tag == tag) {
            queue_.erase(it);
            return true;
        }
    }
    return false;
}

std::size_t Process::drop_all_unwritten(std::uint64_t tag) {
    if (tag == 0) return 0;
    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t before = queue_.size();
    queue_.erase(std::remove_if(queue_.begin(), queue_.end(), [tag](const Line& line) { return line.tag == tag; }),
                 queue_.end());
    return before - queue_.size();
}

std::size_t Process::queued() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return queue_.size();
}

std::size_t Process::queued(std::uint64_t tag) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return static_cast<std::size_t>(
        std::count_if(queue_.begin(), queue_.end(), [tag](const Line& line) { return line.tag == tag; }));
}

void Process::close_input() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        closing_ = true;
    }
    wake_.notify_all();
}

bool Process::exited() const { return WaitForSingleObject(process_, 0) == WAIT_OBJECT_0; }

void Process::set_priority(bool normal) {
    if (process_) SetPriorityClass(process_, normal ? NORMAL_PRIORITY_CLASS : BELOW_NORMAL_PRIORITY_CLASS);
}

unsigned long Process::exit_code() const {
    DWORD code = 0;
    GetExitCodeProcess(process_, &code);
    return code;
}

void Process::drain() {
    TerminateJobObject(job_, 1);
    join(reader_, 2000);
    join(error_reader_, 500);
}

void Process::write_loop() {
    const auto write_all = [this](const char* data, std::size_t size) {
        std::size_t sent = 0;
        while (sent < size) {
            DWORD written = 0;
            // At most 1 MB a call: a body of many MB goes in pieces like any long line.
            const DWORD part = static_cast<DWORD>((std::min)(size - sent, std::size_t(1) << 20));
            if (stopping_ || !WriteFile(input_, data + sent, part, &written, nullptr)) {
                return false;  // stopping, or the program is gone (its exit is noticed elsewhere)
            }
            sent += written;
        }
        return true;
    };
    for (;;) {
        Line line;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [this] { return stopping_ || closing_ || !queue_.empty(); });
            if (stopping_) return;
            if (queue_.empty()) break;  // closing, all written
            line = std::move(queue_.front());
            queue_.pop_front();
        }
        if (!write_all(line.head.data(), line.head.size())) return;
        if (!line.body.empty() &&
            (!write_all(line.body.data(), line.body.size()) || !write_all("\n", 1))) {
            return;
        }
        if (on_written_) on_written_();
    }
    close_handle(input_);  // end of input
}

void Process::read_loop() {
    std::string pending;
    std::size_t scanned = 0;  // bytes of `pending` known to hold no line break
    bool first = true;
    char buffer[16 * 1024];
    DWORD read = 0;
    while (!stopping_ && ReadFile(output_, buffer, sizeof(buffer), &read, nullptr) && read > 0) {
        pending.append(buffer, read);
        std::size_t start = 0;
        for (;;) {
            const std::size_t end = pending.find('\n', (std::max)(start, scanned));
            if (end == std::string::npos) break;
            std::size_t length = end - start;
            if (length > 0 && pending[end - 1] == '\r') --length;
            if (length > max_line_) {
                on_fault_();
                return;
            }
            std::size_t from = start;
            if (first && length >= 3 && pending.compare(from, 3, "\xEF\xBB\xBF") == 0) {
                from += 3;
                length -= 3;
            }
            first = false;
            if (length > 0) on_line_(pending.substr(from, length));
            start = end + 1;
        }
        pending.erase(0, start);
        scanned = pending.size();
        if (pending.size() > max_line_ + 1) {  // + 1: a '\r' before the '\n' still to come
            on_fault_();
            return;
        }
    }
}

void Process::append_log(HANDLE log, const char* data, std::size_t size) {
    LARGE_INTEGER end = {};
    if (!GetFileSizeEx(log, &end)) return;
    if (static_cast<std::size_t>(end.QuadPart) + size > log_cap_) {
        // Start over: the latest output is the useful one.
        SetFilePointerEx(log, LARGE_INTEGER{}, nullptr, FILE_BEGIN);
        SetEndOfFile(log);
        end.QuadPart = 0;
        if (size > log_cap_) {
            data += size - log_cap_;
            size = log_cap_;
        }
    }
    SetFilePointerEx(log, end, nullptr, FILE_BEGIN);
    DWORD written = 0;
    WriteFile(log, data, static_cast<DWORD>(size), &written, nullptr);
}

void Process::error_loop() {
    // Read to the end whatever happens: a full stderr pipe would stop the program.
    HANDLE log = INVALID_HANDLE_VALUE;
    bool tried = false;
    char buffer[4096];
    DWORD read = 0;
    while (!stopping_ && ReadFile(errors_, buffer, sizeof(buffer), &read, nullptr) && read > 0) {
        if (!tried && !log_path_.empty()) {
            tried = true;
            log = CreateFileW(log_path_.c_str(), GENERIC_READ | GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        }
        if (log != INVALID_HANDLE_VALUE) append_log(log, buffer, read);
    }
    if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
}

}  // namespace cxxime::plugin
