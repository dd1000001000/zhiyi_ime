// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "uni_scorer.h"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include <cxxime/model_provider.h>
#include <cxxime/script_convert.h>
#include <cxxime/steady_text.h>
#include <cxxime/uni_files.h>
#include <cxxime/word_scores.h>

#include "model_trace.h"
#include "steady_notes.h"

using cxxime::Config;
using cxxime::PluginRankAnswer;
using cxxime::PluginRankQuery;
using cxxime::uni::Lora;
using cxxime::uni::Prompt;
using cxxime::uni::Scores;
using cxxime::uni::Status;

namespace {

constexpr std::size_t kMaxAnswers = 4096;
constexpr std::chrono::seconds kPauseAfterFailure(30);

const char* tag_of(const std::string& scheme) {
    static const std::unordered_map<std::string, const char*> kTags = {
        {"pinyin", cxxime::uni::kTagPinyin},     {"hant_pinyin", cxxime::uni::kTagHantPinyin},
        {"zhuyin", cxxime::uni::kTagZhuyin},     {"jyutping", cxxime::uni::kTagJyutping},
        {"quick", cxxime::uni::kTagQuick},       {"english", cxxime::uni::kTagEnglish},
        {"wubi", cxxime::uni::kTagWubi},         {"hant_wubi", cxxime::uni::kTagHantWubi},
        {"cangjie3", cxxime::uni::kTagCangjie3}, {"cangjie5", cxxime::uni::kTagCangjie5},
        {"array", cxxime::uni::kTagArray},
    };
    const auto tag = kTags.find(scheme);
    return tag == kTags.end() ? cxxime::uni::kTagPinyin : tag->second;
}

// Traditional writes some characters in several ways (爲 / 為, 裏 / 裡, 麪 / 麵) and the model learned Taiwan's: it is shown
// those. It scores the candidates by their places, so the screen keeps the user's own.
std::string in_learned_forms(const std::string& text, std::string_view tag) {
    constexpr std::string_view kTraditional = "繁體";
    if (tag.substr(0, kTraditional.size()) != kTraditional) return text;
    return cxxime::ScriptConverter::shared()->apply_variants(text, cxxime::Variant::kTaiwan);
}

Prompt scoring_prompt(const PluginRankQuery& query, const UniScorer::Reading& reading) {
    Prompt prompt;
    prompt.tag = tag_of(query.scheme);
    prompt.pinned = reading.notes.pinned;
    prompt.recalled = reading.notes.recalled;
    prompt.before = in_learned_forms(reading.text, prompt.tag);
    prompt.after = in_learned_forms(query.after, prompt.tag);
    for (const std::string& word : query.user_words) prompt.words.push_back(in_learned_forms(word, prompt.tag));
    return prompt;
}

}  // namespace

std::string next_scheme(const Config& config) {
    const std::string table = cxxime::table_scheme(config);
    if (!table.empty()) return table;
    if (config.script != cxxime::Language::kHant) return "pinyin";
    return config.method == "zhuyin" || config.method == "jyutping" ? config.method : "hant_pinyin";
}

Prompt choice_prompt(const PluginRankQuery& query, const UniScorer::Reading& reading) {
    Prompt prompt = scoring_prompt(query, reading);
    prompt.input = query.input;
    return prompt;
}

Prompt next_prompt(const PluginRankQuery& query, const UniScorer::Reading& reading) { return scoring_prompt(query, reading); }

struct UniScorer::State {
    explicit State(Lora which) : lora(which) {}

    const Lora lora;
    mutable std::mutex mutex;
    std::condition_variable changed;
    ScoreModel model;
    std::shared_ptr<const Config> config;
    std::string settings;          // playground.uni as followed last
    std::vector<std::string> can;  // ScoreModel::can
    std::uint64_t generation = 0;  // counts the settings changes: an answer asked for before one is not kept
    std::unordered_map<std::string, PluginRankAnswer> answers;  // in memory only
    std::unordered_set<std::string> waiting;                    // asked, not answered yet
    std::string start;                                          // steady_text's
    SteadyNotes notes;                                          // those of the last prompt
    Clock::time_point unavailable_until{};
    Status last_status = Status::kOk;  // of the last answer that came, for the trace

    bool choice() const { return lora == Lora::kChoice; }

    // The user's own model does it: the 0.5B is not even loaded for it.
    bool replaced() const {
        return !cxxime::own_model(config->plugins, choice() ? cxxime::AdvancedFunction::kRank : cxxime::AdvancedFunction::kNext)
                    .empty();
    }

