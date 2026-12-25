// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 高级选词 and 高级联想: the 0.5B gives words a score (uni_model.h), averaged with the present model's
// (cxxime/word_scores.h). It asks through functions, so that tests need no model. Private boxes are not asked about:
// the callers see to it (SessionManager::external_provider_allowed). Nothing is logged.
#ifndef CXXIME_SERVER_UNI_SCORER_H_
#define CXXIME_SERVER_UNI_SCORER_H_

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <cxxime/config.h>
#include <cxxime/memory_finder.h>
#include <cxxime/plugin_rank.h>
#include <cxxime/uni_model.h>

struct ScoreModel {
    // Loaded and taking requests now (UniQueue::ready).
    std::function<bool()> ready;
    // False: refused (off, no device, shutting down), and then `done` never comes. Else once, on another thread.
    std::function<bool(const cxxime::Config& config, cxxime::uni::Lora lora, cxxime::uni::Prompt prompt,
                       std::vector<std::string> candidates, int timeout_ms, std::function<void(cxxime::uni::Scores)> done)>
        score;
    // Lets the model read the start of a prompt before its question comes (UniQueue::read_ahead). May be empty.
    std::function<void(const cxxime::Config& config, cxxime::uni::Lora lora, const cxxime::uni::Prompt& prompt, int timeout_ms)> read_ahead;
    // 记忆 (all three may be empty: no notes). The global notes and those found for the question; called by read(), never
    // on a key's thread, with no lock held. For English only when the LoRA learned it (`can`).
    std::function<void(cxxime::uni::Lora lora, const cxxime::PluginRankQuery& query, cxxime::FoundMemories* notes)> add_notes;
    // Changes with every edit of the notes; part of the key of kept answers. Cheap: also asked on a key's thread.
    std::function<std::uint64_t()> notes_revision;
    // What the installed LoRA learned beyond the first ones (uni_files.h kUniCan...). Reads a file; may be empty.
    std::function<std::vector<std::string>(cxxime::uni::Lora lora)> can;
    // 高级联想: the words of these notes that may join the page, at most predict.note_words. Called as add_notes is.
    std::function<std::vector<std::string>(const cxxime::PluginRankQuery& query, const std::vector<std::string>& notes)> note_words;
};

class UniScorer : public cxxime::PluginRanker {
public:
    using Clock = std::chrono::steady_clock;

    explicit UniScorer(cxxime::uni::Lora lora);  // kChoice or kPredict: one object for each
    void set_model(ScoreModel model);            // once, before the sessions use it; without one: never active
    // With every settings change. Another playground.uni: the kept answers go, and so does one on its way.
    void follow(const std::shared_ptr<const cxxime::Config>& config);
    // The same with the settings it has: another LoRA may be installed. Reads a file, so when a session gets the focus.
    void follow_installed();

    // The switch, 高级模型 and a device are on, and the model did not fail in the last 30 s. Asked on every key.
    bool active() const override;
    bool ready() const;
    bool reads(const std::string& scheme) const override;  // 五笔 only with a LoRA that learned it
    std::optional<cxxime::PluginRankAnswer> cached(const cxxime::PluginRankQuery& query) override;
    // What the prompt says before the question: the text (steady_text) and the notes (steady_notes.h).
    struct Reading {
        std::string text;
        cxxime::FoundMemories notes;
    };
    // Searches the notes: not on a key's thread. The candidates of `query` do not matter for next words.
    Reading read(const cxxime::PluginRankQuery& query);
    // Not on a key's thread. Asks and waits until `until`. An answer that comes later is kept for cached().
    // nullopt: none in time. `reading`: read()'s for this question, when the caller has it already.
    std::optional<cxxime::PluginRankAnswer> ask(const cxxime::PluginRankQuery& query, Clock::time_point until,
                                                const Reading* reading = nullptr);
    // Asks and does not wait: loads the model and lets it read the text.
    void ask_ahead(const cxxime::PluginRankQuery& query);
    // The model reads the notes and the text of `query` before there are candidates, if it is loaded or being loaded.
    // Not on a key's thread.
    void read_ahead(const cxxime::PluginRankQuery& query);
    // ScoreModel::note_words; none without 记忆.
    std::vector<std::string> note_words(const cxxime::PluginRankQuery& query, const Reading& reading) const;

private:
    struct State;
    std::shared_ptr<State> state_;  // the callbacks hold it too: one that comes after the end is harmless
};

// The scheme 高级联想 asks under: the present way of typing, 双拼 and imported tables as pinyin.
std::string next_scheme(const cxxime::Config& config);

// Exposed for tests.
cxxime::uni::Prompt choice_prompt(const cxxime::PluginRankQuery& query, const UniScorer::Reading& reading);
cxxime::uni::Prompt next_prompt(const cxxime::PluginRankQuery& query, const UniScorer::Reading& reading);
std::string last_characters(const std::string& text, std::size_t count);  // of UTF-8
// The text to send, at most `room` characters: the start of the last request (*start) is kept while it can be, so that
// the model reads only what is new.
std::string steady_text(const std::string& text, std::size_t room, std::string* start);

#endif  // CXXIME_SERVER_UNI_SCORER_H_
