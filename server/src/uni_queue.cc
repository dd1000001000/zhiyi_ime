// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "uni_queue.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <list>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

#include <windows.h>

#include <cxxime/logging.h>

namespace {

namespace uni = cxxime::uni;
using Clock = std::chrono::steady_clock;

// 改错 and 整理 at once, and a score beside them.
constexpr int kWorkers = 3;
// A device where the model does not start, or ends while it works twice within this time, is left alone this long.
constexpr auto kRetryAfterFailure = std::chrono::minutes(5);
// What read_ahead() reads at once, in bytes: about 64 Chinese characters, 50 to 100 ms on 4 threads of a processor.
constexpr std::size_t kPieceBytes = 192;

struct Job {
    UniQueue::Ticket ticket = 0;
    UniQueue::Priority priority = UniQueue::Priority::kTyping;
    uni::Lora lora = uni::Lora::kCompose;
    uni::Prompt prompt;
    const Clock::time_point asked = Clock::now();
    Clock::time_point deadline;
    // One of the three: a text to write, candidates to score, or the start of a prompt to read ahead.
    int max_tokens = 0;
    std::function<void(uni::Written)> written;
    std::vector<std::string> candidates;
    std::function<void(uni::Scores)> scored;
    std::string start;

    bool checked = false;               // the owner has seen that the model that runs is the right one for it
    std::optional<uni::Status> answer;  // known without the model: it was cancelled, or cannot run
    int slot = 0;                       // while it runs
    std::atomic<bool> cancel{false};    // while it runs

    bool writes() const { return static_cast<bool>(written); }
    bool reads_ahead() const { return priority == UniQueue::Priority::kReadAhead; }
    bool background() const { return priority == UniQueue::Priority::kBackground; }
};
using JobPtr = std::shared_ptr<Job>;

int ms_until(Clock::time_point time) {
    return static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(time - Clock::now()).count());
}

}  // namespace

// `text` up to a little beyond what it has in common with `read`; empty when all of it was read.
std::string next_piece(const std::string& text, const std::string& read) {
    const std::size_t shorter = (std::min)(text.size(), read.size());
    const std::size_t common = std::mismatch(text.begin(), text.begin() + shorter, read.begin()).first - text.begin();
    if (common == text.size()) return {};
    std::size_t end = (std::min)(text.size(), common + kPieceBytes);
    while (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) ++end;  // whole characters
    return text.substr(0, end);
}

// The owner thread starts and stops the model; the workers send requests and call back. All of them sleep on one
// condition variable, which is told of every change.
struct UniQueue::Impl {
    std::mutex mutex;
    std::condition_variable changed;
    std::list<JobPtr> waiting;  // by priority, then age
    std::list<JobPtr> running;
    Ticket last_ticket = 0;
    Options wanted;  // of the newest request: the settings of now
    std::vector<std::thread> threads;
    std::atomic<bool> stopping{false};  // also ends a start that is under way

    // `ready`: the model runs and requests may be sent. Only the owner makes it true, and it touches the model only
    // while nothing runs; a worker makes it false after a request that failed.
    bool ready = false;
    bool request_failed = false;  // since the owner last looked at the model
    bool loaded = false;          // the owner started a model and has not stopped it, whether it still runs or not
    uni::Model model;
    Clock::time_point last_used;
    std::map<uni::Lora, std::string> read;  // the prompt the model scored or read last, which it still has

    // Only the owner's.
    std::string crashed_device;  // where the model last ended while it worked, and when
    Clock::time_point crashed_at;
    std::string failed_device;   // left alone until `failed_until`, unless something else is installed
    uni::InstalledModel failed_model;
    Clock::time_point failed_until;

    Ticket add(const Options& options, JobPtr job);

    void own();
    bool needs_the_owner() const;
    void check_model(std::unique_lock<std::mutex>& lock);
    void give_up(const std::string& device, const uni::InstalledModel& installed);

    void work();
    JobPtr take();
    int free_slot(const Job& job) const;
    void run(const JobPtr& job);
    void read_piece(const JobPtr& job);
    void ended(const JobPtr& job, uni::Status status);
};

