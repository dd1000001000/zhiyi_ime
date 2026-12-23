// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The auxiliary-code tables (cxxime/aux_code.h, F1 §5.6): read on this service's own thread from
// <data folder>\zhiyi\auxcode\ (the user's aux_user*.tsv, and data an older version downloaded),
// the program's data\auxcode (the installer's packs) and the imported packs' folder, then shared
// with every session (AuxCodeTable::set_shared_tables). One table for each scheme in use
// (AuxCodeTable::load_scheme), read again when its files change, at least min_reload_interval_ms
// apart, and let go when no input method uses the scheme any more; no scheme, nothing read.
// F8 (§4.4): a pack that fails is shared as an empty table that says why (failed()), so the
// candidate window can say so.
// Key presses never wait for it: until its table is there, a scheme has none
// (AuxCodeTable::shared) and the lead key keeps its old meaning.
#ifndef CXXIME_SERVER_AUX_CODE_SERVICE_H_
#define CXXIME_SERVER_AUX_CODE_SERVICE_H_

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <windows.h>

#include <cxxime/aux_code.h>

namespace cxxime {
struct Config;
}

// The schemes (aux_code_scheme) of the ticked pinyin methods that have aux codes on, each once.
std::vector<std::string> aux_schemes_in_use(const cxxime::Config& config);

class AuxCodeService {
public:
    struct Options {
        std::string directory;           // watched; empty: cxxime::aux_code_directory()
        std::string fallback_directory;  // empty: cxxime::data_dir()
        // Reads a scheme's table (empty: AuxCodeTable::load_scheme over pack_roots); nullptr keeps
        // the one in use.
        std::function<std::shared_ptr<const cxxime::AuxCodeTable>(const std::string& scheme)> loader;
        // Hands out all the tables there are now (empty: AuxCodeTable::set_shared_tables).
        std::function<void(std::vector<std::shared_ptr<const cxxime::AuxCodeTable>>)> publish;
        // Where the packs are (empty builtin: directory, data_dir()\auxcode and the imported
        // packs' folder, cxxime::default_aux_pack_roots()).
        cxxime::AuxPackRoots pack_roots;
        DWORD min_reload_interval_ms = 2000;
        DWORD poll_interval_ms = 2000;  // the files are also checked this often
    };

    AuxCodeService() : AuxCodeService(Options{}) {}
    explicit AuxCodeService(Options options);
    ~AuxCodeService() { stop(); }
    AuxCodeService(const AuxCodeService&) = delete;
    AuxCodeService& operator=(const AuxCodeService&) = delete;

    // schemes: aux_schemes_in_use.
    void start(std::vector<std::string> schemes);
    void update_config(std::vector<std::string> schemes);
    // Stops the thread and waits for it (a load in progress finishes first).
    void stop();
    bool running() const { return thread_.joinable(); }

private:
    void watch();
    std::string fingerprint(const std::string& scheme) const;
    std::vector<std::string> schemes() const;

    Options options_;
    mutable std::mutex schemes_mutex_;
    std::vector<std::string> schemes_;
    std::thread thread_;
    HANDLE stop_event_ = nullptr;
    HANDLE wake_event_ = nullptr;
};

#endif  // CXXIME_SERVER_AUX_CODE_SERVICE_H_