    // Under the mutex.
    bool wanted() const {
        return config && model.score && config->uni.enable && !config->uni.device.empty() && !replaced() &&
               (choice() ? config->uni.choice.enable : config->uni.predict.enable);
    }
    bool on() const { return wanted() && Clock::now() >= unavailable_until; }

    // Under the mutex: the answers so far were for other settings or another LoRA.
    void start_again() {
        ++generation;
        answers.clear();
        waiting.clear();
        start.clear();
        notes.clear();
        unavailable_until = {};
    }

    bool learned(const std::string& what) const {
        std::lock_guard<std::mutex> lock(mutex);
        return std::find(can.begin(), can.end(), what) != can.end();
    }

    std::string key_of(const PluginRankQuery& query) const {
        std::string key = query.scheme + '\x1f' + query.input + '\x1f' + query.context + '\x1f' +
                          query.after + '\x1f' + std::to_string(model.notes_revision ? model.notes_revision() : 0);
        for (const cxxime::PluginRankCandidate& candidate : query.candidates) key += '\x1f' + candidate.text;
        for (const std::string& word : query.user_words) key += '\x1e' + word;
        return key;
    }

    void answered(const std::string& key, std::uint64_t asked_under, std::size_t count, const Scores& scores) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (asked_under == generation) {
                waiting.erase(key);
                last_status = scores.status;
                if (scores.status == Status::kOk && scores.ln_p.size() == count) {
                    PluginRankAnswer answer;
                    for (const double ln_p : scores.ln_p) {
                        answer.scores.push_back(std::isfinite(ln_p) ? std::optional<double>(ln_p) : std::nullopt);
                    }
                    if (answers.size() >= kMaxAnswers) answers.clear();
                    answers[key] = std::move(answer);
                } else if (scores.status == Status::kUnavailable || scores.status == Status::kFailed) {
                    unavailable_until = Clock::now() + kPauseAfterFailure;
                }
            }
        }
        changed.notify_all();
    }

    Reading read(const PluginRankQuery& query) {
        // `model` is set once, before the first question: read without the mutex, which `done` takes.
        const std::uint64_t revision = model.notes_revision ? model.notes_revision() : 1;
        cxxime::FoundMemories found;
        if (model.add_notes && (query.scheme != "english" || learned(cxxime::kUniCanEnglishNotes))) {
            model.add_notes(lora, query, &found);
        }
        std::lock_guard<std::mutex> lock(mutex);
        if (!config) return {};
        Reading reading;
        const int room = choice() ? config->uni.choice.context_chars : config->uni.predict.context_chars;
        reading.text = cxxime::steady_text(query.context, static_cast<std::size_t>(room), &start);
        reading.notes = notes.next(std::move(found), tag_of(query.scheme), reading.text,
                                   revision, config->uni.memory);
        return reading;
    }

    // Puts the question to the model unless it is answered or on its way. False: it was refused.
    static bool put(const std::shared_ptr<State>& state, const PluginRankQuery& query, const std::string& key,
                    const Reading* have, std::uint64_t* asked_under) {
        std::shared_ptr<const Config> config;
        std::uint64_t generation = 0;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            *asked_under = generation = state->generation;
            if (state->answers.count(key) || state->waiting.count(key)) return true;
            if (!state->on()) return false;
            config = state->config;
            state->waiting.insert(key);
        }
        const Reading reading = have ? *have : state->read(query);
        Prompt prompt = state->choice() ? choice_prompt(query, reading) : next_prompt(query, reading);
        std::vector<std::string> candidates;
        const auto offered = [&](const std::string& text) {
            return std::any_of(query.candidates.begin(), query.candidates.end(),
                               [&](const cxxime::PluginRankCandidate& candidate) { return candidate.text == text; });
        };
        for (const cxxime::PluginRankCandidate& candidate : query.candidates) {
            std::string learned = in_learned_forms(candidate.text, prompt.tag);
            // Both 裏 and 裡 are there: each is scored as it is, or they would stand side by side.
            candidates.push_back(learned == candidate.text || offered(learned) ? candidate.text : std::move(learned));
        }
        const std::size_t count = candidates.size();
        if (state->model.score(*config, state->lora, std::move(prompt), std::move(candidates),
                               config->uni.choice.timeout_ms, [state, key, generation, count](const Scores& scores) {
                                   state->answered(key, generation, count, scores);
                               })) {
            return true;
        }
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            if (generation == state->generation) state->waiting.erase(key);
        }
        state->changed.notify_all();  // another who waits for the same answer
        return false;
    }
};

