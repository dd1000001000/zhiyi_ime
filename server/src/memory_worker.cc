// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "memory_worker.h"

#include <algorithm>
#include <optional>
#include <utility>

#include <cxxime/memory_rules.h>
#include <cxxime/model_provider.h>
#include <cxxime/text_correction.h>
#include <cxxime/uni_files.h>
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

// What the model answers. The callback may come late, so it holds this and never the worker.
struct Answer {
    std::mutex mutex;
    std::condition_variable came;
    std::optional<OwnModel::Remembered> given;
};

std::string own_model_of(const cxxime::Config& config) {
    return cxxime::own_model(config.plugins, cxxime::AdvancedFunction::kRemember);
}

cxxime::MemoryRules rules_of(const cxxime::Config::UniConfig::Memory& settings) {
    return {settings.sure_add, settings.sure_change, settings.sure_delete, settings.note_chars};
}

bool may_delete_unasked(bool large) {
    uni::InstalledModel installed;
    return uni::find_installed(large, &installed) && installed.can(uni::Lora::kMemory, cxxime::kUniCanDelete);
}

}  // namespace

MemoryWorker& MemoryWorker::instance() {
    static MemoryWorker worker(UniQueue::instance(), MemoryStore::instance());
    return worker;
}

void MemoryWorker::set_own_model(OwnModel* own) { own_model_ = own; }

void MemoryWorker::configure(const cxxime::Config& config) {
    Asked asked;
    asked.settings = config.uni.memory;
    const std::string own = own_model_of(config);
    if (!own.empty()) asked.own = std::make_shared<const cxxime::Config>(config);
    const bool can_ask = own.empty() ? uni_options(config, &asked.options) : config.uni.enable;
    const bool on = can_ask && config.uni.memory.enable && config.uni.memory.model_may_add();
    bool drop = !on;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) return;
        // What was typed for another model is not for this one.
        if (own != (asked_.own ? own_model_of(*asked_.own) : std::string())) drop = true;
        on_ = on;
        asked_ = std::move(asked);
        if (drop) {
            ++generation_;
            text_.clear();
        }
        if (on && !thread_.joinable()) thread_ = std::thread([this] { run(); });
        changed_.notify_all();
    }
    if (drop) cancel_run();
}

void MemoryWorker::add(const void* box, std::string_view text) {
    if (!on_ || text.empty()) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!on_) return;
    const Clock::time_point now = Clock::now();
    const bool goes_on = box == box_ && now - last_text_ < std::chrono::seconds(asked_.settings.auto_idle_seconds);
    // As the lines of the training: two sentences of a box stand side by side, all else in lines of its own.
    if (!text_.empty() && !(goes_on && cxxime::ends_sentence(cxxime::utf8_to_wide_path(text_)))) text_ += '\n';
    text_ += text;
    keep_tail(&text_, static_cast<std::size_t>(asked_.settings.auto_max_chars));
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

void MemoryWorker::cancel(UniQueue::Ticket ticket) {
    if (OwnModel::is_own(ticket)) own_model_.load()->cancel(ticket);
    else queue_.cancel(ticket);
}

void MemoryWorker::cancel_run() {
    UniQueue::Ticket ticket = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ticket = ticket_;
    }
    if (ticket != 0) cancel(ticket);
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
            Clock::time_point(Clock::duration(last_key_)) + std::chrono::seconds(asked_.settings.auto_idle_seconds);
        if (Clock::now() < rested) {
            changed_.wait_until(lock, rested);
            continue;
        }
        if (characters(text_) < static_cast<std::size_t>(asked_.settings.auto_min_chars) || !cxxime::worth_asking(text_)) {
            text_.clear();
            continue;
        }
        const std::string text = std::exchange(text_, {});
        const Asked asked = asked_;
        const std::uint64_t generation = generation_;
        lock.unlock();
        // Never loads the built-in model for this: that would take the graphics card while the user does something else.
        // The user's own model is started.
        const bool ready = asked.own || queue_.ready();
        const bool answered = ready && ask(text, asked, generation);
        lock.lock();
        if (answered || generation != generation_) continue;
        // Back in front of what was typed meanwhile.
        text_ = text + (text_.empty() ? "" : "\n") + text_;
        keep_tail(&text_, static_cast<std::size_t>(asked_.settings.auto_max_chars));
        if (ready) touch();  // ended by another request: again after the next rest
        else wait_for_text_ = true;
    }
}

