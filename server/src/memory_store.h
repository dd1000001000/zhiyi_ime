// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 记忆 (playground.uni.memory): the user's notes, in notes.json in the user's folder, which only zhiyi-server writes. The
// Settings page edits them through handle_request, 自动记忆 (memory_worker.h) through apply. The functions of 高级模型 get
// notes for a prompt from find() and nowhere else.
//
// Private boxes are judged by the caller, as in uni_queue.h. The text of a note is never logged.
#ifndef CXXIME_SERVER_MEMORY_STORE_H_
#define CXXIME_SERVER_MEMORY_STORE_H_

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <json.hpp>

#include <cxxime/config.h>
#include <cxxime/memory_finder.h>
#include <cxxime/memory_rules.h>

struct MemoryNote {
    std::uint32_t id = 0;      // never used twice
    std::string text;
    bool global = false;       // given to the model every time; 自动记忆 never changes it
    bool automatic = false;    // last written by 自动记忆
    std::int64_t changed = 0;  // Unix seconds
};

struct MemoryChange {          // of 自动记忆, only to be shown
    std::int64_t time = 0;
    std::uint32_t note = 0;    // its id: deleting the note takes its changes with it
    cxxime::MemoryEdit::Kind kind = cxxime::MemoryEdit::Kind::kAdd;
    std::string old_text, new_text;
};

class MemoryStore {
public:
    static MemoryStore& instance();
    MemoryStore() = default;  // tests make their own
    ~MemoryStore() { stop(); }
    MemoryStore(const MemoryStore&) = delete;
    MemoryStore& operator=(const MemoryStore&) = delete;

    void configure(const cxxime::Config& config);
    // Once, after the first configure (its limits) and before the pipes open.
    void load(const std::string& path);

    // The one call for all functions, each time they make a request. Empty while 记忆 or 高级模型 is off. For sessions
    // where may_use_model() is true. Any thread; the caller may hold its session's lock. The first search after an edit or
    // a start reads the notes (up to 2 s for the most the settings allow): on the thread of a key query.wait is false.
    cxxime::FoundMemories find(const cxxime::MemoryQuery& query);
    // Reads the notes on a thread of the store, so that a find() that does not wait has them. Does not wait itself.
    void prepare(std::shared_ptr<const cxxime::Dict> dict, cxxime::MemoryScheme scheme);
    void wait_prepared_for_testing();
    void stop();  // at server exit; joins that thread

    // Raised by every edit and change of the settings: answers of the model kept for an older one no longer hold.
    std::uint64_t revision() const { return revision_; }

    std::vector<MemoryNote> notes() const;  // global first, then newest change first
    // Edits that passed the checks (memory_rules.h). None while 记忆 is off. Dropped one by one:
    // playground.uni.memory.model_access does not allow it now; the note is global, gone or not as `shown` had it any
    // more; the list is full.
    void apply(const std::vector<cxxime::MemoryEdit>& edits, const std::vector<MemoryNote>& shown);
    // A kMemoryRequest payload -> the kMemoryResult payload (memory_control.h).
    bool handle_request(const std::string& payload, std::string* response);

    // The notes without the list of changes; "" when there are none. False: the file cannot be opened, so nobody knows.
    bool backup(std::string* contents);
    // Adds a backup's notes that are missing here. Null, or why it could not (kBackup...: user_backup_control.h).
    const char* merge(const std::string& contents, bool* changed);

private:
    struct Contents {
        std::uint32_t next_id = 1;
        std::vector<MemoryNote> notes;      // in the order of notes()
        std::vector<MemoryChange> changes;  // the newest first
    };
    using Units = std::vector<cxxime::MemoryUnit>;
    struct Index {
        std::shared_ptr<const cxxime::CharSyllables> syllables;
        cxxime::MemoryScheme scheme = cxxime::MemoryScheme::kPinyin;
        std::unordered_map<std::string, Units> readings;  // note -> its units: reading them takes most of the time
        std::shared_ptr<const cxxime::MemoryIndex> index; // null after an edit
    };
    struct ToPrepare {
        std::shared_ptr<const cxxime::Dict> dict;  // null: nothing
        cxxime::MemoryScheme scheme = cxxime::MemoryScheme::kPinyin;
    };

    void read_locked();  // with io_mutex_
    // Runs `change` on a copy and keeps the copy once it is written. Null, or an error of memory_control.h, then nothing
    // has changed.
    const char* edit(const std::function<const char*(Contents&)>& change);
    const char* edit_by_request(const std::string& operation, const nlohmann::json& request);
    nlohmann::json page(const std::string& operation, std::size_t from);
    // The global notes with `text` as one more fit the limits; else the error.
    const char* global_problem(const Contents& contents, std::uint32_t id, const std::string& text) const;
    bool any_to_find_locked() const { return enabled_ && !contents_.notes.empty() && !contents_.notes.back().global; }
    Index* index_locked(const std::shared_ptr<const cxxime::CharSyllables>& syllables, cxxime::MemoryScheme scheme);
    // Without mutex_, which it takes only to fetch the notes and to put the index in. None is put in when the notes have
    // changed meanwhile.
    void make_index(const std::shared_ptr<const cxxime::CharSyllables>& syllables, cxxime::MemoryScheme scheme);
    // The notes or the numbers of the search have changed. The caller lets the old ones go after the lock: a large one
    // takes a while.
    [[nodiscard]] std::vector<std::shared_ptr<const cxxime::MemoryIndex>> take_indexes_locked();
    void run_preparer();
    cxxime::Config::UniConfig::Memory settings() const;

    // Taken in this order. find() takes only the last, never held for long; to make an index also the second.
    mutable std::mutex io_mutex_;
    std::mutex making_mutex_;  // one index at a time; only its holder adds to indexes_ or takes readings out of it
    mutable std::mutex mutex_;
    std::string path_;           // io_mutex_
    bool unreadable_ = false;    // io_mutex_: the file is there and cannot be opened; it must not be written over
    Contents contents_;          // written with both held
    std::string broken_;         // where a damaged file was put; "" once an edit is saved
    bool enabled_ = false;       // mutex_, as the rest
    cxxime::Config::UniConfig::Memory settings_;
    std::vector<Index> indexes_;
    ToPrepare to_prepare_;       // the last one asked for
    bool preparing_ = false, stopping_ = false;
    std::thread preparer_;       // starts with the first prepare()
    std::condition_variable prepare_changed_;
    std::atomic<std::uint64_t> revision_{1};
};

#endif  // CXXIME_SERVER_MEMORY_STORE_H_
