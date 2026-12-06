// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/engine.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <functional>
#include <iterator>
#include <optional>

#include <windows.h>

#include <cxxime/commit_learning.h>
#include <cxxime/custom_phrases.h>
#include <cxxime/input_limits.h>
#include <cxxime/english_candidates.h>
#include <cxxime/uv_mode.h>
#include <cxxime/english_learning.h>
#include <cxxime/english_lexicon.h>
#include <cxxime/laya_rerank.h>
#include <cxxime/pinyin_composer.h>
#include <cxxime/logging.h>
#include <cxxime/output_composer.h>
#include <cxxime/pinyin_resource.h>
#include <cxxime/pinyin_scheme.h>
#include <cxxime/punctuation.h>
#include <cxxime/symbol_table.h>
#include <cxxime/wubi_input_policy.h>
#include <cxxime/wubi_processor.h>
#include <cxxime/wubi_translator.h>

#include "candidate_placement.h"

namespace cxxime {

static inline void record_total_us(QueryTrace& trace,
    std::chrono::steady_clock::time_point start, bool enabled) {
    if (enabled) {
        trace.total_us = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - start).count();
    }
}

static void add_wubi_code_hints(const std::string& input, TranslationResult& result) {
    for (auto& entry : result.entries) {
        Candidate& candidate = entry.candidate;
        if (candidate.source != CandidateSource::kWubi || candidate.code.size() <= input.size() ||
            candidate.code.compare(0, input.size(), input) != 0) {
            continue;
        }

        const size_t suffix_size = candidate.code.size() - input.size();
        if (suffix_size > 3) {
            continue;
        }
        const auto suffix_begin = candidate.code.begin() + input.size();
        if (!std::all_of(suffix_begin, candidate.code.end(),
            [](char ch) { return ch >= 'a' && ch <= 'z'; })) {
            continue;
        }
        entry.hint.assign(suffix_begin, candidate.code.end());
    }
}

static bool is_modifier_key(uint32_t keycode) {
    switch (keycode) {
    case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT:
    case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL:
    case VK_MENU: case VK_LMENU: case VK_RMENU:
    case VK_LWIN: case VK_RWIN: case VK_CAPITAL:
        return true;
    default:
        return false;
    }
}

static bool record_candidate_preference(Dict* dict, const Candidate* candidate,
                                        const std::string& typed_code) {
    return dict && candidate && !typed_code.empty() &&
           dict->record_candidate_preference(*candidate, typed_code);
}

static bool is_main_candidate_command(const KeyEvent& event, const Context& context) {
    if (context.candidate_count() == 0 || event.is_shift() || event.is_ctrl() ||
        event.is_alt()) {
        return false;
    }
    // A number picks a candidate only when the page has it (0 is the tenth); a number past the
    // page is typed like punctuation, after the highlighted candidate.
    const int selectable = context.selectable_candidate_count();
    return (event.keycode >= '1' && event.keycode <= '9' &&
            static_cast<int>(event.keycode - '1') < selectable) ||
           (event.keycode == '0' && selectable >= 10) ||
           page_key(event, context) != PageKey::kNone;
}

static bool is_numpad_text_key(uint32_t keycode) {
    return (keycode >= VK_NUMPAD0 && keycode <= VK_NUMPAD9) || keycode == VK_ADD ||
           keycode == VK_SUBTRACT || keycode == VK_MULTIPLY || keycode == VK_DIVIDE ||
           keycode == VK_DECIMAL;
}

// The punctuation table's entry for a printable key (issue #43, punctuation.h): with Chinese
// punctuation on, from the half- or full-width table.
static const PunctEntry* punctuation_entry(char ch, const OutputOptions& opts) {
    if (!opts.chinese_punct || !opts.punct_mapping) return nullptr;
    const auto& table =
        opts.full_shape ? opts.punct_mapping->full_shape : opts.punct_mapping->half_shape;
    const auto it = table.find(std::string(1, ch));
    return it == table.end() ? nullptr : &it->second;
}

// What an entry types now; `advance` moves a pair to its other half and alternatives on.
static std::string punctuation_text(const PunctEntry& entry, const std::string& key,
                                    Context& context, bool advance) {
    switch (entry.type) {
    case PunctType::COMMIT:
        return entry.commit;
    case PunctType::PAIR: {
        const bool opened = context.pair_open[key];
        if (advance) context.pair_open[key] = !opened;
        return entry.pair[opened ? 1 : 0];
    }
    case PunctType::ALTERNATIVES: {
        const int index = context.alt_index[key] % static_cast<int>(entry.alternatives.size());
        if (advance) context.alt_index[key] = index + 1;
        return entry.alternatives[index];
    }
    }
    return key;
}

// What a printable key types now: its value in the punctuation table, else the key itself, at
// full width in full-shape mode. Every rule about the key goes by this value (issue #43).
static std::string key_value(char ch, const OutputOptions& opts, Context& context, bool advance) {
    if (const PunctEntry* entry = punctuation_entry(ch, opts)) {
        return punctuation_text(*entry, std::string(1, ch), context, advance);
    }
    return opts.full_shape ? OutputComposer::to_full_width(ch) : std::string(1, ch);
}

// Whether the key's English value, typed during a composition, joins the code as literal text
// (C++, name@example) instead of committing the candidate before it: the table's join_code,
// which Settings can change per key.
static bool joins_code(char ch, const OutputOptions& opts) {
    static const PunctMapping kDefaultTable;
    const PunctMapping& table = opts.punct_mapping ? *opts.punct_mapping : kDefaultTable;
    return table.join_code.find(ch) != std::string::npos;
}

static bool is_ascii_digit_or_symbol(char ch) {
    return ch >= 0x21 && ch <= 0x7e && !std::isalpha(static_cast<unsigned char>(ch));
}

static bool is_ascii_symbol(char ch) {
    return ch >= 0x21 && ch <= 0x7e && !std::isalnum(static_cast<unsigned char>(ch));
}

// Static member for global query ID generation
std::atomic<uint64_t> Engine::next_query_id_{0};

bool Engine::symbol_input_enabled(const OutputOptions& opts) const {
    const SymbolTable* symbol_table = runtime_ ? runtime_->symbol_table() : nullptr;
    return symbol_table &&
           !symbol_table->empty() &&
           opts.chinese_mode &&
           opts.chinese_punct &&
           !opts.full_shape;
}

// Self-contained: owns all resources (tests/tools).
bool Engine::initialize(const std::string& dict_path, const std::string& config_path) {
    auto dict = std::make_shared<Dict>(UserDictKind::PINYIN);
    if (!dict->open(dict_path))
        return false;

    Config config;
    if (!config_path.empty()) {
        config.load(config_path);
    }

    std::string sp_path = derive_spellings_path(dict_path);
    const auto& scheme = resolve_pinyin_scheme(config.pinyin_scheme);
    if (scheme.kind == PinyinSchemeKind::kShuangpin) {
        const std::size_t separator = sp_path.find_last_of("\\/");
        sp_path = separator == std::string::npos
                      ? scheme.spelling_filename
                      : sp_path.substr(0, separator + 1) + scheme.spelling_filename;
    }
    const PinyinSpellingRequirement requirement =
        scheme.kind == PinyinSchemeKind::kFullPinyin
            ? PinyinSpellingRequirement::kOptionalForFullPinyin
            : PinyinSpellingRequirement::kRequired;
    auto pinyin_resources =
        PinyinResourceSet::create(scheme.id, scheme.kind, sp_path, requirement);
    // The shuangpin scheme's spellings, when they are next to the dictionary.
    std::shared_ptr<const PinyinResourceSet> shuangpin_resources;
    if (scheme.kind == PinyinSchemeKind::kFullPinyin) {
        const auto& shuangpin = resolve_shuangpin_scheme(config.shuangpin_scheme);
        const std::size_t separator = sp_path.find_last_of("\\/");
        shuangpin_resources = PinyinResourceSet::create(
            shuangpin.id, shuangpin.kind,
            separator == std::string::npos
                ? std::string(shuangpin.spelling_filename)
                : sp_path.substr(0, separator + 1) + shuangpin.spelling_filename);
    }
    return initialize(EngineRuntimeState::create(
        std::move(config), std::move(dict), nullptr, std::move(pinyin_resources), nullptr,
        std::move(shuangpin_resources)));
}

bool Engine::initialize(std::shared_ptr<const EngineRuntimeState> runtime) {
    if (!runtime) {
        return false;
    }
    auto previous_runtime = std::move(runtime_);
    runtime_ = std::move(runtime);
    init_per_session(runtime_->config());
    rebuild_pipeline(InputMode::PINYIN, true);
    return true;
}

bool Engine::apply_runtime_state(std::shared_ptr<const EngineRuntimeState> runtime) {
    if (!runtime) {
        return false;
    }
    auto previous_runtime = std::move(runtime_);
    runtime_ = std::move(runtime);
    init_per_session(runtime_->config());
    rebuild_pipeline(mode_, true);
    return true;
}

void Engine::init_per_session(const Config& config) {
    ascii_composer_.load_config(config);
    english_style_shortcut_ = config.english_style_shortcut;
    ascii_toggle_shortcut_ = config.ascii_toggle_shortcut;
    punct_toggle_shortcut_ = config.punct_toggle_shortcut;
    shape_toggle_shortcut_ = config.shape_toggle_shortcut;
    // Voice input off: the voice key is not taken (the key reaches the program, no notice).
    // Read by the client: not here either.
    voice_input_shortcut_ = config.voice_enable && !voice_key_from_client_
                                ? config.voice_input_shortcut
                                : KeyboardShortcut{};
    english_word_mode_ = config.english.word_mode;
    pinyin_style_ = config.pinyin_style;
    // Start loading the Laya model in the background so it is ready by the first keystroke.
    LayaRerank::instance().preload(config);
}

