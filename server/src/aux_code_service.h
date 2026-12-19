// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The auxiliary-code table (cxxime/aux_code.h, F1 §5.6): read on this service's own thread from
// <data folder>\zhiyi\auxcode\ (the user's aux_user*.tsv, and data an older version downloaded)
// and the program's data\auxcode (the installer's packs), then shared with every session
// (AuxCodeTable::set_shared). Read again when a file there changes, at least
// min_reload_interval_ms apart; a load that fails keeps the table in use. Nothing is read while
// both advanced.aux_code and advanced.aux_code_show are off (a table already read is let go).
// F8 (§4.4): with advanced.aux_code_scheme given (start, update_config) the table is that one
// scheme's pack (AuxCodeTable::load_scheme over pack_roots), read again when the scheme or its
// files change; a pack that fails is published as an empty table that says why (failed()), so
// the candidate window can say so, never the scheme loaded before.
// Key presses never wait for it: until the table is there, shared() is empty and the lead key
// keeps its old meaning.
#ifndef CXXIME_SERVER_AUX_CODE_SERVICE_H_
#define CXXIME_SERVER_AUX_CODE_SERVICE_H_

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include <windows.h>

#include <cxxime/aux_code.h>

namespace cxxime {
struct Config;
}

// Issue #62: what the pinyin methods' own aux code settings ask of the one table: read when any
// method uses aux codes or shows them, with the scheme of the first such method (Simplified full
// pinyin, shuangpin, then Traditional's; none on: full pinyin's). A method set to another scheme
// finds no data for it, and its lead key keeps its old meaning.
struct AuxCodeWanted {
    bool aux_code = false;
    bool aux_code_show = false;
    std::string scheme;
};
AuxCodeWanted aux_code_wanted(const cxxime::Config& config);

class AuxCodeService {
public:
    struct Options {
        std::string directory;           // watched; empty: cxxime::aux_code_directory()
        std::string fallback_directory;  // empty: cxxime::data_dir()
        // Reads the table (empty: AuxCodeTable::load(directory, fallback_directory)); nullptr
        // when it failed.
        std::function<std::shared_ptr<const cxxime::AuxCodeTable>()> loader;
        // Hands the table out (empty: AuxCodeTable::set_shared); nullptr lets it go.
        std::function<void(std::shared_ptr<const cxxime::AuxCodeTable>)> publish;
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

    // advanced.aux_code, advanced.aux_code_show, advanced.aux_code_scheme (empty: the table of
    // the column file, AuxCodeTable::load, as before the packs).
    void start(bool aux_code, bool aux_code_show, const std::string& scheme = {});
    void update_config(bool aux_code, bool aux_code_show, const std::string& scheme = {});
    // Stops the thread and waits for it (a load in progress finishes first).
    void stop();
    bool running() const { return thread_.joinable(); }

private:
    void watch();
    std::string fingerprint() const;
    std::string scheme() const;

    Options options_;
    std::atomic<bool> enabled_{false};
    mutable std::mutex scheme_mutex_;
    std::string scheme_;  // advanced.aux_code_scheme
    std::thread thread_;
    HANDLE stop_event_ = nullptr;
    HANDLE wake_event_ = nullptr;
};

#endif  // CXXIME_SERVER_AUX_CODE_SERVICE_H_
