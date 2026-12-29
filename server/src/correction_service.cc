// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "correction_service.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#include <cxxime/english_lexicon.h>
#include <cxxime/logging.h>
#include <cxxime/model_provider.h>
#include <cxxime/text_correction.h>

namespace {

namespace uni = cxxime::uni;
using cxxime::CorrectionAnswer;
using cxxime::CorrectionChange;
using cxxime::CorrectionRead;
using cxxime::CorrectionWrite;
using Notice = CorrectionState::Notice;
using Tickets = std::vector<UniQueue::Ticket>;

std::wstring wide(const std::string& text) {
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), length);
    return out;
}

std::string utf8(std::wstring_view text) {
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), length, nullptr, nullptr);
    return out;
}

Notice notice_of(CorrectionRead read) {
    switch (read) {
    case CorrectionRead::kPrivate: return Notice::kPrivate;
    case CorrectionRead::kUnreadable: return Notice::kUnreadable;
    case CorrectionRead::kTooLong: return Notice::kTooLong;
    case CorrectionRead::kNothing: return Notice::kNothing;
    case CorrectionRead::kBusy: return Notice::kBusy;
    default: return Notice::kNone;
    }
}

std::string own_model_of(const cxxime::Config& config) {
    return cxxime::own_model(config.plugins, cxxime::AdvancedFunction::kCorrect);
}

// Which model answers: the user's own, or the built-in one and where it runs.
std::string model_of(const cxxime::Config& config) {
    const std::string own = own_model_of(config);
    return own.empty() ? config.uni.model + " " + config.uni.device : own;
}

// '\n' as `text` writes its line breaks; as the engine's commits ("\r\n") when it has none.
std::wstring with_line_breaks_of(std::wstring_view text, const std::wstring& change) {
    std::wstring line_break = L"\r\n";
    const std::size_t at = text.find_first_of(L"\r\n");
    if (at != std::wstring_view::npos && text.substr(at, 2) != line_break) line_break = text[at];
    std::wstring out;
    for (const wchar_t c : change) {
        if (c == L'\n') out += line_break;
        else out += c;
    }
    return out;
}

const char* tag_of(bool tidy, bool traditional) {
    if (tidy) return traditional ? uni::kTagTidyHant : uni::kTagTidyHans;
    return traditional ? uni::kTagCorrectHant : uni::kTagCorrectHans;
}

}  // namespace

CorrectionModel CorrectionModel::of_server() {
    CorrectionModel model;
    model.usable = [](const cxxime::Config& config, UniQueue::Options* options) {
        return uni_options(config, options) && uni::correct_ready(config);
    };
    model.loaded = [] { return UniQueue::instance().ready(); };
    model.write = [](const UniQueue::Options& options, uni::Prompt prompt, int max_tokens, int timeout_ms,
                     std::function<void(uni::Written)> done) {
        return UniQueue::instance().write(options, UniQueue::Priority::kAsked, uni::Lora::kCorrect, std::move(prompt), max_tokens,
                                          timeout_ms, std::move(done));
    };
    model.cancel = [](UniQueue::Ticket ticket) { UniQueue::instance().cancel(ticket); };
    return model;
}

struct CorrectionService::Impl : std::enable_shared_from_this<CorrectionService::Impl> {
    enum class State { kClosed, kRunning, kReady, kMessage, kLost };
    // One tag's answer to the current piece.
    struct Answer {
        uni::Status status = uni::Status::kFailed;
        bool usable = false;  // whole, so its changes count (there may be none)
        std::vector<CorrectionChange> changes;
    };

    std::unique_ptr<CorrectionUi> ui;
    CorrectionModel model;
    Sessions sessions;  // set once by start()

    // Never held while the queue or `sessions` is called. The window may be: it only takes notes, and this keeps the
    // order of what it is shown.
    std::mutex mutex;
    std::shared_ptr<const cxxime::Config> config;
    State state = State::kClosed;
    std::uint64_t number = 0;  // of this text: a late answer to an earlier one finds another number
    std::uint32_t session = 0;
    UniQueue::Options options;
    bool traditional = false;
    CorrectionState view;
    std::wstring before, after;        // the text around view.text in the program; never changed
    std::vector<cxxime::CorrectionPiece> pieces;
    std::size_t piece = 0;             // the one being asked
    std::optional<Answer> answers[2];  // to it: 改错's, 整理's
    Tickets tickets;
    int failed = 0, failed_running = 0;
    std::chrono::steady_clock::time_point began;