UniScorer::UniScorer(Lora lora) : state_(std::make_shared<State>(lora)) {}

void UniScorer::set_model(ScoreModel model) {
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->model = std::move(model);
}

void UniScorer::follow(const std::shared_ptr<const Config>& config) {
    if (!config) return;
    const Config::UniConfig& uni = config->uni;
    std::vector<std::string> can;
    if (state_->model.can && uni.enable) can = state_->model.can(*config, state_->lora);
    // What an answer depends on: the device decides nothing about it, but a change there is a new try.
    const std::string settings = std::to_string(uni.enable) + uni.model + '|' + uni.device + '|' + std::to_string(uni.choice.enable) + '|' +
                                 std::to_string(uni.choice.context_chars) + '|' + std::to_string(uni.predict.enable) + '|' +
                                 std::to_string(uni.predict.context_chars);
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->config = config;
        if (state_->settings == settings && state_->can == can) return;
        state_->settings = settings;
        state_->can = std::move(can);
        state_->start_again();
    }
    state_->changed.notify_all();
}

void UniScorer::follow_installed() {
    std::shared_ptr<const Config> config;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        config = state_->config;
    }
    if (!config || !config->uni.enable || !state_->model.can) return;
    std::vector<std::string> can = state_->model.can(*config, state_->lora);
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        // New settings came while the file was read: follow() has read it for them.
        if (state_->config != config || state_->can == can) return;
        state_->can = std::move(can);
        state_->start_again();
    }
    state_->changed.notify_all();
}

bool UniScorer::reads(const std::string& scheme) const {
    return (scheme != cxxime::kUniCanWubi && scheme != cxxime::kUniCanHantWubi) || state_->learned(scheme);
}

bool UniScorer::word_units() const { return state_->learned(cxxime::kUniCanWordUnits); }

bool UniScorer::active() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->on();
}

bool UniScorer::paused() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->wanted() && !state_->on();
}

bool UniScorer::ready() const { return state_->model.ready && state_->model.ready(); }

std::optional<PluginRankAnswer> UniScorer::cached(const PluginRankQuery& query) {
    const std::string key = state_->key_of(query);
    std::lock_guard<std::mutex> lock(state_->mutex);
    const auto found = state_->answers.find(key);
    if (found == state_->answers.end()) return std::nullopt;
    return found->second;
}

UniScorer::Reading UniScorer::read(const PluginRankQuery& query) { return state_->read(query); }

std::optional<PluginRankAnswer> UniScorer::ask(const PluginRankQuery& query, Clock::time_point until, const Reading* reading) {
    const std::string key = state_->key_of(query);
    const auto unused = [this, asked = Clock::now()](const char* reason) {
        trace_model_unused(state_->choice() ? "choice" : "next", reason, asked);
        return std::nullopt;
    };
    const bool loaded = ready();
    std::uint64_t asked_under = 0;
    if (!State::put(state_, query, key, reading, &asked_under)) return unused("unavailable");
    std::unique_lock<std::mutex> lock(state_->mutex);
    state_->changed.wait_until(lock, until, [&] {
        return state_->generation != asked_under || state_->waiting.count(key) == 0;
    });
    const auto found = state_->answers.find(key);
    if (state_->generation != asked_under) return unused("cancelled");
    if (state_->waiting.count(key) != 0) return unused(loaded ? "timeout" : "loading");
    if (found == state_->answers.end()) return unused(unused_reason(state_->last_status));
    return found->second;
}

std::vector<std::string> UniScorer::note_words(const PluginRankQuery& query, const Reading& reading) const {
    std::vector<std::string> notes = reading.notes.recalled;
    notes.insert(notes.end(), reading.notes.pinned.begin(), reading.notes.pinned.end());
    if (!state_->model.note_words || notes.empty()) return {};
    return state_->model.note_words(query, notes);
}

void UniScorer::ask_ahead(const PluginRankQuery& query) {
    std::uint64_t asked_under = 0;
    State::put(state_, query, state_->key_of(query), nullptr, &asked_under);
}

void UniScorer::read_ahead(const PluginRankQuery& query) {
    std::shared_ptr<const Config> config;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (!state_->on() || !state_->model.read_ahead) return;
        config = state_->config;
    }
    state_->model.read_ahead(*config, state_->lora, next_prompt(query, state_->read(query)), config->uni.choice.timeout_ms);
}
