// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 高级模型 with the user's own model: the questions 混输, 改错 and 自动记忆 put to the downloaded model (uni_queue.h) go to
// the plugin chosen for them instead (cxxime::own_model, model_provider.h), and its answers come back in the same form.
// 高级选词 and 高级联想 need nothing of this: Ranking and Host::next take their capability.
//
// Whose question it is, is for the caller to say (own_model(config.plugins, ...) not empty), and whether it may be asked
// in the box (plugins_allowed), as with the plugin host. A plugin that cannot answer is never replaced by the downloaded model.
#ifndef CXXIME_SERVER_OWN_MODEL_H_
#define CXXIME_SERVER_OWN_MODEL_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <cxxime/config.h>
#include <cxxime/memory_rules.h>
#include <cxxime/model_provider.h>
#include <cxxime/uni_model.h>

#include "plugin_host.h"

// The plugin host's slot for a function of 高级模型.
cxxime::plugin::Capability capability_of(cxxime::AdvancedFunction function);

class OwnModel {
public:
    // As UniQueue's: 0 = refused (the plugin cannot be used now, or the host does not have these settings yet), and then
    // no callback comes. Never the same as one of UniQueue's: is_own tells whose cancel() it is for.
    using Ticket = std::uint64_t;
    static bool is_own(Ticket ticket) { return (ticket >> 63) != 0; }

    struct Remembered {
        cxxime::uni::Status status = cxxime::uni::Status::kFailed;
        std::vector<cxxime::MemoryEdit> edits;  // `note`: an index into the notes of the question; not checked yet
    };
    using WriteDone = std::function<void(cxxime::uni::Written)>;
    using RememberDone = std::function<void(Remembered)>;

    explicit OwnModel(cxxime::plugin::Host& host);
    ~OwnModel();
    OwnModel(const OwnModel&) = delete;
    OwnModel& operator=(const OwnModel&) = delete;

    // None of these waits, and all may be called with the caller's locks held: `done` is called exactly once, always on
    // this class's own thread. A plugin that is not running is started; the time limit (own_model.timeout_ms) counts from
    // when it gets the question. Written has no tokens, and `ended` with kOk.

    // 混输. prompt.tag: one of 拼音, 注音, 粤拼 and 英文; prompt.input: mixed_plugin_input (mixed_keys.h); prompt.before and
    // then prompt.written go as the context: the plugin writes only what `input` stands for.
    Ticket convert(const cxxime::Config& config, const cxxime::uni::Prompt& prompt, WriteDone done);
    // 改错, once for a piece (prompt.input); the tag says 简体 or 繁體. "Nothing to change" comes back as the piece itself.
    Ticket correct(const cxxime::Config& config, const cxxime::uni::Prompt& prompt, WriteDone done);
    // 自动记忆. The edits have the right form only: memory_rules.h's checks are for the caller.
    Ticket remember(const cxxime::Config& config, const std::string& text,
                    const std::vector<cxxime::plugin::ShownNote>& notes, RememberDone done);

    // kCancelled, soon and whatever the plugin does; nothing when it was answered already.
    void cancel(Ticket ticket);

    // Starts the plugin of `function` in the background, so that the first question finds it ready.
    void start(const cxxime::Config& config, cxxime::AdvancedFunction function);
    // It has been started and answers at once.
    bool ready(const cxxime::Config& config, cxxime::AdvancedFunction function) const;
    // An answer that came with kOk was of no use (align_mixed refused it, no edit passed): counted for the plugin's author.
    void answer_unused(const cxxime::Config& config, cxxime::AdvancedFunction function);

    // Refuses new questions and answers those that wait with kCancelled; back when the last callback is. Not from one.
    void stop();

private:
    struct Shared;
    // `send` hands the question to the host, with what to do with the answer.
    template <typename Result, typename Done, typename Send>
    Ticket ask(Done done, Send send);

    cxxime::plugin::Host& host_;
    const std::shared_ptr<Shared> shared_;  // the host's callbacks may outlive this
};

#endif  // CXXIME_SERVER_OWN_MODEL_H_