UniQueue::Ticket UniQueue::Impl::add(const Options& options, JobPtr job) {
    std::lock_guard<std::mutex> lock(mutex);
    if (stopping) return 0;
    job->ticket = ++last_ticket;
    wanted = options;
    if (!job->background()) {
        for (const JobPtr& other : running) {
            if (other->background()) other->cancel = true;
        }
    }
    if (job->reads_ahead()) {  // instead of an older one
        for (const std::list<JobPtr>* jobs : {&waiting, &running}) {
            for (const JobPtr& other : *jobs) {
                if (other->reads_ahead() && other->lora == job->lora) other->cancel = true;
            }
        }
    }
    const auto behind = std::find_if(waiting.begin(), waiting.end(),
                                     [&](const JobPtr& other) { return other->priority > job->priority; });
    waiting.insert(behind, job);
    if (threads.empty()) {
        threads.emplace_back([this] { own(); });
        for (int i = 0; i < kWorkers; ++i) threads.emplace_back([this] { work(); });
    }
    changed.notify_all();
    return job->ticket;
}

// ---- The owner: the model. ----

bool UniQueue::Impl::needs_the_owner() const {
    return std::any_of(waiting.begin(), waiting.end(), [this](const JobPtr& job) {
        return !job->answer && (ready ? !job->checked : !job->reads_ahead());
    });
}

void UniQueue::Impl::own() {
    std::unique_lock<std::mutex> lock(mutex);
    while (!stopping) {
        if (needs_the_owner()) {
            check_model(lock);
        } else if (loaded && waiting.empty() && running.empty()) {
            const auto idle_at = last_used + std::chrono::seconds(wanted.idle_seconds);
            if (Clock::now() < idle_at) {
                changed.wait_until(lock, idle_at);
                continue;
            }
            CXXIME_LOG(L"%s", L"UniQueue: idle, model unloaded");
            ready = loaded = false;
            lock.unlock();
            model.stop();
            lock.lock();
        } else {
            changed.wait(lock);
        }
    }
    changed.wait(lock, [this] { return running.empty(); });
    ready = false;
    lock.unlock();
    model.stop();
}

// Makes the model that runs the one that is installed and wanted now, and lets the jobs that wait go to it, or
// answers them when that cannot be.
void UniQueue::Impl::check_model(std::unique_lock<std::mutex>& lock) {
    std::vector<JobPtr> jobs(waiting.begin(), waiting.end());
    const auto refuse = [&jobs] {
        for (const JobPtr& job : jobs) {
            if (!job->answer) job->answer = uni::Status::kUnavailable;
        }
    };
    const Options options = wanted;
    lock.unlock();
    uni::InstalledModel installed;
    const bool have = uni::find_installed(options.large, &installed);
    lock.lock();
    // A LoRA that is not installed needs no model. A job that a worker has taken meanwhile is the worker's.
    for (const JobPtr& job : jobs) {
        const bool waits = std::find(waiting.begin(), waiting.end(), job) != waiting.end();
        if (waits && !job->answer && !installed.has(job->lora)) job->answer = uni::Status::kUnavailable;
    }
    changed.notify_all();
    if (have && std::all_of(jobs.begin(), jobs.end(), [](const JobPtr& job) { return job->answer.has_value(); })) return;

    const bool failed = request_failed;
    request_failed = false;
    lock.unlock();
    // A server that crashes closes its connections a moment before the process is gone.
    if (failed) Sleep(100);
    const bool fits = have && model.running() && model.device() == options.device && model.installed() == installed;
    // Only while it worked, and not when Settings ended it (its speed test, an update).
    const std::string crashed = failed && model.crashed() ? model.device() : std::string();
    lock.lock();

    if (!fits) {
        ready = false;  // nothing more is sent
        // Reading ahead is no reason to load a model: the next question does.
        if (have && std::all_of(jobs.begin(), jobs.end(), [](const JobPtr& job) { return job->reads_ahead(); })) return;
        changed.wait(lock, [this] { return running.empty(); });
        if (stopping) return;
        if (!crashed.empty()) {
            CXXIME_LOG(L"UniQueue: the model on %S ended while it worked", crashed.c_str());
            if (crashed == crashed_device && Clock::now() - crashed_at < kRetryAfterFailure) give_up(crashed, installed);
            crashed_device = crashed;
            crashed_at = Clock::now();
        }
        loaded = false;
        const bool left_alone = options.device == failed_device && Clock::now() < failed_until && installed == failed_model;
        lock.unlock();
        model.stop();
        bool started = false;
        if (have && !left_alone) {
            uni::Model::Options start;
            start.device = options.device;
            start.threads = options.threads;
            start.cancel = &stopping;
            start.context_tokens = options.context_tokens;
            std::string error;
            const auto from = Clock::now();
            started = model.start(installed, start, &error);
            if (started) {
                CXXIME_LOG(L"UniQueue: model loaded on %S in %d ms", options.device.c_str(), -ms_until(from));
            } else {
                CXXIME_LOG(L"UniQueue: cannot start on %S: %S", options.device.c_str(), error.c_str());
            }
        }
        lock.lock();
        if (stopping) return;
        if (!started) {
            if (have && !left_alone) give_up(options.device, installed);
            refuse();
            changed.notify_all();
            return;
        }
        loaded = true;
        last_used = Clock::now();
        read.clear();
    }
    if (request_failed) return;  // meanwhile: looked at again
    for (const JobPtr& job : jobs) job->checked = true;
    ready = true;
    changed.notify_all();
}

