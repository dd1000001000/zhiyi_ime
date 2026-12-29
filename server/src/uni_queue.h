// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// zhiyi-server's one way to 高级模型 (uni_model.h): the functions put their requests here. The model is
// loaded for the first one and unloaded after playground.uni.idle_seconds without any.
//
// Private input boxes are judged by the caller, in one place beside profile() / experience() in
// session_manager.h: nothing of a private box may come here. (may_ask_translator is not the pattern: it lets
// the translator run in private boxes.) Text, prompts and answers are never logged.
#ifndef CXXIME_SERVER_UNI_QUEUE_H_
#define CXXIME_SERVER_UNI_QUEUE_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <cxxime/config.h>
#include <cxxime/uni_model.h>

class UniQueue {                                      // zhiyi-server's one user of the model
public:
    struct Options {
        std::string device;
        int threads = 4;
        int idle_seconds = 300;
        bool large = false;      // the 1.7B
        int context_tokens = 0;  // Model::Options
    };
    // kBackground runs only while nothing else does, and is ended with kCancelled as soon as another request comes: its
    // caller asks again later. kReadAhead: only of read_ahead().
    enum class Priority { kTyping, kAsked, kReadAhead, kBackground };
    using Ticket = std::uint64_t;                     // 0: refused after stop(), and then no callback comes

    static UniQueue& instance();
    UniQueue();                                       // tests make their own
    ~UniQueue();
    UniQueue(const UniQueue&) = delete;
    UniQueue& operator=(const UniQueue&) = delete;

    // The callback comes exactly once, on a thread of the queue, never from inside these calls and with no lock of the
    // queue held; the time limit counts from here on, loading included.
    Ticket write(const Options& options, Priority priority, cxxime::uni::Lora lora, cxxime::uni::Prompt prompt, int max_tokens,
                 int timeout_ms, std::function<void(cxxime::uni::Written)> done);
    Ticket score(const Options& options, Priority priority, cxxime::uni::Lora lora, cxxime::uni::Prompt prompt,
                 std::vector<std::string> candidates, int timeout_ms, std::function<void(cxxime::uni::Scores)> done);
    // Lets the model read the start of `prompt`, up to the end of the text before the caret, so that a score() with the
    // same start is quicker. In pieces, each only while nothing else runs or waits, so it holds others up for one piece
    // at most. It does not load the model, but waits for one that is being loaded. The newest one of a LoRA counts.
    void read_ahead(const Options& options, cxxime::uni::Lora lora, const cxxime::uni::Prompt& prompt, int timeout_ms);
    void cancel(Ticket ticket);                       // kCancelled, unless it was answered already; does not wait, so
                                                      // the callback may still be running when this returns. A score that
                                                      // runs is not interrupted: its callback comes when it ends
    // A model runs and takes requests now. To be asked each time: it is unloaded when idle, and it can crash.
    bool ready() const;
    void stop();                                      // at server exit; everything waiting gets kCancelled, then joins

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// From playground.uni; false when it is off or no device is chosen. The one place the functions ask.
bool uni_options(const cxxime::Config& config, UniQueue::Options* options);

#endif  // CXXIME_SERVER_UNI_QUEUE_H_
