// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "memory_worker.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include <cxxime/memory_rules.h>
#include <cxxime/text_correction.h>
#include <cxxime/utf8_path.h>

namespace {

namespace uni = cxxime::uni;

// A note goes to the model with its number before it, and a line of the prompt is cut at 256 (uni_model.cc).
constexpr std::size_t kLongestShown = 254;

bool starts_character(char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }

std::size_t characters(const std::string& text) {
    return static_cast<std::size_t>(std::count_if(text.begin(), text.end(), starts_character));
}

// The last `most` characters.
void keep_tail(std::string* text, std::size_t most) {
    std::size_t at = text->size();
    for (std::size_t count = 0; at > 0 && count < most; --at) count += starts_character((*text)[at - 1]);
    text->erase(0, at);
}

std::string trimmed(const std::string& text) {
    const std::size_t from = text.find_first_not_of(" \t\r\n");
    return from == std::string::npos ? std::string() : text.substr(from, text.find_last_not_of(" \t\r\n") + 1 - from);
}

// What the queue answers. The callback may come late, so it holds this and never the worker.
struct Answer {
    std::mutex mutex;
    std::condition_variable came;
    std::optional<uni::Written> written;
};

}  // namespace

MemoryWorker& MemoryWorker::instance() {
    static MemoryWorker worker(UniQueue::instance(), MemoryStore::instance());
    return worker;
}

void MemoryWorker::configure(const cxxime::Config& config) {
    UniQueue::Options options;
    const bool on = uni_options(config, &options) && config.uni.memory.enable && config.uni.memory.model_may_add();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) return;
        on_ = on;
        options_ = options;
        settings_ = config.uni.memory;
        if (!on) {
            ++generation_;
            text_.clear();
        } else if (!thread_.joinable()) {
            thread_ = std::thread([this] { run(); });
        }
        changed_.notify_all();
    }
    if (!on) cancel_run();
}

void MemoryWorker::add(const void* box, std::string_view text) {
    if (!on_ || text.empty()) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!on_) return;
    const Clock::time_point now = Clock::now();
    const bool goes_on = box == box_ && now - last_text_ < std::chrono::seconds(settings_.auto_idle_seconds);
    // As the lines of the training: two sentences of a box stand side by side, all else in lines of its own.
    if (!text_.empty() && !(goes_on && cxxime::ends_sentence(cxxime::utf8_to_wide_path(text_)))) text_ += '\n';
    text_ += text;
    keep_tail(&text_, static_cast<std::size_t>(settings_.auto_max_chars));
    box_ = box;
    last_text_ = now;
    wait_for_text_ = false;
    touch();
    changed_.notify_all();
}

void MemoryWorker::key_pressed() {
    if (!on_) return;
    touch();
    if (asking_) cancel_run();
}

void MemoryWorker::cancel_run() {
    UniQueue::Ticket ticket = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ticket = ticket_;
    }
    if (ticket != 0) queue_.cancel(ticket);
}

void MemoryWorker::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
        on_ = false;
        ++generation_;
        text_.clear();
        changed_.notify_all();
    }
    cancel_run();
    if (thread_.joinable()) thread_.join();
}

void MemoryWorker::run() {
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stopping_) {
        if (text_.empty() || wait_for_text_) {
            changed_.wait(lock);
            continue;
        }
        const Clock::time_point rested =
            Clock::time_point(Clock::duration(last_key_)) + std::chrono::seconds(settings_.auto_idle_seconds);
        if (Clock::now() < rested) {
            changed_.wait_until(lock, rested);
            continue;
        }
        if (characters(text_) < static_cast<std::size_t>(settings_.auto_min_chars) || !cxxime::worth_asking(text_)) {
            text_.clear();
            continue;
        }
        const std::string text = std::exchange(text_, {});
        const UniQueue::Options options = options_;
        const Settings settings = settings_;
        const std::uint64_t generation = generation_;
        lock.unlock();
        // Never loads the model for this: that would take the graphics card while the user does something else.
        const bool ready = queue_.ready();
        const bool answered = ready && ask(text, options, settings, generation);
        lock.lock();
        if (answered || generation != generation_) continue;
        // Back in front of what was typed meanwhile.
        text_ = text + (text_.empty() ? "" : "\n") + text_;
        keep_tail(&text_, static_cast<std::size_t>(settings_.auto_max_chars));
        if (ready) touch();  // ended by another request: again after the next rest
        else wait_for_text_ = true;
    }
}

bool MemoryWorker::ask(const std::string& text, const UniQueue::Options& options, const Settings& settings,
                       std::uint64_t generation) {
    const Clock::rep key_before = last_key_;
    const std::vector<MemoryNote> notes = store_.notes();
    std::vector<MemoryNote> fitting;
    std::vector<std::string> all, fitting_texts;
    for (const MemoryNote& note : notes) {
        all.push_back(note.text);
        if (characters(note.text) > kLongestShown) continue;
        fitting.push_back(note);
        fitting_texts.push_back(note.text);
    }
    uni::Prompt prompt;
    prompt.tag = uni::kTagNotes;
    prompt.before = trimmed(text);
    std::vector<MemoryNote> shown;
    std::vector<std::string> shown_texts;
    const cxxime::MemoryIndex::Options likeness{settings.k1, settings.b, settings.min_count};
    for (const std::size_t i : cxxime::notes_to_show(fitting_texts, prompt.before, static_cast<std::size_t>(settings.auto_shown), likeness)) {
        shown.push_back(fitting[i]);
        shown_texts.push_back(fitting_texts[i]);
        prompt.recalled.push_back(std::to_string(shown.size()) + " " + fitting_texts[i]);
    }

    const std::string typed = prompt.before;
    const auto answer = std::make_shared<Answer>();
    asking_ = true;
    const UniQueue::Ticket ticket =
        queue_.write(options, UniQueue::Priority::kBackground, uni::Lora::kMemory, std::move(prompt), settings.auto_max_tokens,
                     settings.auto_timeout_ms, [answer](uni::Written written) {
                         std::lock_guard<std::mutex> lock(answer->mutex);
                         answer->written = std::move(written);
                         answer->came.notify_all();
                     });
    bool too_late = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ticket_ = ticket;
        too_late = generation != generation_;
    }
    // A key or a switch since then, while the ticket was not known yet.
    if (ticket != 0 && (too_late || last_key_ != key_before)) queue_.cancel(ticket);
    uni::Written written;
    written.status = uni::Status::kCancelled;
    if (ticket != 0) {  // 0: the queue has stopped, no callback comes
        std::unique_lock<std::mutex> lock(answer->mutex);
        answer->came.wait(lock, [&] { return answer->written.has_value(); });
        written = std::move(*answer->written);
    }
    asking_ = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ticket_ = 0;
        if (generation != generation_) return true;
    }
    if (written.status == uni::Status::kCancelled) return false;
    // Any other failure drops the text too: it would only be tried again without end.
    if (written.status != uni::Status::kOk) return true;
    const cxxime::MemoryRules rules{settings.sure_add, settings.sure_change, settings.sure_delete, settings.note_chars};
    std::vector<cxxime::MemoryEdit> edits = cxxime::accepted_edits(written, shown_texts, all, typed, rules);
    if (!settings.model_may_edit()) {
        edits.erase(std::remove_if(edits.begin(), edits.end(),
                                   [](const cxxime::MemoryEdit& edit) { return edit.kind != cxxime::MemoryEdit::Kind::kAdd; }),
                    edits.end());
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (generation != generation_) return true;  // switched off while the edits were checked
    }
    store_.apply(edits, shown);
    return true;
}
