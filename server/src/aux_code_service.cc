// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "aux_code_service.h"

#include <algorithm>
#include <chrono>
#include <utility>

#include <cxxime/config.h>
#include <cxxime/data_path.h>
#include <cxxime/logging.h>

namespace {

using Clock = std::chrono::steady_clock;

constexpr DWORD kSettleMs = 300;  // a save often comes as several writes

std::wstring widen(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>((std::max)(0, size)), L'\0');
    if (size > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

std::string narrow(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
                                         nullptr, nullptr);
    std::string out(static_cast<std::size_t>((std::max)(0, size)), '\0');
    if (size > 0) {
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr,
                            nullptr);
    }
    return out;
}

bool is_user_file(const std::string& name) {
    return name.size() >= 12 && name.compare(0, 8, "aux_user") == 0 &&
           name.compare(name.size() - 4, 4, ".tsv") == 0;
}

bool ends_with(const std::string& name, const char* suffix) {
    const std::size_t size = std::char_traits<char>::length(suffix);
    return name.size() > size && name.compare(name.size() - size, size, suffix) == 0;
}

// Name, size and time of the files of `directory` the table is read from (the data files and the
// flat built-in packs, or also state.json and the user's files; `all`: every file, an imported
// pack's folder).
void add_files(const std::string& directory, bool user_files, std::string* out, bool all = false) {
    if (directory.empty()) return;
    std::wstring pattern = widen(directory);
    if (pattern.back() != L'\\' && pattern.back() != L'/') pattern += L'\\';
    pattern += L"*";
    WIN32_FIND_DATAW data = {};
    HANDLE find = FindFirstFileW(pattern.c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const std::string name = narrow(data.cFileName);
        int version = 0;
        const bool wanted = all || cxxime::parse_aux_data_file_name(name, &version) ||
                            ends_with(name, ".scheme.json") || ends_with(name, ".chars.tsv") ||
                            (user_files && (name == cxxime::kAuxCodeStateFile || is_user_file(name)));
        if (!wanted) continue;
        *out += name + '|' + std::to_string(data.nFileSizeHigh) + ':' + std::to_string(data.nFileSizeLow) + '|' +
                std::to_string(data.ftLastWriteTime.dwHighDateTime) + ':' +
                std::to_string(data.ftLastWriteTime.dwLowDateTime) + '\n';
    } while (FindNextFileW(find, &data));
    FindClose(find);
}

}  // namespace

AuxCodeWanted aux_code_wanted(const cxxime::Config& config) {
    const cxxime::InputMethodsConfig& methods = config.input_methods;
    AuxCodeWanted wanted;
    wanted.scheme = config.advanced.aux_code_scheme;
    bool scheme_chosen = false;
    for (const auto* table : {&methods.hans_pinyin, &methods.hant_pinyin}) {
        for (const char* method : {"full", "shuangpin"}) {
            const auto it = table->find(method);
            if (it == table->end() || !(it->second.aux_code || it->second.aux_code_show)) continue;
            wanted.aux_code = wanted.aux_code || it->second.aux_code;
            wanted.aux_code_show = wanted.aux_code_show || it->second.aux_code_show;
            if (!scheme_chosen) wanted.scheme = it->second.aux_code_scheme;
            scheme_chosen = true;
        }
    }
    return wanted;
}

AuxCodeService::AuxCodeService(Options options) : options_(std::move(options)) {}

void AuxCodeService::start(bool aux_code, bool aux_code_show, const std::string& scheme) {
    if (thread_.joinable()) return;
    if (options_.directory.empty()) options_.directory = cxxime::aux_code_directory();
    if (options_.fallback_directory.empty()) options_.fallback_directory = cxxime::data_dir();
    if (options_.pack_roots.builtin.empty()) {
        const cxxime::AuxPackRoots defaults = cxxime::default_aux_pack_roots();
        options_.pack_roots.builtin = options_.directory;
        if (options_.pack_roots.builtin_fallback.empty()) options_.pack_roots.builtin_fallback = defaults.builtin_fallback;
        if (options_.pack_roots.custom.empty()) options_.pack_roots.custom = defaults.custom;
    }
    {
        std::lock_guard<std::mutex> lock(scheme_mutex_);
        scheme_ = scheme;
    }
    if (!options_.loader) {
        options_.loader = [this, directory = options_.directory, fallback = options_.fallback_directory]() {
            const std::string configured = this->scheme();
            if (configured.empty()) return cxxime::AuxCodeTable::load(directory, fallback);
            return cxxime::AuxCodeTable::load_scheme(configured, options_.pack_roots);
        };
    }
    if (!options_.publish) options_.publish = &cxxime::AuxCodeTable::set_shared;
    enabled_ = aux_code || aux_code_show;
    stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    wake_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!stop_event_ || !wake_event_) {
        if (stop_event_) CloseHandle(stop_event_);
        if (wake_event_) CloseHandle(wake_event_);
        stop_event_ = wake_event_ = nullptr;
        return;
    }
    thread_ = std::thread([this]() { watch(); });
}