void UniQueue::Impl::give_up(const std::string& device, const uni::InstalledModel& installed) {
    failed_device = device;
    failed_model = installed;
    failed_until = Clock::now() + kRetryAfterFailure;
}

// ---- The workers: the requests. ----

void UniQueue::Impl::work() {
    std::unique_lock<std::mutex> lock(mutex);
    for (;;) {
        if (const JobPtr job = take()) {
            lock.unlock();
            run(job);
            lock.lock();
        } else if (stopping) {
            return;
        } else if (waiting.empty()) {
            changed.wait(lock);
        } else {  // a job is answered in time, also while the model loads
            const auto first = std::min_element(waiting.begin(), waiting.end(), [](const JobPtr& a, const JobPtr& b) {
                return a->deadline < b->deadline;
            });
            const auto until = (*first)->deadline;
            changed.wait_until(lock, until);
        }
    }
}

// The slot of its LoRA a job can have, or -1.
int UniQueue::Impl::free_slot(const Job& job) const {
    if (job.writes() && job.lora == uni::Lora::kCompose) {
        // One at a time. Found notes stand before the text, so a prompt with them would push out what was read ahead: it
        // has a slot of its own, and the same text without them is still read when they take too long. So has the tag 英文,
        // which a line can lose and get again while it is typed.
        const bool busy = std::any_of(running.begin(), running.end(), [&](const JobPtr& other) { return other->lora == job.lora; });
        return busy ? -1 : job.prompt.recalled.empty() && job.prompt.tag != uni::kTagEnglish ? 0 : 1;
    }
    const int slots = job.writes() ? uni::slots_of(job.lora) : 1;  // Model::score uses the first
    for (int slot = 0; slot < slots; ++slot) {
        const bool used = std::any_of(running.begin(), running.end(), [&](const JobPtr& other) {
            return other->lora == job.lora && other->slot == slot;
        });
        if (!used) return slot;
    }
    return -1;
}

// The next job to answer or to send, taken off the list; null when there is none now. llama-server computes one LoRA
// at a time: while a slot writes, the prompt of a slot with another LoRA is not even read, and no order of the slots
// changes that. So writes run together only with the same LoRA. A score is computed between two steps of a write
// and may go beside any.
JobPtr UniQueue::Impl::take() {
    const auto now = Clock::now();
    for (auto it = waiting.begin(); it != waiting.end(); ++it) {
        const JobPtr job = *it;
        if (!job->answer && now >= job->deadline) job->answer = loaded ? uni::Status::kTimeout : uni::Status::kLoading;
        if (job->answer) {
            waiting.erase(it);
            changed.notify_all();  // the owner counts the idle time once nothing waits
            return job;
        }
    }
    if (!ready || stopping) return nullptr;
    bool write_waits = false;  // no write passes one that waits before it
    for (auto it = waiting.begin(); it != waiting.end(); ++it) {
        const JobPtr job = *it;
        const int slot = free_slot(*job);
        bool can_run = job->checked && slot >= 0;
        if (job->reads_ahead() || job->background()) can_run = can_run && running.empty() && it == waiting.begin();
        if (job->writes()) {
            can_run = can_run && !write_waits && std::none_of(running.begin(), running.end(), [&](const JobPtr& other) {
                return other->writes() && other->lora != job->lora;
            });
            write_waits = write_waits || !can_run;
        }
        if (can_run) {
            job->slot = slot;
            waiting.erase(it);
            running.push_back(job);
            return job;
        }
    }
    return nullptr;
}

// Asks the model, unless the answer is known already, and calls back.
void UniQueue::Impl::run(const JobPtr& job) {
    if (job->reads_ahead()) return read_piece(job);
    uni::Written written;
    uni::Scores scores;
    uni::Status& status = job->writes() ? written.status : scores.status;
    const int waited = -ms_until(job->asked);
    if (job->answer) {
        status = *job->answer;
    } else {
        const int left = (std::max)(1, ms_until(job->deadline));
        if (job->writes()) {
            written = model.write(job->lora, job->slot, job->prompt, job->max_tokens, left, &job->cancel);
        } else {
            scores = model.score(job->lora, job->prompt, job->candidates, left);
        }
        std::lock_guard<std::mutex> lock(mutex);
        ended(job, status);
        if (!job->writes() && status == uni::Status::kOk) read[job->lora] = uni::build_prompt(job->prompt);
        if (job->cancel) status = uni::Status::kCancelled;
    }
    written.waited_ms = waited;
    if (job->writes()) job->written(std::move(written));
    else job->scored(std::move(scores));
}