    // Asks for the first piece: the notes are searched for it, and the key must not wait for that.
    std::thread asker;
    std::condition_variable changed;
    std::uint64_t to_ask = 0;  // the text's number; 0: none
    bool asker_busy = false, stopping = false;

    void run_asker() {
        std::unique_lock<std::mutex> lock(mutex);
        for (;;) {
            changed.wait(lock, [this] { return stopping || to_ask != 0; });
            if (stopping) return;
            const std::uint64_t asked = std::exchange(to_ask, 0);
            asker_busy = true;
            lock.unlock();
            ask(asked);
            lock.lock();
            asker_busy = false;
            changed.notify_all();
        }
    }

    // ---- with the lock ----

    bool is_open(std::uint32_t id) const { return state != State::kClosed && session == id; }

    // The caller cancels what it gets back once the lock is released.
    Tickets end(State next) {
        state = next;
        ++number;
        if (next == State::kClosed) {
            view = {};
            before.clear();
            after.clear();
            pieces.clear();
            ui->hide();
        }
        return std::exchange(tickets, {});
    }

    void say(Notice notice) {
        view = {};
        view.notice = notice;
        ui->show(view);
    }

    void show() {
        view.can_apply = state == State::kReady && changes_on() > 0;
        view.can_copy = state == State::kLost;
        ui->show(view);
    }

    int changes_on() const {
        int count = 0;
        for (const CorrectionState::Change& change : view.changes) count += change.on;
        return count;
    }