UniQueue::Ticket MemoryWorker::send(const Asked& asked, const std::string& typed, const std::vector<MemoryNote>& shown,
                                    AnswerDone done) {
    if (asked.own) {
        OwnModel* own = own_model_;
        if (!own) return 0;
        std::vector<cxxime::plugin::ShownNote> notes;
        for (const MemoryNote& note : shown) notes.push_back({note.text, note.global});
        return own->remember(*asked.own, typed, notes, std::move(done));
    }
    uni::Prompt prompt;
    prompt.tag = uni::kTagNotes;
    prompt.before = typed;
    for (const MemoryNote& note : shown) prompt.recalled.push_back(std::to_string(prompt.recalled.size() + 1) + " " + note.text);
    return queue_.write(asked.options, UniQueue::Priority::kBackground, uni::Lora::kMemory, std::move(prompt),
                        asked.settings.auto_max_tokens, asked.settings.auto_timeout_ms,
                        [done = std::move(done), count = shown.size(), rules = rules_of(asked.settings)](uni::Written written) {
                            OwnModel::Remembered answer;
                            answer.status = written.status;
                            if (written.status == uni::Status::kOk) answer.edits = cxxime::sure_edits(written, count, rules);
                            done(std::move(answer));
                        });
}

OwnModel::Remembered MemoryWorker::answer_of(const Asked& asked, const std::string& typed,
                                             const std::vector<MemoryNote>& shown, std::uint64_t generation,
                                             Clock::rep key_before) {
    const auto answer = std::make_shared<Answer>();
    const UniQueue::Ticket ticket = send(asked, typed, shown, [answer](OwnModel::Remembered given) {
        std::lock_guard<std::mutex> lock(answer->mutex);
        answer->given = std::move(given);
        answer->came.notify_all();
    });
    bool too_late = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ticket_ = ticket;
        too_late = generation != generation_;
    }
    // A key or a switch since then, while the ticket was not known yet.
    if (ticket != 0 && (too_late || last_key_ != key_before)) cancel(ticket);
    OwnModel::Remembered given;
    // Refused: the queue has stopped, or the user's own model cannot run and the text is dropped.
    given.status = asked.own ? uni::Status::kUnavailable : uni::Status::kCancelled;
    if (ticket != 0) {
        std::unique_lock<std::mutex> lock(answer->mutex);
        answer->came.wait(lock, [&] { return answer->given.has_value(); });
        given = std::move(*answer->given);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    ticket_ = 0;
    return given;
}

bool MemoryWorker::ask(const std::string& text, const Asked& asked, std::uint64_t generation) {
    const Settings& settings = asked.settings;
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
    const std::string typed = trimmed(text);
    std::vector<MemoryNote> shown;
    std::vector<std::string> shown_texts;
    const cxxime::MemoryIndex::Options likeness{settings.k1, settings.b, settings.min_count};
    for (const std::size_t i : cxxime::notes_to_show(fitting_texts, typed, static_cast<std::size_t>(settings.auto_shown), likeness)) {
        shown.push_back(fitting[i]);
        shown_texts.push_back(fitting_texts[i]);
    }

    asking_ = true;
    OwnModel::Remembered given = answer_of(asked, typed, shown, generation, key_before);
    // The plugin was still starting when the time limit passed: it did not get the question, which goes on waiting.
    // That ends, since a plugin that does not start is kUnavailable.
    while (asked.own && given.status == uni::Status::kLoading) {
        given = answer_of(asked, typed, shown, generation, key_before);
    }
    asking_ = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (generation != generation_) return true;
    }
    if (given.status == uni::Status::kCancelled) return false;
    // Any other failure drops the text too: it would only be tried again without end.
    if (given.status != uni::Status::kOk) return true;
    cxxime::MemoryRules rules = rules_of(settings);
    rules.delete_unasked = !asked.own && may_delete_unasked(asked.options.large);
    std::vector<cxxime::MemoryEdit> edits = cxxime::checked_edits(given.edits, shown_texts, all, typed, rules);
    if (asked.own && edits.empty() && !given.edits.empty()) {
        own_model_.load()->answer_unused(*asked.own, cxxime::AdvancedFunction::kRemember);
    }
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
