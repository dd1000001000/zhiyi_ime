// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 改错 (高级模型): one text at a time, from the key to the edits the text service writes. The text goes to the model
// piece by piece. The built-in one gets each piece twice at once: 整理 (fillers, words taken back) and 改错 (wrong
// characters); 整理's answer is used when it makes the piece shorter. text_correction.h says which changes are shown.
// The user's own model (plugins.correct) gets it once, and every change it makes is shown.
// Text and answers are never logged, only lengths, counts and times.
#ifndef CXXIME_SERVER_CORRECTION_SERVICE_H_
#define CXXIME_SERVER_CORRECTION_SERVICE_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

#include <cxxime/config.h>
#include <cxxime/correction_wire.h>
#include <cxxime/ipc_protocol.h>
#include <cxxime/uni_model.h>

#include "correction_ui.h"
#include "uni_queue.h"

// UniQueue::instance() and uni::find_installed, and OwnModel for the user's own model; or a test's fake.
struct CorrectionModel {
    // Switched on, a device chosen, the LoRA there.
    std::function<bool(const cxxime::Config& config, UniQueue::Options* options)> usable;
    std::function<bool()> loaded;
    std::function<UniQueue::Ticket(const UniQueue::Options& options, cxxime::uni::Prompt prompt, int max_tokens, int timeout_ms,
                                   std::function<void(cxxime::uni::Written)> done)> write;
    // The user's own model, asked instead of the above: OwnModel::ready and correct. 0: refused, no callback comes.
    std::function<bool(const cxxime::Config& config)> own_ready;
    std::function<UniQueue::Ticket(const cxxime::Config& config, const cxxime::uni::Prompt& prompt,
                                   std::function<void(cxxime::uni::Written)> done)> write_own;
    std::function<std::string(const cxxime::Config& config)> own_trouble;  // CorrectionState::trouble
    std::function<void(UniQueue::Ticket ticket)> cancel;  // of either
    // 记忆: puts the global notes and those found for this piece of text into the prompt, whose tag is 改错's. 整理
    // gets the same. Empty: no notes.
    std::function<void(const std::string& piece, cxxime::uni::Prompt* prompt)> add_notes;
    // The same for the user's own words that read as a part of the piece (told_words.h).
    std::function<void(const std::string& piece, cxxime::uni::Prompt* prompt)> add_words;

    static CorrectionModel of_server();
};

class CorrectionService {
public:
    struct Sessions {
        // SessionEntry::may_use_model(), whether Traditional is typed, and the text behind the one to correct (the client
        // sends it just before that one). False: no such session.
        std::function<bool(std::uint32_t id, bool* may_use_model, bool* traditional, std::string* after)> describe;
        std::function<bool(const std::string& text)> user_word;
        std::function<void(std::uint32_t id)> apply;  // "替换" was clicked: the client does what Enter does
    };
    explicit CorrectionService(std::unique_ptr<CorrectionUi> ui, CorrectionModel model = CorrectionModel::of_server());
    ~CorrectionService();
    CorrectionService(const CorrectionService&) = delete;
    CorrectionService& operator=(const CorrectionService&) = delete;

    void start(Sessions sessions, const std::shared_ptr<const cxxime::Config>& config);
    void stop();                                      // joins its threads; before UniQueue::stop()
    void update_config(const std::shared_ptr<const cxxime::Config>& config);

    void handle(const cxxime::IPCRequest& request, std::string_view tail, cxxime::IPCResponse& response);  // CORRECTION
    // Replaces an open one. Returns at once: another thread looks for the notes and asks the model.
    void begin(std::uint32_t session, const cxxime::CorrectionStart& start);
    void wait_until_asked_for_testing();              // for the first piece of begin()'s text
    cxxime::CorrectionAnswer key(std::uint32_t session, std::uint32_t key);   // CorrectionAction::kKey
    std::string edits(std::uint32_t session);         // encode_text_edits of the changes that are on
    void written(std::uint32_t session, cxxime::CorrectionWrite result);
    bool close(std::uint32_t session);                // also when it loses the focus or ends; false: it had none open

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;                      // the queue's callbacks hold a weak_ptr
};

#endif  // CXXIME_SERVER_CORRECTION_SERVICE_H_