    void finish(Notice when_nothing_worked) {
        const bool nothing = view.changes.empty();
        CXXIME_LOG(L"correct pieces=%zu failed=%d changes=%zu ms=%lld", pieces.size(), failed, view.changes.size(),
                   static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count()));
        std::wstring trouble;
        if (failed && model.own_trouble && !own_model_of(*config).empty()) trouble = wide(model.own_trouble(*config));
        if (nothing) {
            state = State::kMessage;
            view = {};
            view.notice = failed ? when_nothing_worked : Notice::kNoChanges;
            if (view.notice != Notice::kStarting) view.trouble = trouble;  // it may be of the run before
            ui->show(view);
            return;
        }
        state = State::kReady;
        view.done = view.text.size();
        view.notice = failed ? Notice::kSomeFailed : Notice::kNone;
        view.count = failed;
        view.trouble = trouble;
        show();
    }

    // Of the built-in model. Both answers are looked at. False: another answer has to come first.
    bool settle(const cxxime::CorrectionRules& rules) {
        const std::optional<Answer>& correct = answers[0];
        const std::optional<Answer>& tidy = answers[1];
        if (!tidy) return false;
        const cxxime::CorrectionPiece at = pieces[piece];
        const bool tidied = tidy->usable && cxxime::tidy_wins(std::wstring_view(view.text).substr(at.start, at.length), tidy->changes, rules);
        if (!tidied && !correct) return false;
        // The model is still being loaded, which can take longer than a piece may: this piece is asked again. That ends,
        // since a model that does not start is kUnavailable.
        if (!tidied && !correct->usable && (tidy->status == uni::Status::kLoading || correct->status == uni::Status::kLoading)) return true;
        take(tidied ? *tidy : *correct);
        return true;
    }

    // Takes the piece's changes and goes on.
    void take(const Answer& taken) {
        const cxxime::CorrectionPiece at = pieces[piece];
        for (const CorrectionChange& change : taken.changes) view.changes.push_back({at.start + change.start, change.length, change.text});
        failed += !taken.usable;
        failed_running = taken.usable ? 0 : failed_running + 1;
        const bool unavailable = taken.status == uni::Status::kUnavailable;
        ++piece;
        // Two pieces in a row, or no model at all: the rest would fail too, and each takes its time limit.
        const bool stop = unavailable || failed_running >= 2;
        if (stop) failed += static_cast<int>(pieces.size() - piece);
        if (stop || piece == pieces.size()) {
            const bool starting = taken.status == uni::Status::kLoading;
            finish(unavailable ? Notice::kUnavailable : starting ? Notice::kStarting : Notice::kFailed);
        } else {
            view.notice = Notice::kWorking;
            view.done = pieces[piece].start;
            show();
        }
    }

    // ---- without the lock ----

    void cancel(const Tickets& old) const {
        for (const UniQueue::Ticket ticket : old) model.cancel(ticket);
    }

    cxxime::CorrectionRules rules(const cxxime::Config& from) const {
        cxxime::CorrectionRules rules;
        rules.tidy_shorter = from.uni.correct.tidy_shorter;
        rules.max_change_chars = from.uni.correct.max_change_chars;
        rules.max_changed_ratio = from.uni.correct.max_changed_ratio;
        rules.known_english = [lexicon = cxxime::EnglishLexicon::shared()](const std::string& word) { return lexicon && lexicon->contains(word); };
        rules.user_word = sessions.user_word;
        return rules;
    }

    // The current piece of text `asked`: the built-in model once with each tag, the user's own model once.
    void ask(std::uint64_t asked) {
        std::shared_ptr<const cxxime::Config> settings;
        UniQueue::Options with;
        std::wstring text, precedes, follows;
        std::size_t index = 0;
        bool hant = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (number != asked || state != State::kRunning) return;
            settings = config;
            with = options;
            index = piece;
            const cxxime::CorrectionPiece at = pieces[piece];
            text = view.text.substr(at.start, at.length);
            hant = traditional && !cxxime::reads_english(text);
            precedes = cxxime::text_that_precedes(before + view.text.substr(0, at.start), settings->uni.correct.before_chars);
            const std::wstring rest = view.text.substr(at.start + at.length) + after;
            if (cxxime::ends_sentence(text, rest)) follows = cxxime::text_that_follows(rest, settings->uni.correct.after_chars);
            // It begins with the piece itself (好的, then 好的，我马上来): the model would go on with it.
            const std::size_t next = follows.find_first_not_of(L'\n');
            if (next != std::wstring::npos && follows.compare(next, text.size(), text) == 0) follows.clear();
            answers[0].reset();
            answers[1].reset();
            tickets.clear();
        }
        uni::Prompt prompt;
        prompt.tag = tag_of(false, hant);
        prompt.input = utf8(text);
        prompt.after = utf8(follows);
        if (model.add_notes) model.add_notes(prompt.input, &prompt);
        if (model.add_words) model.add_words(prompt.input, &prompt);
        // False: closed or settled meanwhile, so nobody else cancels it.
        const auto keep = [&](UniQueue::Ticket ticket) {
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (number == asked && state == State::kRunning && piece == index) {
                    tickets.push_back(ticket);
                    return true;
                }
            }
            model.cancel(ticket);
            return false;
        };
        if (!own_model_of(*settings).empty()) {
            prompt.before = utf8(precedes);
            const UniQueue::Ticket ticket =
                model.write_own(*settings, prompt, [weak = weak_from_this(), asked, index, text](uni::Written written) {
                    if (const std::shared_ptr<Impl> self = weak.lock()) self->own_answered(asked, index, text, written);
                });
            if (ticket != 0) {
                keep(ticket);
                return;
            }
            uni::Written refused;
            refused.status = uni::Status::kUnavailable;
            own_answered(asked, index, text, refused);
            return;
        }
        for (const bool tidy : {true, false}) {
            prompt.tag = tag_of(tidy, hant);
            prompt.before = tidy ? std::string() : utf8(precedes);  // 整理 was trained without it
            const UniQueue::Ticket ticket = model.write(
                with, prompt, static_cast<int>(text.size()) * 2 + 16, settings->uni.correct.piece_timeout_ms,
                [weak = weak_from_this(), settings, asked, index, tidy, text, follows](uni::Written written) {
                    if (const std::shared_ptr<Impl> self = weak.lock()) self->answered(*settings, asked, index, tidy, text, follows, written);
                });
            if (!keep(ticket)) return;
        }
    }

    // The answer of the user's own model, shown as it is: the plugin host has looked at its form.
    void own_answered(std::uint64_t asked, std::size_t index, const std::wstring& text, const uni::Written& written) {
        Answer answer;
        answer.status = written.status;
        answer.usable = written.status == uni::Status::kOk;
        if (answer.usable) answer.changes = cxxime::all_changes(text, wide(written.text));
        bool go_on = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (number != asked || state != State::kRunning || piece != index) return;
            for (CorrectionChange& change : answer.changes) change.text = with_line_breaks_of(view.text, change.text);
            tickets.clear();
            take(answer);
            go_on = state == State::kRunning;
        }
        if (go_on) ask(asked);
    }

    void answered(const cxxime::Config& settings, std::uint64_t asked, std::size_t index, bool tidy, const std::wstring& text,
                  const std::wstring& follows, const uni::Written& written) {
        cxxime::CorrectionRules checks = rules(settings);
        checks.follows = follows;
        Answer answer;
        answer.status = written.status;
        const std::wstring result = wide(written.text);
        answer.usable = written.status == uni::Status::kOk && written.ended && result.find_first_not_of(L" \t\r\n") != std::wstring::npos;
        if (answer.usable) answer.changes = cxxime::checked_changes(text, result, tidy, checks);
        Tickets old;
        bool go_on = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (number != asked || state != State::kRunning || piece != index) return;
            answers[tidy] = std::move(answer);
            if (!settle(checks)) return;
            old = std::exchange(tickets, {});
            go_on = state == State::kRunning;
        }
        cancel(old);  // 改错's, when 整理's answer is taken
        if (go_on) ask(asked);
    }

    // With the lock. An arrow key or space, once there are changes to go through. Space before the first arrow does
    // nothing: typed into the program it would replace the selected text.
    void move_or_switch(std::uint32_t key) {
        const int last = static_cast<int>(view.changes.size()) - 1;
        int& current = view.current;
        if (key == VK_RIGHT) {
            current = (std::min)(current + 1, last);
        } else if (key == VK_LEFT) {
            current = current < 0 ? last : (std::max)(current - 1, 0);
        } else if (current >= 0) {
            view.changes[current].on = !view.changes[current].on;
        }
        view.reveal = true;
        show();
        view.reveal = false;
    }

    // With the lock. A digit: its change, if there is one.
    void switch_change(std::uint32_t digit) {
        if (digit == '0' || digit - '1' >= view.changes.size()) return;
        view.changes[digit - '1'].on = !view.changes[digit - '1'].on;
        show();
    }

    void clicked(std::uint32_t id, cxxime::PopupHit hit) {
        using cxxime::PopupTarget;
        Tickets old;
        bool apply = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (!is_open(id)) return;
            switch (hit.target) {
            case PopupTarget::kChange:
                if (state != State::kReady || hit.item >= view.changes.size()) break;
                view.changes[hit.item].on = !view.changes[hit.item].on;
                show();
                break;
            case PopupTarget::kApply:
                apply = state == State::kReady && changes_on() > 0;
                break;
            case PopupTarget::kCopy:
                if (state != State::kLost) break;
                ui->copy(corrected_text(view));
                old = end(State::kClosed);
                break;
            case PopupTarget::kCancel:
            case PopupTarget::kClosed:
                old = end(State::kClosed);
                break;
            default:
                break;
            }
        }
        cancel(old);
        if (apply && sessions.apply) sessions.apply(id);
    }
};

