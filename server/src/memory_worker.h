// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 自动记忆 (playground.uni.memory.model_access): what was typed with 混输 -> edits of the user's notes, made by 高级模型, or by the
// user's own model (plugins.remember), while nothing is typed. The text stays in memory only and is never logged. SessionEntry::memory() gives this to a session, and
// nothing in a private box.
#ifndef CXXIME_SERVER_MEMORY_WORKER_H_
#define CXXIME_SERVER_MEMORY_WORKER_H_

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <cxxime/config.h>

#include "memory_store.h"
#include "own_model.h"
#include "uni_queue.h"

class MemoryWorker {
public:
    static MemoryWorker& instance();
    MemoryWorker(UniQueue& queue, MemoryStore& store) : queue_(queue), store_(store) {}  // tests: own queue and store
    ~MemoryWorker() { stop(); }
    MemoryWorker(const MemoryWorker&) = delete;
    MemoryWorker& operator=(const MemoryWorker&) = delete;

    // The user's own models. It must outlive this, or be stopped first.
    void set_own_model(OwnModel* own);
    void configure(const cxxime::Config& config);  // the thread starts when first on; off: the text is dropped, a run ends
    void add(const void* box, std::string_view text);  // a commit of 混输
    void key_pressed();                                // every key, private boxes too: only that there was one
    void stop();                                       // before UniQueue::stop(), after OwnModel::stop(); joins
    std::string text_for_testing() {                   // what waits to be asked about
        std::lock_guard<std::mutex> lock(mutex_);
        return text_;
    }

private:
    using Clock = std::chrono::steady_clock;
    using Settings = cxxime::Config::UniConfig::Memory;

    // Whom to ask, and how.
    struct Asked {
        std::shared_ptr<const cxxime::Config> own;  // set: the user's own model
        UniQueue::Options options;                  // else the built-in one
        Settings settings;
    };
    using AnswerDone = std::function<void(OwnModel::Remembered)>;

    void run();
    // Asks the model about `text` and applies what passes. False: it was ended, the text is to be asked again.
    bool ask(const std::string& text, const Asked& asked, std::uint64_t generation);
    // Sends it and waits for the answer. A key pressed or a switch since `key_before` ends it: kCancelled.
    OwnModel::Remembered answer_of(const Asked& asked, const std::string& typed, const std::vector<MemoryNote>& shown,
                                   std::uint64_t generation, Clock::rep key_before);
    // 0: refused, no callback comes.
    UniQueue::Ticket send(const Asked& asked, const std::string& typed, const std::vector<MemoryNote>& shown, AnswerDone done);
    void cancel(UniQueue::Ticket ticket);
    void cancel_run();
    void touch() { last_key_ = Clock::now().time_since_epoch().count(); }

    UniQueue& queue_;
    MemoryStore& store_;
    std::atomic<OwnModel*> own_model_{nullptr};
    std::atomic<bool> on_{false};
    std::atomic<Clock::rep> last_key_{0};
    std::atomic<bool> asking_{false};

    std::mutex mutex_;  // the rest. Never held while the queue or the store is called
    std::condition_variable changed_;
    std::thread thread_;
    bool stopping_ = false;
    Asked asked_;
    std::uint64_t generation_ = 0;  // raised when switched off or another model is chosen: a late answer is for nobody
    std::string text_;              // typed and not asked about yet
    const void* box_ = nullptr;     // where its last piece was typed
    Clock::time_point last_text_;
    bool wait_for_text_ = false;    // the model did not run; looked at again after the next text
    UniQueue::Ticket ticket_ = 0;   // or OwnModel's
};

#endif  // CXXIME_SERVER_MEMORY_WORKER_H_