// After a request, under the mutex.
void UniQueue::Impl::ended(const JobPtr& job, uni::Status status) {
    running.remove(job);
    last_used = Clock::now();
    if (status == uni::Status::kFailed || status == uni::Status::kUnavailable) {
        ready = false;  // the owner looks whether the model still runs
        request_failed = true;
    }
    changed.notify_all();
}

// Then the job waits again, behind all that was asked meanwhile, until everything is read.
void UniQueue::Impl::read_piece(const JobPtr& job) {
    std::unique_lock<std::mutex> lock(mutex);
    if (job->answer) return;  // too late, or cannot run
    std::string piece = job->cancel ? std::string() : next_piece(job->start, read[job->lora]);
    if (piece.empty()) {
        running.remove(job);
        changed.notify_all();
        return;
    }
    lock.unlock();
    const uni::Status status = model.read(job->lora, piece, (std::max)(1, ms_until(job->deadline)));
    lock.lock();
    ended(job, status);
    if (status != uni::Status::kOk) return;
    read[job->lora] = std::move(piece);
    if (stopping) return;
    const auto behind = std::find_if(waiting.begin(), waiting.end(), [](const JobPtr& other) { return other->background(); });
    waiting.insert(behind, job);
}

// ---- The queue. ----

UniQueue& UniQueue::instance() {
    static UniQueue queue;
    return queue;
}

UniQueue::UniQueue() : impl_(new Impl) {}
UniQueue::~UniQueue() { stop(); }

UniQueue::Ticket UniQueue::write(const Options& options, Priority priority, uni::Lora lora, uni::Prompt prompt,
                                 int max_tokens, int timeout_ms, std::function<void(uni::Written)> done) {
    auto job = std::make_shared<Job>();
    job->priority = priority;
    job->lora = lora;
    job->prompt = std::move(prompt);
    job->deadline = Clock::now() + std::chrono::milliseconds(timeout_ms);
    job->max_tokens = max_tokens;
    job->written = std::move(done);
    return impl_->add(options, std::move(job));
}

UniQueue::Ticket UniQueue::score(const Options& options, Priority priority, uni::Lora lora, uni::Prompt prompt,
                                 std::vector<std::string> candidates, int timeout_ms,
                                 std::function<void(uni::Scores)> done) {
    auto job = std::make_shared<Job>();
    job->priority = priority;
    job->lora = lora;
    job->prompt = std::move(prompt);
    job->deadline = Clock::now() + std::chrono::milliseconds(timeout_ms);
    job->candidates = std::move(candidates);
    job->scored = std::move(done);
    return impl_->add(options, std::move(job));
}

void UniQueue::read_ahead(const Options& options, uni::Lora lora, const uni::Prompt& prompt, int timeout_ms) {
    auto job = std::make_shared<Job>();
    job->priority = Priority::kReadAhead;
    job->lora = lora;
    job->start = uni::prompt_start(prompt);
    job->deadline = Clock::now() + std::chrono::milliseconds(timeout_ms);
    impl_->add(options, std::move(job));
}

void UniQueue::cancel(Ticket ticket) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    for (const JobPtr& job : impl_->waiting) {
        if (job->ticket == ticket) job->answer = uni::Status::kCancelled;
    }
    for (const JobPtr& job : impl_->running) {
        if (job->ticket == ticket) job->cancel = true;
    }
    impl_->changed.notify_all();
}

bool UniQueue::ready() const {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->ready;
}

void UniQueue::stop() {
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->stopping = true;
        for (const JobPtr& job : impl_->waiting) job->answer = uni::Status::kCancelled;
        for (const JobPtr& job : impl_->running) job->cancel = true;
        impl_->changed.notify_all();
    }
    for (std::thread& thread : impl_->threads) thread.join();
    impl_->threads.clear();
}

bool uni_options(const cxxime::Config& config, UniQueue::Options* options) {
    if (!config.uni.enable || config.uni.device.empty()) return false;
    options->device = config.uni.device;
    options->threads = config.uni.cpu_threads;
    options->idle_seconds = config.uni.idle_seconds;
    options->large = config.uni.large_model();
    options->context_tokens = options->large ? config.uni.large.context_tokens : 0;
    return true;
}