CorrectionService::CorrectionService(std::unique_ptr<CorrectionUi> ui, CorrectionModel model) : impl_(std::make_shared<Impl>()) {
    impl_->ui = std::move(ui);
    impl_->model = std::move(model);
}

CorrectionService::~CorrectionService() { stop(); }

void CorrectionService::start(Sessions sessions, const std::shared_ptr<const cxxime::Config>& config) {
    impl_->sessions = std::move(sessions);
    update_config(config);
    Impl* impl = impl_.get();  // stop() ends both before it goes
    impl_->asker = std::thread([impl] { impl->run_asker(); });
    impl_->ui->start([impl](std::uint32_t session, cxxime::PopupHit hit) { impl->clicked(session, hit); });
}

void CorrectionService::stop() {
    Tickets old;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (impl_->state != Impl::State::kClosed) old = impl_->end(Impl::State::kClosed);
        impl_->stopping = true;
        impl_->changed.notify_all();
    }
    impl_->cancel(old);
    if (impl_->asker.joinable()) impl_->asker.join();
    impl_->ui->stop();
}

void CorrectionService::update_config(const std::shared_ptr<const cxxime::Config>& config) {
    Tickets old;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        // Another model is chosen: the rest of the text is not for it.
        const bool other_model = impl_->state == Impl::State::kRunning && model_of(*impl_->config) != model_of(*config);
        impl_->config = config;
        impl_->ui->update_config(config);
        if (impl_->state != Impl::State::kClosed && (other_model || !(config->uni.enable && config->uni.correct.enable))) {
            old = impl_->end(Impl::State::kClosed);
        }
    }
    impl_->cancel(old);
}

