// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// What the models and the plugins say about the readings of the candidate search (engine_lattice.cc).
#include <cxxime/engine.h>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

#include <cxxime/word_scores.h>

#include "composition_aux.h"
#include "laya/ngram.h"
#include "lattice/lattice.h"
#include "lattice_page.h"
#include "lattice_session.h"
#include "method_traits.h"

namespace cxxime {

using lattice::Reading;

namespace {

bool has_text(const std::vector<Reading>& readings, const std::string& text) {
    return std::any_of(readings.begin(), readings.end(), [&](const Reading& reading) { return reading.text == text; });
}

// The reading whose syllables the word-choice model is told: the first one spelled as typed. Null when a slip was put
// right: the model then goes by the context alone, or it would hold the slip against the word.
const Reading* model_reading(const std::vector<Reading>& readings) {
    if (std::any_of(readings.begin(), readings.end(), [](const Reading& r) { return !r.corrected_keys.empty(); })) return nullptr;
    const auto plain = std::find_if(readings.begin(), readings.end(),
                                    [](const Reading& r) { return !r.has(lattice::ReadAs::kFuzzy); });
    return plain != readings.end() ? &*plain : &readings.front();
}

}  // namespace

// The letters of a reading as the models know them.
std::string Engine::pinyin_letters(const Reading& reading, CompositionScheme scheme, const std::string& input) const {
    const bool other_keys = method_traits_for(scheme).model_reading == ModelReading::kSyllables ||
                            runtime_->lattice_source()->reads_zhuyin();
    if (other_keys) return pinyin_meant(reading);
    return keys_meant(reading, input, *lattice_->words->tables);
}

bool Engine::rank_readings(const CompositionState& state, bool is_page, std::vector<Reading>& readings,
                           std::size_t* scored, SecondScores* second_scores) {
    const Config& config = runtime_->config();
    const std::string& input = state.active().input;
    const CompositionScheme scheme = state.active().scheme;
    const bool zhuyin = runtime_->lattice_source()->reads_zhuyin();
    // The models read the first ones; the others stay behind them in the order of the search.
    const std::size_t own = (std::min)(readings.size(), static_cast<std::size_t>(config.lattice.model_list));
    std::vector<Reading> rest(std::make_move_iterator(readings.begin() + static_cast<std::ptrdiff_t>(own)),
                              std::make_move_iterator(readings.end()));
    readings.resize(own);

    // The advanced model (高级选词) judges words, when a word leads.
    TranslationResult words;
    for (const Reading& reading : readings) {
        words.entries.push_back(lattice_entry(reading, nullptr, *lattice_->words, runtime_->pinyin_dict(), input));
    }
    std::string syllables = syllables_of(readings.front());
    std::replace(syllables.begin(), syllables.end(), ':', '\'');
    *second_scores = choice_for_page(state, words, zhuyin ? zhuyin_meant(readings.front()) : std::string(), syllables);
    const bool word_leads = !is_sentence(readings.front());
    const bool coded = !readings.front().code_letters().empty();

    ModelScores scores;
    // Not when any character may have the code: there is none to keep it in.
    const AuxConstraint aux = make_aux_constraint(config, state, direct_aux_pass_);
    const bool writes = !direct_aux_pass_ && (!state.active().has_codes() || (config.laya.compose_in_aux && !(aux.on() && aux.mode == AuxMatchMode::kAny)));
    if (writes && stage_active(ModelScenario::kCompose, /*plugin=*/false, scheme, coded)) {
        scores.sentences = read_sentences(state, is_page, readings);
    }
    // The word-choice model judges both kinds of page, each only when its scenario is the built-in models'.
    if (stage_active(word_leads ? ModelScenario::kRank : ModelScenario::kCompose, /*plugin=*/false, scheme, coded)) {
        std::vector<std::string> texts;
        for (const Reading& reading : readings) texts.push_back(reading.text);
        // Zhuyin is told as symbols and tones: the best reading's, a slip put right or not.
        const Reading* read = zhuyin ? &readings.front() : model_reading(readings);
        const std::string typed = zhuyin ? zhuyin_meant(*read) : read ? pinyin_letters(*read, scheme, input) : input;
        scores.words = LayaRerank::instance().word_scores(config, laya_context(state), typed, read ? syllables_of(*read) : std::string(),
                                                          texts, is_page && may_record(),
                                                          is_page || zhuyin ? &context_read_ : nullptr);  // or the window's (list_zhuyin_picks)
        if (!scores.words.empty() && *second_scores && word_leads) {
            std::vector<std::string> asked;
            std::vector<std::size_t> places;
            for (std::size_t i = 0; i < readings.size(); ++i) {
                if (is_sentence(readings[i])) continue;
                asked.push_back(readings[i].text);
                places.push_back(i);
            }
            const std::vector<Score> answer = (*second_scores)(asked);
            if (answer.size() == asked.size()) {
                std::vector<Score> second(readings.size());
                for (std::size_t k = 0; k < places.size(); ++k) second[places[k]] = answer[k];
                const std::vector<Score> first(scores.words.begin(), scores.words.end());
                const std::vector<Score> both = average_scores(first, second, second_scores->weight);
                for (std::size_t i = 0; i < both.size(); ++i) scores.words[i] = both[i].value_or(scores.words[i]);
            }
        }
    }
    sort_by_total(readings, scores, own, lattice_->words->tables->config);
    *scored = readings.size();
    for (Reading& reading : rest) {
        if (!has_text(readings, reading.text)) readings.push_back(std::move(reading));
    }
    return !scores.words.empty() || !scores.sentences.empty();
}

std::vector<std::optional<double>> Engine::read_sentences(const CompositionState& state, bool is_page,
                                                          std::vector<Reading>& readings) {
    const Config& config = runtime_->config();
    const std::string& input = state.active().input;
    const bool zhuyin = runtime_->lattice_source()->reads_zhuyin();
    // The first readings that differ in syllables, each with the texts it has.
    struct Path {
        Reading first;
        LayaRerank::SentencePath asked;
    };
    std::vector<Path> paths;
    std::vector<std::size_t> path_of;  // by reading; paths.size() at the end: none
    for (const Reading& reading : readings) {
        const std::string letters = pinyin_letters(reading, state.active().scheme, input);
        std::vector<std::string> syllables;
        std::vector<std::uint8_t> tones;
        for (const lattice::ReadSyllable& syllable : reading.syllables) {
            syllables.push_back(syllable.syllable);
            if (zhuyin) tones.push_back(syllable.mark == kSpaceTone ? std::uint8_t{1} : static_cast<std::uint8_t>(syllable.mark));
        }
        const auto same = std::find_if(paths.begin(), paths.end(), [&](const Path& path) {
            return path.asked.syllables == syllables && path.asked.letters == letters && path.asked.tones == tones;
        });
        path_of.push_back(static_cast<std::size_t>(same - paths.begin()));
        if (same != paths.end()) {
            if (same->asked.texts.size() < static_cast<std::size_t>(config.lattice.scored_texts)) same->asked.texts.push_back(reading.text);
        } else if (paths.size() < static_cast<std::size_t>(config.lattice.model_readings)) {
            paths.push_back({reading, {std::move(syllables), letters, {reading.text}, std::move(tones)}});
        } else {
            path_of.back() = SIZE_MAX;
        }
    }
    // Traditional: the model writes and reads Taiwan's forms only (為, 裡).
    const lattice::LatticeTables& tables = *lattice_->words->tables;
    const auto as_model = [&](const std::string& text) { return tables.forms ? tables.forms->taiwan(text) : text; };
    std::vector<LayaRerank::SentencePath> asked;
    for (const Path& path : paths) {
        asked.push_back(path.asked);
        for (std::string& text : asked.back().texts) text = as_model(text);
    }
    std::shared_ptr<const ContinuationWork> work;
    const auto answers = LayaRerank::instance().sentence_scores(config, laya_context(state), asked, &work);
    if (work && is_page) {
        continuation_work_ = std::move(work);
        continuation_work_key_ = continuation_key(state);
    }
    if (std::all_of(answers.begin(), answers.end(), [](const auto& answer) { return answer.empty(); })) return {};

    // What it wrote itself joins the list.
    for (std::size_t p = 0; p < paths.size() && tables.ngram; ++p) {
        std::vector<std::string> written;
        int rows = 0;
        for (const LayaRerank::PathSentence& sentence : answers[p]) {
            if (!sentence.written || rows++ == config.lattice.written_sentences) break;
            std::string text = in_shown_forms(sentence.text, paths[p].first.syllables, tables);
            const bool hidden = tables.hidden && tables.hidden->count(text) != 0;
            if (!hidden && !has_text(readings, text)) written.push_back(std::move(text));
        }
        const std::vector<double> language = tables.language_of(laya_context(state), written);
        for (std::size_t i = 0; i < written.size(); ++i) {
            Reading sentence = written_as(paths[p].first, written[i], language[i], tables);
            if (!std::isfinite(sentence.price)) continue;  // a character of it does not have the code typed for it
            readings.push_back(std::move(sentence));
            path_of.push_back(p);
        }
    }

    std::vector<std::optional<double>> below(readings.size());
    for (std::size_t i = 0; i < readings.size(); ++i) {
        if (path_of[i] >= paths.size() || answers[path_of[i]].empty()) continue;
        double best = -HUGE_VAL;
        double own = -HUGE_VAL;
        const std::string text = as_model(readings[i].text);
        for (const LayaRerank::PathSentence& sentence : answers[path_of[i]]) {
            best = (std::max)(best, sentence.ln_p);
            if (sentence.text == text) own = sentence.ln_p;
        }
        below[i] = own - best;
    }
    return below;
}

void Engine::recommend_first(const CompositionState& state, const std::string& found_first, bool judged,
                             const SecondScores& second_scores, const TranslationRequest& request,
                             TranslationResult& result) {
    const Config& config = runtime_->config();
    const CompositionScheme scheme = state.active().scheme;
    const std::string& input = state.active().input;
    std::vector<CandidateEntry>& entries = result.entries;
    // The first place the user has not given away, among the candidates for the whole input.
    const auto slot = std::find_if(entries.begin(), entries.end(), [](const CandidateEntry& e) { return !e.candidate.pinned; });
    if (slot == entries.end() || std::get<TextSelectionAction>(slot->selection).consumed_input_bytes != input.size()) return;
    // The first is read with a letter of an aux code: it spells other keys, and no plugin knows of the letter.
    const bool coded = slot->aux_reading;
    const std::function<bool(const Candidate&)> spells_exactly =
        !coded && only_exact_spelling_first(input, /*by_lattice=*/true) ? exact_spelling(input) : nullptr;
    // A correction that leads has paid its price: the keys spell what they spell only by the slip.
    const bool corrected = !std::get<TextSelectionAction>(slot->selection).corrected_keys.empty();
    if (spells_exactly && (!corrected || config.laya.exact_pinyin_first)) {
        const auto exact = std::find_if(slot, entries.end(), [&](const CandidateEntry& e) { return spells_exactly(e.candidate); });
        if (exact != entries.end()) std::rotate(slot, exact, exact + 1);
    }
    if (judged) {
        Candidate& pick = slot->candidate;
        const bool sentence = pick.origin == CandidateOrigin::kComposed;
        pick.recommended = true;
        pick.recommended_by = sentence ? RecommendedBy::kLayaSentence : RecommendedBy::kLayaWord;
        pick.promoted = pick.text != found_first;
        // laya.promote_position 2: the search's own first stays first, the models' word is second.
        if (config.laya.promote_position == 2 && pick.promoted && !sentence) {
            const auto found = std::find_if(slot, entries.end(),
                                            [&](const CandidateEntry& e) { return e.candidate.text == found_first; });
            if (found != entries.end()) std::rotate(slot, found, found + 1);
        }
    }

    if (coded) return;
    if (stage_active(ModelScenario::kCompose, /*plugin=*/true, scheme)) {
        compose_with_plugin(state, result, spells_exactly, request);
    }
    if (stage_active(ModelScenario::kRank, /*plugin=*/true, scheme)) {
        rank_with_plugin(state, result, spells_exactly, second_scores);
    } else if (second_scores && choice_replaces_model() && stage_active(ModelScenario::kRank, /*plugin=*/false, scheme)) {
        rank_with_choice(state, result, second_scores, spells_exactly);
    }
    result.plugin_ordered = !compose_plugin_.shown_key.empty() || !rank_plugin_.shown_key.empty();
}

}  // namespace cxxime