void AuxCodeService::update_config(bool aux_code, bool aux_code_show, const std::string& scheme) {
    {
        std::lock_guard<std::mutex> lock(scheme_mutex_);
        scheme_ = scheme;
    }
    enabled_ = aux_code || aux_code_show;
    if (wake_event_) SetEvent(wake_event_);
}

void AuxCodeService::stop() {
    if (stop_event_) SetEvent(stop_event_);
    if (thread_.joinable()) thread_.join();
    if (stop_event_) CloseHandle(stop_event_);
    if (wake_event_) CloseHandle(wake_event_);
    stop_event_ = wake_event_ = nullptr;
}

std::string AuxCodeService::scheme() const {
    std::lock_guard<std::mutex> lock(scheme_mutex_);
    return scheme_;
}

std::string AuxCodeService::fingerprint() const {
    const std::string configured = scheme();
    std::string out = "scheme=" + configured + "\n";
    add_files(options_.directory, true, &out);
    out += "--\n";
    add_files(options_.fallback_directory, false, &out);
    if (!configured.empty()) {
        // The packs' folders: the built-in fallback, an imported pack's own folder.
        for (const std::string& folder : cxxime::aux_pack_folders(configured, options_.pack_roots)) {
            if (folder == options_.directory || folder == options_.fallback_directory) continue;
            out += "--\n";
            add_files(folder, false, &out, folder != options_.pack_roots.builtin_fallback);
        }
    }
    return out;
}

void AuxCodeService::watch() {
    // The folder is watched (it may hold only the user's tables, or nothing yet).
    const std::wstring directory = widen(options_.directory);
    CreateDirectoryW(directory.c_str(), nullptr);
    HANDLE change = FindFirstChangeNotificationW(
        directory.c_str(), FALSE,
        FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE);
    if (change == INVALID_HANDLE_VALUE) {
        CXXIME_LOG(L"%s", L"aux_code event=watch result=failed");  // the periodic check still runs
        change = nullptr;
    }
    const auto interval = std::chrono::milliseconds(options_.min_reload_interval_ms);
    bool ever_loaded = false;
    Clock::time_point last_load;
    bool loaded = false;     // read for the files as they are now (enabled)
    bool published = false;  // a table handed out
    std::string loaded_files;
    while (true) {
        DWORD timeout = options_.poll_interval_ms;
        if (enabled_) {
            const std::string files = fingerprint();
            if (!loaded || files != loaded_files) {
                const auto now = Clock::now();
                if (!ever_loaded || now - last_load >= interval) {
                    ever_loaded = true;
                    last_load = now;
                    std::shared_ptr<const cxxime::AuxCodeTable> table = options_.loader();
                    loaded = true;
                    loaded_files = files;
                    if (table && table->failed()) {
                        // F8 §4.4: an empty table that says why (the candidate window shows it).
                        options_.publish(table);
                        published = true;
                        CXXIME_LOG(L"aux_code event=load result=failed scheme=%hs reason=%hs",
                                   table->scheme_ref().c_str(), table->load_error().c_str());
                    } else if (table) {
                        options_.publish(table);
                        published = true;
                        CXXIME_LOG(L"aux_code event=load version=%d", table->data_version());
                    } else {
                        CXXIME_LOG(L"%s", L"aux_code event=load result=failed kept=old");
                    }
                } else {
                    const auto wait = std::chrono::duration_cast<std::chrono::milliseconds>(interval - (now - last_load));
                    timeout = (std::min)(timeout, static_cast<DWORD>(wait.count()) + 1);
                }
            }
        } else if (loaded) {
            if (published) options_.publish(nullptr);
            published = false;
            loaded = false;
            loaded_files.clear();
        }
        const HANDLE handles[] = {stop_event_, wake_event_, change};
        const DWORD count = change ? 3 : 2;
        const DWORD result = WaitForMultipleObjects(count, handles, FALSE, timeout);
        if (result == WAIT_OBJECT_0 || result == WAIT_FAILED) break;
        if (result == WAIT_OBJECT_0 + 2) {
            // Let the writes settle, then look once.
            if (WaitForSingleObject(stop_event_, kSettleMs) == WAIT_OBJECT_0) break;
            if (!FindNextChangeNotification(change)) {
                FindCloseChangeNotification(change);
                change = nullptr;
            }
        }
    }
    if (change) FindCloseChangeNotification(change);
}