void CorrectionService::handle(const cxxime::IPCRequest& request, std::string_view tail, cxxime::IPCResponse& response) {
    const auto answer = [&response](CorrectionAnswer value) { response.highlighted = static_cast<std::uint32_t>(value); };
    const std::uint32_t id = request.session_id;
    switch (static_cast<cxxime::CorrectionAction>(request.candidate_index)) {
    case cxxime::CorrectionAction::kStart: {
        cxxime::CorrectionStart start;
        if (!cxxime::decode_correction_start(tail, &start)) {
            response.status = cxxime::IPCStatus::ERR_ENGINE_PROCESS_FAILED;
            break;
        }
        begin(id, start);
        answer(CorrectionAnswer::kEaten);
        break;
    }
    case cxxime::CorrectionAction::kKey:
        answer(key(id, request.key_code));
        break;
    case cxxime::CorrectionAction::kTake:
        answer(CorrectionAnswer::kTake);
        cxxime::set_correction_part(response, edits(id), request.key_code);
        break;
    case cxxime::CorrectionAction::kResult:
        written(id, static_cast<CorrectionWrite>(request.key_code));
        break;
    case cxxime::CorrectionAction::kClose:
        answer(close(id) ? CorrectionAnswer::kClosed : CorrectionAnswer::kNone);
        break;
    }
}

void CorrectionService::begin(std::uint32_t session, const cxxime::CorrectionStart& start) {
    std::shared_ptr<const cxxime::Config> config;
    Tickets old;
    std::uint64_t asked = 0;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        config = impl_->config;
        old = impl_->end(Impl::State::kClosed);
        asked = impl_->number;
    }
    impl_->cancel(old);
    if (!config) return;

    bool may_use_model = false, traditional = false;
    std::string after;
    const bool known = impl_->sessions.describe && impl_->sessions.describe(session, &may_use_model, &traditional, &after);
    UniQueue::Options options;
    std::wstring text;
    std::vector<cxxime::CorrectionPiece> pieces;
    Notice notice = notice_of(start.read);
    if (notice == Notice::kNone && !(known && may_use_model)) notice = Notice::kPrivate;
    // Whether the user's own model can run is known once it is asked.
    const bool own = config->uni.enable && config->uni.correct.enable && !own_model_of(*config).empty();
    if (notice == Notice::kNone && !own && !impl_->model.usable(*config, &options)) notice = Notice::kNoModel;
    if (notice == Notice::kNone) {
        text = wide(start.text);
        pieces = cxxime::correction_pieces(text, config->uni.correct.piece_chars);
        if (pieces.empty()) notice = Notice::kNoChanges;
    }
    const bool message = notice != Notice::kNone;
    if (!message) {
        traditional = cxxime::reads_traditional(start.text, traditional);
        notice = (own ? impl_->model.own_ready(*config) : impl_->model.loaded()) ? Notice::kWorking : Notice::kLoading;
    }
    CXXIME_LOG(L"correct chars=%zu pieces=%zu notice=%d", text.size(), pieces.size(), static_cast<int>(notice));
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (impl_->number != asked) return;  // another one began meanwhile
        impl_->session = session;
        impl_->ui->open(session, start);
        if (message) {
            impl_->state = Impl::State::kMessage;
            impl_->say(notice);
            return;
        }
        impl_->state = Impl::State::kRunning;
        impl_->options = options;
        impl_->traditional = traditional;
        impl_->before = wide(start.before);
        impl_->after = wide(after);
        impl_->pieces = std::move(pieces);
        impl_->piece = 0;
        impl_->failed = impl_->failed_running = 0;
        impl_->began = std::chrono::steady_clock::now();
        impl_->view = {};
        impl_->view.text = std::move(text);
        impl_->view.notice = notice;
        impl_->show();
        impl_->to_ask = asked;
        impl_->changed.notify_all();
    }
}

