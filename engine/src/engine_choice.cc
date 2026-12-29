// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 高级选词 in the engine: what the 0.5B, or the user's own model in its place, is asked about a first page, and its answer
// (Engine::set_choice_scorer).
// The averaging is in LayaRerank::apply / apply_english and in rank_with_plugin / rank_english_with_plugin; the 繁體 tables
// have no other model (rank_with_choice).

#include <cxxime/engine.h>

#include <algorithm>
#include <cctype>
#include <string_view>
#include <utility>

#include <cxxime/context_budget.h>
#include <cxxime/dict.h>
#include <cxxime/english_lexicon.h>
#include <cxxime/laya_rerank.h>
#include <cxxime/word_scores.h>

#include "method_traits.h"

namespace cxxime {
namespace {

// Full pinyin in the units the LoRA learned: `dict` is null for one that learned the longest syllables.
std::string full_pinyin_units(const std::string& keys, const Dict* dict) {
    return dict ? pinyin_units(keys, *dict) : pinyin_units(keys);
}

// The syllables the keys of 双拼 spell, the half-typed one as typed: "nih" with "ni'hui" -> "ni h", "niv" with "ni'zhong" ->
// "ni zh". Keys that do not spell `syllables`: these in full, or the full pinyin typed (Candidate::shuangpin_bridge).
std::string shuangpin_units(const std::string& keys, const std::string& syllables, const PinyinResourceSet& resources,
                            const Dict* dict) {
    std::string units;
    std::size_t typed = 0;
    for (std::size_t at = 0; at < syllables.size() && typed < keys.size();) {
        const std::size_t end = (std::min)(syllables.find('\'', at), syllables.size());
        const std::string syllable = syllables.substr(at, end - at);
        at = end + 1;
        if (keys[typed] == '\'') ++typed;
        if (syllable.empty() || typed == keys.size()) break;
        const std::vector<SpellingMatch> matches = resources.prefix_search(std::string_view(keys).substr(typed), false);
        const bool whole = std::any_of(matches.begin(), matches.end(), [&](const SpellingMatch& match) {
            return match.input_key_len == 2 && match.syllable == syllable;
        });
        const bool one_key_initial = syllable.size() > 1 && syllable[1] == 'h' && keys[typed] != syllable[0];  // zh ch sh
        if (!units.empty()) units += ' ';
        units += whole ? syllable : one_key_initial ? syllable.substr(0, 2) : std::string(1, keys[typed]);
        typed += whole ? 2 : 1;
    }
    return typed == keys.size() ? units : full_pinyin_units(syllables, dict);
}

std::size_t characters(const std::string& text) {
    return static_cast<std::size_t>(
        std::count_if(text.begin(), text.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
}

bool own_choice_model(const Config& config) { return !own_model(config.plugins, AdvancedFunction::kRank).empty(); }

// The LoRA learned single characters only for these; a longer word keeps its place.
bool characters_only(const std::string& scheme) {
    return scheme == "cangjie3" || scheme == "cangjie5" || scheme == "quick" || scheme == "array";
}

}  // namespace

std::string Engine::choice_scheme(CompositionScheme scheme) const {
    const Config& config = runtime_->config();
    const bool hant = config.script == Language::kHant;
    switch (input_method(scheme, shuangpin_input(), zhuyin_, jyutping_)) {
        case InputMethod::kFullPinyin:
        case InputMethod::kShuangpin:
            return hant ? "hant_pinyin" : "pinyin";
        case InputMethod::kZhuyin:
            return "zhuyin";
        case InputMethod::kJyutping:
            return "jyutping";
        case InputMethod::kWubi:
        case InputMethod::kHantTable:
            return table_scheme(config);
        case InputMethod::kNone:
            break;
    }
    return "";
}

bool Engine::choice_active() const {
    if (!choice_scorer_ || !runtime_) return false;
    // The 0.5B is never asked in a private box; the user's own model is a plugin like the others.
    const bool allowed = own_choice_model(runtime_->config()) ? may_use_plugins() : !private_input_;
    return allowed && choice_scorer_->active();
}

bool Engine::choice_ranks_alone(CompositionScheme scheme) const {
    const Config& config = runtime_->config();
    return scheme == CompositionScheme::kWubi && config.script == Language::kHant && config.laya.rank &&
           !stage_active(ModelScenario::kRank, /*plugin=*/false, scheme) && choice_active() &&
           !choice_scheme(scheme).empty() && choice_scorer_->reads(choice_scheme(scheme));
}

std::vector<std::string> Engine::own_words(CompositionScheme scheme, const TranslationResult& result) const {
    const Dict* dict = scheme == CompositionScheme::kWubi ? runtime_->wubi_dict() : &runtime_->pinyin_dict();
    std::vector<std::string> words;
    for (const CandidateEntry& entry : result.entries) {
        if (dict && dict->is_own_word(entry.candidate)) words.push_back(entry.candidate.text);
    }
    return words;
}

SecondScores Engine::choice_for_page(const CompositionState& state, const TranslationResult& result,
                                     const std::string& zhuyin, const std::string& syllables) {
    // The pieces of a zhuyin sentence and the direct aux codes' own reading are no pages: not asked.
    if (direct_aux_pass_ || zhuyin_span_text_ || !choice_active()) return {};
    PluginRankQuery query;
    query.scheme = choice_scheme(state.active().scheme);
    if (query.scheme.empty() || !choice_scorer_->reads(query.scheme)) return {};
    const std::string& input = state.active().input;
    query.keys = input;
    if (state.active().scheme != CompositionScheme::kWubi) query.syllables = syllables;
    if (query.scheme == "zhuyin") {
        query.input = zhuyin_units(zhuyin);
        query.pinyin = pinyin_units(syllables);
    } else if (query.scheme == "jyutping") {
        query.input = jyutping_units(input, syllables);
        query.pinyin = query.input;
    } else if (state.active().scheme == CompositionScheme::kWubi) {  // a table: the code as typed
        for (const char key : input) query.input += static_cast<char>(std::tolower(static_cast<unsigned char>(key)));
    } else {
        const PinyinResourceSet* resources = shuangpin_input() && !syllables.empty() ? active_pinyin_resources() : nullptr;
        const Dict* dict = choice_scorer_->word_units() ? &runtime_->pinyin_dict() : nullptr;
        query.input = resources ? shuangpin_units(input, syllables, *resources, dict) : full_pinyin_units(input, dict);
        query.pinyin = query.input;
    }
    if (query.input.empty()) return {};
    if (!own_choice_model(runtime_->config())) query.user_words = own_words(state.active().scheme, result);
    return second_scores(state, std::move(query));
}

SecondScores Engine::second_scores(const CompositionState& state, PluginRankQuery query) {
    const Config::UniConfig::Choice& choice = runtime_->config().uni.choice;
    return {[this, &state, query = std::move(query)](const std::vector<std::string>& words) {
                return choice_scores(state, query, words);
            },
            choice_scorer_->word_units() ? choice.weight : choice.other_weight};
}

SecondScores Engine::choice_for_english(const CompositionState& state, const std::string& typed) {
    if (!choice_active()) return {};
    PluginRankQuery query;
    query.scheme = "english";
    query.input = query.keys = typed;
    return second_scores(state, std::move(query));
}

std::vector<Score> Engine::choice_scores(const CompositionState& state, PluginRankQuery query,
                                         const std::vector<std::string>& words) {
    const AroundCaret chars = advanced_chars(runtime_->config(), AdvancedFunction::kRank);
    query.context = text_before(state, static_cast<std::size_t>(chars.before));
    if (query.context.find_first_not_of(" \t\r\n") == std::string::npos) return {};  // it chooses by the text before
    query.after = text_after_caret(chars.after);
    query.profile = may_record();
    const bool only_characters = characters_only(query.scheme) && !own_choice_model(runtime_->config());
    // Of the user's words those that are compared, in the order of the page.
    std::vector<std::string> own;
    std::vector<std::size_t> scored;  // the places in `words` of the candidates
    for (std::size_t i = 0; i < words.size(); ++i) {
        if (own.size() < static_cast<std::size_t>(runtime_->config().uni.choice.user_words) &&
            std::find(query.user_words.begin(), query.user_words.end(), words[i]) != query.user_words.end()) {
            own.push_back(words[i]);
        }
        if (only_characters && characters(words[i]) != 1) continue;
        query.candidates.push_back({words[i], false});
        scored.push_back(i);
    }
    query.user_words = std::move(own);
    if (scored.size() < 2) return {};
    if (const std::optional<PluginRankAnswer> answer = choice_scorer_->cached(query)) {
        if (answer->scores.size() != scored.size()) return {};
        std::vector<Score> scores(words.size());
        for (std::size_t k = 0; k < scored.size(); ++k) scores[scored[k]] = answer->scores[k];
        return scores;
    }
    choice_page_.work = std::make_shared<PluginRankQuery>(std::move(query));
    choice_page_.work_key = continuation_key(state);
    return {};
}

// As Quick's page (LayaRerank::apply): where candidates have exactly the code typed, only one of those may go first, and a
// single one stays where it is.
void Engine::rank_with_choice(const CompositionState& state, TranslationResult& result, const SecondScores& second_scores,
                              const std::function<bool(const Candidate&)>& spells_exactly) {
    const Config& config = runtime_->config();
    const std::string& input = state.active().input;
    const bool table = state.active().scheme == CompositionScheme::kWubi;
    const std::vector<std::size_t> compared = plugin_rank_entries(
        result, input, static_cast<std::size_t>((std::max)(2, config.laya_candidate_count())));
    if (compared.size() < 2) return;
    const std::size_t first = compared.front();
    if (!table && result.entries[first].candidate.origin == CandidateOrigin::kComposed) return;  // 组句's business
    // Behind anything but the user's pinned ones the pick could not go first.
    if (!std::all_of(result.entries.begin(), result.entries.begin() + static_cast<std::ptrdiff_t>(first),
                     [](const CandidateEntry& entry) { return entry.candidate.pinned; })) {
        return;
    }
    std::vector<std::string> texts;
    std::vector<bool> exact;
    for (const std::size_t i : compared) {
        const Candidate& candidate = result.entries[i].candidate;
        texts.push_back(candidate.text);
        exact.push_back(table ? candidate.code == input : spells_exactly && spells_exactly(candidate));
    }
    if (table && std::count(exact.begin(), exact.end(), true) == 1) return;
    PluginRankAnswer answer;
    answer.scores = second_scores(texts);
    if (answer.scores.size() != compared.size()) return;
    const std::optional<std::size_t> pick = pick_plugin_candidate(answer, exact);
    // A word the model was not asked about keeps the first place.
    if (!pick || (!answer.scores.front() && config.laya.promote_position != 2)) return;
    const std::size_t from = compared[*pick];
    Candidate& picked = result.entries[place_word_pick(config, result.entries, first, from, nullptr)].candidate;
    picked.recommended = true;
    picked.recommended_by = RecommendedBy::kRule;  // the profile page counts the built-in model and the plugins only
    picked.promoted = from != first;
}

bool Engine::choice_replaces_model() const {
    return own_choice_model(runtime_->config()) && !LayaRerank::instance().stats().model_ready;
}

bool Engine::rank_english_with_choice(const CompositionState& state, const std::string& typed, std::vector<EnglishWord>& words) {
    const SecondScores second_scores = words.size() < 2 || typed.empty() ? SecondScores() : choice_for_english(state, typed);
    if (!second_scores) return false;
    std::vector<std::string> texts;
    for (const EnglishWord& word : words) texts.push_back(word.text);
    PluginRankAnswer answer;
    answer.scores = second_scores(texts);
    if (answer.scores.size() != words.size()) return false;
    const std::vector<std::size_t> order = order_plugin_english(answer, words.size());
    if (order.empty()) return false;
    std::vector<EnglishWord> ordered;
    for (const std::size_t i : order) ordered.push_back(std::move(words[i]));
    words = std::move(ordered);
    return true;
}

}  // namespace cxxime