namespace {

// The last `max_chars` characters of UTF-8 `text`.
std::string tail_chars(const std::string& text, std::size_t max_chars) {
    std::size_t begin = text.size();
    std::size_t chars = 0;
    while (begin > 0 && chars < max_chars) {
        --begin;
        if ((static_cast<unsigned char>(text[begin]) & 0xC0) != 0x80) ++chars;
    }
    return text.substr(begin);
}

// Appends, keeping a bounded tail (bytes); LayaRerank trims to config.laya.context_chars.
void append_bounded(std::string& history, const std::string& text) {
    history += text;
    constexpr size_t kMaxHistoryBytes = 1024;
    if (history.size() > kMaxHistoryBytes) {
        size_t cut = history.size() - kMaxHistoryBytes / 2;
        while (cut < history.size() && (static_cast<unsigned char>(history[cut]) & 0xC0) == 0x80) {
            ++cut;  // do not split a UTF-8 sequence
        }
        history.erase(0, cut);
    }
}

// Shuangpin: what the Laya model reads for `input`, the full pinyin of the first candidate
// covering it ("ni'hao" for "nihk"); empty otherwise (the model reads the input).
std::string shuangpin_model_pinyin(const std::string& input, const TranslationResult& result,
                                   bool shuangpin) {
    if (!shuangpin) return {};
    for (const auto& entry : result.entries) {
        const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
        if (!action || action->consumed_input_bytes != input.size() ||
            action->primary_variant >= action->variants.size()) {
            continue;
        }
        std::string pinyin = action->variants[action->primary_variant].syllables;
        if (pinyin.empty()) continue;
        std::replace(pinyin.begin(), pinyin.end(), ':', '\'');
        return pinyin;
    }
    return {};
}

// For a long input the composer offers the context model up to 8 sentences to choose among
// (pinyin_translator.cc kWideSentenceSyllables); the page shows the first kShownSentences of
// them, after reranking, and the rest go to the end, behind the words for part of the input
// (这个输入法), so those stay on the first page.
void move_extra_sentences_back(const std::string& input, TranslationResult& result) {
    constexpr std::size_t kShownSentences = 5;
    std::vector<CandidateEntry> extra;
    std::size_t sentences = 0;
    for (std::size_t i = 0; i < result.entries.size();) {
        const auto* action = std::get_if<TextSelectionAction>(&result.entries[i].selection);
        if (result.entries[i].candidate.origin == CandidateOrigin::kComposed && action &&
            action->consumed_input_bytes == input.size() && ++sentences > kShownSentences) {
            extra.push_back(std::move(result.entries[i]));
            result.entries.erase(result.entries.begin() + static_cast<std::ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
    for (auto& entry : extra) result.entries.push_back(std::move(entry));
}

}  // namespace

const std::string& Engine::live_laya_history() const {
    static const std::string kNone;
    const int seconds = runtime_ ? runtime_->config().laya.context_memory_seconds : 0;
    if (!laya_history_read_ && seconds > 0 &&
        std::chrono::steady_clock::now() - laya_history_time_ > std::chrono::seconds(seconds)) {
        return kNone;
    }
    return laya_history_;
}

std::string Engine::laya_context(std::size_t max_chars) const {
    return tail_chars(live_laya_history(), max_chars);
}

void Engine::set_private_input(bool on) {
    private_input_ = on;
    if (on) {
        clear_laya_context();
        plugin_work_.reset();
        plugin_work_key_.clear();
    }
}

void Engine::set_text_before_caret(const std::string& text) {
    if (private_input_) {  // nothing of a private box is kept
        clear_laya_context();
        return;
    }
    laya_history_.clear();
    append_bounded(laya_history_, text);
    laya_history_read_ = true;
    laya_history_time_ = std::chrono::steady_clock::now();
}

void Engine::clear_laya_context() {
    laya_history_.clear();
    laya_history_read_ = false;
}

void Engine::remember_commit(const std::string& text) {
    if (phrase_committed_ || private_input_) {  // a phone number, an address, a private box:
        phrase_committed_ = false;              // nobody's context
        return;
    }
    if (text.empty()) return;
    if (&live_laya_history() != &laya_history_) laya_history_.clear();  // forgotten: start afresh
    append_bounded(laya_history_, text);
    laya_history_time_ = std::chrono::steady_clock::now();
}

std::string Engine::laya_context(const CompositionState& state) const {
    std::string context = live_laya_history();
    for (const auto& segment : state.converted_segments()) context += segment.text;
    return context;
}

std::string Engine::continuation_key(const CompositionState& state) const {
    return laya_context(state) + '\x1f' + state.active().input + '\x1f' +
           std::to_string(static_cast<int>(state.active().scheme)) + '\x1f' +
           std::to_string(static_cast<int>(pinyin_style_));
}

std::string Engine::continuation_key() const {
    return context_.is_composing() ? continuation_key(context_.composition()) : std::string();
}

bool Engine::refresh_continuation(const std::string& key) {
    if (!translator_ || !context_.is_composing() || key.empty() || key != continuation_key() ||
        context_.page_index() != 0 || context_.page_offset() != 0 || context_.highlighted() > 0) {
        return false;
    }
    TranslationResult translated =
        translate_current_composition(QueryDeadline::from_now(query_deadline_ms_));
    // Paths still missing are not asked for again: the keys start the background work.
    continuation_work_.reset();
    continuation_work_key_.clear();
    // Out of time (or nothing composed): the page of the key stays rather than an empty one.
    if (!translated.usable() || translated.entries.empty()) return false;
    context_.update_translation(std::move(translated));
    return true;
}

void Engine::finalize() {
    reset_composition_state();
    handled_shortcut_key_ = 0;
    translator_.reset();
    processor_.reset();
    runtime_.reset();
}

CandidatePage Engine::translate_for_search(const std::string& input, int limit) {
    if (!translator_ || input.empty() || limit <= 0) {
        return {};
    }

    QueryScratch scratch;
    QueryBudget budget = budget_;
    budget.deadline = QueryDeadline{};
    TranslationRequest request;
    request.scheme = scheme_for_mode(mode_);
    request.input = input;
    request.page_size = limit;
    request.budget = &budget;
    request.scratch = &scratch;
    return translator_->translate(request).candidate_page();
}

bool Engine::record_search_result(const std::string& input, const std::string& result) {
    if (!translator_ || input.empty() || result.empty()) {
        return false;
    }

    const CandidatePage page = translate_for_search(input, 64);
    const auto candidate = std::find_if(
        page.candidates.begin(), page.candidates.end(),
        [&](const Candidate& item) { return item.text == result; });
    if (candidate == page.candidates.end()) {
        return false;
    }
    Dict* dict = candidate->source == CandidateSource::kWubi
                     ? runtime_->wubi_dict()
                     : &runtime_->pinyin_dict();
    const std::string& learning_code =
        candidate->source == CandidateSource::kPinyin && !candidate->input_code.empty()
            ? candidate->input_code
            : input;
    return record_candidate_preference(dict, &*candidate, learning_code);
}

ProcessResult Engine::process_key(const KeyEvent& event) {
    return process_key(event, OutputOptions{});
}

ProcessResult Engine::process_key(const KeyEvent& event, const OutputOptions& opts,
                                  int visible_candidate_count) {
    const ProcessResult result = process_key_event(event, opts, visible_candidate_count);
    // The last character typed, for the period after a number (handle_punctuation): what was
    // committed, or the key passed to the application; another key (an arrow, Backspace, a
    // composition started) forgets it.
    if (result == ProcessResult::COMMITTED && !context_.committed_text.empty()) {
        context_.last_committed_char = context_.committed_text.back();
    } else if (!event.is_key_up && !is_modifier_key(event.keycode)) {
        const std::optional<char> typed = normalize_ascii_key(event);
        context_.last_committed_char = result == ProcessResult::REJECTED && typed &&
                                               !event.is_ctrl() && !event.is_alt()
                                           ? *typed
                                           : '\0';
    }
    return result;
}

ProcessResult Engine::process_key_event(const KeyEvent& event, const OutputOptions& opts,
                                        int visible_candidate_count) {
    CXXIME_LOG(L"Engine::process_key: vk=%u, is_key_up=%d, composing=%d",
               event.keycode, event.is_key_up, context_.is_composing());
    // The voice key as the client read it (docs/key-gestures.md).
    if (event.keycode == kVoiceKeyPress || event.keycode == kVoiceKeyRelease ||
        event.keycode == kVoiceKeyCancel) {
        if (event.is_key_up) return ProcessResult::INPUT_MODE_SHORTCUT_HANDLED;
        if (event.keycode == kVoiceKeyPress) {
            if (!voice_capture_) return request_voice_input();
            voice_request_ = VoiceRequest::kToggle;
        } else if (voice_capture_) {
            voice_request_ = event.keycode == kVoiceKeyRelease ? VoiceRequest::kStop
                                                               : VoiceRequest::kCancel;
        }
        return ProcessResult::INPUT_MODE_SHORTCUT_HANDLED;
    }
    const uint64_t input_revision_before = context_.preedit_revision();
    context_.visible_candidate_count = (std::max)(0, visible_candidate_count);
    context_.page_up_key = runtime_ ? runtime_->config().page_up_key : 0;
    context_.page_down_key = runtime_ ? runtime_->config().page_down_key : 0;

    // Initialize the trace for this query when tracing is enabled.
    // Preserve session_id/revision set by caller (server) before this call.
    std::chrono::steady_clock::time_point total_start;
    if (trace_enabled_) {
        uint32_t saved_session_id = trace_.session_id;
        uint64_t saved_revision = trace_.revision;
        trace_ = QueryTrace{};
        trace_.query_id = next_query_id_.fetch_add(1, std::memory_order_relaxed);
        trace_.session_id = saved_session_id;
        trace_.revision = saved_revision;
        total_start = std::chrono::steady_clock::now();
    }

    // Create the per-query deadline.
    QueryDeadline per_query_deadline = QueryDeadline::from_now(query_deadline_ms_);

    // Let AsciiComposer track modifier key state and update ascii_mode when needed.
    const bool modifier_binding_applied =
        ascii_composer_.process_key(event.keycode, event.is_key_up, context_,
                                    event.is_caps_lock());
    // The other switch keys on a tapped Shift or Ctrl (ascii_composer.switch_key).
    switch (ascii_composer_.take_tap_toggle()) {
    case AsciiModeSwitchStyle::TOGGLE_PUNCT:
        record_total_us(trace_, total_start, trace_enabled_);
        return ProcessResult::TOGGLE_PUNCT;
    case AsciiModeSwitchStyle::TOGGLE_SHAPE:
        record_total_us(trace_, total_start, trace_enabled_);
        return ProcessResult::TOGGLE_SHAPE;
    case AsciiModeSwitchStyle::TOGGLE_STYLE:
        // As the style shortcut below.
        record_total_us(trace_, total_start, trace_enabled_);
        return opts.chinese_mode ? ProcessResult::CYCLE_INPUT_STYLE
                                 : ProcessResult::TOGGLE_ENGLISH_STYLE;
    case AsciiModeSwitchStyle::TOGGLE_VOICE:
        if (voice_key_from_client_) break;  // the client sent it already
        record_total_us(trace_, total_start, trace_enabled_);
        if (voice_capture_) {
            voice_request_ = VoiceRequest::kToggle;
            return ProcessResult::INPUT_MODE_SHORTCUT_HANDLED;
        }
        return request_voice_input();
    default:
        break;
    }

    // Recording (or turning it into text): nothing reaches the input box. The other switch
    // keys still switch (pressed during a long press of the voice key, they end it first).
    const bool switch_combination =
        !event.is_key_up &&
        (ascii_toggle_shortcut_.matches(event) || punct_toggle_shortcut_.matches(event) ||
         shape_toggle_shortcut_.matches(event) || english_style_shortcut_.matches(event));
    if (voice_capture_ && !switch_combination) {
        record_total_us(trace_, total_start, trace_enabled_);
        if (is_modifier_key(event.keycode)) return ProcessResult::REJECTED;
        if (event.is_key_up) {
            if (event.keycode == handled_shortcut_key_) handled_shortcut_key_ = 0;
            return ProcessResult::INPUT_MODE_SHORTCUT_HANDLED;
        }
        if (voice_input_shortcut_.matches(event)) {
            if (handled_shortcut_key_ != event.keycode) {  // not auto-repeat
                handled_shortcut_key_ = event.keycode;
                voice_request_ = VoiceRequest::kToggle;
            }
            return ProcessResult::INPUT_MODE_SHORTCUT_HANDLED;
        }
        handled_shortcut_key_ = 0;
        if (event.keycode == VK_ESCAPE) voice_request_ = VoiceRequest::kCancel;
        return ProcessResult::INPUT_MODE_SHORTCUT_HANDLED;
    }

    // The key after a commit decides what the commit taught: Backspace takes it back (the
    // text was wrong), any other key keeps it; modifiers alone decide nothing.
    if (!event.is_key_up && last_learning_.armed && !is_modifier_key(event.keycode)) {
        if (event.keycode == VK_BACK && !context_.is_composing() && !event.is_ctrl() &&
            !event.is_alt()) {
            revoke_last_commit_learning();
        } else {
            last_learning_ = {};
        }
    }

    CXXIME_LOG(L"Engine::process_key: after ascii_composer, committed_text='%S'",
               context_.committed_text.c_str());

    if (event.is_key_up && handled_shortcut_key_ != 0 &&
        event.keycode == handled_shortcut_key_) {
        handled_shortcut_key_ = 0;
        record_total_us(trace_, total_start, trace_enabled_);
        return ProcessResult::INPUT_MODE_SHORTCUT_HANDLED;
    }
    if (!event.is_key_up && handled_shortcut_key_ != 0 &&
        event.keycode != handled_shortcut_key_) {
        handled_shortcut_key_ = 0;
    }
    // Chinese/English switch shortcut (a key combination; tapping a modifier alone is handled
    // by the AsciiComposer above). Its key-up is swallowed like the style shortcut's.
    if (!event.is_key_up && ascii_toggle_shortcut_.matches(event)) {
        record_total_us(trace_, total_start, trace_enabled_);
        if (handled_shortcut_key_ != 0) {
            return ProcessResult::INPUT_MODE_SHORTCUT_HANDLED;  // auto-repeat
        }
        handled_shortcut_key_ = event.keycode;
        ascii_composer_.toggle_by_shortcut(context_);
        if (!context_.committed_text.empty()) {
            apply_commit_learning_plan();
            return ProcessResult::COMMITTED;
        }
        return ProcessResult::INPUT_MODE_SHORTCUT_HANDLED;
    }

    // Punctuation (Chinese/English) and full/half width shortcuts; auto-repeat and the key-up
    // are swallowed like the other switch keys'.
    for (const auto& [shortcut, toggle] :
         {std::pair{&punct_toggle_shortcut_, ProcessResult::TOGGLE_PUNCT},
          std::pair{&shape_toggle_shortcut_, ProcessResult::TOGGLE_SHAPE}}) {
        if (!event.is_key_up && shortcut->matches(event)) {
            record_total_us(trace_, total_start, trace_enabled_);
            if (handled_shortcut_key_ != 0) {
                return ProcessResult::INPUT_MODE_SHORTCUT_HANDLED;
            }
            handled_shortcut_key_ = event.keycode;
            return toggle;
        }
    }

    // Voice input; auto-repeat and the key-up are swallowed like the other switch keys'.
    if (!event.is_key_up && voice_input_shortcut_.matches(event)) {
        record_total_us(trace_, total_start, trace_enabled_);
        if (handled_shortcut_key_ != 0) {
            return ProcessResult::INPUT_MODE_SHORTCUT_HANDLED;
        }
        handled_shortcut_key_ = event.keycode;
        return request_voice_input();
    }

    // Style shortcut: in English mode word completion <-> letter by letter (a word being typed
    // stays open; the new style applies from the next word); in Chinese mode the next input
    // style (full pinyin, initials, Wubi, shuangpin; the server applies it).
    if (!event.is_key_up && english_style_shortcut_.matches(event)) {
        record_total_us(trace_, total_start, trace_enabled_);
        if (handled_shortcut_key_ == 0) {
            handled_shortcut_key_ = event.keycode;
            return opts.chinese_mode ? ProcessResult::CYCLE_INPUT_STYLE
                                     : ProcessResult::TOGGLE_ENGLISH_STYLE;
        }
        return ProcessResult::INPUT_MODE_SHORTCUT_HANDLED;
    }

    // Learning mode: Ctrl+number types that candidate's translation (docs/learning-mode.md), and
    // with learning.digits_type_translation the keys trade places: the number types the
    // translation, Ctrl+number the candidate. The numbers are 1..9, and 0 for the tenth where 0
    // picks it (ten candidates on the page, not in Symbol mode). Without a translation nothing
    // is typed. While typing Ctrl+0..9 is ours either way, so it never reaches the application
    // (a browser would switch tabs); auto-repeat and the key-up are swallowed too.
    const Config* config = runtime_ ? &runtime_->config() : nullptr;
    const bool learning_keys =
        config && (!config->chinese_gloss_target.empty() || !config->english_gloss_target.empty()) &&
        config->layout != "horizontal";
    const bool swapped_keys = learning_keys && config->digits_type_translation;
    const bool zero_picks = !SymbolProcessor::is_active(context_) &&
                            context_.selectable_candidate_count() >= 10;
    const bool digits_typed = UvModeProcessor::digits_are_input(context_);
    const int digit_index = event.keycode >= '1' && event.keycode <= '9'
                                ? static_cast<int>(event.keycode - '1')
                                : event.keycode == '0' ? 9 : -1;
    const bool digit_picks = digit_index >= 0 && !digits_typed &&
                             digit_index < context_.selectable_candidate_count() &&
                             (event.keycode != '0' || zero_picks);
    // A plain number past the page is typed as a number (below); Ctrl+0..9 is ours either way.
    const bool learning_digit =
        learning_keys && !picking_by_ctrl_digit_ && !event.is_key_up && !event.is_alt() &&
        !event.is_shift() && digit_index >= 0 && (digit_picks || event.is_ctrl()) &&
        (context_.is_composing() || handled_shortcut_key_ == event.keycode);
    if (learning_digit && swapped_keys && event.is_ctrl()) {
        record_total_us(trace_, total_start, trace_enabled_);
        if (handled_shortcut_key_ == event.keycode) {
            return ProcessResult::INPUT_MODE_SHORTCUT_HANDLED;
        }
        if (!digit_picks) {  // past the page: nothing to pick
            handled_shortcut_key_ = event.keycode;
            return ProcessResult::ACCEPTED;
        }
        // The candidate itself, as the number picks it otherwise.
        KeyEvent plain = event;
        plain.modifiers &= ~kKeyModifierControl;
        picking_by_ctrl_digit_ = true;
        const ProcessResult result = process_key(plain, opts, visible_candidate_count);
        picking_by_ctrl_digit_ = false;
        handled_shortcut_key_ = event.keycode;
        return result;
    }
    if (learning_digit && event.is_ctrl() != swapped_keys) {
        record_total_us(trace_, total_start, trace_enabled_);
        if (handled_shortcut_key_ == event.keycode) {
            return ProcessResult::INPUT_MODE_SHORTCUT_HANDLED;
        }
        handled_shortcut_key_ = event.keycode;
        if (!digit_picks) return ProcessResult::ACCEPTED;  // Ctrl+number past the page
        translation_request_ = digit_index;
        return ProcessResult::COMMIT_TRANSLATION;
    }

    // Application and system shortcuts own modified key combinations unless
    // CxxIME matched an explicit shortcut above.
    if (event.is_ctrl() || event.is_alt()) {
        record_total_us(trace_, total_start, trace_enabled_);
        return ProcessResult::REJECTED;
    }

    const std::optional<char> normalized = normalize_ascii_key(event);

    // The numeric keypad is a literal number/formula input area. Its digits and operators stay
    // ASCII regardless of Chinese punctuation or full-shape mode.
    if (!event.is_key_up && !context_.is_composing() && normalized &&
        is_numpad_text_key(event.keycode)) {
        context_.committed_text.assign(1, *normalized);
        context_.set_commit_source(CommitSource::kRawCodePretransformed);
        record_total_us(trace_, total_start, trace_enabled_);
        return ProcessResult::COMMITTED;
    }

    // Full-shape mode is an explicit literal-symbol input mode. Handle idle main-keyboard
    // symbols before the backslash Symbol trigger: their value in the full-width punctuation
    // table (issue #43), where an English value is the key itself, left to the application.
    if (!event.is_key_up && !context_.is_composing() && opts.full_shape && normalized &&
        is_ascii_symbol(*normalized) && !is_numpad_text_key(event.keycode)) {
        const bool typed = handle_punctuation(event, context_, opts) ||
                           handle_full_shape(event, context_, opts);
        record_total_us(trace_, total_start, trace_enabled_);
        return typed ? ProcessResult::COMMITTED : ProcessResult::REJECTED;
    }

    // Check if AsciiComposer committed text (e.g. Shift toggle with code style)
    if (!context_.committed_text.empty()) {
        apply_commit_learning_plan();
        record_total_us(trace_, total_start, trace_enabled_);
        return ProcessResult::COMMITTED;
    }

    // Laya: English word completion in English (ASCII) mode.
    if (auto english = process_english_key(event, opts)) {
        record_total_us(trace_, total_start, trace_enabled_);
        return *english;
    }

    // Keep modifier key-up available to the host while allowing the server to return the
    // composition snapshot after a binding converts IME/Symbol input to inline ASCII.
    if (event.is_key_up && modifier_binding_applied && context_.is_composing()) {
        record_total_us(trace_, total_start, trace_enabled_);
        return ProcessResult::ACCEPTED;
    }

    // Enter always submits the exact active preedit without changing the persistent mode.
    if (!event.is_key_up && event.keycode == VK_RETURN && context_.is_composing()) {
        context_.finalize_raw(CommitSource::kRawCodePreserveCase);
        apply_commit_learning_plan();
        ascii_composer_.finish_temporary_ascii();
        record_total_us(trace_, total_start, trace_enabled_);
        return ProcessResult::COMMITTED;
    }

    // U mode and V mode (uv_mode.h): u / v first in full pinyin, Shift+U / Shift+V in shuangpin
    // and Wubi, where those letters are codes (before Shift+letter starts English).
    if (const std::optional<char> prefix = uv_mode_trigger(event, opts)) {
        context_.start_composition(CompositionScheme::kUvMode, std::string(1, *prefix), 1);
        context_.reset_pagination();
        TranslationResult translated = translate_current_composition(per_query_deadline);
        if (translated.usable()) context_.update_translation(std::move(translated));
        else context_.clear_translation();
        record_total_us(trace_, total_start, trace_enabled_);
        return ProcessResult::ACCEPTED;
    }

    const InlineAsciiResult inline_result =
        ascii_composer_.process_inline_ascii_composition(event, context_, opts.chinese_mode);
    if (inline_result == InlineAsciiResult::kCommitted) {
        apply_commit_learning_plan();
        record_total_us(trace_, total_start, trace_enabled_);
        return ProcessResult::COMMITTED;
    }
    if (inline_result != InlineAsciiResult::kNotHandled) {
        if (inline_result == InlineAsciiResult::kResumeOrigin && context_.is_composing()) {
            context_.update_translation(translate_current_composition(per_query_deadline));
        }
        record_total_us(trace_, total_start, trace_enabled_);
        return ProcessResult::ACCEPTED;
    }

    // Propagate CapsLock style to Context for the processors (the page keys are set above)
    context_.caps_lock_style = ascii_composer_.get_binding(VK_CAPITAL);

    // CapsLock plus a letter commits directly with case inversion.
    // When CapsLock is not configured as an IME switch, keep the OS CapsLock
    // behavior: letters commit directly with case inversion.
    if (!event.is_key_up && event.is_caps_lock() && !ascii_composer_.is_ascii_mode() &&
        context_.caps_lock_style == AsciiModeSwitchStyle::NOOP) {
        uint32_t vk = event.keycode;
        if (vk >= 'A' && vk <= 'Z') {
            char ch = static_cast<char>(vk);
            if (event.is_shift())
                ch = static_cast<char>(tolower(ch));
            else
                ch = static_cast<char>(toupper(ch));
            context_.committed_text = std::string(1, ch);
            context_.set_commit_source(CommitSource::kRawCodePretransformed);
            record_total_us(trace_, total_start, trace_enabled_);
            return ProcessResult::COMMITTED;
        }
    }

    // Intercept digit keys in English full-width mode.
    if (!context_.is_composing() &&
        OutputComposer::intercept_key(event, opts, context_.committed_text)) {
        context_.set_commit_source(CommitSource::kRawCode);
        record_total_us(trace_, total_start, trace_enabled_);
        return ProcessResult::COMMITTED;
    }

    // If in ASCII mode, handle letters/space directly
    if (ascii_composer_.is_ascii_mode() && !context_.is_composing() && !event.is_key_up) {
        uint32_t vk = event.keycode;

        // Letter keys (A-Z). Half-width: the program's own, as with no IME, so single-key
        // shortcuts (Photoshop's B, issue #46) reach it and typing gives the same letter. Full
        // width, or a letter of the temporary English after Shift in Chinese: the IME types it,
        // respecting Shift and CapsLock.
        if (vk >= 'A' && vk <= 'Z') {
            if (!opts.full_shape && !ascii_composer_.is_temporary_ascii()) {
                record_total_us(trace_, total_start, trace_enabled_);
                return ProcessResult::REJECTED;
            }
            char ch = static_cast<char>(vk);
            // Shift XOR CapsLock means uppercase; neither or both means lowercase.
            bool upper = event.is_shift() != event.is_caps_lock();
            if (!upper)
                ch = static_cast<char>(tolower(ch));
            context_.committed_text = opts.full_shape
                ? OutputComposer::to_full_width(ch)
                : std::string(1, ch);
            context_.set_commit_source(CommitSource::kRawCodePretransformed);
            if (ascii_composer_.is_temporary_ascii()) {
                ascii_composer_.set_ascii_mode(false);
            }
            if (trace_enabled_) {
                auto total_end = std::chrono::steady_clock::now();
                trace_.total_us = std::chrono::duration_cast<std::chrono::microseconds>(total_end - total_start).count();
            }
            return ProcessResult::COMMITTED;
        }

        // Idle half-width Space belongs to the host, including application shortcuts.
        // Only full-width Space needs an IME text commit.
        if (vk == 0x20) {  // VK_SPACE
            if (!opts.full_shape) {
                record_total_us(trace_, total_start, trace_enabled_);
                return ProcessResult::REJECTED;
            }
            context_.committed_text = OutputComposer::to_full_width(' ');
            context_.set_commit_source(CommitSource::kRawCode);
            if (trace_enabled_) {
                auto total_end = std::chrono::steady_clock::now();
                trace_.total_us = std::chrono::duration_cast<std::chrono::microseconds>(total_end - total_start).count();
            }
            return ProcessResult::COMMITTED;
        }

        // Enter is an application command in ASCII mode. Let the host handle it
        // so address bars and dialogs can navigate/confirm.
        if (vk == 0x0D) {  // VK_RETURN
            if (trace_enabled_) {
                auto total_end = std::chrono::steady_clock::now();
                trace_.total_us = std::chrono::duration_cast<std::chrono::microseconds>(total_end - total_start).count();
            }
            return ProcessResult::REJECTED;
        }

        // Punctuation / full-shape handling
        if (handle_punctuation(event, context_, opts)) {
            if (trace_enabled_) {
                auto total_end = std::chrono::steady_clock::now();
                trace_.total_us = std::chrono::duration_cast<std::chrono::microseconds>(total_end - total_start).count();
            }
            return ProcessResult::COMMITTED;
        }
        if (handle_full_shape(event, context_, opts)) {
            if (trace_enabled_) {
                auto total_end = std::chrono::steady_clock::now();
                trace_.total_us = std::chrono::duration_cast<std::chrono::microseconds>(total_end - total_start).count();
            }
            return ProcessResult::COMMITTED;
        }

        // Other keys: reject (pass through to app)
        record_total_us(trace_, total_start, trace_enabled_);
        return ProcessResult::REJECTED;
    }

    bool wubi_continuation_commit = false;
    const bool symbol_trigger_enabled = symbol_input_enabled(opts);
    const bool symbol_trigger = symbol_trigger_enabled && !context_.is_composing() &&
                                SymbolProcessor::is_trigger(event);
    const bool plain_main_zero = event.keycode == '0' && !event.is_shift();
    const bool processor_code_key = normalized && is_ascii_digit_or_symbol(*normalized) &&
                                    processor_ && processor_->accepts_code_key(event, context_);
    std::optional<ProcessResult> routed_result;

    if (context_.composition_scheme() != CompositionScheme::kSymbol &&
        context_.composition_scheme() != CompositionScheme::kInlineAscii &&
        context_.composition_scheme() != CompositionScheme::kUvMode &&
        context_.is_composing() &&
        !processor_code_key &&
        normalized && is_ascii_digit_or_symbol(*normalized) &&
        !is_main_candidate_command(event, context_)) {
        routed_result =
            type_into_composition(*normalized, is_numpad_text_key(event.keycode), opts);
    }

    const bool plain_letter_key = !event.is_key_up && !event.is_shift() && !event.is_ctrl() &&
                                  !event.is_alt() && !event.is_caps_lock() &&
                                  event.keycode >= 'A' && event.keycode <= 'Z';
    const WubiFifthKeyAction fifth_key_action = plain_letter_key
        ? WubiInputPolicy::fifth_key_action(context_.composition_scheme(),
                                            context_.active_input(), context_.preedit_cursor(),
                                            context_.translation(), runtime_->config(),
                                            event.keycode)
        : WubiFifthKeyAction::kNone;
    if (!routed_result && fifth_key_action == WubiFifthKeyAction::kCommitFirstAndRestart) {
        const CandidateEntry* first = context_.candidate_entry(0);
        if (first && finalize_selection(*first)) {
            const char restarted_code = static_cast<char>(event.keycode - 'A' + 'a');
            context_.start_composition(scheme_for_mode(mode_), std::string(1, restarted_code), 1);
            wubi_continuation_commit = true;
            routed_result = ProcessResult::ACCEPTED;
        }
    } else if (!routed_result && fifth_key_action == WubiFifthKeyAction::kRestartAfterMiss) {
        const char restarted_code = static_cast<char>(event.keycode - 'A' + 'a');
        context_.start_composition(scheme_for_mode(mode_), std::string(1, restarted_code), 1);
        context_.clear_translation();
        context_.reset_pagination();
        routed_result = ProcessResult::ACCEPTED;
    }

    // Process pinyin and Wubi input.
    std::chrono::steady_clock::time_point t0, t1, t2;
    if (trace_enabled_) {
        t0 = std::chrono::steady_clock::now();
    }
    ProcessResult result;
    bool candidate_action_applied = false;
    if (routed_result) {
        result = *routed_result;
    } else if (SymbolProcessor::is_active(context_) &&
               context_.active_input() == std::string(1, kSymbolPrefix) &&
               SymbolProcessor::is_trigger(event)) {
        // A second / right after the one that opened symbol input: / itself.
        context_.reset();
        if (!handle_punctuation(event, context_, opts)) {
            commit_with_punctuation(context_, std::string(1, kSymbolPrefix));
        }
        result = ProcessResult::COMMITTED;
    } else if (SymbolProcessor::is_active(context_) || symbol_trigger) {
        result = symbol_processor_.process_key(event, context_, symbol_trigger_enabled);
    } else if (UvModeProcessor::is_active(context_)) {
        result = uv_processor_.process_key(event, normalized, context_);
    } else {
        result = processor_->process_key(event, context_);
    }
    if (result == ProcessResult::CANDIDATE_SELECTED) {
        // An English word among Chinese candidates goes alone, like a Chinese one: no space.
        const std::optional<int> requested = context_.take_requested_candidate_selection();
        if (!requested || !dispatch_candidate_selection(*requested, per_query_deadline)) {
            result = ProcessResult::ACCEPTED;
        } else {
            candidate_action_applied = context_.is_composing();
            result = context_.is_composing() ? ProcessResult::ACCEPTED : ProcessResult::COMMITTED;
        }
    }

    if (result == ProcessResult::REJECTED &&
        context_.composition_scheme() == CompositionScheme::kSymbol && normalized &&
        is_ascii_digit_or_symbol(*normalized)) {
        result = type_into_composition(
            *normalized,
            is_numpad_text_key(event.keycode) || (plain_main_zero && !opts.full_shape), opts);
    }
    const std::optional<CandidateNavigationRequest> navigation =
        context_.take_candidate_navigation();
    const bool input_changed = context_.preedit_revision() != input_revision_before;
    if (input_changed) {
        context_.reset_pagination();
    }
    const bool previous_page_requested =
        navigation && navigation->direction == CandidateNavigation::kPreviousPage;
    const bool next_page_requested =
        navigation && navigation->direction == CandidateNavigation::kNextPage;
    const bool previous_page_applied =
        !input_changed && previous_page_requested &&
        context_.apply_previous_page(navigation->highlight_last);
    CandidateNavigationOutcome navigation_outcome = previous_page_applied
                                                        ? CandidateNavigationOutcome::kMovedPrevious
                                                        : CandidateNavigationOutcome::kNone;
    uint32_t continuation_effort = 0;
    if (trace_enabled_) {
        t1 = std::chrono::steady_clock::now();
        trace_.processor_us = std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();

        // Record raw_input AFTER processor updates the buffer (captures current state, not stale)
        if (result == ProcessResult::ACCEPTED) {
            size_t input_len = context_.active_input().size();
            if (input_len >= sizeof(trace_.raw_input))
                input_len = sizeof(trace_.raw_input) - 1;
            std::memcpy(trace_.raw_input, context_.active_input().data(), input_len);
            trace_.raw_input[input_len] = '\0';
        }
    }

    // Preserve explicit sources set by candidate and raw-text finalization.
    if (result == ProcessResult::COMMITTED &&
        context_.commit_source() == CommitSource::kRawCode) {
        if (context_.active_input().empty()) {
            context_.set_commit_source(CommitSource::kRawCode);
        } else {
            context_.set_commit_source(CommitSource::kCandidate);
        }
    }

    // Auto-restore from temporary inline_ascii when composition ends
    if (result == ProcessResult::COMMITTED && ascii_composer_.is_temporary_ascii()) {
        ascii_composer_.finish_temporary_ascii();
    }

    // Handle punctuation and full-width input only when the input processor rejects the key.
    if (result == ProcessResult::REJECTED && !SymbolProcessor::is_active(context_)) {
        if (handle_punctuation(event, context_, opts)) {
            result = ProcessResult::COMMITTED;
        } else if (handle_full_shape(event, context_, opts)) {
            result = ProcessResult::COMMITTED;
        }
    }

    // Update candidates after processing while the composition remains active.
    if (result == ProcessResult::ACCEPTED && context_.is_composing()) {
        if (trace_enabled_) {
            trace_.page_index = context_.page_index();
            trace_.page_size = runtime_->config().page_size;
        }
        bool append_raw = context_.composition_scheme() == CompositionScheme::kInlineAscii ||
                                context_.commit_source() == CommitSource::kRawCodePreserveCase;
        const bool refresh_candidates =
            !candidate_action_applied && (input_changed || next_page_requested);
        if (refresh_candidates) {
            // Skip translate if deadline already expired (e.g. slow ascii_composer/processor)
            if (per_query_deadline.enabled && per_query_deadline.expired()) {
                if (trace_enabled_) {
                    trace_.deadline_exceeded = true;
                    trace_.truncated = true;
                }
                if (input_changed) {
                    context_.clear_translation();
                } else if (next_page_requested) {
                    navigation_outcome = CandidateNavigationOutcome::kRetryable;
                }
            } else if (append_raw) {
                context_.clear_translation();
                context_.reset_pagination();
            } else if (next_page_requested && !input_changed) {
                const int visible_count = context_.selectable_candidate_count();
                const int target_offset = context_.page_offset() + visible_count;
                const CandidateExtent current_extent = context_.translation().extent;
                const bool anchored_continuation =
                    context_.composition_scheme() != CompositionScheme::kSymbol &&
                    context_.composition_scheme() != CompositionScheme::kUvMode;
                if (visible_count > 0 &&
                    candidate_extent_may_continue(current_extent, target_offset)) {
                    continuation_effort = !current_extent.complete
                                              ? context_.begin_candidate_continuation()
                                              : 0;
                    bool sequence_invalidated = false;
                    TranslationResult translated =
                        anchored_continuation
                            ? translate_after_visible_anchor(per_query_deadline, visible_count,
                                                             target_offset, continuation_effort,
                                                             &sequence_invalidated)
                            : translate_composition(context_.composition(),
                                                    context_.page_index() + 1, target_offset,
                                                    per_query_deadline);
                    if (sequence_invalidated && translated.usable()) {
                        context_.replace_candidate_sequence(std::move(translated));
                        navigation_outcome = CandidateNavigationOutcome::kSequenceReset;
                    } else if (translated.usable() && !translated.entries.empty()) {
                        if (context_.apply_next_page(std::move(translated), visible_count)) {
                            navigation_outcome = CandidateNavigationOutcome::kMovedNext;
                        }
                    } else if (translated.usable()) {
                            context_.update_current_extent(translated.extent);
                            navigation_outcome =
                                translated.extent.state == CandidateExtentState::kExhausted
                                    ? CandidateNavigationOutcome::kConfirmedEnd
                                    : CandidateNavigationOutcome::kRetryable;
                    } else {
                        context_.update_current_extent(translated.extent);
                        navigation_outcome = CandidateNavigationOutcome::kRetryable;
                    }
                } else {
                    navigation_outcome = CandidateNavigationOutcome::kConfirmedEnd;
                }
            } else {
                TranslationResult translated = translate_current_composition(per_query_deadline);
                if (translated.usable()) {
                    context_.update_translation(std::move(translated));
                } else {
                    context_.clear_translation();
                }
            }
        }
        if (trace_enabled_) {
            trace_.candidate_count = context_.candidate_count();
            trace_.candidate_known_count = context_.translation().extent.known_count;
            trace_.candidate_extent_state =
                static_cast<uint32_t>(context_.translation().extent.state);
            trace_.candidate_extent_complete = context_.translation().extent.complete ? 1u : 0u;
            trace_.navigation_outcome = navigation_outcome;
            trace_.continuation_effort = continuation_effort;
            trace_.page_index = context_.page_index();
        }

        // Auto-commit a unique 4-code Wubi candidate in Wubi or mixed mode.
        if ((refresh_candidates || previous_page_applied) && !append_raw &&
            result == ProcessResult::ACCEPTED &&
            WubiInputPolicy::should_auto_commit(context_.composition_scheme(),
                                                context_.active_input(),
                                                context_.translation(),
                                                runtime_->config())) {
            const CandidateEntry* first = context_.candidate_entry(0);
            if (first && finalize_selection(*first)) {
                result = ProcessResult::COMMITTED;
            }
        }
    }
    if (wubi_continuation_commit && result == ProcessResult::ACCEPTED) {
        context_.set_commit_source(CommitSource::kCandidate);
        result = ProcessResult::COMMITTED;
    }
    if (trace_enabled_) {
        t2 = std::chrono::steady_clock::now();
        trace_.translate_us = std::chrono::duration_cast<std::chrono::microseconds>(t2 - t1).count();
    }

    CXXIME_LOG(L"Engine::process_key: result=%d, input='%S'",
               (int)result, context_.active_input().c_str());

    if (result == ProcessResult::COMMITTED) {
        apply_commit_learning_plan();
    }

    // Finalize the query trace.
    if (trace_enabled_) {
        auto total_end = std::chrono::steady_clock::now();
        trace_.total_us = std::chrono::duration_cast<std::chrono::microseconds>(total_end - total_start).count();
    }

    return result;
}

void Engine::commit_with_punctuation(Context& context, const std::string& output) {
    const int selectable_count = context.selectable_candidate_count();
    if (context.is_composing() && selectable_count > 0) {
        int index = context.highlighted();
        if (index < 0 || index >= selectable_count) {
            index = 0;
        }
        if (context.commit_candidate(index)) {
            context.committed_text += output;
            context.set_commit_source(CommitSource::kCandidate);
        } else {
            context.set_commit_source(CommitSource::kRawCodePreserveCase);
            auto committed = context.commit_with_source();
            context.committed_text = std::move(committed.first) + output;
            context.set_commit_source(CommitSource::kRawCodePreserveCase);
        }
    } else if (context.is_composing()) {
        context.set_commit_source(CommitSource::kRawCodePreserveCase);
        auto committed = context.commit_with_source();
        context.committed_text = std::move(committed.first) + output;
        context.set_commit_source(CommitSource::kRawCodePreserveCase);
    } else {
        context.committed_text = output;
        context.set_commit_source(CommitSource::kRawCodePretransformed);
    }
}

bool Engine::handle_punctuation(const KeyEvent& event, Context& context,
                                const OutputOptions& opts) {
    if (event.is_key_up || event.is_ctrl() || event.is_alt())
        return false;
    const std::optional<char> normalized = normalize_ascii_key(event);
    if (!normalized)
        return false;

    // Chinese punctuation: the key's value in the half- or full-width table (issue #43).
    const PunctEntry* entry = punctuation_entry(*normalized, opts);
    if (!entry)
        return false;
    const std::string key(1, *normalized);
    std::string output = punctuation_text(*entry, key, context, false);
    if (context.active_input().empty() && output == "\xE3\x80\x82" /* 。 */ &&
        std::isdigit(static_cast<unsigned char>(context.last_committed_char))) {
        // The period right after a number is a decimal point (3.14, issue #32).
        output = opts.full_shape ? OutputComposer::to_full_width('.') : std::string(".");
    } else {
        output = punctuation_text(*entry, key, context, true);
    }
    // An English value that is the key itself goes to the application as typed when idle, as
    // with English punctuation.
    if (output == key && !context.is_composing())
        return false;

    commit_with_punctuation(context, output);
    CXXIME_LOG(L"handle_punctuation: key='%c' -> '%S'", *normalized, output.c_str());
    return true;
}

// A printable key typed during a composition, by what it types now (issue #43,
// docs/punctuation.md): an English value joins the code as literal text when the key is set
// to (C++, name@example), and so does any key with nothing to choose (a full-width value then
// still commits the code); any other value commits the candidate and then itself. A `literal`
// key (the numeric keypad) always joins.
ProcessResult Engine::type_into_composition(char ch, bool literal, const OutputOptions& opts) {
    std::string value = literal ? std::string(1, ch) : key_value(ch, opts, context_, false);
    const bool english = is_ascii_text(value);
    const bool has_candidates = context_.candidate_count() > 0;
    if (literal || (english && joins_code(ch, opts)) || (!has_candidates && !opts.full_shape)) {
        if (!english) value.assign(1, ch);
        if (context_.composition().raw_input_size() + value.size() <= kMaxInputCodeLength) {
            context_.enter_inline_ascii(true);
            for (const char c : value) context_.insert_preedit(c);
            context_.clear_translation();
            context_.reset_pagination();
        }
        return ProcessResult::ACCEPTED;
    }
    commit_with_punctuation(context_, key_value(ch, opts, context_, true));
    return ProcessResult::COMMITTED;
}

bool Engine::handle_full_shape(const KeyEvent& event, Context& context, const OutputOptions& opts) {
    // Guard: key-up
    if (event.is_key_up)
        return false;

    // Guard: modifier keys
    if (event.is_ctrl() || event.is_alt())
        return false;

    // Guard: full_shape mode
    if (!opts.full_shape)
        return false;

    // Step 1: convert virtual key to character.
    const std::optional<char> normalized = normalize_ascii_key(event);
    if (!normalized)
        return false;
    const char ch = *normalized;

    // Step 2: range check
    if (static_cast<unsigned char>(ch) < 0x20 || static_cast<unsigned char>(ch) > 0x7e)
        return false;
    // A symbol with Chinese punctuation on types its value in the full-width table
    // (handle_punctuation), which may be the key itself.
    if (punctuation_entry(ch, opts))
        return false;

    // Step 3: full-width conversion
    std::string output = OutputComposer::to_full_width(ch);

    // Step 4: commit
    commit_with_punctuation(context, output);
    CXXIME_LOG(L"handle_full_shape: '%c' -> full-width", ch);
    return true;
}

const Context& Engine::context() const {
    return context_;
}

Context& Engine::context() {
    return context_;
}

bool Engine::select_candidate(int index) {
    if (index < 0 || index >= context_.candidate_count()) {
        return false;
    }
    // Only English mode spaces a word picked by the mouse (issue #28); among Chinese candidates
    // it goes alone.
    const CandidateEntry* chosen = context_.candidate_entry(index);
    const bool english_word = english_composing_ && chosen &&
                              chosen->candidate.source == CandidateSource::kEnglish;
    if (!dispatch_candidate_selection(index, QueryDeadline::from_now(query_deadline_ms_))) {
        return false;
    }
    if (!context_.is_composing()) {
        if (english_word) context_.committed_text += english_auto_space();
        apply_commit_learning_plan();
    }
    return true;
}

ProcessResult Engine::commit_translation(int index, const std::string& translation,
                                         bool spaced) {
    const CandidateEntry* entry = context_.candidate_entry(index);
    const auto* action = entry ? std::get_if<TextSelectionAction>(&entry->selection) : nullptr;
    if (!action || translation.empty() ||
        action->consumed_input_bytes > context_.active_input().size()) {
        return ProcessResult::ACCEPTED;
    }
    std::string text;
    for (const auto& segment : context_.composition().converted_segments()) text += segment.text;
    text += translation;
    const std::string rest = context_.active_input().substr(action->consumed_input_bytes);
    const bool english = english_composing_;
    // The input ends here: a translation into a language written with spaces gets the space of
    // engine.auto_space after it (issue #28).
    if (spaced && (rest.empty() || english) && runtime_ && runtime_->config().auto_space) {
        text += ' ';
    }
    reset_composition_state();
    english_composing_ = false;
    if (!rest.empty() && !english &&
        context_.start_composition(scheme_for_mode(mode_), rest, rest.size())) {
        TranslationResult translated =
            translate_current_composition(QueryDeadline::from_now(query_deadline_ms_));
        if (translated.usable()) context_.update_translation(std::move(translated));
    }
    context_.committed_text = std::move(text);
    context_.set_commit_source(CommitSource::kCandidate);
    return ProcessResult::COMMITTED;
}

std::string Engine::get_commit_text() {
    std::string text = context_.committed_text;
    reset_composition_state();
    remember_commit(text);
    return text;
}

std::pair<std::string, CommitSource> Engine::take_commit_text_with_source() {
    auto result = std::make_pair(std::move(context_.committed_text), context_.commit_source());
    remember_commit(result.first);
    if (context_.is_composing()) {
        context_.committed_text.clear();
        context_.set_commit_source(CommitSource::kRawCode);
    } else {
        reset_composition_state();
    }
    return result;
}

std::pair<std::string, CommitSource> Engine::commit_composition_with_source() {
    auto result = context_.commit_with_source();
    remember_commit(result.first);
    apply_commit_learning_plan();
    ascii_composer_.finish_temporary_ascii();
    return result;
}

std::string Engine::commit_raw_composition() {
    if (!context_.finalize_raw(CommitSource::kRawCodePreserveCase)) {
        return {};
    }
    apply_commit_learning_plan();
    std::string raw = std::move(context_.committed_text);
    reset_composition_state();
    remember_commit(raw);
    return raw;
}

void Engine::clear() {
    reset_composition_state();
    handled_shortcut_key_ = 0;
}

void Engine::clear_composition() {
    reset_composition_state();
    handled_shortcut_key_ = 0;
}

void Engine::reset_composition_state() {
    plugin_work_.reset();
    plugin_work_key_.clear();
    plugin_shown_key_.clear();
    plugin_shown_text_.clear();
    context_.reset();
    ascii_composer_.finish_temporary_ascii();
}

TranslationResult Engine::translate_current_composition(const QueryDeadline& deadline) {
    return translate_composition(context_.composition(), context_.page_index(),
                                 context_.page_offset(), deadline);
}

TranslationResult Engine::translate_composition(const CompositionState& state,
                                                int page_index,
                                                int page_offset,
                                                const QueryDeadline& deadline,
                                                int candidate_limit,
                                                uint32_t continuation_effort) {
    if (state.active().scheme == CompositionScheme::kUvMode) {
        return translate_uv_mode(state.active().input, page_index, page_offset, candidate_limit);
    }
    if (state.active().scheme == CompositionScheme::kSymbol) {
        TranslationRequest request;
        request.scheme = CompositionScheme::kSymbol;
        request.input = state.active().input.substr(1);
        request.page_index = page_index;
        request.page_offset = page_offset;
        request.page_size = candidate_limit > 0 ? candidate_limit : runtime_->config().page_size;
        const SymbolTable* symbol_table = runtime_->symbol_table();
        return symbol_table ? symbol_table->translate(request, time_symbol_categories(state.active().input))
                            : TranslationResult{};
    }

    scratch_.reset_for_query();
    QueryBudget effective_budget =
        make_budget(static_cast<int>(state.active().input.size()),
                    candidate_limit > 0 ? candidate_limit : runtime_->config().page_size);
    effective_budget = scale_query_budget(effective_budget, continuation_effort);
    effective_budget.deadline = deadline;
    TranslationRequest request;
    request.scheme = state.active().scheme;
    request.input = state.active().input;
    request.page_index = page_index;
    request.page_offset = page_offset;
    request.page_size = candidate_limit > 0 ? candidate_limit : runtime_->config().page_size;
    // Laya looks at laya_candidate_count() candidates (2 * page_size by default): the first
    // pinyin or Wubi page fetches that many and keeps page_size after reranking. (Later pages re-query from the start with a longer limit,
    // rerank the same way and skip the candidates already shown.)
    const int page_size = runtime_->config().page_size;
    // The first page of pinyin and of Wubi candidates goes through the model (Wubi: the
    // candidates of a code judged by the context, no pinyin for the model to read).
    const bool laya_page = (request.scheme == CompositionScheme::kPinyin ||
                            request.scheme == CompositionScheme::kWubi) &&
                           page_index == 0 && page_offset == 0;
    // Both fetch 2 * page_size candidates for the model to compare, as the next page's query
    // (translate_after_visible_anchor) does. Wubi's auto-commit is unchanged: a unique
    // four-key code is one candidate however many are fetched.
    const bool first_page = laya_page && candidate_limit <= 0;
    const bool laya_first_page = first_page && runtime_->config().laya.enable;
    // A rank plugin (plugin_rank.h) compares as many, with or without the model.
    const bool plugin_on = laya_page && plugin_ranker_ && !private_input_ && plugin_ranker_->active();
    const bool wide_page = laya_first_page || (plugin_on && first_page);
    if (wide_page) {
        request.page_size = (std::max)(page_size, runtime_->config().laya_candidate_count());
    }
    if (first_page) {
        if (!plugin_on) {  // with a plugin, rank_with_plugin decides what stays
            plugin_shown_key_.clear();
            plugin_shown_text_.clear();
        }
        plugin_work_.reset();
        plugin_work_key_.clear();
    }
    request.policy = translation_policy_;
    request.trace = trace_enabled_ ? &trace_ : nullptr;
    request.budget = &effective_budget;
    request.scratch = &scratch_;
    // Long pinyin: the model's continuation head scores the composer's lattice (laya.continuation).
    std::unique_ptr<SpanScorer> span_scorer;
    if (laya_first_page && request.scheme == CompositionScheme::kPinyin) {
        span_scorer = LayaRerank::instance().span_scorer(runtime_->config(), laya_context(state));
        request.span_scorer = span_scorer.get();
    }
    TranslationResult result = translator_->translate(request);
    request.span_scorer = nullptr;
    if (span_scorer) {
        if (auto work = LayaRerank::instance().take_continuation_work(*span_scorer)) {
            continuation_work_ = std::move(work);
            continuation_work_key_ = continuation_key(state);
        }
    }
    if (runtime_->config().wubi_code_hint) {
        add_wubi_code_hints(state.active().input, result);
    }
    // Laya: reorder the first page by context, choosing among the laya_candidate_count()
    // candidates fetched above (so the pick may come from what would have been page 2). Later
    // pages keep the translator's order after the candidates already shown.
    if (laya_page) {
        LayaApplyOptions options;
        options.slots = request.scheme == CompositionScheme::kPinyin;
        options.lattice_scored = span_scorer && span_scorer->scored();
        // Issue #34: which candidates spell the input exactly, every syllable in full (fuzzy
        // readings with fuzzy pinyin on); only those may be put first when there are any.
        const PinyinResourceSet* resources = active_pinyin_resources();
        std::function<bool(const Candidate&)> spells_exactly;
        if (options.slots && runtime_->config().laya.exact_pinyin_first && resources) {
            std::string typed = request.input;
            typed.erase(std::remove(typed.begin(), typed.end(), '\''), typed.end());
            spells_exactly = [resources, typed, policy = runtime_->pinyin_query_policy()](const Candidate& candidate) {
                return candidate.source == CandidateSource::kPinyin &&
                       resources->matches_in_full(typed, candidate.syllables, policy.enable_fuzzy,
                                                  policy.fuzzy_groups);
            };
            options.exact.reserve(result.entries.size());
            for (const CandidateEntry& entry : result.entries) {
                const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
                options.exact.push_back(action && action->consumed_input_bytes == request.input.size() &&
                                        spells_exactly(entry.candidate));
            }
        }
        std::vector<std::pair<std::string, double>> builtin_scores;  // for a rank plugin
        if (plugin_on) options.scores = &builtin_scores;
        LayaRerank::instance().apply(
            runtime_->config(), laya_context(state), request.input, result,
            shuangpin_model_pinyin(request.input, result, shuangpin_input()), options);
        // Long pinyin: the continuation head's own sentence first when it clearly beats the pick
        // (laya.model_sentences).
        if (span_scorer && span_scorer->scored()) {
            LayaRerank::instance().promote_model_sentence(runtime_->config(), request.input, result,
                                                          *span_scorer, spells_exactly);
        }
        move_extra_sentences_back(request.input, result);
        // A rank plugin's say comes last, before the candidates at fixed places.
        if (first_page ? plugin_on : !plugin_shown_key_.empty()) {
            rank_with_plugin(state, first_page, result, spells_exactly, builtin_scores);
        }
        if (wide_page && static_cast<int>(result.entries.size()) > page_size) {
            result.entries.resize(page_size);
            result.page_size = page_size;
            result.extent = make_candidate_extent(result.extent.known_count, page_size,
                                                  !result.extent.complete);
        }
    }
    const bool pinyin_page = request.scheme == CompositionScheme::kPinyin;
    if ((pinyin_page || request.scheme == CompositionScheme::kWubi) && page_index == 0 &&
        page_offset == 0) {
        // The next page's query (translate_after_visible_anchor) asks for more than a page and
        // continues after the last candidate shown: it keeps that many (issue #21).
        const int limit = candidate_limit > 0 ? candidate_limit : page_size;
        // Candidates at fixed places (candidate_placement.h), after the ranking: custom phrases
        // and the date and time, an English word; emoji follow their words before, so they never
        // move one.
        std::vector<SlotRequest> requests = phrase_requests(request.input, pinyin_page);
        if (pinyin_page) {
            SlotRequest english;
            english.priority = PlacementPriority::kEnglish;
            if (english_candidate(request.input, result, &english.entry, &english.slot)) {
                requests.push_back(std::move(english));
            }
            add_emoji_candidates(limit, result);
        }
        place_slot_requests(std::move(requests), result.entries, limit);
        if (result.highlighted < 0 && !result.entries.empty()) result.highlighted = 0;
    }
    if (pinyin_page && page_index == 0 && page_offset == 0) {
        // Nothing matched (neither pinyin nor an English word): offer the typed text itself.
        const std::string& input = request.input;
        // Only for a completed query: a failed or degraded one keeps the engine's retry and
        // retention behaviour.
        if (result.entries.empty() && input.size() >= 2 && state.converted_segments().empty() &&
            result.status == TranslationStatus::kSuccess && result.extent.complete &&
            std::all_of(input.begin(), input.end(), [](char c) { return c >= 'a' && c <= 'z'; })) {
            Candidate raw;
            raw.text = input;
            raw.source = CandidateSource::kEnglish;
            raw.code = input;
            raw.input_code = input;
            result.entries.push_back(make_text_candidate_entry(std::move(raw), input.size(), input));
            result.highlighted = 0;
            result.extent = make_candidate_extent(1, 1, false);
        }
    }
    return result;
}

void Engine::rank_with_plugin(const CompositionState& state, bool first_page, TranslationResult& result,
                              const std::function<bool(const Candidate&)>& spells_exactly,
                              const std::vector<std::pair<std::string, double>>& builtin) {
    const Config& config = runtime_->config();
    const std::string& input = state.active().input;
    const std::vector<std::size_t> compared = plugin_rank_entries(
        result, input, static_cast<std::size_t>((std::max)(2, config.laya_candidate_count())));
    const std::string key = continuation_key(state);
    if (!first_page) {
        // The following pages continue after the first page as it was shown.
        if (key != plugin_shown_key_) return;
        for (const std::size_t i : compared) {
            if (result.entries[i].candidate.text == plugin_shown_text_) {
                put_plugin_pick_first(result, compared, i);
                return;
            }
        }
        return;
    }
    // What the plugin put first for this very input and context, kept below while a changed
    // page (a continuation refresh) waits for its new answer.
    const std::string previous = plugin_shown_key_ == key ? plugin_shown_text_ : std::string();
    plugin_shown_key_.clear();
    plugin_shown_text_.clear();
    if (compared.size() < 2) return;

    auto query = std::make_shared<PluginRankQuery>();
    const bool wubi = state.active().scheme == CompositionScheme::kWubi;
    query->scheme = wubi ? "wubi" : "pinyin";
    query->input = input;
    if (!wubi) query->pinyin = shuangpin_model_pinyin(input, result, true);
    // Never more than the built-in model reads.
    const int chars = (std::max)(0, (std::min)(config.plugins.context_chars, config.laya.context_chars));
    query->context = tail_chars(laya_context(state), static_cast<std::size_t>(chars));
    for (const std::size_t i : compared) {
        const Candidate& candidate = result.entries[i].candidate;
        query->candidates.push_back({candidate.text, candidate.origin == CandidateOrigin::kComposed});
    }

    const std::optional<PluginRankAnswer> answer = plugin_ranker_->cached(*query);
    if (!answer) {
        plugin_work_ = std::move(query);
        plugin_work_key_ = key;
        for (const std::size_t i : compared) {
            if (!previous.empty() && result.entries[i].candidate.text == previous) {
                plugin_shown_key_ = key;
                plugin_shown_text_ = previous;
                put_plugin_pick_first(result, compared, i);
                break;
            }
        }
        return;
    }
    if (answer->scores.size() != compared.size()) return;
    std::vector<std::optional<double>> scores(compared.size());
    std::vector<bool> exact(compared.size(), false);
    for (std::size_t k = 0; k < compared.size(); ++k) {
        const Candidate& candidate = result.entries[compared[k]].candidate;
        const auto found = std::find_if(builtin.begin(), builtin.end(),
                                        [&](const auto& scored) { return scored.first == candidate.text; });
        if (found != builtin.end()) scores[k] = found->second;
        exact[k] = spells_exactly && spells_exactly(candidate);
    }
    const std::optional<std::size_t> pick = pick_plugin_candidate(*answer, scores, exact);
    if (!pick) return;
    plugin_shown_key_ = key;
    plugin_shown_text_ = result.entries[compared[*pick]].candidate.text;
    put_plugin_pick_first(result, compared, compared[*pick]);
}

bool Engine::english_candidate(const std::string& input, const TranslationResult& result,
                               CandidateEntry* entry, int* slot) const {
    const auto& ec = runtime_->config().english;
    if (!ec.mixed_in_chinese || static_cast<int>(input.size()) < ec.min_input) return false;
    if (!std::all_of(input.begin(), input.end(), [](char c) { return c >= 'a' && c <= 'z'; })) return false;
    auto lexicon = EnglishLexicon::shared();
    if (!lexicon) return false;

    // Only a word typed in full (exact match, rare words included); the best-scored spelling
    // when several differ in case ("us" / "US").
    const std::vector<EnglishWord> words = lexicon->lookup(input, 1, 0, true);
    if (words.empty() || !words[0].exact) return false;

    // Valid pinyin (a candidate consumes the whole input): the word goes after the leading
    // (Laya-ranked) Chinese candidate, whichever that is. Otherwise (e.g. "hello", where the
    // pinyin candidates only cover a prefix) the word leads the page.
    const bool valid_pinyin =
        std::any_of(result.entries.begin(), result.entries.end(), [&](const CandidateEntry& e) {
            const auto* action = std::get_if<TextSelectionAction>(&e.selection);
            return action && action->consumed_input_bytes == input.size();
        });
    // Shuangpin reads nearly any letters as syllables: a word only where it does not.
    if (valid_pinyin && shuangpin_input()) return false;
    Candidate c;
    c.text = words[0].text;
    c.source = CandidateSource::kEnglish;
    c.code = input;
    c.input_code = input;
    c.frequency = words[0].score;
    c.source_frequency = words[0].score;
    *slot = valid_pinyin ? (std::max)(0, ec.position_in_pinyin) + 1 : 1;
    *entry = make_text_candidate_entry(std::move(c), input.size(), input);
    return true;
}

void Engine::add_emoji_candidates(int limit, TranslationResult& result) const {
    const SymbolTable* symbols = runtime_->symbol_table();
    if (!runtime_->config().emoji_candidates || !symbols) return;
    // A few, so the page stays mostly words: at most two after a word and three a page.
    constexpr int kEmojiPerWord = 2;
    constexpr int kEmojiPerPage = 3;
    // The words of the first page (the next page's query, translate_after_visible_anchor,
    // sees the same ones and so the same emoji).
    const int page_size = runtime_->config().page_size;
    int added = 0;
    std::size_t index = 0;
    for (int word = 0; word < page_size && index < result.entries.size() && added < kEmojiPerPage;
         ++word) {
        const CandidateEntry& entry = result.entries[index++];
        const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
        const std::vector<std::string>* emoji =
            action && entry.candidate.source == CandidateSource::kPinyin
                ? symbols->emoji_for(entry.candidate.text)
                : nullptr;
        if (!emoji) continue;
        const std::size_t consumed = action->consumed_input_bytes;
        int after_word = 0;
        for (const std::string& text : *emoji) {
            if (after_word == kEmojiPerWord || added == kEmojiPerPage) break;
            if (std::any_of(result.entries.begin(), result.entries.end(),
                            [&](const CandidateEntry& e) { return e.candidate.text == text; }))
                continue;
            // A symbol: it consumes what its word does and committing it learns nothing.
            Candidate c;
            c.text = text;
            c.source = CandidateSource::kSymbol;
            result.entries.insert(result.entries.begin() + static_cast<std::ptrdiff_t>(index),
                                  make_text_candidate_entry(std::move(c), consumed));
            ++index;
            ++after_word;
            ++added;
        }
    }
    // Words pushed out reappear on the next page, as after English words.
    if (limit > 0 && static_cast<int>(result.entries.size()) > limit)
        result.entries.resize(static_cast<size_t>(limit));
}

namespace {

CandidateEntry make_english_entry(const std::string& text, const std::string& code, int score) {
    Candidate c;
    c.text = text;
    c.source = CandidateSource::kEnglish;
    c.code = code;
    c.input_code = code;
    c.frequency = score;
    c.source_frequency = score;
    return make_text_candidate_entry(std::move(c), code.size(), code);
}

char english_letter(const KeyEvent& event) {
    const char ch = static_cast<char>(event.keycode);  // 'A'..'Z'
    const bool upper = event.is_shift() != event.is_caps_lock();
    return upper ? ch : static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
}

}  // namespace

void Engine::refresh_english_candidates() {
    const std::string typed = context_.composition().active().input;
    const auto& ec = runtime_->config().english;
    // Two pages at least, as many as the model compares in pinyin (laya_candidate_count).
    const int count = (std::max)(2 * (std::max)(1, runtime_->config().page_size),
                                 runtime_->config().laya_candidate_count());
    std::vector<CandidateEntry>& entries = english_entries_;
    entries.clear();
    // The typed text always comes first, so Space/1 commit exactly what was typed when no
    // dictionary word matches.
    entries.push_back(make_english_entry(typed, typed, 0));
    english_corrections_shown_.clear();
    if (auto lexicon = EnglishLexicon::shared()) {
        // Dictionary order (exact match first, then by frequency; corrections and learned words
        // merged in) in the typed case, as the model was trained; Laya then picks the word for
        // the recommended slot by context.
        const std::shared_ptr<EnglishLearning> learning =
            runtime_->config().candidate_learning ? EnglishLearning::shared() : nullptr;
        EnglishPool pool = build_english_pool(*lexicon, learning.get(), typed, ec, count);
        std::vector<EnglishWord>& words = pool.words;
        // The model compares the words of the first two pages, as in pinyin; a learned pick
        // stays among them.
        if (static_cast<int>(words.size()) > count) {
            auto pick = std::find_if(words.begin(), words.end(),
                                     [&](const EnglishWord& w) { return w.text == pool.learned_pick; });
            if (!pool.learned_pick.empty() && pick - words.begin() >= count)
                std::rotate(words.begin() + (count - 1), pick, pick + 1);
            words.resize(static_cast<size_t>(count));
        }
        // The model was trained on completions of the typed letters and favours words sharing
        // its beginning (thier -> this), so it does not choose among corrections: they keep
        // their own order (frequency and typing cost) and only the best one competes with the
        // completions. The others follow it.
        std::vector<EnglishWord> later_corrections;
        bool best_correction = false;
        for (auto it = words.begin(); it != words.end();) {
            if (it->corrected && best_correction) {
                later_corrections.push_back(std::move(*it));
                it = words.erase(it);
            } else {
                best_correction = best_correction || it->corrected;
                ++it;
            }
        }
        bool recommended = LayaRerank::instance().apply_english(
            runtime_->config(), laya_context(context_.composition()), typed, words);
        if (!recommended && !words.empty() && words.front().corrected)
            recommended = true;  // only corrections: the best one is the recommendation
        if (!later_corrections.empty()) {
            auto best = std::find_if(words.begin(), words.end(),
                                     [](const EnglishWord& w) { return w.corrected; });
            if (best != words.end()) ++best;
            words.insert(best, std::make_move_iterator(later_corrections.begin()),
                         std::make_move_iterator(later_corrections.end()));
        }
        if (!pool.learned_pick.empty()) {
            // A correction picked again and again takes the recommended slot.
            auto pick = std::find_if(words.begin(), words.end(),
                                     [&](const EnglishWord& w) { return w.text == pool.learned_pick; });
            if (pick != words.end()) {
                std::rotate(words.begin(), pick, pick + 1);
                recommended = true;
            }
        }
        if (recommended && !words.empty() && words.front().text == typed)
            entries.front().candidate.recommended = true;  // the pick is what was typed
        int corrections = 0;
        for (size_t i = 0; i < words.size(); ++i) {
            const auto& w = words[i];
            if (static_cast<int>(entries.size()) >= count) break;
            if (w.text == typed) continue;  // already first
            if (w.corrected && corrections >= ec.correction_count) continue;
            entries.push_back(make_english_entry(w.text, typed, w.score));
            entries.back().candidate.recommended = recommended && i == 0;
            if (w.corrected) {
                ++corrections;
                english_corrections_shown_.push_back(w.text);
            }
        }
    }
    context_.reset_pagination();
    context_.update_translation(english_page(0, 0));
}

TranslationResult Engine::english_page(int offset, int page_index) const {
    const int page_size = (std::max)(1, runtime_->config().page_size);
    const int count = static_cast<int>(english_entries_.size());
    const int end = (std::min)(count, offset + page_size);
    TranslationResult page;
    page.page_size = page_size;
    page.page_index = page_index;
    page.page_offset = offset;
    if (offset < end)
        page.entries.assign(english_entries_.begin() + offset, english_entries_.begin() + end);
    page.extent = make_candidate_extent(count, end, false);
    page.highlighted = 0;
    return page;
}

void Engine::follow_english_navigation() {
    const std::optional<CandidateNavigationRequest> navigation =
        context_.take_candidate_navigation();
    if (!navigation) return;
    if (navigation->direction == CandidateNavigation::kPreviousPage) {
        context_.apply_previous_page(navigation->highlight_last);
        return;
    }
    const int visible = context_.selectable_candidate_count();
    const int offset = context_.page_offset() + visible;
    if (visible > 0 && offset < static_cast<int>(english_entries_.size()))
        context_.apply_next_page(english_page(offset, context_.page_index() + 1), visible);
}

void Engine::learn_english_commit(const std::string& typed, const std::string& committed) {
    if (!runtime_ || !runtime_->config().candidate_learning) return;
    const std::shared_ptr<EnglishLearning> learning = EnglishLearning::shared();
    const std::shared_ptr<const EnglishLexicon> lexicon = EnglishLexicon::shared();
    if (!learning || !lexicon) return;
    auto lower = [](std::string s) {
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    if (lower(committed) == lower(typed)) {
        // The typed text as it is (or a learned word in its own case, e.g. useState).
        learning->record_kept(committed,
                              english_common_word(*lexicon, committed, runtime_->config().english));
        return;
    }
    if (std::find(english_corrections_shown_.begin(), english_corrections_shown_.end(), committed) ==
        english_corrections_shown_.end()) {
        return;  // an ordinary completion
    }
    // Learn the dictionary form of the correction (the shown text is in the typed case).
    for (const auto& w : lexicon->lookup(committed, 4, 0, true)) {
        if (w.exact && lower(w.text) == lower(committed)) {
            learning->record_correction(typed, w.text);
            return;
        }
    }
}

std::string Engine::english_auto_space() const {
    if (!runtime_ || !runtime_->config().auto_space) return {};
    const auto& languages = runtime_->config().translation_space_languages;
    return std::find(languages.begin(), languages.end(), "en") != languages.end() ? " " : "";
}

void Engine::set_voice_key_from_client(bool from_client) {
    voice_key_from_client_ = from_client;
    if (from_client) voice_input_shortcut_ = {};
}

ProcessResult Engine::request_voice_input() {
    voice_request_ = VoiceRequest::kToggle;
    if (!context_.is_composing()) return ProcessResult::INPUT_MODE_SHORTCUT_HANDLED;
    // As the Chinese/English switch: what was typed goes in as typed.
    context_.finalize_raw(CommitSource::kRawCodePreserveCase);
    english_composing_ = false;
    if (context_.committed_text.empty()) {
        reset_composition_state();
        return ProcessResult::INPUT_MODE_SHORTCUT_HANDLED;
    }
    apply_commit_learning_plan();
    return ProcessResult::COMMITTED;
}

ProcessResult Engine::commit_english(std::string text) {
    reset_composition_state();
    english_composing_ = false;
    context_.committed_text = std::move(text);
    context_.set_commit_source(CommitSource::kRawCodePretransformed);
    return ProcessResult::COMMITTED;
}

std::optional<ProcessResult> Engine::process_english_key(const KeyEvent& event, const OutputOptions& opts) {
    if (event.is_key_up || !runtime_) return std::nullopt;  // uninitialized engines (tests) skip this
    if (!context_.is_composing()) english_composing_ = false;
    const uint32_t vk = event.keycode;
    const bool letter = vk >= 'A' && vk <= 'Z';

    if (!english_composing_) {
        // Start a word only from idle, persistent (not temporary) English mode.
        // CapsLock keeps its literal meaning (uppercase letters committed directly).
        if (!letter || !english_word_mode_ || !runtime_->config().english.completion_in_ascii || event.is_caps_lock() ||
            !ascii_composer_.is_ascii_mode() || ascii_composer_.is_temporary_ascii() ||
            context_.is_composing() || opts.full_shape || !EnglishLexicon::shared()) {
            return std::nullopt;
        }
        if (!context_.start_composition(CompositionScheme::kInlineAscii,
                                        std::string(1, english_letter(event)), 1)) {
            return std::nullopt;
        }
        english_composing_ = true;
        refresh_english_candidates();
        return ProcessResult::ACCEPTED;
    }

    const std::string typed = context_.composition().active().input;
    if (letter) {
        context_.insert_preedit(english_letter(event));
        refresh_english_candidates();
        return ProcessResult::ACCEPTED;
    }
    switch (vk) {
    case VK_BACK:
    case VK_DELETE:
        if (vk == VK_BACK) {
            context_.erase_preedit_before_cursor();
        } else {
            context_.erase_preedit_at_cursor();
        }
        if (context_.composition().active().input.empty()) {
            reset_composition_state();
            english_composing_ = false;
        } else {
            refresh_english_candidates();
        }
        return ProcessResult::ACCEPTED;
    case VK_ESCAPE:
        reset_composition_state();
        english_composing_ = false;
        return ProcessResult::ACCEPTED;
    case VK_RETURN:
        learn_english_commit(typed, typed);
        return commit_english(typed + english_auto_space());
    case VK_SPACE: {
        const int h = (std::max)(0, context_.translation().highlighted);
        const CandidateEntry* entry = context_.candidate_entry(h);
        const std::string word = entry ? entry->candidate.text : typed;
        learn_english_commit(typed, word);
        return commit_english(word + " ");
    }
    case VK_DOWN:
        context_.move_to_next_candidate();
        follow_english_navigation();
        return ProcessResult::ACCEPTED;
    case VK_UP:
        context_.move_to_previous_candidate();
        follow_english_navigation();
        return ProcessResult::ACCEPTED;
    case VK_LEFT:
        context_.move_preedit_cursor_left();
        return ProcessResult::ACCEPTED;
    case VK_RIGHT:
        context_.move_preedit_cursor_right();
        return ProcessResult::ACCEPTED;
    case VK_HOME:
        context_.move_preedit_cursor_home();
        return ProcessResult::ACCEPTED;
    case VK_END:
        context_.move_preedit_cursor_end();
        return ProcessResult::ACCEPTED;
    default:
        break;
    }
    if (is_cycle_key(event)) {
        context_.cycle_highlight(event.is_shift());
        return ProcessResult::ACCEPTED;
    }
    // PageUp / PageDown and the page keys (shortcuts.page_up / page_down), as in Chinese mode.
    if (const PageKey page = page_key(event, context_); page != PageKey::kNone) {
        if (page == PageKey::kNext) {
            context_.request_next_page();
        } else {
            context_.request_previous_page();
        }
        follow_english_navigation();
        return ProcessResult::ACCEPTED;
    }
    // 1-9 on the main keyboard select a candidate, and 0 the tenth (as in Chinese mode); a
    // number past the candidates is typed after the word, as below.
    const int selectable = context_.selectable_candidate_count();
    const int digit = vk >= '1' && vk <= '9' ? static_cast<int>(vk - '1')
                      : vk == '0' && selectable >= 10 ? 9
                                                      : -1;
    if (digit >= 0 && digit < selectable && !event.is_shift()) {
        const CandidateEntry* entry = context_.candidate_entry(digit);
        if (entry) {
            learn_english_commit(typed, entry->candidate.text);
            return commit_english(entry->candidate.text + english_auto_space());
        }
    }
    // Any other printable key (punctuation, 0, numpad, shifted digits): the word and the
    // character, so ordinary English typing is never blocked. A punctuation mark goes after the
    // highlighted word, as Space does (the typed text unless the arrows moved; issue #28: no
    // space then); a digit after the typed text ("mp3").
    if (auto ch = normalize_ascii_key(event)) {
        const int h = (std::max)(0, context_.translation().highlighted);
        const CandidateEntry* entry = *ch >= '0' && *ch <= '9' ? nullptr : context_.candidate_entry(h);
        const std::string word = entry ? entry->candidate.text : typed;
        learn_english_commit(typed, word);
        return commit_english(word + *ch);
    }
    return ProcessResult::ACCEPTED;  // other non-text keys are ignored while a word is open
}

TranslationResult Engine::translate_after_visible_anchor(const QueryDeadline& deadline,
                                                         int visible_count, int target_offset,
                                                         uint32_t continuation_effort,
                                                         bool* sequence_invalidated) {
    if (sequence_invalidated) {
        *sequence_invalidated = false;
    }
    TranslationResult unavailable;
    unavailable.status = TranslationStatus::kFailed;
    unavailable.extent.state = CandidateExtentState::kIndeterminate;
    unavailable.extent.complete = false;
    const CandidateEntry* anchor = context_.candidate_entry(visible_count - 1);
    if (!anchor) {
        return unavailable;
    }

    const int prefix_limit = target_offset + runtime_->config().page_size + 1;
    TranslationResult prefix = translate_composition(context_.composition(), 0, 0, deadline,
                                                     prefix_limit, continuation_effort);
    if (!prefix.usable()) {
        return unavailable;
    }
    const auto anchor_position = std::find_if(
        prefix.entries.begin(), prefix.entries.end(),
        [&](const CandidateEntry& entry) { return same_candidate_entry_identity(entry, *anchor); });
    if (anchor_position == prefix.entries.end()) {
        if (!prefix.extent.complete) {
            return unavailable;
        }
        if (sequence_invalidated) {
            *sequence_invalidated = true;
        }
        prefix.page_index = 0;
        prefix.page_offset = 0;
        prefix.page_size = runtime_->config().page_size;
        if (static_cast<int>(prefix.entries.size()) > runtime_->config().page_size) {
            prefix.entries.resize(runtime_->config().page_size);
        }
        const bool prefix_incomplete = !prefix.extent.complete;
        prefix.extent = make_candidate_extent(
            prefix.extent.known_count, static_cast<int>(prefix.entries.size()), prefix_incomplete);
        prefix.highlighted = prefix.entries.empty() ? -1 : 0;
        return prefix;
    }

    const int anchor_end = static_cast<int>(anchor_position - prefix.entries.begin()) + 1;
    std::vector<CandidateEntry> remaining;
    remaining.reserve(prefix.entries.size() - static_cast<std::size_t>(anchor_end));
    for (auto entry = prefix.entries.begin() + anchor_end; entry != prefix.entries.end(); ++entry) {
        if (!context_.candidate_was_published(*entry, visible_count)) {
            remaining.push_back(std::move(*entry));
        }
    }
    const int available_after_anchor = static_cast<int>(remaining.size());
    const int next_count = (std::min)(runtime_->config().page_size, available_after_anchor);
    TranslationResult next;
    next.status = prefix.status;
    next.page_index = context_.page_index() + 1;
    next.page_offset = target_offset;
    next.page_size = runtime_->config().page_size;
    next.entries.assign(std::make_move_iterator(remaining.begin()),
                        std::make_move_iterator(remaining.begin() + next_count));
    if (!next.entries.empty()) {
        next.highlighted = 0;
    }
    const int unmaterialized_known =
        (std::max)(0, prefix.extent.known_count - static_cast<int>(prefix.entries.size()));
    const int known_count = target_offset + available_after_anchor + unmaterialized_known;
    const bool prefix_incomplete = !prefix.extent.complete;
    next.extent = make_candidate_extent(known_count, target_offset + next_count, prefix_incomplete);
    if (next.extent.state == CandidateExtentState::kIndeterminate &&
        next.status == TranslationStatus::kSuccess) {
        next.status = TranslationStatus::kStableDegraded;
    }
    return next;
}

bool Engine::finalize_selection(const CandidateEntry& entry) {
    const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    if (!action || action->consumed_input_bytes != context_.active_input().size()) {
        return false;
    }
    // `entry` may be an element of the context's candidate list, which committing frees:
    // read what is needed from it first.
    const bool is_phrase = entry.candidate.source == CandidateSource::kPhrase;
    if (!context_.commit_entry(entry)) {
        return false;
    }
    phrase_committed_ = is_phrase;
    return true;
}

std::optional<char> Engine::uv_mode_trigger(const KeyEvent& event, const OutputOptions& opts) const {
    if (event.is_key_up || event.is_caps_lock() || !opts.chinese_mode || !runtime_ ||
        ascii_composer_.is_ascii_mode() || context_.is_composing() ||
        (event.keycode != 'U' && event.keycode != 'V'))
        return std::nullopt;
    const Config::AdvancedConfig& advanced = runtime_->config().advanced;
    const bool v = event.keycode == 'V';
    if (!(v ? advanced.v_mode : advanced.u_mode)) return std::nullopt;
    // No syllable starts with u or v in full pinyin; they are codes in shuangpin and Wubi.
    const bool full_pinyin = mode_ == InputMode::PINYIN && !shuangpin_input();
    if (event.is_shift() == full_pinyin) return std::nullopt;
    return v ? kVModePrefix : kUModePrefix;
}

// All the candidates of a U / V mode input (kept until the input changes, for the pages).
const std::vector<CandidateEntry>& Engine::uv_mode_entries(const std::string& input) {
    if (input == uv_input_) return uv_entries_;
    uv_input_ = input;
    uv_entries_.clear();
    const std::string rest = input.substr(1);
    std::vector<UvCandidate> found;
    if (input[0] == kVModePrefix) {
        found = v_mode_candidates(rest);
    } else if (!rest.empty() && rest[0] == kUModePrefix) {
        // uu: a symbol group, as the / menu (uudw 单位); Microsoft Pinyin's names for ours.
        static const std::pair<const char*, const char*> kAliases[] = {
            {"xh", "sz"}, {"zm", "xl"}, {"jh", "ts"}};
        std::string code = rest.substr(1);
        for (const auto& [from, to] : kAliases) {
            if (code == from) code = to;
        }
        const SymbolTable* symbols = runtime_->symbol_table();
        if (symbols && !code.empty()) {
            const CandidatePage page = symbols->translate_page(code, 0, 1000, 0);
            for (const Candidate& c : page.candidates) found.push_back({c.text, {}});
        } else if (symbols) {
            // The groups: choosing one opens it in the / menu.
            TranslationRequest request;
            request.scheme = CompositionScheme::kSymbol;
            request.page_size = 1000;
            for (CandidateEntry& entry : symbols->translate(request).entries) uv_entries_.push_back(std::move(entry));
            return uv_entries_;
        }
    } else if (const auto table = UModeTable::shared()) {
        constexpr std::size_t kUModeLimit = 500;
        found = u_mode_candidates(*table, rest, kUModeLimit);
    }
    for (UvCandidate& c : found) {
        Candidate candidate;
        candidate.text = std::move(c.text);
        // A symbol: committing it learns nothing.
        candidate.source = CandidateSource::kSymbol;
        candidate.code = input;
        candidate.input_code = input;
        CandidateEntry entry = make_text_candidate_entry(std::move(candidate), input.size(), input);
        entry.hint = std::move(c.comment);
        uv_entries_.push_back(std::move(entry));
    }
    // An English word typed in Chinese (very, user, update) stays second, as in pinyin.
    CandidateEntry english;
    int slot = 0;
    if (input.size() > 1 && english_candidate(input, TranslationResult{}, &english, &slot)) {
        const std::size_t at = uv_entries_.size() > 1 ? 1 : uv_entries_.size();
        uv_entries_.insert(uv_entries_.begin() + static_cast<std::ptrdiff_t>(at), std::move(english));
    }
    return uv_entries_;
}

TranslationResult Engine::translate_uv_mode(const std::string& input, int page_index,
                                            int page_offset, int candidate_limit) {
    TranslationResult result;
    result.page_size = candidate_limit > 0 ? candidate_limit : runtime_->config().page_size;
    result.page_index = page_index;
    result.page_offset = page_offset > 0 ? page_offset : page_index * result.page_size;
    if (input.empty()) return result;
    const std::vector<CandidateEntry>& all = uv_mode_entries(input);
    const int total = static_cast<int>(all.size());
    const int end = (std::min)(result.page_offset + result.page_size, total);
    for (int i = result.page_offset; i < end; ++i) result.entries.push_back(all[static_cast<std::size_t>(i)]);
    result.extent = make_candidate_extent(total, (std::max)(end, result.page_offset), false);
    if (!result.entries.empty()) result.highlighted = 0;
    result.letter_labels = input[0] == kVModePrefix && v_mode_letters_choose(input.substr(1)) &&
                           !result.entries.empty();
    return result;
}

// The / menu's date, time and weekday: always there (the custom phrase switches are for typing).
std::vector<SymbolCategory> Engine::time_symbol_categories(const std::string& input) {
    const std::tm now = phrase_time(input);
    return {{"rq", "日期", builtin_time_phrases(BuiltinTime::kDate, now)},
            {"sj", "时间", builtin_time_phrases(BuiltinTime::kTime, now)},
            {"xq", "星期", builtin_time_phrases(BuiltinTime::kWeek, now)}};
}

std::tm Engine::phrase_time(const std::string& input) {
    if (input != phrase_time_input_ || phrase_time_input_.empty()) {
        const std::time_t now = std::time(nullptr);
        localtime_s(&phrase_time_, &now);
        phrase_time_input_ = input;
    }
    return phrase_time_;
}

std::vector<SlotRequest> Engine::phrase_requests(const std::string& input, bool pinyin) {
    std::vector<SlotRequest> requests;
    const Config& config = runtime_->config();
    if (!config.phrases.enable) return requests;
    // The letters as typed, the syllable separators left out.
    std::string code;
    for (char ch : input) {
        if (ch == '\'') continue;
        if (ch < 'a' || ch > 'z') return requests;
        code += ch;
    }
    if (!is_valid_custom_phrase_code(code)) return requests;
    auto make = [&](std::string text, int slot, PlacementPriority priority) {
        Candidate c;
        // The first line shown, the whole text committed.
        const std::size_t line_end = text.find('\n');
        c.text = line_end == std::string::npos ? text : text.substr(0, line_end) + "…";
        c.source = CandidateSource::kPhrase;
        c.code = code;
        c.input_code = code;
        SlotRequest request;
        request.entry = make_text_candidate_entry(std::move(c), input.size(), code);
        std::string committed;
        for (char ch : text) {
            if (ch == '\n') committed += "\r\n";
            else committed += ch;
        }
        std::get<TextSelectionAction>(request.entry.selection).text = std::move(committed);
        request.slot = slot;
        request.priority = priority;
        requests.push_back(std::move(request));
    };
    const auto table = CustomPhraseTable::shared();
    const std::vector<CustomPhrase>* phrases = table ? table->lookup(code) : nullptr;
    if (phrases) {
        const std::tm now = phrase_time(input);
        for (const CustomPhrase& phrase : *phrases) {
            make(expand_custom_phrase(phrase.text, now), phrase.position, PlacementPriority::kUserPhrase);
        }
        return requests;  // the user's own rq / sj / xq replace the built-in ones
    }
    // Pinyin read as 日期 / 时间 / 星期 (riqi, rq, shijian, shij, sj, xq ...).
    const BuiltinTime kind = pinyin ? builtin_time_for(code) : BuiltinTime::kNone;
    const bool enabled = (kind == BuiltinTime::kDate && config.phrases.builtin_date) ||
                         (kind == BuiltinTime::kTime && config.phrases.builtin_time) ||
                         (kind == BuiltinTime::kWeek && config.phrases.builtin_week);
    const std::vector<std::string> texts =
        enabled ? builtin_time_phrases(kind, phrase_time(input)) : std::vector<std::string>();
    // Second on the page and after: the first stays the pinyin's own.
    int slot = 2;
    for (const std::string& text : texts) make(text, slot++, PlacementPriority::kBuiltinPhrase);
    return requests;
}

void Engine::apply_commit_learning_plan() {
    CommitLearningPlan plan = context_.take_commit_learning_plan();
    if (!runtime_ || !runtime_->config().candidate_learning || plan.empty()) {
        return;
    }
    last_learning_ = {};
    for (const CandidatePreferenceLearningEvent& event : plan.candidate_preferences) {
        Dict* dictionary = nullptr;
        if (event.target == LearningTarget::kPinyin) {
            dictionary = &runtime_->pinyin_dict();
        } else if (event.target == LearningTarget::kWubi) {
            dictionary = runtime_->wubi_dict();
        }
        CandidatePreferenceReceipt receipt;
        if (dictionary && event.candidate.source != CandidateSource::kSymbol &&
            event.candidate.source != CandidateSource::kPhrase &&
            dictionary->record_candidate_preference(event.candidate, event.typed_code,
                                                    &receipt)) {
            last_learning_.receipts.emplace_back(dictionary, std::move(receipt));
        }
    }
    last_learning_.armed = !last_learning_.receipts.empty();
}

void Engine::revoke_last_commit_learning() {
    CommitLearningSession session = std::move(last_learning_);
    last_learning_ = {};
    for (const auto& [dictionary, receipt] : session.receipts) {
        dictionary->revoke_candidate_preference(receipt);
    }
}

bool Engine::replace_active_input(const ReplaceActiveInputAction& action,
                                  const QueryDeadline& deadline) {
    CompositionState next = context_.composition();
    if (!next.replace_active_input(action)) {
        return false;
    }
    TranslationResult translated = translate_composition(next, 0, 0, deadline);
    if (!translated.usable() || !derive_composition_presentation(next).fits_transport()) {
        return false;
    }
    context_.replace_composition(std::move(next), std::move(translated));
    return true;
}

bool Engine::dispatch_candidate_selection(int index, const QueryDeadline& deadline) {
    const CandidateEntry* current = context_.candidate_entry(index);
    if (!current) {
        return false;
    }
    CandidatePick pick;
    pick.index = index;
    pick.recommended = current->candidate.recommended;
    for (int i = 0; i < context_.candidate_count() && !pick.had_recommendation; ++i) {
        const CandidateEntry* entry = context_.candidate_entry(i);
        pick.had_recommendation = entry && entry->candidate.recommended;
        pick.plugin = entry && entry->candidate.plugin_ranked;
    }
    last_pick_ = pick;
    CandidateEntry entry = *current;
    if (const auto* replacement = std::get_if<ReplaceActiveInputAction>(&entry.selection)) {
        return replace_active_input(*replacement, deadline);
    }
    const auto& action = std::get<TextSelectionAction>(entry.selection);
    if (action.consumed_input_bytes == context_.active_input().size()) {
        return finalize_selection(entry);
    }

    CompositionState next = context_.composition();
    if (!next.confirm_prefix(action)) {
        return false;
    }
    TranslationResult translated = translate_composition(next, 0, 0, deadline);
    const CompositionPresentation presentation = derive_composition_presentation(next);
    if (!translated.usable() || !presentation.fits_transport()) {
        return false;
    }
    context_.replace_composition(std::move(next), std::move(translated));
    return true;
}

CompositionScheme Engine::scheme_for_mode(InputMode mode) {
    return mode == InputMode::WUBI ? CompositionScheme::kWubi : CompositionScheme::kPinyin;
}

void Engine::set_sentence_composition_enabled(bool enabled) {
    sentence_composition_enabled_ = enabled;
    if (translator_) {
        translator_->set_sentence_composition_enabled(enabled);
    }
}

void Engine::clear_query_cache() {
    if (translator_) {
        translator_->clear_query_cache();
    }
}

void Engine::switch_mode(InputMode mode) {
    rebuild_pipeline(mode);
}

void Engine::set_pinyin_style(PinyinStyle style) {
    if (pinyin_style_ == style) {
        return;
    }
    pinyin_style_ = style;
    if (mode_ != InputMode::PINYIN) {
        return;
    }
    // The keys typed so far, confirmed parts included, are read again in the new style: the
    // composition shows them as typed, so nothing visible is lost.
    std::string typed;
    const CompositionState& state = context_.composition();
    if (context_.is_composing() && !english_composing_ &&
        state.active().scheme == CompositionScheme::kPinyin) {
        for (const auto& segment : state.converted_segments()) typed += segment.raw_input;
        typed += state.active().input;
    }
    rebuild_pipeline(mode_, true);
    // ';' is a key only in shuangpin.
    const PinyinResourceSet* resources = active_pinyin_resources();
    if (!resources || resources->kind() != PinyinSchemeKind::kShuangpin) {
        typed.erase(std::remove(typed.begin(), typed.end(), ';'), typed.end());
    }
    if (!typed.empty() &&
        context_.start_composition(CompositionScheme::kPinyin, typed, typed.size())) {
        TranslationResult translated =
            translate_current_composition(QueryDeadline::from_now(query_deadline_ms_));
        if (translated.usable()) context_.update_translation(std::move(translated));
    }
}

std::shared_ptr<const PinyinResourceSet> Engine::active_pinyin_resources_ptr() const {
    if (!runtime_) return nullptr;
    if (pinyin_style_ == PinyinStyle::kShuangpin && runtime_->shuangpin_resources_ptr()) {
        return runtime_->shuangpin_resources_ptr();
    }
    return runtime_->pinyin_resources_ptr();
}

const PinyinResourceSet* Engine::active_pinyin_resources() const {
    return active_pinyin_resources_ptr().get();
}

void Engine::rebuild_pipeline(InputMode mode, bool force) {
    if (!runtime_) {
        return;
    }
    Dict& pinyin_dict = runtime_->pinyin_dict();
    Dict* wubi_dict = runtime_->wubi_dict();
    const Config& config = runtime_->config();

    // Chinese input is pinyin or Wubi (mixed input was removed). Fall back to pinyin when the
    // optional Wubi dictionary is unavailable.
    if (mode != InputMode::WUBI || !wubi_dict)
        mode = InputMode::PINYIN;

    if (!force && mode == mode_) return;

    reset_composition_state();

    mode_ = mode;
    context_.set_ime_scheme(scheme_for_mode(mode_));
    if (mode == InputMode::WUBI) {
        processor_ = std::make_unique<WubiProcessor>();
        auto wubi_trans = std::make_unique<WubiTranslator>();
        wubi_trans->set_dict(wubi_dict);
        translator_ = std::move(wubi_trans);
    } else {
        // Full pinyin, initials (full pinyin's spellings, one letter a syllable) or shuangpin
        // (its scheme's spellings; ';' is a key once typing has started).
        const auto resources = active_pinyin_resources_ptr();
        const bool shuangpin = resources && resources->kind() == PinyinSchemeKind::kShuangpin;
        auto pinyin_processor = std::make_unique<PinyinProcessor>();
        pinyin_processor->set_shuangpin_enabled(shuangpin);
        processor_ = std::move(pinyin_processor);
        auto pinyin_trans = std::make_unique<PinyinTranslator>();
        pinyin_trans->set_dict(&pinyin_dict);
        PinyinQueryPolicy policy = runtime_->pinyin_query_policy();
        policy.initials_only = pinyin_style_ == PinyinStyle::kInitials && !shuangpin;
        pinyin_trans->bind_pinyin(resources, policy);
        if (pinyin_dict.has_short_cache()) {
            pinyin_trans->set_short_cache(&pinyin_dict.short_cache());
        }
        translator_ = std::move(pinyin_trans);
    }
    translator_->set_sentence_composition_enabled(sentence_composition_enabled_);
    translator_->set_candidate_learning_enabled(config.candidate_learning);
}

std::string Engine::derive_spellings_path(const std::string& dict_path) {
    // pinyin.dict.bin -> pinyin.spellings.bin
    // pinyin.dict.db  -> pinyin.spellings.bin
    static const char kDictBinExt[] = ".dict.bin";
    static const char kDictDbExt[] = ".dict.db";
    static const char kSpellingsExt[] = ".spellings.bin";

    std::string path = dict_path;
    auto replace_ext = [&](const char* from, const char* to) {
        size_t pos = path.rfind(from);
        if (pos != std::string::npos && pos + strlen(from) == path.size()) {
            path.replace(pos, strlen(from), to);
            return true;
        }
        return false;
    };

    if (replace_ext(kDictBinExt, kSpellingsExt))
        return path;
    if (replace_ext(kDictDbExt, kSpellingsExt))
        return path;

    // Unknown extension: append .spellings.bin.
    return path + kSpellingsExt;
}

} // namespace cxxime