void CorrectionService::wait_until_asked_for_testing() {
    std::unique_lock<std::mutex> lock(impl_->mutex);
    impl_->changed.wait(lock, [this] { return impl_->stopping || (impl_->to_ask == 0 && !impl_->asker_busy); });
}

CorrectionAnswer CorrectionService::key(std::uint32_t session, std::uint32_t key) {
    using State = Impl::State;
    Tickets old;
    CorrectionAnswer answer = CorrectionAnswer::kClosed;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (!impl_->is_open(session)) return CorrectionAnswer::kNone;
        const State state = impl_->state;
        if (key == VK_RETURN && state == State::kRunning) return CorrectionAnswer::kEaten;
        if (key == VK_RETURN && state == State::kReady && impl_->changes_on() > 0) return CorrectionAnswer::kTake;
        const bool digit = key >= '0' && key <= '9';
        const bool moves = key == VK_LEFT || key == VK_RIGHT || key == VK_SPACE;
        if (digit || moves) {
            // Never the program's while the text is shown, used or not: they would replace the selected text.
            if (state != State::kMessage) {
                if (state == State::kReady && moves) impl_->move_or_switch(key);
                if (state == State::kReady && digit) impl_->switch_change(key);
                return CorrectionAnswer::kEaten;
            }
            answer = CorrectionAnswer::kNone;  // a message only: the program's
        }
        old = impl_->end(State::kClosed);
    }
    impl_->cancel(old);
    return answer;
}

std::string CorrectionService::edits(std::uint32_t session) {
    std::vector<cxxime::TextEdit> edits;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (!impl_->is_open(session) || impl_->state != Impl::State::kReady) return {};
    for (const CorrectionState::Change& change : impl_->view.changes) {
        if (!change.on) continue;
        edits.push_back({static_cast<std::uint32_t>(change.start), static_cast<std::uint32_t>(change.length), utf8(change.text)});
    }
    return cxxime::encode_text_edits(edits);
}

void CorrectionService::written(std::uint32_t session, CorrectionWrite result) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (!impl_->is_open(session) || impl_->state != Impl::State::kReady) return;
    CXXIME_LOG(L"correct taken=%d of %zu result=%d", impl_->changes_on(), impl_->view.changes.size(), static_cast<int>(result));
    if (result == CorrectionWrite::kDone) {
        impl_->end(Impl::State::kClosed);
        return;
    }
    impl_->state = Impl::State::kLost;
    impl_->view.notice = result == CorrectionWrite::kChanged ? Notice::kLost : Notice::kNotWritten;
    impl_->view.current = -1;
    impl_->show();
}

bool CorrectionService::close(std::uint32_t session) {
    Tickets old;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (!impl_->is_open(session)) return false;
        old = impl_->end(Impl::State::kClosed);
    }
    impl_->cancel(old);
    return true;
}

std::wstring corrected_text(const CorrectionState& view) {
    std::vector<CorrectionChange> on;
    for (const CorrectionState::Change& change : view.changes) {
        if (change.on) on.push_back({change.start, change.length, change.text});
    }
    return cxxime::apply_changes(view.text, on);
}
