// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The engine's part in 混输 (mixed_input.h): the words of a group, the sentence without the model, the user's words and
// learning.

#include <cxxime/engine.h>

#include <algorithm>
#include <cassert>
#include <iterator>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <variant>

#include <cxxime/commit_learning.h>
#include <cxxime/word_gap.h>

namespace cxxime {
namespace {

// The characters of a text that is all Chinese; 0 for any other.
std::size_t han_characters(const std::string& text) {
    std::size_t count = 0;
    for (std::size_t at = 0; at < text.size(); ++count) {
        if (!is_han(utf8_code_point_at(text, &at))) return 0;
    }
    return count;
}

// Pinyin's Chinese candidates: no phrases, emoji or English.
const TextSelectionAction* chinese(const CandidateEntry& entry) {
    const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    const bool pinyin = action != nullptr && entry.candidate.source == CandidateSource::kPinyin;
    return pinyin && han_characters(action->text) > 0 ? action : nullptr;
}

// The place in the run's keys where its first `count` syllables end.
std::size_t keys_end(const MixedRun& run, std::size_t count) {
    if (count == 0) return 0;
    if (count >= run.syllables) return run.keys.size();
    if (run.keys.find('\'') == std::string::npos) return run.keys.size() / run.syllables * count;  // 双拼
    std::size_t end = run.keys.find('\'');
    for (std::size_t i = 1; i < count; ++i) end = run.keys.find('\'', end + 1);
    return end;
}

// The syllables [first, last) of the run.
MixedRun part_of(const MixedRun& run, std::size_t first, std::size_t last) {
    MixedRun part;
    part.syllables = last - first;
    std::size_t begin = keys_end(run, first);
    if (begin < run.keys.size() && run.keys[begin] == '\'') ++begin;
    part.keys = run.keys.substr(begin, keys_end(run, last) - begin);
    if (!run.tones.empty()) {
        part.tones.assign(run.tones.begin() + static_cast<std::ptrdiff_t>(first),
                          run.tones.begin() + static_cast<std::ptrdiff_t>(last));
    }
    std::istringstream symbols(run.model_text);
    std::string syllable;
    for (std::size_t i = 0; i < last && symbols >> syllable; ++i) {
        if (i >= first) part.model_text += (part.model_text.empty() ? "" : " ") + syllable;
    }
    return part;
}

// Where whole syllables and initials (全拼: one letter, no vowel) meet, and the end of the run.
std::vector<std::size_t> initial_edges(const MixedRun& run) {
    std::vector<std::size_t> edges;
    if (run.keys.find('\'') != std::string::npos) {
        const auto initial = [&](std::size_t i) {
            const std::string keys = part_of(run, i, i + 1).keys;
            return keys.size() == 1 && std::string_view("aoe").find(keys[0]) == std::string_view::npos;
        };
        for (std::size_t i = 1; i < run.syllables; ++i) {
            if (initial(i) != initial(i - 1)) edges.push_back(i);
        }
    }
    edges.push_back(run.syllables);
    return edges;
}

}  // namespace

TranslationResult Engine::translate_mixed(const MixedRun& run, const std::string& before, int paging) {
    assert(!context_.is_composing());
    CompositionState state;
    if (!runtime_ || run.syllables == 0 || !state.set_active_input(run.keys, run.keys.size())) return {};
    std::vector<std::uint8_t> tones = run.tones;
    if (std::all_of(tones.begin(), tones.end(), [](std::uint8_t tone) { return tone == 0; })) tones.clear();
    // What stands before the run is all the models read: the text before the caret is part of it.
    std::string history = std::exchange(laya_history_, before);
    const bool read = std::exchange(laya_history_read_, true);
    // Where nothing reads it all, the sentence goes on behind the word that reads its beginning.
    const bool partial = std::exchange(translation_policy_.allow_partial_selection, true);
    TranslationResult result =
        translate_run(state, tones, run.model_text, QueryDeadline::from_now(query_deadline_ms_), paging);
    laya_history_ = std::move(history);
    laya_history_read_ = read;
    translation_policy_.allow_partial_selection = partial;
    // Nobody waits for the models' later answers: they are for the composition, and this is none.
    continuation_work_.reset();
    continuation_work_key_.clear();
    for (PluginPageMemory* plugin : {&rank_plugin_, &compose_plugin_}) {
        plugin->forget_work();
        plugin->forget_shown();
    }
    return result;
}

std::vector<CandidateEntry> Engine::mixed_words(const MixedRun& run, const std::string& before, std::size_t limit) {
    std::vector<CandidateEntry> words, sentences;
    std::unordered_set<std::string> listed;
    // The first page as the models rank it, then the rest of the words.
    for (const int paging : {0, static_cast<int>(limit)}) {
        for (CandidateEntry& entry : translate_mixed(run, before, paging).entries) {
            const TextSelectionAction* action = chinese(entry);
            if (action == nullptr || action->consumed_input_bytes != run.keys.size() ||
                han_characters(action->text) != run.syllables || !listed.insert(action->text).second) {
                continue;
            }
            // The letters it was typed with, for learn_mixed: no composition holds them.
            for (CandidateCanonicalVariant& variant : std::get<TextSelectionAction>(entry.selection).variants) {
                if (variant.input_code.empty()) variant.input_code = run.keys;
            }
            const bool composed = run.syllables > 1 && entry.candidate.origin == CandidateOrigin::kComposed;
            (composed ? sentences : words).push_back(std::move(entry));
        }
    }
    if (words.empty()) words = std::move(sentences);
    if (words.size() > limit) words.resize(limit);
    return words;
}

std::string Engine::mixed_sentence(const MixedRun& run, const std::string& before, const QueryDeadline& soon) {
    constexpr std::size_t kShortPart = 6;  // syllables: the longest words, read in a few ms
    std::string sentence;
    // Adds what reads the beginning of the part and returns how many syllables that is.
    const auto read = [&](const MixedRun& part) -> std::size_t {
        for (const CandidateEntry& entry : translate_mixed(part, before + sentence, 0).entries) {
            const TextSelectionAction* action = chinese(entry);
            if (action == nullptr) continue;
            const std::size_t consumed = action->consumed_input_bytes;
            for (std::size_t count = 1; count <= part.syllables; ++count) {
                // The ' behind a syllable may be read with it.
                const std::size_t end = keys_end(part, count);
                if (consumed == end || (consumed == end + 1 && part.keys[end] == '\'')) {
                    sentence += action->text;
                    return count;
                }
            }
        }
        return 0;
    };
    // An initial in it may be of a word (nh: 你好); letters of a word nobody listed mostly make the whole unreadable:
    // then the syllables on both sides of the initials are read apart, words and all.
    const std::vector<std::size_t> edges = initial_edges(run);
    if (edges.size() > 1 && run.syllables <= kShortPart) {
        if (read(run) == run.syllables) return sentence;
        sentence.clear();
    }
    std::size_t first = 0;
    for (const std::size_t last : edges) {
        while (first < last) {
            std::size_t count = read(part_of(run, first, soon.expired() ? (std::min)(last, first + kShortPart) : last));
            if (count == 0 && last - first > 1) count = read(part_of(run, first, first + 1));
            if (count == 0) {  // nothing reads it: its keys
                sentence += part_of(run, first, first + 1).keys;
                count = 1;
            }
            first += count;
        }
    }
    return sentence;
}

std::vector<std::string> Engine::mixed_user_words(const MixedReading& reading, std::size_t limit) {
    constexpr std::size_t kMaxSyllables = 6;
    std::vector<std::string> words;
    if (!runtime_ || limit == 0 || private_input_) return words;
    const std::vector<MixedUnit>& units = reading.units;
    std::unordered_set<std::string> listed;
    for (std::size_t length = kMaxSyllables; length >= 2; --length) {
        for (std::size_t first = 0; first + length <= units.size(); ++first) {
            std::vector<std::string> syllables;
            for (std::size_t i = first; i < first + length; ++i) {
                // Inside one chunk; 注音's space is a tone.
                if (units[i].kind != MixedUnit::Kind::kSyllable || (!zhuyin_ && units[i].chunk != units[first].chunk)) break;
                syllables.push_back(units[i].reading);
            }
            if (syllables.size() != length) continue;
            for (const Candidate& word : runtime_->pinyin_dict().own_words_read_as(syllables, runtime_->config().candidate_learning)) {
                if (han_characters(word.text) != length) continue;
                if (listed.insert(word.text).second) words.push_back(word.text);
                if (words.size() == limit) return words;
            }
        }
    }
    return words;
}

void Engine::learn_mixed(const std::vector<CandidateEntry>& picked) {
    last_learning_ = {};  // of the commit before this one: Backspace no longer takes it back
    CommitLearningPlan plan;
    for (const CandidateEntry& entry : picked) {
        const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
        if (action == nullptr) continue;
        CommitLearningPlan word = make_candidate_learning_plan(CompositionState(), *action);
        std::move(word.candidate_preferences.begin(), word.candidate_preferences.end(),
                  std::back_inserter(plan.candidate_preferences));
    }
    learn(plan);
}

}  // namespace cxxime
