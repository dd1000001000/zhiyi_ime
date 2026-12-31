// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/engine.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iterator>
#include <limits>
#include <optional>
#include <unordered_map>
#include <unordered_set>

#include <windows.h>

#include <cxxime/auto_pair.h>
#include <cxxime/aux_code.h>
#include <cxxime/candidate_preference.h>
#include <cxxime/commit_learning.h>
#include <cxxime/context_budget.h>
#include <cxxime/custom_phrases.h>
#include <cxxime/word_followers.h>
#include <cxxime/expanded_cells.h>
#include <cxxime/input_limits.h>
#include <cxxime/english_candidates.h>
#include <cxxime/uv_mode.h>
#include <cxxime/english_learning.h>
#include <cxxime/english_lexicon.h>
#include <cxxime/fuzzy_pinyin.h>
#include <cxxime/table_words.h>
#include <cxxime/typo_suppressions.h>
#include <cxxime/laya_rerank.h>
#include <cxxime/pinyin_composer.h>
#include <cxxime/logging.h>
#include <cxxime/output_composer.h>
#include <cxxime/pinyin_resource.h>
#include <cxxime/pinyin_scheme.h>
#include <cxxime/shuangpin_pack.h>
#include <cxxime/plugin_sentences.h>
#include <cxxime/punctuation.h>
#include <cxxime/script_convert.h>
#include <cxxime/symbol_table.h>
#include <cxxime/wubi_input_policy.h>
#include <cxxime/wubi_processor.h>
#include <cxxime/wubi_translator.h>
#include <cxxime/zhuyin_input.h>

#include "candidate_placement.h"
#include "candidate_tiers.h"
#include "composition_aux.h"
#include "english_sentence_lane.h"
#include "later_pages.h"
#include "learning_trace.h"
#include "method_traits.h"
#include "pinyin_path_filter.h"
#include "pinyin_query_key.h"
#include "pinyin_translator_internal.h"
#include "reading_match.h"
#include "slot_aux.h"
#include "table_choice.h"
#include "zhuyin_processor.h"

namespace cxxime {

static inline void record_total_us(QueryTrace& trace,
    std::chrono::steady_clock::time_point start, bool enabled) {
    if (enabled) {
        trace.total_us = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - start).count();
    }
}

// A table candidate whose code goes on past the input: the rest of the code as its hint, when it
// is shorter than a full code and all code keys (shown by their key names, table_keys.h).
static void add_wubi_code_hints(const std::string& input, const TableKeys& keys,
                                TranslationResult& result) {
    for (auto& entry : result.entries) {
        Candidate& candidate = entry.candidate;
        if (candidate.source != CandidateSource::kWubi || candidate.code.size() <= input.size() ||
            candidate.code.compare(0, input.size(), input) != 0) {
            continue;
        }

        const size_t suffix_size = candidate.code.size() - input.size();
        if (suffix_size + 1 > keys.full_length) {
            continue;
        }
        const std::string suffix = candidate.code.substr(input.size());
        if (!std::all_of(suffix.begin(), suffix.end(), [&](char ch) { return keys.is_code(ch); })) {
            continue;
        }
        entry.hint = table_display_code(suffix, keys);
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

// `table`: the table method's keys (its select keys pick); nullptr in pinyin (1-9 and 0).
static bool is_main_candidate_command(const KeyEvent& event, const Context& context,
                                      const TableKeys* table) {
    if (context.candidate_count() == 0 || event.is_shift() || event.is_ctrl() ||
        event.is_alt()) {
        return false;
    }
    // A number picks a candidate only when the page has it (0 is the tenth); a number past the
    // page is typed like punctuation, after the highlighted candidate.
    const int selectable = context.selectable_candidate_count();
    if (table) {
        const char key = plain_key_char(event);
        const int index = table->select_index(key);
        return (key != ' ' && index >= 0 && index < selectable) ||
               page_key(event, context) != PageKey::kNone;
    }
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
// punctuation on, or in English (its own table, issue #62), from the half- or full-width table.
static const PunctEntry* punctuation_entry(char ch, const OutputOptions& opts) {
    if (!(opts.chinese_punct || opts.english_punct) || !opts.punct_mapping) return nullptr;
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

// F1: whether the aux codes of the configured scheme can be used now (AuxCodeTable::shared
// hands out what the server's loader read; it never loads).
static bool aux_data_ready(const Config* config) {
    AuxScheme scheme = AuxScheme::kComponents;
    if (!config || !parse_aux_scheme(config->advanced.aux_code_scheme, &scheme)) return false;
    const std::shared_ptr<const AuxCodeTable> table = AuxCodeTable::shared(config->advanced.aux_code_scheme);
    return table && table->ready_for(config->advanced.aux_code_scheme);
}

// Issue #62 P18: whether the method types Traditional, and the user's 字形 there.
static bool types_traditional(const Config& config) { return config.script == Language::kHant; }

// The built-in Quick table (速成), the one Traditional table the built-in model ranks (stage_active).
static bool types_quick(const Config& config) {
    return types_traditional(config) && config.method == "table:quick3";
}

static Variant hant_variant(const Config& config) {
    return parse_variant(hant_variant_for(config.input_methods, config.method)).value_or(Variant::kGeneric);
}

// Static member for global query ID generation
std::atomic<uint64_t> Engine::next_query_id_{0};

bool Engine::style_key_has_target(const OutputOptions& opts) const {
    return opts.chinese_mode ? chinese_style_choice_ : english_style_choice_;
}

bool Engine::symbol_input_enabled(const OutputOptions& opts) const {
    const SymbolTable* symbol_table = runtime_ ? runtime_->symbol_table() : nullptr;
    return symbol_table &&
           !symbol_table->empty() &&
           runtime_->config().slash_symbols &&  // off: / types itself
           opts.chinese_mode &&
           opts.chinese_punct &&
           !opts.full_shape;
}

bool Engine::table_code_key(const KeyEvent& event, const OutputOptions& opts) const {
    if (zhuyin_) {  // issue #62 Z4: a zhuyin layout's symbol and digit keys (大千's , . ; / - and digits)
        return opts.chinese_mode && !ascii_composer_.is_ascii_mode() && processor_ &&
               processor_->accepts_code_key(event, context_);
    }
    return mode_ == InputMode::WUBI && opts.chinese_mode && !ascii_composer_.is_ascii_mode() &&
           table_keys_.types_code(plain_key_char(event),
                                  context_.is_composing() && context_.candidate_count() > 0);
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
        const std::string folder =
            separator == std::string::npos ? std::string() : sp_path.substr(0, separator + 1);
        if (shuangpin.id == normalize_shuangpin_scheme_ref(config.shuangpin_scheme)) {
            shuangpin_resources = PinyinResourceSet::create(shuangpin.id, shuangpin.kind,
                                                            folder + shuangpin.spelling_filename);
        }
        // F8: no table next to the dictionary (or an imported scheme): the pack, compiled
        // (<folder>schemes/shuangpin/<id>; imported ones in the user's data folder).
        std::vector<std::string> syllabary;
        if (!shuangpin_resources && read_syllabary_file(sp_path, &syllabary)) {
            SchemeRoots roots = default_shuangpin_roots();
            roots.builtin = folder + "schemes/shuangpin";
            shuangpin_resources =
                load_shuangpin_pack(config.shuangpin_scheme, roots, syllabary).resources;
        }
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
    // A settings change must not end, without a word, a composition the client still shows (plugin
    // switched, model unloaded, page size...): the pipeline is rebuilt for the new settings and the
    // composition is typed into it again, converted parts included, its first page translated anew (the
    // pages after the change are the pages of the new settings). It is kept only when the keys still
    // mean what they meant: the same input mode, pinyin style and spelling scheme. Otherwise it ends
    // (the server tells the client with a candidate revision).
    std::optional<CompositionState> kept;
    bool kept_english = false;
    const bool shift_english = context_.shift_english();
    if (context_.is_composing() && !context_.composition_origin() && !ascii_composer_.is_temporary_ascii()) {
        const CompositionScheme scheme = context_.composition().active().scheme;
        kept_english = english_composing_ && scheme == CompositionScheme::kInlineAscii;
        if (kept_english || scheme == scheme_for_mode(mode_)) kept = context_.composition();
    }
    std::vector<WubiWord> kept_choices;
    if (kept && mode_ == InputMode::WUBI && runtime_ && runtime_->wubi_dict() == runtime->wubi_dict() &&
        runtime->config().wubi_sentence_input()) {
        if (wubi_edit_ && wubi_edit_->revision == context_.preedit_revision())
            kept_choices = std::get<TextSelectionAction>(wubi_edit_->sentence.selection).wubi_words;
        else
            kept_choices = std::move(wubi_choices_);
    }
    const InputMode kept_mode = mode_;
    const PinyinStyle kept_style = pinyin_style_;
    const PinyinResourceSet* kept_resources = active_pinyin_resources();
    const std::string kept_scheme = kept_resources ? kept_resources->scheme_id() : std::string();
    auto previous_runtime = std::move(runtime_);
    runtime_ = std::move(runtime);
    init_per_session(runtime_->config());
    rebuild_pipeline(mode_, true);
    // F1: the aux codes of a kept composition go when the keys no longer mean what they meant
    // (switch off, another scheme, lead key or match mode); the pinyin stays.
    if (kept && previous_runtime) {
        const Config::AdvancedConfig& before = previous_runtime->config().advanced;
        const Config::AdvancedConfig& now = runtime_->config().advanced;
        if (!now.aux_code || before.aux_code_scheme != now.aux_code_scheme ||
            before.aux_code_key != now.aux_code_key || before.aux_code_match != now.aux_code_match) {
            kept->clear_codes();
        }
    }
    if (kept && mode_ == kept_mode && pinyin_style_ == kept_style) {
        if (kept_english) {
            if (runtime_->config().english.completion_in_ascii &&
                (shift_english || (english_word_mode_ && ascii_composer_.is_ascii_mode())) &&
                context_.start_composition(CompositionScheme::kInlineAscii, kept->active().input,
                                           kept->active().cursor)) {
                if (shift_english) context_.mark_shift_english();
                refresh_english_candidates();
            }
        } else {
            const PinyinResourceSet* resources = active_pinyin_resources();
            const bool same_scheme = mode_ == InputMode::WUBI ||
                                     (resources && kept_resources && resources->scheme_id() == kept_scheme &&
                                      resources->kind() == kept_resources->kind());
            if (same_scheme) {
                wubi_choices_ = std::move(kept_choices);
                TranslationResult translated =
                    translate_first_page(*kept, QueryDeadline::from_now(query_deadline_ms_));
                if (translated.usable()) context_.replace_composition(std::move(*kept), std::move(translated));
                else wubi_choices_.clear();
            }
        }
    }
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
    pinyin_style_ =
        config.pinyin_style == PinyinStyle::kInitials ? PinyinStyle::kFull : config.pinyin_style;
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

std::string head_chars(const std::string& text, std::size_t max_chars) {
    std::size_t end = 0;
    for (; end < text.size(); ++end) {
        const bool starts_character = (static_cast<unsigned char>(text[end]) & 0xC0) != 0x80;
        if (starts_character && max_chars-- == 0) break;
    }
    return text.substr(0, end);
}

// F4 (context_budget.h, design 3.3): the history keeps the last kMaxContextChars (1024) characters (code
// points), the most any role's number asks for. It is cut back to them only once it holds more than 1280, so
// a commit does not copy the whole history every time.
constexpr std::size_t kHistoryKeepChars = static_cast<std::size_t>(kMaxContextChars);
constexpr std::size_t kHistoryCutChars = kHistoryKeepChars + kHistoryKeepChars / 4;  // 1280
// And by bytes: 1280 characters of valid UTF-8 are never more than 1280 * 4 bytes, 1024 never more than 4096.
// Only stray continuation bytes (malformed text from a box) are no character and would pass the character
// limits without end; these caps bound them.
constexpr std::size_t kHistoryCutBytes = kHistoryCutChars * 4;   // 5120
constexpr std::size_t kHistoryKeepBytes = kHistoryKeepChars * 4;  // 4096

// `text` has more than `limit` characters (counted from its end, stopping there).
bool more_chars_than(const std::string& text, std::size_t limit) {
    std::size_t chars = 0;
    for (std::size_t i = text.size(); i-- > 0;) {
        if ((static_cast<unsigned char>(text[i]) & 0xC0) != 0x80 && ++chars > limit) return true;
    }
    return false;
}

// What the history keeps of `text`: its last 1024 characters, and of them at most the last 4096 bytes. The
// byte cut moves past at most the three continuation bytes of the character it lands in (that character
// goes whole); stray bytes beyond them are no character and are cut as bytes.
std::string history_tail(const std::string& text) {
    std::string kept = tail_chars(text, kHistoryKeepChars);
    if (kept.size() > kHistoryKeepBytes) {
        std::size_t begin = kept.size() - kHistoryKeepBytes;
        for (int skipped = 0; skipped < 3 && (static_cast<unsigned char>(kept[begin]) & 0xC0) == 0x80; ++skipped) {
            ++begin;
        }
        kept.erase(0, begin);
    }
    return kept;
}

// Appends, keeping the last 1024 characters once there are more than 1280 (or more than 1280 * 4 bytes).
// Each role takes its own number of them (role_chars), the built-in models at most their caps (LayaRerank,
// normalize_context).
// Text read from an input box with every line break as '\n', the only one the models know. Notepad and Word give
// '\r', Word also '\v' for Shift+Enter, web pages U+2028 / U+2029.
std::string with_plain_line_breaks(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r') {
            if (i + 1 == text.size() || text[i + 1] != '\n') out += '\n';
        } else if (text[i] == '\v') {
            out += '\n';
        } else if (text.compare(i, 3, "\xE2\x80\xA8") == 0 || text.compare(i, 3, "\xE2\x80\xA9") == 0) {
            out += '\n';
            i += 2;
        } else {
            out += text[i];
        }
    }
    return out;
}

void append_bounded(std::string& history, const std::string& text) {
    if (text.size() > kHistoryCutBytes || more_chars_than(text, kHistoryCutChars)) {
        history = history_tail(text);  // a long text read from the input box: no full copy
        return;
    }
    history += text;
    if (history.size() > kHistoryCutBytes || more_chars_than(history, kHistoryCutChars)) {
        history = history_tail(history);
    }
}

// F4: how much of the history laya_context(state), and so continuation_key, carries: the most the built-in
// models can read (word choice and English 512, composition 640: approx_builtin_cap) and the number of a chosen
// rank / compose plugin, 高级选词's too (up to 1024). 640 by default. What lies further back reaches nobody, so the key
// need not copy it on every key.
std::size_t composition_context_chars(const Config& config) {
    int chars = (std::max)({approx_builtin_cap(ContextRole::kRank), approx_builtin_cap(ContextRole::kRank, true),
                            approx_builtin_cap(ContextRole::kCompose)});
    chars = (std::max)({chars, role_chars(config, ContextRole::kRank), role_chars(config, ContextRole::kCompose),
                        advanced_chars(config, AdvancedFunction::kRank).before});
    return static_cast<std::size_t>((std::min)(chars, kMaxContextChars));
}

// What the Laya model reads for `input` (MethodTraits::model_reading): kSyllables, the full pinyin of
// the first candidate covering it ("ni'hao" for xiaohe "nihc"); empty otherwise (the model reads the
// input).
std::string model_pinyin(const std::string& input, const TranslationResult& result, ModelReading reading) {
    if (reading != ModelReading::kSyllables) return {};
    for (const auto& entry : result.entries) {
        const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
        if (!action || action->consumed_input_bytes != input.size() ||
            action->primary_variant >= action->variants.size()) {
            continue;
        }
        std::string pinyin = action->variants[action->primary_variant].syllables;
        if (pinyin.empty()) continue;
        // A candidate of the full-pinyin bridge (Candidate::shuangpin_bridge): the full pinyin typed, the
        // single keys as initials ("tigongbaow").
        if (entry.candidate.shuangpin_bridge && !entry.candidate.input_code.empty()) return entry.candidate.input_code;
        std::replace(pinyin.begin(), pinyin.end(), ':', '\'');
        return pinyin;
    }
    return {};
}

// Shuangpin, the full-pinyin bridge: the codes its candidates were typed by ("tigongbaow", the model's
// reading), where their learning key (the variant's) is the syllables' instead.
std::unordered_set<std::string> shuangpin_bridge_codes(const TranslationResult& result) {
    std::unordered_set<std::string> codes;
    for (const auto& entry : result.entries) {
        const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
        if (!action || !entry.candidate.shuangpin_bridge || entry.candidate.input_code.empty()) continue;
        codes.insert(entry.candidate.input_code);
    }
    return codes;
}

// A sentence the model or a plugin added takes the input code of the candidate it came from; when
// that is one of the bridge's typed codes (`codes`), it learns by its own syllables ("tigongbaowen")
// instead, as the bridge's candidates do.
void shuangpin_bridge_learning_keys(const std::unordered_set<std::string>& codes, TranslationResult& result) {
    if (codes.empty()) return;
    for (auto& entry : result.entries) {
        auto* action = std::get_if<TextSelectionAction>(&entry.selection);
        if (!action || entry.candidate.syllables.empty()) continue;
        std::string key = entry.candidate.syllables;
        key.erase(std::remove_if(key.begin(), key.end(), [](char c) { return c == ':' || c == '\''; }), key.end());
        for (auto& variant : action->variants) {
            if (codes.count(variant.input_code) != 0) variant.input_code = key;
        }
    }
}

// Whether `text` is exactly one code point (a character a dictionary lists under one syllable).
bool is_one_character(const std::string& text) {
    if (text.empty()) return false;
    const unsigned char lead = static_cast<unsigned char>(text[0]);
    const std::size_t length = lead < 0x80 ? 1 : lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 0;
    return length != 0 && length == text.size();
}

// How many whole-input sentences lead a page (move_extra_sentences_back).
struct SentenceLimits {
    std::size_t shown = 5;  // engine.shown_sentences
    // Issue #89 (pinyin_internal::few_sentences): the last syllable only begun, or a long input typed
    // in full (engine.long_input_syllables): one sentence, and a second only when its composer score
    // is at most `gap` (ln, engine.unfinished_sentence_gap) below the first's.
    bool few = false;
    std::size_t tail_letters = 0;  // the letters after the last syllable typed in full (0: none)
    double gap = 0.0;
    // With `few`: where the sentences moved back go (the first page's size: they open the second
    // page); past the end, the end.
    std::size_t moved_to = SIZE_MAX;
};

// Keep three automatic sentences per reading ahead of the parts (#80), at most limits.shown of them.
// Distinct segmentations (yue vs yu'e) are useful even on the first page (#80).
// The last syllable only begun or a long input (#89): one, or two close in score; the others open the next page.
void move_extra_sentences_back(const std::string& input, TranslationResult& result, const SentenceLimits& limits) {
    std::unordered_map<std::string, int> readings;
    std::vector<CandidateEntry> extra;
    std::size_t sentences = 0;
    int64_t first_score = 0;
    for (std::size_t i = 0; i < result.entries.size();) {
        const auto& entry = result.entries[i];
        const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
        const bool whole = entry.candidate.origin == CandidateOrigin::kComposed && action &&
                           action->consumed_input_bytes == input.size() && !entry.candidate.pinned &&
                           !entry.candidate.learned;
        const bool repeated =
            pinyin_internal::groupable_sentence(entry, input.size()) &&
            ++readings[entry.candidate.syllables] > pinyin_internal::kSentencesPerReading;
        // A fourth sentence of a reading goes back whatever the count; it does not count (#80).
        const bool counted = whole && !repeated;
        bool shown = !counted || ++sentences <= limits.shown;
        if (counted && limits.few) {
            const int64_t score = entry.candidate.composed_score;
            if (sentences == 1) {
                first_score = score;
            } else {
                // Scores in thousandths of ln (Candidate::composed_score); none (0) is never close.
                const double gap = std::abs(static_cast<double>(first_score - score)) / 1000.0;
                shown = sentences == 2 && limits.gap > 0.0 && first_score < 0 && score < 0 && gap <= limits.gap;
            }
        }
        if (repeated || !shown) {
            extra.push_back(std::move(result.entries[i]));
            result.entries.erase(result.entries.begin() + static_cast<std::ptrdiff_t>(i));
        } else {
            ++i;
        }
    }
    const std::size_t at = limits.few ? (std::min)(limits.moved_to, result.entries.size()) : result.entries.size();
    result.entries.insert(result.entries.begin() + static_cast<std::ptrdiff_t>(at), std::make_move_iterator(extra.begin()),
                          std::make_move_iterator(extra.end()));
}

// User 2026-12-08: uppercase letters typed while composing (Shift+letter) are literal letters.
bool is_uppercase_letter(char ch) { return ch >= 'A' && ch <= 'Z'; }

bool has_uppercase_letter(const std::string& input) {
    return std::any_of(input.begin(), input.end(), is_uppercase_letter);
}

// Aux codes on: the uppercase letters at the end of a pinyin input, right after the code, are
// first an aux code. The aux state of the part before them (the letters lowercased) in *aux_state
// and where the letters start; false when they are not read as one (Engine::
// translate_literal_letters, Engine::typed_aux_code).
bool uppercase_aux_state(const Config& config, const CompositionState& state, CompositionState* aux_state,
                         std::size_t* first_letter) {
    const std::string& input = state.active().input;
    const std::size_t first =
        static_cast<std::size_t>(std::find_if(input.begin(), input.end(), is_uppercase_letter) - input.begin());
    if (first == 0 || first >= input.size() || state.active().aux_active) return false;
    if (state.active().last_mark() >= first) return false;  // the syllable has a code already (#96)
    if (!std::all_of(input.begin() + static_cast<std::ptrdiff_t>(first), input.end(), is_uppercase_letter)) {
        return false;
    }
    AuxScheme scheme = AuxScheme::kComponents;
    if (state.active().scheme != CompositionScheme::kPinyin || !config.advanced.aux_code ||
        !parse_aux_scheme(config.advanced.aux_code_scheme, &scheme)) {
        return false;
    }
    *aux_state = state;
    aux_state->truncate_input(first);
    bool built = aux_state->enter_aux(config.advanced.aux_code_key.empty() ? '`' : config.advanced.aux_code_key[0]);
    for (std::size_t i = first; built && i < input.size(); ++i) {
        built = aux_state->append_aux(static_cast<char>(input[i] - 'A' + 'a'),
                                      aux_code_max_length(config.advanced.aux_code_scheme));
    }
    if (!built || !make_aux_constraint(config, *aux_state).active) return false;
    *first_letter = first;
    return true;
}

// F1: the aux code in effect for a composition, whichever way it was typed (user 2026-12-09: the
// two look and behave the same): the lead key's aux state, or the uppercase letters right after the
// code (uppercase_aux_state, which translate_literal_letters translates). Inactive when none is.
// `typed_begin` (optional): where the uppercase letters start in the active input; the input's size
// otherwise (the lead key's letters are not in it). The one test paging (Engine::paging_aux_state,
// translate_later_page's lead block) and the presentation (Engine::typed_aux_input_bytes) use.
AuxConstraint effective_aux_constraint(const Config& config, const CompositionState& state,
                                       std::size_t* typed_begin = nullptr) {
    if (typed_begin) *typed_begin = state.active().input.size();
    if (state.active().aux_active) return make_aux_constraint(config, state);
    if (!has_uppercase_letter(state.active().input)) return {};
    CompositionState aux_state;
    std::size_t first = 0;
    if (!uppercase_aux_state(config, state, &aux_state, &first)) return {};
    if (typed_begin) *typed_begin = first;
    return make_aux_constraint(config, aux_state);
}

std::size_t consumed_input(const CandidateEntry& entry) {
    const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    return action ? action->consumed_input_bytes : 0;
}

// A literal letter or the sentence with them: never learned, but the model's context
// (Candidate::literal_letters; designer's decision 2026-12-08).
CandidateEntry literal_letters_entry(std::string text, std::size_t consumed) {
    Candidate candidate;
    candidate.text = std::move(text);
    candidate.source = CandidateSource::kPhrase;
    candidate.origin = CandidateOrigin::kComposed;
    candidate.literal_letters = true;
    return make_text_candidate_entry(std::move(candidate), consumed);
}

// A full first page makes room for one entry more: its last entry waits for the next pages first
// (TranslationResult::set_aside).
void make_room_for_one(TranslationResult& result, int page_size) {
    if (static_cast<int>(result.entries.size()) < page_size) return;
    result.set_aside.insert(result.set_aside.begin(), std::move(result.entries.back()));
    result.entries.pop_back();
}

// The direct aux codes (issues #93, #96): `candidates` go in at `at` (at most the page's end); the same texts from
// there on go.
void place_candidates(std::vector<CandidateEntry> candidates, std::size_t at, int page_size, TranslationResult& result) {
    at = (std::min)(at, result.entries.size());
    const std::size_t room = page_size > static_cast<int>(at) ? static_cast<std::size_t>(page_size) - at : 0;
    if (candidates.size() > room) candidates.resize(room);
    if (candidates.empty()) return;
    const auto same_text = [&](const CandidateEntry& entry) {
        return std::any_of(candidates.begin(), candidates.end(),
                           [&](const CandidateEntry& c) { return c.candidate.text == entry.candidate.text; });
    };
    result.entries.erase(std::remove_if(result.entries.begin() + static_cast<std::ptrdiff_t>(at), result.entries.end(),
                                        same_text),
                         result.entries.end());
    result.set_aside.erase(std::remove_if(result.set_aside.begin(), result.set_aside.end(), same_text),
                           result.set_aside.end());
    for (CandidateEntry& entry : candidates) {
        make_room_for_one(result, page_size);
        result.entries.insert(result.entries.begin() + static_cast<std::ptrdiff_t>(at++), std::move(entry));
    }
    // A short page (texts taken out) takes back what was set aside for the next pages.
    while (static_cast<int>(result.entries.size()) < page_size && !result.set_aside.empty()) {
        result.entries.push_back(std::move(result.set_aside.front()));
        result.set_aside.erase(result.set_aside.begin());
    }
    if (result.highlighted < 0) result.highlighted = 0;
}

// Issue #116 (advanced.aux_direct_first): the best of `candidates` goes first, the page's first right behind it, then
// the others, at `at` of the page without the best.
void place_before_first(std::vector<CandidateEntry> candidates, std::size_t at, int page_size,
                        TranslationResult& result) {
    for (CandidateEntry& entry : candidates) {
        // One star a page: that of the usual reading.
        entry.candidate.recommended = false;
        entry.candidate.recommended_by = RecommendedBy::kNone;
        entry.candidate.promoted = false;
    }
    std::vector<CandidateEntry> best;
    best.push_back(std::move(candidates.front()));
    best.front().candidate.typed_ends.clear();  // without the letter: no word of it can be marked (word_editing.cc)
    candidates.erase(candidates.begin());
    place_candidates(std::move(candidates), at, page_size, result);
    place_candidates(std::move(best), 0, page_size, result);
}

// What the user put first for these very keys, a word or a custom phrase: nothing goes above it.
bool is_users_first(const Candidate& candidate) {
    return candidate.pinned || (candidate.source == CandidateSource::kPhrase && !candidate.literal_letters);
}

struct FlagGuard {
    bool& flag;
    bool saved;
    explicit FlagGuard(bool& f) : flag(f), saved(f) { flag = true; }
    ~FlagGuard() { flag = saved; }
};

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
        end_table_run(false);
        clear_laya_context();
        rank_plugin_ = {};
        compose_plugin_ = {};
        choice_page_ = {};
    }
}

bool Engine::may_use_plugins() const {
    return runtime_ && plugins_allowed(runtime_->config(), !private_input_);
}

bool Engine::may_learn() const {
    return may_record() && runtime_ && runtime_->config().candidate_learning;
}

void Engine::set_text_before_caret(const std::string& text) {
    if (private_input_) {  // nothing of a private box is kept
        clear_laya_context();
        return;
    }
    text_after_caret_.clear();
    laya_history_.clear();
    append_bounded(laya_history_, with_plain_line_breaks(text));  // F4: its last 1024 characters, no longer 512 bytes
    laya_history_read_ = true;
    laya_history_time_ = std::chrono::steady_clock::now();
}

void Engine::set_text_after_caret(const std::string& text) {
    text_after_caret_ = private_input_ ? std::string() : with_plain_line_breaks(text);
    // Many programs end every text with a line break: that is nothing to read.
    if (text_after_caret_.find_first_not_of(" \t\n") == std::string::npos) text_after_caret_.clear();
}

std::string Engine::text_after_caret(int max_chars) const {
    return head_chars(text_after_caret_, static_cast<std::size_t>((std::max)(max_chars, 0)));
}

void Engine::clear_laya_context() {
    end_table_run(false);  // a new input box
    text_after_caret_.clear();
    laya_history_.clear();
    laya_history_read_ = false;
}

void Engine::remember_commit(const std::string& text) {
    context_.note_commit(text);  // engine.auto_space: the text is now before the caret
    note_table_commit(text);
    last_commit_phrase_ = std::exchange(context_.committed_phrase, false);
    last_commit_word_follower_ = std::exchange(context_.committed_follower, false);
    if (last_commit_phrase_ || private_input_) return;
    if (text.empty()) return;
    if (&live_laya_history() != &laya_history_) laya_history_.clear();  // forgotten: start afresh
    append_bounded(laya_history_, text);
    laya_history_time_ = std::chrono::steady_clock::now();
}

std::string Engine::laya_context(const CompositionState& state) const {
    // F4: only the part of the history a model or a plugin reads (composition_context_chars), not all of
    // it: continuation_key copies this on every key.
    const std::size_t chars = runtime_ ? composition_context_chars(runtime_->config()) : kHistoryKeepChars;
    std::string context = tail_chars(live_laya_history(), chars);
    for (const auto& segment : state.converted_segments()) context += segment.text;
    return context;
}

std::string Engine::text_before(const CompositionState& state, std::size_t max_chars) const {
    return tail_chars(laya_context(state), max_chars);
}

std::string Engine::continuation_key(const CompositionState& state) const {
    std::string key = laya_context(state) + '\x1f' + state.active().input + '\x1f' +
                      std::to_string(static_cast<int>(state.active().scheme)) + '\x1f' +
                      std::to_string(static_cast<int>(pinyin_style_));
    if (state.active().aux_active && runtime_) {
        // F1 aux state: the list depends on the code, its scheme, the match mode and the table.
        const Config::AdvancedConfig& advanced = runtime_->config().advanced;
        const std::shared_ptr<const AuxCodeTable> table = AuxCodeTable::shared(advanced.aux_code_scheme);
        const auto mode = aux_match_mode(runtime_->config(), state, direct_aux_pass_);
        key += std::string("\x1f" "aux") + '\x1f' + state.active().aux + '\x1f' + advanced.aux_code_scheme +
               '\x1f' + (mode == AuxMatchMode::kAny ? "any" : "last") + '\x1f' + std::to_string(table ? table->version() : 0);
    }
    if (runtime_) {  // issue #96: the codes inside the input
        const SlotAuxConstraint slots = make_slot_aux(runtime_->config(), state);
        if (slots.on()) key += std::string("\x1f" "marks") + '\x1f' + slots.key();
    }
    return key;
}

std::string Engine::continuation_key() const {
    return context_.is_composing() ? continuation_key(context_.composition()) : std::string();
}

bool Engine::refresh_continuation(const std::string& key) {
    if (!translator_ || !context_.is_composing() || key.empty() || key != continuation_key() ||
        context_.page_index() != 0 || context_.page_offset() != 0 || context_.highlighted() > 0) {
        return false;
    }
    // Issue #69: not under an open expanded panel. Its grid highlight is not the page's, and a new
    // first page would close the panel under the user (the next Space would pick from row 0).
    // The late answer is dropped; the next key composes again.
    if (expanded_panel_current()) return false;
    if (wubi_edit_ && wubi_edit_->revision == context_.preedit_revision()) return false;
    // Nor over the words zhuyin's window lists: shut, it reads the sentences again.
    if (zhuyin_ && context_.zhuyin.window_open && zhuyin_picks_shown_) return false;
    if (english_composing_ && context_.composition().active().scheme == CompositionScheme::kInlineAscii) {
        // English word completion: a rank plugin's answer for the typed word came in
        // (rank_english_with_plugin); the list is built again with it.
        refresh_english_candidates();
        return true;
    }
    FlagGuard refreshing(refreshing_page_);
    TranslationResult translated =
        translate_current_composition(QueryDeadline::from_now(query_deadline_ms_));
    // Paths still missing are not asked for again: the keys start the background work.
    continuation_work_.reset();
    continuation_work_key_.clear();
    // Out of time (or nothing composed): the page of the key stays rather than an empty one.
    if (!translated.usable() || translated.entries.empty()) return false;
    context_.update_translation(std::move(translated));
    // Zhuyin's sentence (what the composition shows and Enter commits) is the new first candidate's.
    if (zhuyin_ && !context_.zhuyin.empty()) refresh_zhuyin(false, QueryDeadline::from_now(query_deadline_ms_));
    return true;
}

void Engine::finalize() {
    reset_composition_state();
    handled_shortcut_key_ = 0;
    swallow_repeat_key_ = 0;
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
    caret_shift_ = 0;
    const bool was_composing = context_.is_composing();
    if (!was_composing) phrase_time_input_.clear();
    if (!event.is_key_up) {
        // engine.auto_space (word_gap.h). A key that starts a composition gives it the character the
        // client read before the caret; nothing when it could not read one (no space is guessed from
        // an earlier commit). Inside a composition the left side moves only with a commit (note_commit).
        WordSpacing spacing = context_.word_spacing();
        spacing.on = words_spaced();
        if (!was_composing) {
            spacing.left = opts.caret.before_known() ? caret_edge(opts.caret.before) : TextEdge{};
        }
        context_.set_word_spacing(spacing);
    }
    const ProcessResult result = process_key_event(event, opts, visible_candidate_count);
    expanded_choice_.reset();  // the key that closed the panel is done
    if (was_composing && !context_.is_composing()) {
        lattice_.reset();
        wubi_choices_.clear();
    }
    // Holding Backspace or Delete stops where the typed code runs out (issue #64): the press
    // that emptied the composition (nothing committed) swallows the key's auto-repeat until the
    // key is released (process_key_event). A new press then goes to the program as before.
    const bool erase_key = event.keycode == VK_BACK || event.keycode == VK_DELETE;
    if (!event.is_key_up && erase_key && was_composing && !context_.is_composing() &&
        result != ProcessResult::COMMITTED) {
        swallow_repeat_key_ = event.keycode;
    }
    // The last character typed, for the period after a number (handle_punctuation): what was
    // committed, or the key passed to the application; another key (an arrow, Backspace, a
    // composition started) forgets it.
    // A key the program gets ends a run of characters for 造词: Backspace, Delete or a Ctrl / Alt
    // shortcut (Ctrl+Z, Ctrl+Backspace may change the text) without a word.
    if (!event.is_key_up && !was_composing && result == ProcessResult::REJECTED && !is_modifier_key(event.keycode)) {
        end_table_run(!erase_key && !event.is_ctrl() && !event.is_alt());
    }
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
    // Initialize the trace for this query when tracing is enabled, before any return: the trace of an
    // earlier key, perhaps typed in a private box, must not be logged again with this one.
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

    // Backspace / Delete held after it emptied the composition (process_key): its auto-repeat
    // is swallowed; releasing it or pressing any other key ends that. Before the commit-learning
    // check below, so a swallowed key never takes a commit's learning back.
    if (swallow_repeat_key_ != 0) {
        if (!event.is_key_up && event.keycode == swallow_repeat_key_) {
            return ProcessResult::INPUT_MODE_SHORTCUT_HANDLED;
        }
        if (!event.is_key_up || event.keycode == swallow_repeat_key_) {
            swallow_repeat_key_ = 0;
        }
    }
    // The voice key as the client read it (docs/key-gestures.md).
    if (event.keycode == kVoiceKeyPress || event.keycode == kVoiceKeyRelease ||
        event.keycode == kVoiceKeyCancel) {
        ascii_composer_.note_shortcut();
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
    const auto segments_before = context_.composition().converted_segments().size();
    // A key-up carries nothing about the window (the client sends no candidate context with it):
    // the count and the expanded panel's permission stay as the key-down left them (issue #69).
    if (!event.is_key_up) {
        context_.visible_candidate_count = (std::max)(0, visible_candidate_count);
        context_.expand_allowed = expand_allowed();
    }
    context_.page_up_key = runtime_ ? runtime_->config().page_up_key : 0;
    context_.page_down_key = runtime_ ? runtime_->config().page_down_key : 0;
    if (mode_ == InputMode::WUBI) {  // a table's code and select keys come first (issue #76)
        context_.page_up_key = table_page_key(context_.page_up_key, '-', table_keys_);
        context_.page_down_key = table_page_key(context_.page_down_key, '=', table_keys_);
    }

    // Create the per-query deadline.
    QueryDeadline per_query_deadline = QueryDeadline::from_now(query_deadline_ms_);
    if (paging_deadline_passed_ && per_query_deadline.enabled) {
        per_query_deadline.expires_at = QueryDeadline::Clock::now() - std::chrono::milliseconds(1);
    }
    if (!event.is_key_up) {
        paging_stats_.key_builds = 0;
        paging_stats_.key_cuts = 0;
    }

    // Issue #98: before the modifiers do what they are bound to.
    if (const std::optional<int> position = picked_by_key(event, opts)) {
        ascii_composer_.end_tap();
        const ProcessResult picked = pick_by_position(*position, opts);
        record_total_us(trace_, total_start, trace_enabled_);
        return picked;
    }

    // Shortcut picks use the current group list. Bare modifiers must reach the tap tracker.
    if (!is_modifier_key(event.keycode) &&
        (wubi_edit_ || (mode_ == InputMode::WUBI && event.keycode == VK_UP))) {
        if (auto edited = edit_wubi_sentence(event)) return *edited;
    }

    // A language tap can commit the current candidate through AsciiComposer.
    // A highlighted group option is only a preview, never a prefix of the sentence.
    if (wubi_edit_ && !wubi_edit_->options.empty() &&
        ascii_composer_.get_binding(event.keycode) == AsciiModeSwitchStyle::CANDIDATE) {
        const bool switching = event.keycode == VK_CAPITAL
            ? !event.is_key_up && event.is_caps_lock()
            : event.is_key_up && ascii_composer_.language_switch() &&
              ascii_composer_.release_of(event.keycode, runtime_->config().shortcut_hold_ms) != ModifierRelease::kNone;
        if (switching) leave_wubi_edit(false);
    }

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
        // As the style shortcut below (nothing when the language has one method ticked).
        if (!style_key_has_target(opts)) break;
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
    // by the AsciiComposer above). Its key-up is swallowed like the style shortcut's. One language
    // ticked: not used, the key reaches the program (issue #62).
    if (!event.is_key_up && ascii_toggle_shortcut_.matches(event) &&
        ascii_composer_.language_switch()) {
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
    // style (full pinyin, Wubi, shuangpin; the server applies it). With one method ticked for the
    // language the key is not taken: it reaches the program (issue #62).
    if (!event.is_key_up && english_style_shortcut_.matches(event) && style_key_has_target(opts)) {
        record_total_us(trace_, total_start, trace_enabled_);
        if (handled_shortcut_key_ == 0) {
            handled_shortcut_key_ = event.keycode;
            return opts.chinese_mode ? ProcessResult::CYCLE_INPUT_STYLE
                                     : ProcessResult::TOGGLE_ENGLISH_STYLE;
        }
        return ProcessResult::INPUT_MODE_SHORTCUT_HANDLED;
    }

    // Issue #69: Down opening the expanded panel, and the keys of the open panel.
    // Zhuyin: Down opens its candidate window (ZHUYIN_JYUTPING_DESIGN §5), not the panel.
    if (!zhuyin_ || context_.expanded_panel().open) {
        ProcessResult expanded = ProcessResult::ACCEPTED;
        if (handle_expanded_key(event, &expanded)) {
            record_total_us(trace_, total_start, trace_enabled_);
            return expanded;
        }
    }

    // Learning mode: Ctrl+number types that candidate's translation (docs/learning-mode.md), and
    // with learning.digits_type_translation the keys trade places: the number types the
    // translation, Ctrl+number the candidate. The numbers are 1..9, and 0 for the tenth where 0
    // picks it (ten candidates on the page, not in Symbol mode). Without a translation nothing
    // is typed. While typing Ctrl+0..9 is ours either way, so it never reaches the application
    // (a browser would switch tabs); auto-repeat and the key-up are swallowed too.
    const Config* config = runtime_ ? &runtime_->config() : nullptr;
    const bool learning_keys = learning_number_keys();
    const bool swapped_keys = learning_number_keys_swapped();
    const bool zero_picks = !SymbolProcessor::is_active(context_) &&
                            context_.selectable_candidate_count() >= 10;
    // Zhuyin: digits are its keys while the candidate window is shut (大千 1 = ㄅ).
    const bool digits_typed = UvModeProcessor::digits_are_input(context_) ||
                              (zhuyin_ && !context_.zhuyin.window_open);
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
    // F1 error state (no candidate matches the aux code): neither the number nor Ctrl+number picks
    // a candidate or types its translation; eaten, the key-up too. The literal sentence's own pick key
    // (user 2026-12-08: the number, Ctrl+number with digits_type_translation) still picks it.
    const bool literal_pick = digit_index >= 0 && !event.is_shift() && !event.is_alt() &&
                              digit_index == context_.aux_error_literal_index();
    if (learning_keys && !event.is_key_up && !event.is_alt() && !event.is_shift() &&
        digit_index >= 0 && context_.aux_error() &&
        !(literal_pick && (picking_by_ctrl_digit_ || event.is_ctrl() == swapped_keys))) {
        record_total_us(trace_, total_start, trace_enabled_);
        handled_shortcut_key_ = event.keycode;
        return ProcessResult::ACCEPTED;
    }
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
        translation_request_ = context_.page_offset() + digit_index;  // a global index
        return ProcessResult::COMMIT_TRANSLATION;
    }

    // Application and system shortcuts own modified key combinations unless
    // CxxIME matched an explicit shortcut above.
    if ((event.is_ctrl() || event.is_alt()) && !moves_by_character(event)) {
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

    // Issue #76: a table method's temporary pinyin, its lead key typed with nothing composed (before
    // the idle punctuation and / symbol input: the lead key is a mark, ` by default).
    if (table_pinyin_trigger(event, opts)) {
        table_pinyin_input_.clear();  // a new query: the pinyin dictionary may have learned since
        context_.start_composition(CompositionScheme::kTablePinyin, std::string(1, table_keys_.pinyin_lead), 1);
        context_.reset_pagination();
        context_.clear_translation();
        record_total_us(trace_, total_start, trace_enabled_);
        return ProcessResult::ACCEPTED;
    }

    // Full-shape mode is an explicit literal-symbol input mode. Handle idle main-keyboard
    // symbols before the backslash Symbol trigger: their value in the full-width punctuation
    // table (issue #43), where an English value is the key itself, left to the application.
    if (!event.is_key_up && !context_.is_composing() && opts.full_shape && normalized &&
        is_ascii_symbol(*normalized) && !is_numpad_text_key(event.keycode) &&
        !table_code_key(event, opts)) {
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

    // F1: the aux codes' table taken away (both switches off on the server) or without the scheme:
    // the codes' keys become text, nothing typed is lost (design §3.4).
    if (!event.is_key_up && context_.composition().active().has_codes() &&
        !context_.composition().active().phrase_gathered() && !aux_data_ready(config)) {
        context_.enter_inline_ascii(true);
        context_.clear_translation();
        context_.reset_pagination();
    }

    // Enter always submits the exact active preedit without changing the persistent mode.
    // (Zhuyin: Enter commits the sentence shown, ZhuyinProcessor.)
    if (!event.is_key_up && event.keycode == VK_RETURN && context_.is_composing() && !zhuyin_) {
        const CompositionScheme scheme = context_.composition().active().scheme;
        const std::string typed = context_.composition().active().input;
        const bool finalized = context_.finalize_raw(CommitSource::kRawCodePreserveCase);
        // Issue #85: letters typed in full pinyin and committed as they are (wokao + Enter) are
        // an English word, learned as in English mode. Not in shuangpin or Wubi, whose raw keys
        // (nihk, aaaa) are not words. Nothing converted, no aux code (a private box: see
        // learn_english_commit).
        const PinyinResourceSet* resources = active_pinyin_resources();
        const bool full_pinyin = scheme == CompositionScheme::kPinyin &&
                                 (!resources || resources->kind() == PinyinSchemeKind::kFullPinyin);
        if (finalized && full_pinyin && context_.committed_text == typed) {
            learn_english_commit(typed, typed);
        }
        apply_commit_learning_plan();
        ascii_composer_.finish_temporary_ascii();
        record_total_us(trace_, total_start, trace_enabled_);
        return ProcessResult::COMMITTED;
    }

    // Full pinyin and Wubi's temporary pinyin use u/v. Shuangpin and the
    // other tables use Shift+U/V before Shift+letter starts English.
    if (const std::optional<char> prefix = uv_mode_trigger(event, opts)) {
        uv_input_.clear();
        uv_complete_english_ = event.is_shift() && completes_english(opts);
        context_.start_composition(CompositionScheme::kUvMode, std::string(1, *prefix), 1);
        context_.reset_pagination();
        TranslationResult translated = translate_current_composition(per_query_deadline);
        if (translated.usable()) context_.update_translation(std::move(translated));
        else context_.clear_translation();
        record_total_us(trace_, total_start, trace_enabled_);
        return ProcessResult::ACCEPTED;
    }

    // PR #88: Shift+letter with nothing typed starts English or types the capital letter (the
    // method's own setting, Config::shift_letter).
    const bool type_capital = runtime_ && runtime_->config().shift_letter == "capital";
    const InlineAsciiResult inline_result = ascii_composer_.process_inline_ascii_composition(
        event, context_, opts.chinese_mode, type_capital);
    if (inline_result == InlineAsciiResult::kCommitted) {
        apply_commit_learning_plan();
        record_total_us(trace_, total_start, trace_enabled_);
        return ProcessResult::COMMITTED;
    }
    if (inline_result != InlineAsciiResult::kNotHandled) {
        if (inline_result == InlineAsciiResult::kResumeOrigin && context_.is_composing()) {
            context_.update_translation(translate_current_composition(per_query_deadline));
        }
        offer_shift_english(opts);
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

        // Other keys: reject (pass through to app), but for a symbol to pair (issue #63)
        record_total_us(trace_, total_start, trace_enabled_);
        return type_english_auto_pair(event, opts) ? ProcessResult::COMMITTED : ProcessResult::REJECTED;
    }

    bool wubi_continuation_commit = false;
    const bool symbol_trigger_enabled = symbol_input_enabled(opts);
    // A table whose code keys have / (行列) types it as a code.
    const bool symbol_trigger = symbol_trigger_enabled && !context_.is_composing() &&
                                SymbolProcessor::is_trigger(event) && !table_code_key(event, opts);
    const bool plain_main_zero = event.keycode == '0' && !event.is_shift();
    // Temporary pinyin's only mark is the syllable separator; the table's keys are not its own.
    const bool table_pinyin = UvModeProcessor::is_table_pinyin(context_);
    const bool processor_code_key = normalized && is_ascii_digit_or_symbol(*normalized) &&
                                    (table_pinyin ? *normalized == '\''
                                                  : processor_ && processor_->accepts_code_key(event, context_));
    std::optional<ProcessResult> routed_result;

    // F1 aux state: the numeric keypad is eaten (it would turn the composition into inline ASCII);
    // in the error state every digit and symbol is too (nothing to commit), page keys aside.
    // (The error state also comes from uppercase letters read as an aux code, outside the aux state; and
    // from a code inside the input (issue #96), where the keys of the pinyin still type: another code.)
    const bool types_on = processor_code_key && !context_.composition().active().aux_marks.empty();
    routed_result = process_character_key(event);
    if (!routed_result && !event.is_key_up && normalized &&
        (((context_.aux_active() || context_.correcting()) && is_numpad_text_key(event.keycode)) ||
         (context_.aux_error() && is_ascii_digit_or_symbol(*normalized) && !literal_pick && !types_on &&
          page_key(event, context_) == PageKey::kNone))) {
        record_total_us(trace_, total_start, trace_enabled_);
        return ProcessResult::ACCEPTED;
    }

    // Before the key is typed as punctuation.
    if (!routed_result) routed_result = process_phrase_gather_key(event, processor_code_key);

    // A table's code key typed with Shift ("a_1"): only where a code of the table goes on with it, else
    // it is punctuation as always.
    if (!routed_result && mode_ == InputMode::WUBI && !table_pinyin && context_.is_composing() &&
        context_.composition_scheme() == scheme_for_mode(mode_) && event.is_shift() && normalized &&
        is_ascii_digit_or_symbol(*normalized) && table_keys_.is_code(*normalized) &&
        context_.active_input().size() < table_keys_.full_length &&
        context_.preedit_cursor() == context_.active_input().size()) {
        auto* table = dynamic_cast<WubiTranslator*>(translator_.get());
        if (table && table->has_code(context_.active_input() + *normalized)) {
            context_.insert_preedit(*normalized);
            routed_result = ProcessResult::ACCEPTED;
        }
    }

    if (!routed_result && context_.composition_scheme() != CompositionScheme::kSymbol &&
        context_.composition_scheme() != CompositionScheme::kInlineAscii &&
        context_.composition_scheme() != CompositionScheme::kUvMode &&
        context_.is_composing() &&
        !processor_code_key &&
        normalized && is_ascii_digit_or_symbol(*normalized) &&
        !is_main_candidate_command(event, context_,
                                   mode_ == InputMode::WUBI && !table_pinyin ? &table_keys_ : nullptr)) {
        routed_result =
            type_into_composition(*normalized, is_numpad_text_key(event.keycode), opts);
    }

    // A table's code key after a full code (a letter, or ; , . / of some tables; not with CapsLock).
    const char table_code = !event.is_caps_lock() && table_code_key(event, opts)
                                ? plain_key_char(event) : 0;
    // 空码前顶屏 (the table's commit_before_empty_code): does the code with this key still have
    // candidates, in the table or as (the start of) a custom phrase's code?
    bool code_continues = true;
    if (table_code != 0 && WubiInputPolicy::looks_ahead(context_.composition_scheme(), context_.active_input(),
                                                        context_.preedit_cursor(), context_.translation(),
                                                        runtime_->config())) {
        if (auto* table = dynamic_cast<WubiTranslator*>(translator_.get())) {
            const std::string code = context_.active_input() + table_code;
            const auto phrases = CustomPhraseTable::shared();
            code_continues = table->has_code(code) ||
                             (runtime_->config().phrases.enable && phrases && phrases->has_code_starting_with(code));
        }
    }
    const WubiFifthKeyAction fifth_key_action = table_code != 0
        ? WubiInputPolicy::fifth_key_action(context_.composition_scheme(),
                                            context_.active_input(), context_.preedit_cursor(),
                                            context_.translation(), runtime_->config(),
                                            table_code, code_continues)
        : WubiFifthKeyAction::kNone;
    if (!routed_result && fifth_key_action == WubiFifthKeyAction::kCommitFirstAndRestart) {
        const CandidateEntry* first = context_.candidate_entry(0);
        if (first && finalize_selection(*first)) {
            context_.start_composition(scheme_for_mode(mode_), std::string(1, table_code), 1);
            wubi_continuation_commit = true;
            routed_result = ProcessResult::ACCEPTED;
        }
    } else if (!routed_result && fifth_key_action == WubiFifthKeyAction::kRestartAfterMiss) {
        context_.start_composition(scheme_for_mode(mode_), std::string(1, table_code), 1);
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
    } else if (UvModeProcessor::is_active(context_) || table_pinyin) {
        result = uv_processor_.process_key(event, normalized, context_);
    } else if (zhuyin_ && is_modifier_key(event.keycode)) {
        result = ProcessResult::REJECTED;  // alone it leaves zhuyin's open window as it is (Shift, then a mark)
    } else {
        // Z6 逐字式: the next syllable's key commits the character highlighted (or the first) first.
        const char typed = plain_key_char(event);
        const bool digit_picks_here = typed >= '0' && typed <= '9' && context_.zhuyin.window_open;
        if (zhuyin_ && context_.is_composing() && context_.zhuyin.by_char && !context_.zhuyin.syllables.empty() && typed != 0 &&
            !digit_picks_here && !event.is_key_up && processor_->accepts_code_key(event, context_)) {
            const CandidateEntry* chosen = context_.highlighted_entry();
            if (chosen == nullptr) chosen = context_.candidate_entry(0);
            wubi_continuation_commit = chosen != nullptr && finalize_selection(*chosen);
        }
        context_.note_corrected(corrected_characters());
        result = processor_->process_key(event, context_);
    }
    if (result == ProcessResult::CANDIDATE_SELECTED) {
        // An English word among Chinese candidates gets no trailing space (that is English mode's); the
        // spaces between it and the words next to it are engine.auto_space's (word_gap.h).
        const std::optional<int> requested = context_.take_requested_candidate_selection();
        if (!requested || !dispatch_candidate_selection(*requested, per_query_deadline, context_.lock_requested())) {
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
    if (zhuyin_ && context_.zhuyin.ended && result == ProcessResult::ACCEPTED) recut_zhuyin();
    const bool input_changed = context_.preedit_revision() != input_revision_before;
    if (input_changed) {
        // Reopening a prefix prepends codes, so group choices no longer line up.
        if (context_.composition().converted_segments().size() < segments_before) wubi_choices_.clear();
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
        } else if (type_english_auto_pair(event, opts)) {
            result = ProcessResult::COMMITTED;  // English punctuation to pair (issue #63)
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
        // Pinyin and Wubi PageDown: translate_later_page past the deadline too (issue #57 §3.2b): a page seq
        // holds is shown, a pool to build counts as cut, so the next PageDown builds it without the deadline.
        const bool later_paging = refresh_candidates && next_page_requested && !input_changed && !append_raw &&
                                  method_traits_for(context_.composition_scheme()).page_frame;
        if (refresh_candidates) {
            // Skip translate if deadline already expired (e.g. slow ascii_composer/processor)
            if (per_query_deadline.enabled && per_query_deadline.expired() && !later_paging) {
                if (trace_enabled_) {
                    trace_.deadline_exceeded = true;
                    trace_.truncated = true;
                }
                if (input_changed) {
                    show_no_list(per_query_deadline);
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
                // Pinyin and Wubi: the paging seq (issue #57 §3.2b); symbols and U/V mode page their
                // own fixed lists. The seq decides where pinyin and Wubi end: a first page that says it is
                // the end may leave out what the pool holds (nv: rare characters; §3.2b.4 item 7).
                if (visible_count > 0 &&
                    (later_paging || candidate_extent_may_continue(current_extent, target_offset))) {
                    TranslationResult translated =
                        later_paging
                            ? translate_later_page(per_query_deadline, visible_count, target_offset)
                            : translate_composition(context_.composition(),
                                                    context_.page_index() + 1, target_offset,
                                                    per_query_deadline);
                    if (translated.usable() && !translated.entries.empty()) {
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
                list_current_composition(per_query_deadline);
            }
        }
        if (trace_enabled_) {
            trace_.candidate_count = context_.candidate_count();
            trace_.candidate_known_count = context_.translation().extent.known_count;
            trace_.candidate_extent_state =
                static_cast<uint32_t>(context_.translation().extent.state);
            trace_.candidate_extent_complete = context_.translation().extent.complete ? 1u : 0u;
            trace_.navigation_outcome = navigation_outcome;
            trace_.continuation_effort = paging_stats_.key_builds > 0 ? context_.paging_state().pool_effort : 0;
            trace_.page_index = context_.page_index();
        }

        // A phrase waits for the gather key after this code (#97): the table's rules below leave the code
        // open, as they do for a phrase of the code itself.
        const bool gather_phrase_next = has_gather_phrase(context_.active_input());
        // Auto-commit a unique 4-code Wubi candidate in Wubi or mixed mode.
        if ((refresh_candidates || previous_page_applied) && !append_raw && !gather_phrase_next &&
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
        // empty_code "clear": a table code without candidates goes at once (issue #76).
        if (refresh_candidates && input_changed && !append_raw && !gather_phrase_next &&
            result == ProcessResult::ACCEPTED && context_.is_composing() &&
            WubiInputPolicy::should_clear_empty_code(context_.composition_scheme(),
                                                     context_.translation(),
                                                     runtime_->config())) {
            context_.reset();
        }
    }
    // Z5: the zhuyin sentence and the words at the caret.
    if (zhuyin_ && !event.is_key_up && context_.is_composing() && !context_.zhuyin.empty()) {
        refresh_zhuyin(input_changed, per_query_deadline);
    }
    // 逐字式: the character went even when the key then types nothing (a tone with no syllable).
    if (wubi_continuation_commit && (result == ProcessResult::ACCEPTED || (zhuyin_ && result == ProcessResult::REJECTED))) {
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
    // F1 error state: no candidate to commit (the key is eaten before it gets here).
    if (context.aux_error()) return;
    // Zhuyin (issue #62 Z4): the sentence as shown, symbols still typed included, then the mark.
    // 逐字式 (Z6): the character highlighted. After a sentence and a mark come no next words, after a character they do.
    if (context.composing_zhuyin()) {
        const bool by_char = context.zhuyin.by_char;
        context.commit_zhuyin();
        context.committed_text += output;
        if (!by_char) context.set_commit_source(CommitSource::kRawCodePretransformed);
        return;
    }
    const int selectable_count = context.selectable_candidate_count();
    if (context.is_composing() && selectable_count > 0) {
        int index = context.highlighted();
        if (index < 0 || index >= selectable_count) {
            index = 0;
        }
        // Issue #69: the cell the expanded panel highlighted when this key closed it, else the
        // page's highlight.
        const CandidateEntry* chosen = expanded_choice_ ? &*expanded_choice_ : nullptr;
        const CandidateEntry* entry = chosen ? chosen : context.candidate_entry(index);
        if (entry && context.commit_entry(*entry)) {
            context.committed_text += output;
            context.set_commit_source(CommitSource::kCandidate);
        } else {
            context.set_commit_source(CommitSource::kRawCodePreserveCase);
            auto committed = context.commit_with_source(chosen);
            context.committed_text = std::move(committed.first) + output;
            context.set_commit_source(CommitSource::kRawCodePreserveCase);
        }
    } else if (context.is_composing()) {
        const CommitSource source =
            context.only_converted() ? CommitSource::kCandidate : CommitSource::kRawCodePreserveCase;
        context.set_commit_source(CommitSource::kRawCodePreserveCase);
        auto committed = context.commit_with_source();
        context.committed_text = std::move(committed.first) + output;
        context.set_commit_source(source);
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
    if (context.active_input().empty() && !context.only_converted() && output == "\xE3\x80\x82" /* 。 */ &&
        std::isdigit(static_cast<unsigned char>(context.last_committed_char))) {
        // The period right after a number is a decimal point (3.14, issue #32).
        output = opts.full_shape ? OutputComposer::to_full_width('.') : std::string(".");
    } else if ((output != key || context.is_composing()) &&
               commit_key_auto_pair(context, *normalized, opts)) {
        return true;  // issue #63: with its pair, or over the closer after the caret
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
    // F1 error state: nothing is committed or joined (eaten before it gets here).
    if (context_.aux_error()) return ProcessResult::ACCEPTED;
    // Zhuyin: the sentence shown, then what the key types (its keys never join as text).
    if (zhuyin_ && !context_.zhuyin.empty()) {
        commit_with_punctuation(context_, literal ? std::string(1, ch) : key_value(ch, opts, context_, true));
        return ProcessResult::COMMITTED;
    }
    std::string value = literal ? std::string(1, ch) : key_value(ch, opts, context_, false);
    const bool english = is_ascii_text(value);
    const bool has_candidates = context_.candidate_count() > 0;
    // After a locked part (issue #96) there is no code to join: it is committed as a candidate is.
    const bool joins = !context_.only_converted() &&
                       ((english && joins_code(ch, opts)) || (!has_candidates && !opts.full_shape));
    if (literal || joins) {
        if (!english) value.assign(1, ch);
        // F1: the aux codes' keys join as text too; with them the text's 256 bytes count.
        const CompositionState& state = context_.composition();
        const std::size_t aux_text = state.aux_suffix().size();
        const std::size_t text_size = state.text_size() + value.size();
        if (state.raw_input_size() + aux_text + value.size() <= kMaxInputCodeLength &&
            (!state.active().has_codes() || text_size < kCandidateTextCapacity)) {
            context_.enter_inline_ascii(true);
            for (const char c : value) context_.insert_preedit(c);
            context_.clear_translation();
            context_.reset_pagination();
        }
        return ProcessResult::ACCEPTED;
    }
    if (!commit_key_auto_pair(context_, ch, opts)) {
        commit_with_punctuation(context_, key_value(ch, opts, context_, true));
    }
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

    // Step 4: commit (issue #63: with its pair, or over the closer after the caret)
    if (!commit_auto_pair(context, output, std::string(), opts)) {
        commit_with_punctuation(context, output);
    }
    CXXIME_LOG(L"handle_full_shape: '%c' -> full-width", ch);
    return true;
}

bool Engine::commit_auto_pair(Context& context, const std::string& value, const std::string& entry_close,
                              const OutputOptions& opts) {
    if (!opts.auto_pair || !opts.caret.readable || context.aux_error()) return false;
    // A composition is committed first: a word then stands before the symbol.
    const bool word_before = context.is_composing() || is_word_unit(opts.caret.before);
    const std::optional<AutoPair> pair = auto_pair(value, entry_close, word_before, opts.caret.after);
    if (!pair) return false;
    commit_with_punctuation(context, pair->open);  // the candidate or the code first, as before
    if (context.is_composing()) return true;       // not all of it went in: the open half alone
    context.committed_text += pair->close;
    caret_shift_ = pair->caret_shift;
    CXXIME_LOG(L"auto pair: '%S' '%S' caret %d", pair->open.c_str(), pair->close.c_str(), caret_shift_);
    return true;
}

bool Engine::commit_key_auto_pair(Context& context, char ch, const OutputOptions& opts) {
    const PunctEntry* entry = punctuation_entry(ch, opts);
    if (entry && entry->type == PunctType::ALTERNATIVES) return false;
    const std::string entry_close =
        entry && entry->type == PunctType::PAIR && entry->pair.size() == 2 ? entry->pair[1] : std::string();
    return commit_auto_pair(context, key_value(ch, opts, context, false), entry_close, opts);
}

bool Engine::type_english_auto_pair(const KeyEvent& event, const OutputOptions& opts) {
    if (event.is_key_up || event.is_ctrl() || event.is_alt() || context_.is_composing() ||
        is_numpad_text_key(event.keycode)) {
        return false;
    }
    const std::optional<char> ch = normalize_ascii_key(event);
    return ch && is_ascii_symbol(*ch) && commit_auto_pair(context_, std::string(1, *ch), std::string(), opts);
}

const Context& Engine::context() const {
    return context_;
}

Context& Engine::context() {
    return context_;
}

std::string Engine::typed_aux_code() const {
    if (!runtime_) return {};
    const CompositionState& state = context_.composition();
    std::size_t typed_begin = 0;
    if (!effective_aux_constraint(runtime_->config(), state, &typed_begin).active) return {};
    // The lead key's letters (lowercase), or the uppercase letters as typed.
    return state.active().aux_active ? state.active().aux : state.active().input.substr(typed_begin);
}

std::size_t Engine::typed_aux_input_bytes() const {
    if (!runtime_) return 0;
    const CompositionState& state = context_.composition();
    if (state.active().aux_active) return 0;  // its letters follow the input (CompositionState::aux_suffix)
    std::size_t typed_begin = 0;
    if (!effective_aux_constraint(runtime_->config(), state, &typed_begin).active) return 0;
    return state.active().input.size() - typed_begin;
}

std::vector<std::string> Engine::shown_hints(const std::vector<CandidateEntry>& entries) const {
    std::vector<std::string> hints;
    hints.reserve(entries.size());
    for (const CandidateEntry& entry : entries) hints.push_back(entry.hint);
    if (!runtime_) return hints;
    const Config& config = runtime_->config();
    // Both ways of typing it (typed_aux_code): the aux state of the lead key, and uppercase
    // letters right after the code (the bug of 2026-12-09: shiR filtered the candidates but
    // showed no codes).
    const std::string typed = typed_aux_code();
    const bool aux = !typed.empty();
    // advanced.aux_code is the master switch (F8 §5.1): off, "show the code" does nothing either.
    const bool show = config.advanced.aux_code && config.advanced.aux_code_show &&
                      context_.composition_scheme() == CompositionScheme::kPinyin;
    if (!aux && !show) return hints;
    const std::shared_ptr<const AuxCodeTable> table = AuxCodeTable::shared(config.advanced.aux_code_scheme);
    AuxScheme scheme = AuxScheme::kComponents;
    if (!table || !parse_aux_scheme(config.advanced.aux_code_scheme, &scheme) ||
        !table->ready_for(config.advanced.aux_code_scheme)) {
        return hints;
    }
    const AuxMatchMode mode = aux_match_mode(config, context_.composition());
    std::string lower = typed;
    for (char& c : lower) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const Candidate& candidate = entries[i].candidate;
        std::string& hint = hints[i];
        // The literal sentence (是R, 是VQ; also in the error state) is the letters themselves.
        if (candidate.literal_letters || candidate.word_follower || entries[i].raw_input) continue;
        if (aux) {
            const AuxMatch match = table->match(candidate.text, lower, scheme, mode);
            if (match.matched && match.character != 0) {
                hint = aux_code_hint_with(hint, typed);
                continue;
            }
        }
        if (!show) continue;
        // One character: its usual code.
        char32_t character = 0;
        int count = 0;
        for_each_code_point(candidate.text, [&](std::uint32_t cp) {
            character = static_cast<char32_t>(cp);
            ++count;
        });
        if (count != 1 || character < 0x80) continue;
        const std::vector<std::string_view> codes = table->codes(character, scheme);
        if (codes.empty()) continue;
        std::string code(codes.front());
        if (hint.empty()) {
            hint = std::move(code);
        } else {
            // "gc · zhāng"; past the comment's room the code is left out.
            std::string merged = code + " · " + hint;
            if (merged.size() < kCandidateCommentCapacity) hint = std::move(merged);
        }
    }
    return hints;
}

bool Engine::select_candidate(int index) {
    if (index < 0 || index >= context_.candidate_count()) {
        return false;
    }
    if (wubi_edit_ && !wubi_edit_->options.empty()) return pick_wubi_edit(index);
    // Z5: a word of the zhuyin window at the caret stays fixed in the sentence (nothing is committed).
    ZhuyinComposition& zhuyin = context_.zhuyin;
    if (zhuyin_ && zhuyin.window_open && zhuyin_picks_shown_) {
        if (!zhuyin_pick(zhuyin, zhuyin.pick_first + static_cast<std::size_t>(index))) return false;
        refresh_zhuyin(false, QueryDeadline::from_now(query_deadline_ms_));
        return true;
    }
    if (english_composing_ && context_.shift_english()) return pick_english(index) == ProcessResult::COMMITTED;
    // Only English mode spaces a word picked by the mouse (issue #28); among Chinese candidates
    // it goes alone.
    const CandidateEntry* chosen = context_.candidate_entry(index);
    const bool english_word = english_composing_ && chosen &&
                              chosen->candidate.source == CandidateSource::kEnglish;
    if (!dispatch_candidate_selection(index, QueryDeadline::from_now(query_deadline_ms_))) {
        return false;
    }
    if (!context_.is_composing()) {
        wubi_edit_.reset();
        if (english_word) context_.committed_text += english_auto_space();
        apply_commit_learning_plan();
    }
    return true;
}

ProcessResult Engine::commit_translation(int index, const std::string& translation,
                                         bool spaced) {
    const std::optional<CandidateEntry> entry = candidate_at(index);
    const auto* action = entry ? std::get_if<TextSelectionAction>(&entry->selection) : nullptr;
    if (!action || translation.empty() ||
        action->consumed_input_bytes > context_.active_input().size()) {
        return ProcessResult::ACCEPTED;
    }
    // The confirmed parts as any commit spaces them (engine.auto_space); never a space before the
    // translation (learning.space_languages puts one after it).
    std::string text = context_.composition().converted_text(context_.word_spacing());
    text += translation;
    ActiveSegment rest = context_.composition().active().after(action->consumed_input_bytes);
    rest.cursor = rest.input.size();
    const bool english = english_composing_;
    // The input ends here: a translation into a language written with spaces gets the space of
    // engine.auto_space after it (issue #28).
    if (spaced && (rest.input.empty() || english) && runtime_ && runtime_->config().auto_space) {
        text += ' ';
    }
    reset_composition_state();
    context_.close_expanded_panel();
    if (!rest.input.empty() && !english &&
        context_.start_composition(scheme_for_mode(mode_), rest.input, rest.cursor)) {
        if (rest.has_codes()) context_.restore_active(std::move(rest));
        list_current_composition(QueryDeadline::from_now(query_deadline_ms_));
    }
    context_.committed_text = std::move(text);
    context_.set_commit_source(CommitSource::kCandidate);
    return ProcessResult::COMMITTED;
}

std::string Engine::get_commit_text() {
    std::string text = context_.committed_text;
    remember_commit(text);
    reset_composition_state();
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
    const auto* sentence = wubi_edit_ && wubi_edit_->revision == context_.preedit_revision()
                               ? &wubi_edit_->sentence : nullptr;
    auto result = context_.commit_with_source(sentence);
    wubi_edit_.reset();
    apply_commit_learning_plan();  // first: 造词 matches the commit with what it picked
    remember_commit(result.first);
    english_composing_ = false;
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
    swallow_repeat_key_ = 0;
}

void Engine::clear_composition() {
    reset_composition_state();
    handled_shortcut_key_ = 0;
    swallow_repeat_key_ = 0;
}

void Engine::reset_composition_state() {
    rank_plugin_ = {};
    compose_plugin_ = {};
    choice_page_ = {};
    phrase_time_input_.clear();
    wubi_edit_.reset();
    wubi_choices_.clear();
    context_.reset();
    kept_.reset();
    lattice_.reset();
    english_composing_ = false;
    ascii_composer_.finish_temporary_ascii();
}

// ---- Who serves word choice and sentence composition (model_provider.h) ----
// A first page passes through the built-in model's pass, the built-in composition step, the compose
// plugin and the rank plugin, in that order (translate_composition).

ModelProviderInfo Engine::stage_info(ModelScenario scenario, bool plugin) const {
    if (scenario == ModelScenario::kNext || !plugin) return builtin_provider_info(scenario);
    std::string id;
    if (runtime_) {
        id = scenario == ModelScenario::kRank ? runtime_->config().plugins.rank : runtime_->config().plugins.compose;
    }
    return plugin_provider_info(scenario, id);
}

bool Engine::stage_active(ModelScenario scenario, bool plugin, CompositionScheme scheme, bool direct_aux) const {
    direct_aux = direct_aux || direct_aux_pass_;
    if (!runtime_ || scenario == ModelScenario::kNext) return false;
    const Config& config = runtime_->config();
    // The scenario's switch (issue #95: laya.rank, laya.compose) holds the built-in model and the plugin alike.
    if (!(scenario == ModelScenario::kRank ? config.laya.rank : config.laya.compose)) return false;
    // The built-in model: no plugin chosen for the scenario (a chosen plugin replaces the model, even while
    // it cannot answer).
    // Neither for a method the models cannot read (MethodTraits::models); the plugins read Mandarin pinyin
    // (MethodTraits::model_plugins: not jyutping).
    const auto& method = method_traits_for(scheme);
    if (!method.models || (method.supports_sentence_groups && config.wubi_sentence_input())) return false;
    if (!plugin) {
        // Traditional's shape tables (wubi86-hant, cangjie, array, imported ones) keep the table's order
        // (user 2026-12-18; lakg: 國號 before 國), all but Quick, where a code has many characters (user
        // 2026-12-22). A plugin the user chose still ranks them all; Simplified Wubi keeps the model.
        if (scheme == CompositionScheme::kWubi && types_traditional(config) && !types_quick(config)) return false;
        // Jyutping: the plugins are off, so the model stays on with one chosen.
        // Issue #93: the direct aux reading is the built-in model's, a plugin chosen or not.
        return !plugin_chosen(config, scenario) || !method.model_plugins || direct_aux;
    }
    if (!method.model_plugins || direct_aux) return false;
    // A plugin: chosen by the settings, then usable by the host and allowed in this box. Compose: pinyin
    // readings only (the composer makes the sentences).
    if (scenario == ModelScenario::kCompose && !method.pinyin_readings) return false;
    PluginRanker* host = scenario == ModelScenario::kRank ? plugin_ranker_ : plugin_composer_;
    return plugin_chosen(config, scenario) && host && may_use_plugins() && host->active();
}

ModelProviderInfo Engine::serving_provider(ModelScenario scenario, CompositionScheme) const {
    // The settings choose, the host's state does not: a chosen plugin serves the scenario (with the
    // default page when it cannot answer now), the built-in model never takes over from it.
    const bool plugin = scenario != ModelScenario::kNext && runtime_ && plugin_chosen(runtime_->config(), scenario);
    return stage_info(scenario, plugin);
}

TranslationResult Engine::translate_current_composition(const QueryDeadline& deadline) {
    if (!context_.page_index() && !context_.page_offset()) {
        return translate_first_page(context_.composition(), deadline);
    }
    return translate_composition(context_.composition(), context_.page_index(),
                                 context_.page_offset(), deadline);
}

void Engine::list_current_composition(const QueryDeadline& deadline) {
    TranslationResult translated = translate_current_composition(deadline);
    if (translated.usable()) {
        context_.update_translation(std::move(translated));
    } else {
        show_no_list(deadline);
    }
}

void Engine::show_no_list(const QueryDeadline& deadline) {
    TranslationResult nothing;
    if (deadline.expired()) nothing.status = TranslationStatus::kFailed;
    if (context_.composition().active().has_codes()) nothing.set_aux_error();
    context_.clear_translation();
    context_.update_translation(std::move(nothing));
}

TranslationResult Engine::translate_with_codes(TranslationRequest& request) {
    TranslationResult result = translator_->translate(request);
    // No character has the code, or none is read with those that stay (the sentence shown was of a reading that
    // is not used under codes, a typo's; or the letters of a corrected one changed).
    const SlotAuxConstraint corrected = request.slots.without_kept();
    if (result.aux_error && corrected.marks.size() < request.slots.marks.size()) {
        request.slots = corrected;
        result = translator_->translate(request);
    }
    const SlotAuxConstraint codes = corrected.codes_only();
    if (!result.aux_error || codes.marks.size() == corrected.marks.size()) return result;
    // The corrected characters that cannot stand there go, the others stay: from the codes alone, each comes back
    // that a sentence can hold with those before it.
    request.slots = codes;
    for (const SlotAux& mark : corrected.marks) {
        if (!mark.is_character()) continue;
        TranslationRequest with = request;
        with.span_scorer = nullptr;
        with.slots.add(mark);
        if (with.slots.marks.size() == corrected.marks.size()) break;  // all of them: tried above
        if (!translator_->translate(with).aux_error) request.slots = std::move(with.slots);
    }
    return translator_->translate(request);
}

TranslationResult Engine::translate_letters(CompositionScheme scheme, const std::string& letters,
                                            const SlotAuxConstraint& slots, const QueryDeadline& deadline) {
    if (!translator_) return {};
    TranslationRequest request;
    request.scheme = scheme;
    request.input = letters;
    request.slots = slots;
    request.page_size = runtime_->config().page_size;
    request.policy = translation_policy_;
    QueryBudget budget = make_budget(static_cast<int>(letters.size()), request.page_size);
    budget.deadline = deadline;
    request.budget = &budget;
    scratch_.reset_for_query();
    request.scratch = &scratch_;
    return translate_with_codes(request);
}

Engine::LiteralRead Engine::append_literal_letters(SpacedText& sentence, CompositionScheme scheme,
                                                   const std::string& text, const SlotAuxConstraint& slots,
                                                   const QueryDeadline& deadline) {
    std::size_t at = 0;
    while (at < text.size()) {
        const bool letters = is_uppercase_letter(text[at]);
        std::size_t end = at;
        while (end < text.size() && is_uppercase_letter(text[end]) == letters) ++end;
        const std::string part = text.substr(at, end - at);
        const SlotAuxConstraint part_slots = slots.part(at, end);
        at = end;
        if (letters) {  // capitals typed with Shift: an English word (PPT, CEO)
            sentence.append(part, true, true);
            continue;
        }
        // No model: the first candidate covering the part, else the part as typed.
        const TranslationResult result = reads_by_lattice(scheme) ? read_letters_by_lattice(part, part_slots)
                                                                  : translate_letters(scheme, part, part_slots, deadline);
        const auto covering = std::find_if(result.entries.begin(), result.entries.end(), [&](const CandidateEntry& entry) {
            return consumed_input(entry) == part.size();
        });
        if (covering != result.entries.end()) {
            const bool english = english_candidate_text(covering->candidate);
            sentence.append(covering->candidate.text, english, english);
        } else if (part_slots.on()) {
            return result.aux_error ? LiteralRead::kCodeError : LiteralRead::kUnread;
        } else {
            sentence.append_as_typed(part);
        }
    }
    return LiteralRead::kRead;
}

TranslationResult Engine::translate_literal_letters(const CompositionState& state, int page_index, int page_offset,
                                                    const QueryDeadline& deadline, int paging, uint32_t paging_effort,
                                                    bool later_pages) {
    const std::string& input = state.active().input;
    // Its parts are translated as inputs of their own: no long-pinyin page fill for them.
    struct PartGuard {
        bool& flag;
        bool saved;
        ~PartGuard() { flag = saved; }
    } part_guard{literal_letters_part_, literal_letters_part_};
    literal_letters_part_ = true;
    const std::size_t first_letter = static_cast<std::size_t>(
        std::find_if(input.begin(), input.end(), is_uppercase_letter) - input.begin());
    const bool first_page = page_index == 0 && page_offset == 0 && paging == 0;
    const int page_size = runtime_->config().page_size;
    const SlotAuxConstraint slots = make_slot_aux(runtime_->config(), state).without_kept();

    // The input starts with a letter: it offers that letter alone.
    if (first_letter == 0) {
        TranslationResult result;
        result.page_index = page_index;
        result.page_offset = page_offset;
        result.page_size = page_size;
        if (first_page) result.entries.push_back(literal_letters_entry(input.substr(0, 1), 1));
        result.highlighted = result.entries.empty() ? -1 : 0;
        result.extent.state = CandidateExtentState::kExhausted;
        result.extent.complete = true;
        result.extent.known_count = page_offset + static_cast<int>(result.entries.size());
        return result;
    }

    // Aux codes on: the uppercase letters at the end, right after the code, are first an aux code
    // (the aux state of the part before them); page 1 ends with the literal sentence.
    {
        CompositionState aux_state;
        std::size_t aux_first = 0;
        if (uppercase_aux_state(runtime_->config(), state, &aux_state, &aux_first)) {
            TranslationResult result = translate_composition(aux_state, page_index, page_offset, deadline, paging,
                                                             paging_effort, later_pages);
            // The aux state's candidates spell the whole pinyin: here they take the letters too.
            const auto take_all = [&](std::vector<CandidateEntry>& entries) {
                for (CandidateEntry& entry : entries) {
                    if (auto* action = std::get_if<TextSelectionAction>(&entry.selection);
                        action && action->consumed_input_bytes == first_letter) {
                        action->consumed_input_bytes = input.size();
                    }
                }
            };
            take_all(result.entries);
            take_all(result.set_aside);
            result.segment_pages = false;
            if (first_page && result.usable()) {
                SpacedText sentence(context_.word_spacing().on);
                if (append_literal_letters(sentence, state.active().scheme, input, slots, deadline) ==
                    LiteralRead::kRead) {
                    make_room_for_one(result, page_size);
                    result.entries.push_back(literal_letters_entry(sentence.take(), input.size()));
                }
            }
            return result;
        }
    }

    // Literal letters: the first part's list, the whole input converted first.
    CompositionState part = state;
    part.truncate_input(first_letter);
    TranslationResult result =
        translate_composition(part, page_index, page_offset, deadline, paging, paging_effort, later_pages);
    result.segment_pages = false;
    if (slots.on() && result.aux_error) return result;  // a code no character has: no sentence to offer
    const SlotAuxConstraint rest_slots = slots.part(first_letter, input.size());
    // The later pages read the rest only for its error state.
    if (!result.usable() || (!first_page && !rest_slots.on())) return result;
    const auto covering = std::find_if(result.entries.begin(), result.entries.end(), [&](const CandidateEntry& entry) {
        return consumed_input(entry) == first_letter;
    });
    // Spaced as its parts will be committed (engine.auto_space: 用 PPT 做).
    SpacedText sentence(context_.word_spacing().on);
    LiteralRead first_read = LiteralRead::kRead;
    if (covering != result.entries.end()) {
        const bool english = english_candidate_text(covering->candidate);
        sentence.append(covering->candidate.text, english, english);
    } else {
        first_read = append_literal_letters(sentence, state.active().scheme, input.substr(0, first_letter),
                                            slots.within(first_letter), deadline);
    }
    const LiteralRead rest_read =
        append_literal_letters(sentence, state.active().scheme, input.substr(first_letter), rest_slots, deadline);
    if (rest_read == LiteralRead::kCodeError) {
        result.set_aux_error();
        return result;
    }
    if (!first_page || first_read != LiteralRead::kRead || rest_read != LiteralRead::kRead) return result;
    make_room_for_one(result, page_size);
    result.entries.insert(result.entries.begin(), literal_letters_entry(sentence.take(), input.size()));
    result.highlighted = 0;
    result.aux_error = false;
    return result;
}

namespace {

// Issue #96: whether aux letters may stand inside the input. Words with a code first (issue #116) include it: who
// types codes so types them there too.
bool letters_inside(const Config::AdvancedConfig& advanced) {
    return advanced.aux_direct_sentence || advanced.aux_direct_first;
}

// Issue #93: whether the last key also reads as an aux letter: an odd number of keys, a letter (never ';', a
// final in some schemes) after two keys at least, up to the switch's number of keys (0: any).
bool end_letter_due(const Config::AdvancedConfig& advanced, const std::string& input) {
    const std::size_t max_keys = static_cast<std::size_t>(advanced.aux_direct_max_keys);
    const bool in_reach = max_keys == 0 || input.size() <= max_keys ||
                          (letters_inside(advanced) &&
                           input.size() <= static_cast<std::size_t>(advanced.aux_sentence_max_keys));
    return in_reach && input.size() >= 3 && input.size() % 2 == 1 && input.back() >= 'a' && input.back() <= 'z';
}

// Issue #96 (letters_inside): how many of the keys may be aux letters after syllables, each after
// one of its own. Syllables are two keys, so one letter makes the number of keys odd and two even. 0: not read so.
int sentence_letters(const Config::AdvancedConfig& advanced, const std::string& input) {
    if (!letters_inside(advanced)) return 0;
    const int letters = input.size() % 2 == 1 ? 1 : 2;
    const int max_keys = letters == 1 ? advanced.aux_sentence_max_keys : advanced.aux_sentence_two_max_keys;
    return static_cast<int>(input.size()) <= max_keys ? letters : 0;
}

// Issue #126: a letter after every character, of three or four characters (of two: sentence_letters). How many letters;
// 0: not that many keys.
int letters_after_each(const Config::AdvancedConfig& advanced, const std::string& input) {
    return advanced.aux_direct_first && (input.size() == 9 || input.size() == 12) ? static_cast<int>(input.size() / 3) : 0;
}

// The words the user put first stay so, in the user's order (Candidate::pinned: nothing goes above them), then the
// best by `score`.
template <typename Score>
void sort_letter_candidates(std::vector<CandidateEntry>& candidates, const Score& score) {
    std::stable_sort(candidates.begin(), candidates.end(), [&](const CandidateEntry& a, const CandidateEntry& b) {
        if (a.candidate.pinned || b.candidate.pinned) return a.candidate.pinned && !b.candidate.pinned;
        return score(a) > score(b);
    });
}

// The user's own word: put first, picked before or added.
bool is_users_own(const Candidate& candidate) {
    return candidate.pinned || candidate.learned || candidate.origin == CandidateOrigin::kUser ||
           candidate.origin == CandidateOrigin::kLearned;
}

// A word of the dictionary or the user's own, not a sentence made for these keys.
bool is_word(const Candidate& candidate) {
    return candidate.origin != CandidateOrigin::kComposed || is_users_own(candidate);
}

std::size_t character_count(const std::string& text) {
    return static_cast<std::size_t>(
        std::count_if(text.begin(), text.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
}

// A character outside the common ones, or a sentence made with one: the code asked for it, but plain input reads as some
// too (䮸 for wom, 我们 half typed), so it never goes first. With `advanced.aux_direct_first` a word is known as a whole
// (深圳, 草莓); without it the pages stay as they were (issue #96).
bool is_rare(const Config& config, const Candidate& candidate) {
    if (is_users_own(candidate)) return false;
    if (config.advanced.aux_direct_first && is_word(candidate) && character_count(candidate.text) >= 2) return false;
    return !all_common_characters(candidate.text, types_traditional(config));
}

// Whether its one letter is the last key.
bool is_end_letter(const DirectAuxReading& reading) {
    return reading.codes.size() == 1 && reading.codes.front().at == reading.input.size();
}

// A gathered code belongs to a fixed syllable. Positions on the composition
// count implicit letters too, whereas a DirectAuxReading counts only phonetic
// keys. Never move the original marks: Backspace and Enter need the exact keys.
std::vector<DirectAuxReading> mixed_gather_readings(const ActiveSegment& active, const Config& config,
                                                   DirectAuxReader& reader) {
    const auto& options = config.advanced;
    if (!active.has_codes() || active.input.size() < 5 || !options.aux_code || !options.aux_direct ||
        options.aux_direct_slots <= 0 || (active.aux_active && !active.aux_gathered) ||
        active.phrase_gathered() || active.correction || active.aux_corrected || !active.kept.empty() ||
        std::any_of(active.aux_marks.begin(), active.aux_marks.end(), [](const AuxMark& mark) {
            return !mark.gathered || mark.corrected || mark.code.empty();
        })) return {};
    const int inside = sentence_letters(options, active.input);
    const bool tail = end_letter_due(options, active.input);
    if (!inside && !tail) return {};
    auto readings = reader.readings(active.input, inside ? inside : 1, slot_aux_table(config));
    std::vector<DirectAuxReading> valid;
    for (auto& reading : readings) {
        if (!inside && !is_end_letter(reading)) continue;
        std::vector<SlotAux> slots = reading.codes;
        const auto bind = [&](std::size_t raw, const std::string& code) {
            std::size_t removed = 0;
            for (const auto& letter : reading.codes) {
                if (letter.at + removed >= raw) break;
                ++removed;
            }
            const auto at = raw - removed;
            if (!at || at % 2 || at > reading.input.size()) return false;
            const auto pos = std::lower_bound(slots.begin(), slots.end(), at,
                [](const SlotAux& slot, std::size_t offset) { return slot.at < offset; });
            if (pos != slots.end() && pos->at == at) return false;
            slots.insert(pos, SlotAux{at, code});
            return true;
        };
        if (!std::all_of(active.aux_marks.begin(), active.aux_marks.end(),
                         [&](const AuxMark& mark) { return bind(mark.at, mark.code); })) continue;
        if (active.aux_active && !bind(active.input.size(), active.aux)) continue;
        reading.codes = std::move(slots);
        valid.push_back(std::move(reading));
    }
    return valid;
}

// A candidate of a direct aux reading takes all the keys typed, its aux letters too, and shows them (是(r)).
void take_letters(const std::string& input, const std::string& letters, CandidateEntry& entry) {
    std::get<TextSelectionAction>(entry.selection).consumed_input_bytes = input.size();
    entry.aux_reading = true;
    entry.hint = aux_code_hint_with(entry.hint, letters);
}

}  // namespace

bool Engine::direct_aux_due(const CompositionState& state) const {
    if (!runtime_ || direct_aux_inner_ || literal_letters_part_ || !shuangpin_input()) return false;
    if (reads_by_lattice(state)) return false;  // the candidate search reads the letters itself
    const Config::AdvancedConfig& advanced = runtime_->config().advanced;
    const ActiveSegment& active = state.active();
    // The lead key's or the gather key's aux state, codes inside the input (#96) and uppercase letters are aux
    // codes already.
    return advanced.aux_code && advanced.aux_direct && advanced.aux_direct_slots > 0 &&
           active.scheme == CompositionScheme::kPinyin && !active.has_codes() && !has_uppercase_letter(active.input) &&
           (end_letter_due(advanced, active.input) || sentence_letters(advanced, active.input) > 0);
}

bool Engine::aux_reading_leads(const std::string& input, const Candidate& aux, const CandidateEntry& usual) {
    if (is_users_first(usual.candidate)) return false;
    if (candidate_reads_as_english(usual.candidate)) {
        // Unless it is only the keys, offered when nothing else is found.
        CandidateEntry word;
        int slot = 0;
        return usual.candidate.text == input && !english_candidate(input, {}, &word, &slot);
    }
    const TypoSuppressions& picked = runtime_->learning_dict().typo_suppressions();
    if (picked.contains(input, TypoSuppressions::Kind::kAuxFirst)) return true;
    if (picked.contains(input, TypoSuppressions::Kind::kUsualFirst)) return false;
    if (!std::get<TextSelectionAction>(usual.selection).corrected_keys.empty()) return true;  // it takes a key as wrong
    if (!direct_aux_reader_.whole_syllables(input)) return true;
    return is_word(aux) && !(is_word(usual.candidate) && consumed_input(usual) == input.size());
}

TranslationResult Engine::translate_direct_aux(const CompositionState& state, const QueryDeadline& deadline,
                                               uint32_t paging_effort, bool later_pages) {
    const Config& config = runtime_->config();
    const std::string& input = state.active().input;
    FlagGuard inner(direct_aux_inner_);
    TranslationResult result = translate_composition(state, 0, 0, deadline, 0, paging_effort, later_pages);
    if (!result.usable()) return result;
    // Their own time (advanced.aux_direct_budget_ms): these readings come on every second key at least; past it
    // the page has what is ready.
    QueryDeadline aux_deadline = deadline;
    if (config.advanced.aux_direct_budget_ms > 0) {
        const QueryDeadline own = QueryDeadline::from_now(static_cast<uint32_t>(config.advanced.aux_direct_budget_ms));
        if (!aux_deadline.enabled || own.expires_at < aux_deadline.expires_at) aux_deadline = own;
    }
    const std::string first = result.entries.empty() ? std::string() : result.entries.front().candidate.text;
    FlagGuard pass(direct_aux_pass_);
    const SlotAuxConstraint table = slot_aux_table(config);
    std::vector<DirectAuxReading> readings =
        direct_aux_reader_.readings(input, letters_after_each(config.advanced, input), table);
    for (DirectAuxReading& reading :
         direct_aux_reader_.readings(input, sentence_letters(config.advanced, input), table)) {
        readings.push_back(std::move(reading));
    }
    const bool only_at_end = std::all_of(readings.begin(), readings.end(), is_end_letter);
    // Issue #116: the best of them may go first; then the usual first may be one of them. A refresh of the page (the
    // model's sentence came in) takes those the key showed: their time may cut them this time, and the first would
    // change.
    const bool may_lead = config.advanced.aux_direct_first;
    const std::string not_listed = may_lead ? std::string() : first;
    const std::string key = may_lead ? continuation_key(state) : std::string();
    DirectAuxCandidates found{key, {}, false};
    std::vector<CandidateEntry>& candidates = found.entries;
    if (may_lead && refreshing_page_ && direct_aux_shown_.key == key) {
        found = direct_aux_shown_;
    } else {
        if (!only_at_end) {
            candidates = letter_reading_candidates(state, readings, not_listed, aux_deadline);
        } else if (end_letter_due(config.advanced, input)) {
            candidates = end_letter_candidates(state, not_listed, aux_deadline, paging_effort, later_pages);
        }
        const auto best = std::find_if(candidates.begin(), candidates.end(),
                                       [](const CandidateEntry& entry) { return !entry.aux_longer; });
        found.lead = may_lead && best != candidates.end() && !is_rare(config, best->candidate) &&
                     (result.entries.empty() || aux_reading_leads(input, best->candidate, result.entries.front()));
        if (found.lead) std::rotate(candidates.begin(), best, best + 1);
        if (may_lead) direct_aux_shown_ = found;
    }
    // The usual first keeps its own place, unless the best of them is the same text.
    candidates.erase(std::remove_if(candidates.begin() + (found.lead ? 1 : 0), candidates.end(),
                                    [&](const CandidateEntry& entry) { return entry.candidate.text == first; }),
                     candidates.end());
    const std::size_t slots = static_cast<std::size_t>(config.advanced.aux_direct_slots);
    if (candidates.size() > slots) candidates.resize(slots);
    if (candidates.empty()) return result;
    // After the first, and after the English word the user picked for these keys, which has its place already.
    const auto picked = std::find_if(result.entries.begin(), result.entries.end(), [&](const CandidateEntry& entry) {
        return is_english_word(entry) && picked_english_slot(input, entry, {}, {}) > 0;
    });
    const std::size_t at = picked == result.entries.end() ? 1 : static_cast<std::size_t>(picked - result.entries.begin()) + 1;
    if (found.lead) {
        place_before_first(std::move(candidates), at, config.page_size, result);
    } else {
        place_candidates(std::move(candidates), at, config.page_size, result);
    }
    return result;
}

std::vector<CandidateEntry> Engine::end_letter_candidates(const CompositionState& state, const std::string& first,
                                                          const QueryDeadline& deadline, uint32_t paging_effort,
                                                          bool later_pages) {
    const Config& config = runtime_->config();
    const std::string& input = state.active().input;
    // The keys before the last one, the last one as the aux code (as "vf`j").
    CompositionState aux_state = state;
    const std::size_t code_size = input.size() - 1;
    aux_state.truncate_input(code_size);
    if (!aux_state.enter_aux(config.advanced.aux_code_key.empty() ? '`' : config.advanced.aux_code_key[0]) ||
        !aux_state.append_aux(input.back(), aux_code_max_length(config.advanced.aux_code_scheme)) ||
        !make_aux_constraint(config, aux_state, direct_aux_pass_).on()) {
        return {};
    }
    TranslationResult result = translate_composition(aux_state, 0, 0, deadline, 0, paging_effort, later_pages);
    if (result.status != TranslationStatus::kSuccess || result.aux_error) return {};
    std::vector<CandidateEntry> candidates;
    const int block = (std::clamp)(result.aux_block_size, 0, static_cast<int>(result.entries.size()));
    for (int i = 0; i < block; ++i) {
        CandidateEntry& entry = result.entries[static_cast<std::size_t>(i)];
        if (consumed_input(entry) != code_size || entry.candidate.text == first) continue;
        take_letters(input, input.substr(code_size), entry);
        entry.aux_longer = character_count(entry.candidate.text) * 2 > code_size;  // two keys a syllable
        candidates.push_back(std::move(entry));
    }
    return candidates;
}

std::vector<CandidateEntry> Engine::letter_reading_candidates(const CompositionState& state,
                                                              const std::vector<DirectAuxReading>& readings,
                                                              const std::string& first,
                                                              const QueryDeadline& deadline) {
    const Config& config = runtime_->config();
    const std::string& input = state.active().input;
    std::vector<CandidateEntry> candidates;
    for (const DirectAuxReading& reading : readings) {
        if (deadline.expired()) break;
        // The translator alone: no parts, English, phrases or emoji in these places.
        QueryTrace trace;
        QueryBudget budget = make_budget(static_cast<int>(reading.input.size()), config.page_size);
        budget.deadline = deadline;
        scratch_.reset_for_query();
        TranslationRequest request;
        request.scheme = state.active().scheme;
        request.input = reading.input;
        request.page_size = config.page_size;
        request.trace = &trace;
        request.budget = &budget;
        request.scratch = &scratch_;
        request.slots = slot_aux_table(config);
        request.slots.marks = reading.codes;
        request.whole_syllables = true;
        TranslationResult list = translator_->translate(request);
        if (trace.deadline_exceeded) break;
        if (list.aux_error) continue;

        std::string letters;
        for (const SlotAux& code : reading.codes) letters += code.code;
        // Plain input reads with letters inside too, two of them nearly always, but then mostly as rare characters
        // (没疣碣 for mwyznjpd, 没有南派). The letter at the end alone may ask for one, as in issue #93.
        const bool rare_too = is_end_letter(reading);
        for (CandidateEntry& entry : list.entries) {
            // A character a syllable: a longer word (针线活 for vfxm) is more than was typed.
            const bool whole = consumed_input(entry) == reading.input.size() &&
                               entry.candidate.typed_ends.size() * 2 == reading.input.size();
            const bool listed = entry.candidate.text == first ||
                                std::any_of(candidates.begin(), candidates.end(), [&](const CandidateEntry& other) {
                                    return other.candidate.text == entry.candidate.text;
                                });
            // The translator makes a word the user added from its characters when a code is inside.
            if (runtime_->pinyin_dict().added_by_user(entry.candidate.text)) entry.candidate.origin = CandidateOrigin::kUser;
            if (!whole || listed || (!rare_too && is_rare(config, entry.candidate))) continue;
            take_letters(input, letters, entry);
            entry.candidate.typed_ends.clear();  // of the reading's input, not of the keys typed
            candidates.push_back(std::move(entry));
        }
    }
    // The composer's score compares readings; a learned word has none and goes first.
    const auto score = [](const CandidateEntry& entry) { return composed_reading_score(entry.candidate).value_or(0.0); };
    sort_letter_candidates(candidates, score);
    if (candidates.size() > 1 && !deadline.expired()) order_letter_candidates(state, deadline, candidates);
    return candidates;
}

void Engine::order_letter_candidates(const CompositionState& state, const QueryDeadline& deadline,
                                     std::vector<CandidateEntry>& candidates) {
    const Config& config = runtime_->config();
    // Words and sentences compete here, so the model judges both or neither.
    if (!stage_active(ModelScenario::kRank, /*plugin=*/false, state.active().scheme) ||
        !stage_active(ModelScenario::kCompose, /*plugin=*/false, state.active().scheme)) {
        return;
    }
    std::vector<std::pair<std::string, double>> scores;
    LayaApplyOptions options;
    options.one_reading = false;
    options.deadline = deadline;
    options.scores = &scores;
    TranslationResult list;
    list.entries = std::move(candidates);
    LayaRerank::instance().apply(config, laya_context(state), state.active().input, list, {}, options);
    candidates = std::move(list.entries);
    // Both places matter, not only the model's pick: all in its order. Those past the ones it compares, and all
    // of them without a model or when it was stopped, stay as they were.
    const auto score = [&](const CandidateEntry& entry) {
        const auto found = std::find_if(scores.begin(), scores.end(),
                                        [&](const auto& scored) { return scored.first == entry.candidate.text; });
        return found != scores.end() ? found->second : -std::numeric_limits<double>::infinity();
    };
    sort_letter_candidates(candidates, score);
}

TranslationResult Engine::translate_composition(const CompositionState& state,
                                                int page_index,
                                                int page_offset,
                                                const QueryDeadline& deadline,
                                                int paging,
                                                uint32_t paging_effort,
                                                bool later_pages) {
    ++paging_stats_.queries;
    const bool is_page = page_index == 0 && page_offset == 0 && paging == 0 && !direct_aux_pass_;
    if (is_page) context_read_.clear();
    if (state.active().scheme == CompositionScheme::kUvMode) {
        return translate_uv_mode(state.active().input, page_index, page_offset);
    }
    if (state.active().scheme == CompositionScheme::kTablePinyin) {
        return translate_table_pinyin(state.active().input, page_index, page_offset);
    }
    if (state.active().phrase_gathered()) {
        return translate_gathered_phrases(state, paging > 0 ? paging : runtime_->config().page_size, page_index,
                                          page_offset);
    }
    if (method_traits_for(state.active().scheme).page_frame && !state.active().aux_active &&
        has_uppercase_letter(state.active().input)) {
        return translate_literal_letters(state, page_index, page_offset, deadline, paging, paging_effort,
                                         later_pages);
    }
    if (page_index == 0 && page_offset == 0 && runtime_ && !direct_aux_inner_ && !literal_letters_part_ &&
        state.active().has_codes() && method_traits_for(state.active().scheme).mixed_aux_gather && !reads_by_lattice(state)) {
        const Config& config = runtime_->config();
        const auto readings = mixed_gather_readings(state.active(), config, direct_aux_reader_);
        if (!readings.empty()) {
            FlagGuard inner(direct_aux_inner_);
            std::vector<CandidateEntry> matches;
            {
                FlagGuard pass(direct_aux_pass_);
                matches = letter_reading_candidates(state, readings, {}, deadline);
            }
            const int limit = paging > 0 ? paging : config.page_size;
            // The final gather key made this odd span unambiguous. Never
            // fall back to a partial or unrelated word on a mistyped code.
            if (state.active().aux_gathered && state.active().input.size() % 2 != 0) {
                TranslationResult gathered;
                gathered.page_size = config.page_size;
                const int known = static_cast<int>(matches.size());
                if (known > limit) matches.resize(static_cast<std::size_t>(limit));
                gathered.entries = std::move(matches);
                gathered.aux_block_size = static_cast<int>(gathered.entries.size());
                gathered.extent = make_candidate_extent(known, gathered.aux_block_size, false);
                if (gathered.entries.empty()) gathered.set_aux_error();
                else gathered.highlighted = 0;
                lead_with_gathered_phrases(state, limit, gathered);
                return gathered;
            }
            TranslationResult result = translate_composition(state, 0, 0, deadline, paging, paging_effort, later_pages);
            if (!result.usable()) return result;
            if (matches.empty()) return result;
            // A partial match may even display the same word, but leaves the last
            // letter unconsumed. Only keep the ordinary lead if it is selectable
            // and takes all the keys.
            const bool complete = !result.aux_error && !result.entries.empty() &&
                                  consumed_input(result.entries.front()) == state.active().input.size();
            if (!complete) {
                result = {};
                result.page_size = config.page_size;
                result.highlighted = 0;
            }
            const bool lead = !complete || (config.advanced.aux_direct_first &&
                !is_users_first(result.entries.front().candidate) && !is_rare(config, matches.front().candidate));
            if (!lead) {
                const auto& first = result.entries.front().candidate.text;
                matches.erase(std::remove_if(matches.begin(), matches.end(), [&](const CandidateEntry& entry) {
                    return entry.candidate.text == first;
                }), matches.end());
            }
            const auto slots = static_cast<std::size_t>(config.advanced.aux_direct_slots);
            if (complete && matches.size() > slots) matches.resize(slots);
            const int inserted = static_cast<int>(matches.size());
            place_candidates(std::move(matches), lead ? 0 : 1, limit, result);
            const int count = static_cast<int>(result.entries.size());
            if (state.active().aux_gathered) {
                result.aux_block_size = (std::min)(count, result.aux_block_size + inserted);
            }
            result.extent = make_candidate_extent((std::max)(result.extent.known_count, count), count,
                                                  !result.extent.complete);
            return result;
        }
    }
    if (page_index == 0 && page_offset == 0 && paging == 0 && direct_aux_due(state)) {
        return translate_direct_aux(state, deadline, paging_effort, later_pages);
    }
    if (state.active().scheme == CompositionScheme::kSymbol) {
        TranslationRequest request;
        request.scheme = CompositionScheme::kSymbol;
        request.input = state.active().input.substr(1);
        request.page_index = page_index;
        request.page_offset = page_offset;
        request.page_size = runtime_->config().page_size;
        const SymbolTable* symbol_table = runtime_->symbol_table();
        return symbol_table ? symbol_table->translate(request, time_symbol_categories(state.active().input))
                            : TranslationResult{};
    }

    // Zhuyin (issue #62 Z4): keys that only stand for the syllable being typed read nothing yet.
    if (&state == &context_.composition() && context_.zhuyin.keys_are_typing) return {};

    // The candidate search instead of the translators (engine.candidate_order, engine_lattice.cc).
    if (reads_by_lattice(state)) return translate_lattice(state, page_offset, paging);

    scratch_.reset_for_query();
    QueryBudget effective_budget =
        make_budget(static_cast<int>(state.active().input.size()), runtime_->config().page_size);
    // F1 auxiliary codes: the aux state (lead key typed); off otherwise.
    const AuxConstraint aux = make_aux_constraint(runtime_->config(), state, direct_aux_pass_);
    // The aux state's plain list pool (translator.h AuxPool) takes only the deadline from the
    // budget: its scans are its own, the same for every page and the paging pool.
    const bool aux_on = aux.on();
    effective_budget.deadline = deadline;
    TranslationRequest request;
    request.scheme = state.active().scheme;
    request.input = state.active().input;
    request.page_index = page_index;
    request.page_offset = page_offset;
    request.page_size = runtime_->config().page_size;
    request.tones = zhuyin_span_tones_ ? *zhuyin_span_tones_ : zhuyin_active_tones(context_.zhuyin, state);
    request.tone_relax = runtime_->config().zhuyin_tone_relax;
    request.space_tone_demote = runtime_->config().zhuyin_space_tone_demote;
    // Issue #57 §3.2b: the paging pool of `paging` whole-input entries (later_pages.h) for the pages
    // after the first: the translator's order, no model, plugin or emoji.
    const bool paging_pool = paging > 0;
    if (paging_pool) {
        request.paging = paging;
        request.paging_effort = paging_effort;
        request.page_size = paging;
    }
    const int page_size = runtime_->config().page_size;
    const MethodTraits& method = method_traits_for(request.scheme);
    const bool pinyin_page = method.pinyin_readings;
    // The first page of pinyin and of Wubi candidates goes through the model (Wubi: the
    // candidates of a code judged by the context, no pinyin for the model to read). The later pages
    // come from the paging pool (translate_later_page).
    const bool first_page = method.page_frame && page_index == 0 && page_offset == 0 && !paging_pool;
    // Who serves each scenario (the two are independent, stage_active): the built-in model judges words
    // when no rank plugin is chosen, sentences when no compose plugin is chosen; each only with its switch
    // (laya.rank, laya.compose).
    const bool builtin_rank = stage_active(ModelScenario::kRank, /*plugin=*/false, request.scheme);
    const bool builtin_compose = stage_active(ModelScenario::kCompose, /*plugin=*/false, request.scheme);
    // A rank plugin (plugin_rank.h) compares as many, with or without the model; so does a compose
    // plugin (pinyin only).
    const bool plugin_on = first_page && stage_active(ModelScenario::kRank, /*plugin=*/true, request.scheme);
    const bool compose_on = first_page && stage_active(ModelScenario::kCompose, /*plugin=*/true, request.scheme);
    // A first page someone ranks fetches laya_candidate_count() candidates (2 * page_size by default) for
    // them to compare, and keeps page_size after the ranking (the rest: set_aside). Wubi's auto-commit is
    // unchanged: a unique four-key code is one candidate however many are fetched.
    const bool choice_alone = first_page && !plugin_on && choice_ranks_alone(request.scheme);
    const bool fetch_wide = first_page && (builtin_rank || builtin_compose || plugin_on || compose_on || choice_alone);
    if (fetch_wide) {
        request.page_size = (std::max)(page_size, runtime_->config().laya_candidate_count());
    }
    if (first_page && !direct_aux_pass_) {
        // With a plugin on, rank_with_plugin / compose_with_plugin decide what stays shown.
        if (!plugin_on) rank_plugin_.forget_shown();
        if (!compose_on) compose_plugin_.forget_shown();
        rank_plugin_.forget_work();
        compose_plugin_.forget_work();
        // Not by the pieces of a zhuyin sentence: they are translated after the page, whose question it is.
        if (!zhuyin_span_text_) choice_page_.forget_work();
    }
    request.policy = translation_policy_;
    request.trace = trace_enabled_ ? &trace_ : nullptr;
    request.budget = &effective_budget;
    request.scratch = &scratch_;
    request.aux = aux;
    request.slots = make_slot_aux(runtime_->config(), state);
    const bool coded = request.slots.on();
    request.whole_syllables = direct_aux_pass_ && direct_aux_reader_.whole_syllables(request.input);
    // Issue #57: the later pages of long pinyin also list the first syllable's characters.
    request.first_syllable_chars = later_pages;
    request.include_sentence_parts = first_page && pinyin_page && !aux_on;
    // Long pinyin: the model's continuation head scores the composer's lattice (laya.continuation);
    // only when the model composes. With a compose plugin chosen the translator composes as with
    // laya.compose off: the plugin gets those sentences as its hints.
    // Issue #62 M: what the model reads of zhuyin's and jyutping's keys (zhuyin: the tones and the symbols).
    LayaTyped typed;
    if (zhuyin_) {
        typed.kind = LayaTyped::Kind::kZhuyin;
        typed.tones = request.tones;
        // Space's first tone reads as the first tone (as no tone: toneless sentences +2.6, toned -1.8).
        std::replace(typed.tones.begin(), typed.tones.end(), kSpaceTone, uint8_t{1});
        typed.text = zhuyin_span_text_ ? *zhuyin_span_text_ : zhuyin_active_text(context_.zhuyin, state);
    } else if (jyutping_) {
        typed.kind = LayaTyped::Kind::kJyutping;
    }
    std::unique_ptr<SpanScorer> span_scorer;
    if (first_page && builtin_compose && pinyin_page) {
        // The scheme's erhua key (F8 §6.5): a shuangpin scheme's r initial key, r in full pinyin.
        const PinyinResourceSet* pinyin = active_pinyin_resources();
        const char erhua_key = !method.erhua ? 0 : pinyin ? pinyin->erhua_key() : 'r';
        span_scorer =
            LayaRerank::instance().span_scorer(runtime_->config(), laya_context(state), erhua_key, typed);
        // A model that writes whole sentences itself (lattice() false) does not score the lattice: below, after
        // the translation, it reads the page's syllables instead.
        request.span_scorer = span_scorer && span_scorer->lattice() ? span_scorer.get() : nullptr;
    }
    TranslationResult result = translate_with_codes(request);
    if (method.supports_sentence_groups && !wubi_choices_.empty())
        restore_wubi_choices(request.input, result);
    request.span_scorer = nullptr;
    // Issue #93: the direct aux reading cut by its time is dropped (translate_direct_aux): no model on it.
    if (direct_aux_pass_ && result.status != TranslationStatus::kSuccess) return result;
    // Issue #96, no character has a code typed inside the input: the list is the parts before it, nothing to
    // rank or choose.
    if (coded && result.aux_error) {
        result.segment_pages = false;
        result.aux_block_size = 0;
        if (first_page && static_cast<int>(result.entries.size()) > page_size) {
            result.set_aside.assign(std::make_move_iterator(result.entries.begin() + page_size),
                                    std::make_move_iterator(result.entries.end()));
            result.entries.resize(page_size);
            result.page_size = page_size;
            result.extent = make_candidate_extent(result.extent.known_count, page_size, !result.extent.complete);
        }
        return result;
    }
    // Issue #57: the later pages list the input's parts for plain long pinyin only (not in the F1
    // aux state).
    if (aux_on || !pinyin_page) {
        result.segment_pages = false;
    }
    // User, 2026-12-08: the extension words past the first few and the rare characters (the translator
    // lists them last) are not ranked by the model or a plugin; they come back after what the stages
    // ranked, so they only take the room the page has left (a short first page fills with them).
    std::vector<CandidateEntry> trailing;
    std::unordered_set<std::string> trailing_ids;
    if (first_page && !aux_on && pinyin_page) {
        trailing = take_trailing_entries(result.entries, request.input.size());
    }
    // F1 aux state: the models below see the matching block only; the tail waits and comes back
    // after them, in its order.
    std::vector<CandidateEntry> aux_tail;
    if (aux_on && first_page) {
        const auto block = result.entries.begin() +
                           (std::clamp)(result.aux_block_size, 0, static_cast<int>(result.entries.size()));
        aux_tail.assign(std::make_move_iterator(block), std::make_move_iterator(result.entries.end()));
        result.entries.erase(block, result.entries.end());
    }
    // Fuzzy pinyin in full pinyin: the cost of the fuzzy readings, for the models below (fuzzy_pinyin.h).
    std::optional<FuzzyPinyin> fuzzy = fuzzy_pinyin(request.scheme);
    // Aux codes (issue #96): the decoder writes characters with the codes, the one at the end and those inside the
    // input. Not under "any character" for the one at the end, which names no slot (then only the ones inside),
    // nor in the direct aux pass, which has a few ms (issue #93). (A lattice scorer needs nothing here: the
    // translator keeps its sentences to the codes.)
    const bool end_code = aux_on && aux.mode == AuxMatchMode::kLast;
    const bool decoder_writes = !direct_aux_pass_ && ((!aux_on && !coded) ||
                                                      (runtime_->config().laya.compose_in_aux && (end_code || coded)));
    if (span_scorer && !span_scorer->lattice() && decoder_writes) {
        LayaRerank::instance().prepare_sentences(runtime_->config(), request.input,
                                                 model_pinyin(request.input, result, method.model_reading),
                                                 result, *span_scorer, fuzzy ? &*fuzzy : nullptr,
                                                 end_code ? &aux : nullptr, &request.slots);
    }
    if (span_scorer && !direct_aux_pass_) {
        if (auto work = LayaRerank::instance().take_continuation_work(*span_scorer)) {
            continuation_work_ = std::move(work);
            continuation_work_key_ = continuation_key(state);
        }
    }
    if (runtime_->config().table.code_hint) {
        add_wubi_code_hints(state.active().input, table_keys_, result);
    }
    SentenceLimits sentence_limits;
    sentence_limits.shown = static_cast<std::size_t>(runtime_->config().shown_sentences);
    if (pinyin_page && !aux_on && !zhuyin_ && !jyutping_) {
        if (const PinyinResourceSet* resources = active_pinyin_resources()) {
            sentence_limits.tail_letters =
                pinyin_internal::unfinished_tail_letters(*resources, request.input, runtime_->pinyin_query_policy());
            sentence_limits.few = pinyin_internal::few_sentences(*resources, request.input, runtime_->pinyin_query_policy(),
                                                                 runtime_->config().long_input_syllables);
            sentence_limits.gap = runtime_->config().unfinished_sentence_gap;
            sentence_limits.moved_to = static_cast<std::size_t>(page_size);
        }
    }
    if (paging_pool) {
        // What a page does with the translator's list whatever the model: the sentences past the shown
        // ones go back (the block's and the tail's apart in the F1 aux state).
        if (aux_on) {
            const auto split = result.entries.begin() +
                               (std::clamp)(result.aux_block_size, 0, static_cast<int>(result.entries.size()));
            TranslationResult block;
            TranslationResult tail;
            block.entries.assign(std::make_move_iterator(result.entries.begin()), std::make_move_iterator(split));
            tail.entries.assign(std::make_move_iterator(split), std::make_move_iterator(result.entries.end()));
            move_extra_sentences_back(request.input, block, sentence_limits);
            move_extra_sentences_back(request.input, tail, sentence_limits);
            result.entries = std::move(block.entries);
            for (CandidateEntry& entry : tail.entries) result.entries.push_back(std::move(entry));
        } else if (!sentence_limits.few) {
            // Issue #89: the last syllable only begun or a long input, the sentences stay ahead of the parts:
            // the ones the first page moved back open the next page (order_later_pages' E).
            move_extra_sentences_back(request.input, result, sentence_limits);
        }
        drop_entries_breaking_marks(request.slots, request.input.size(), result);
    }
    // Laya: reorder the first page by context, choosing among the laya_candidate_count()
    // candidates fetched above (so the pick may come from what would have been page 2). The later
    // pages (the paging pool) keep the translator's order.
    if (first_page) {
        LayaApplyOptions options;
        options.slots = pinyin_page;
        options.lattice_scored = span_scorer && span_scorer->scored();
        // Issue #34: only a candidate that spells the input exactly may be put first, when there is one
        // (the model's pass, the model's own sentence, both plugins).
        const std::function<bool(const Candidate&)> spelling =
            pinyin_page ? exact_spelling(request.input) : nullptr;
        std::function<bool(const Candidate&)> spells_exactly =
            only_exact_spelling_first(request.input) ? spelling : nullptr;
        // A code table: which of its words the models may choose among, if any.
        const TableChoice table =
            method.typed_code_first ? table_choice(result.entries, request.input) : TableChoice::kAnyWord;
        if (table == TableChoice::kTypedCode) {
            spells_exactly = [code = request.input](const Candidate& candidate) { return candidate.code == code; };
        }
        const bool composing_table = method.supports_sentence_groups && runtime_->config().wubi_sentence_input();
        const bool models_choose = !composing_table && table != TableChoice::kNone;
        options.spells_exactly = spells_exactly;
        options.typed = typed;
        if (!spells_exactly) options.finished = spelling;
        if (!pinyin_page && types_quick(runtime_->config())) {
            // Quick: the model reads the code typed, as it was trained, and puts first only a character with
            // exactly that code.
            options.typed.text = request.input;
            options.spells_exactly = [code = request.input](const Candidate& candidate) {
                return candidate.code == code && is_one_character(candidate.text);
            };
        }
        if (table == TableChoice::kTypedCode) options.first_stays_by = runtime_->config().laya.table_margin;
        options.score_words = builtin_rank;
        options.score_sentences = builtin_compose;
        options.fuzzy = fuzzy ? &*fuzzy : nullptr;
        // Issue #93's own pass keeps its page as it was: the model once started runs to its end there.
        if (direct_aux_pass_ && letters_inside(runtime_->config().advanced)) options.deadline = deadline;
        options.profile = may_record() && !direct_aux_pass_;  // issue #78
        if (is_page) options.context_read = &context_read_;
        if (!composing_table) {
            options.second_scores =
                choice_for_page(state, result, typed.text, model_pinyin(request.input, result, ModelReading::kSyllables));
        }
        // Shuangpin, the full-pinyin bridge: what the stages add learns by its syllables (below).
        std::unordered_set<std::string> bridge_codes;
        if (method.full_pinyin_bridge) bridge_codes = shuangpin_bridge_codes(result);
        // 1. The one model pass, over what the model serves (words, sentences or both).
        if (models_choose && (builtin_rank || builtin_compose)) {
            LayaRerank::instance().apply(runtime_->config(), laya_context(state), request.input, result,
                                         model_pinyin(request.input, result, method.model_reading), options);
        }
        if (is_page && context_read_.empty() && span_scorer) context_read_ = span_scorer->context();
        // 2. Long pinyin: the continuation head's own sentence first when it clearly beats the pick
        // (laya.model_sentences, only when the model composes): the lattice the model scored, or the
        // sentences a decoder-composing model wrote (prepare_sentences).
        if (builtin_compose && span_scorer && (span_scorer->scored() || !span_scorer->lattice())) {
            LayaRerank::instance().promote_model_sentence(runtime_->config(), request.input, result, *span_scorer,
                                                          spells_exactly);
        }
        // 3, 4. A plugin's say comes last, before the candidates at fixed places: the sentences' order
        // when a sentence leads the page, else the word to put first.
        if (compose_on) compose_with_plugin(state, result, spells_exactly, request);
        // The auxiliary block must be filtered before grouping by reading.
        if (!aux_on) move_extra_sentences_back(request.input, result, sentence_limits);
        if (sentence_limits.tail_letters != 0 && runtime_->config().unfinished_prefix_sentence) {
            align_finished_part(request.input, sentence_limits.tail_letters, result);
        }
        if (plugin_on && models_choose) rank_with_plugin(state, result, spells_exactly, options.second_scores);
        if (plugin_on && !models_choose) rank_plugin_.forget_shown();
        if (models_choose && options.second_scores && (choice_alone || (builtin_rank && choice_replaces_model()))) {
            rank_with_choice(state, result, options.second_scores, spells_exactly);
        }
        result.plugin_ordered =
            (compose_on && !compose_plugin_.shown_key.empty()) || (plugin_on && !rank_plugin_.shown_key.empty());
        shuangpin_bridge_learning_keys(bridge_codes, result);
        if (aux_on) {
            // The block holds matches only (a stage's own sentence that does not match goes); the
            // tail rejoins after filtering.
            result.entries.erase(std::remove_if(result.entries.begin(), result.entries.end(),
                                                [&](const CandidateEntry& entry) {
                                                    return !aux_matches(aux, entry.candidate.text);
                                                }),
                                 result.entries.end());
            // No parts on an auxiliary page. Fill spare slots with matching
            // homophones before considering anything from the unmatched tail.
            move_extra_sentences_back(request.input, result, sentence_limits);
            result.aux_block_size = static_cast<int>(result.entries.size());
            TranslationResult tail;
            tail.entries = std::move(aux_tail);
            move_extra_sentences_back(request.input, tail, sentence_limits);
            for (auto& entry : tail.entries) result.entries.push_back(std::move(entry));
        }
        for (CandidateEntry& entry : trailing) {
            trailing_ids.insert(paging_identity(entry));
            const bool listed = std::any_of(result.entries.begin(), result.entries.end(), [&](const CandidateEntry& other) {
                return same_candidate_entry_identity(other, entry);
            });
            if (!listed) result.entries.push_back(std::move(entry));
        }
        drop_entries_breaking_marks(request.slots, request.input.size(), result);
        if ((fetch_wide || request.include_sentence_parts) &&
            static_cast<int>(result.entries.size()) > page_size) {
            // Issue #57: what the page does not keep, for the next pages (TranslationResult::set_aside).
            result.set_aside.assign(result.entries.begin() + page_size, result.entries.end());
            result.entries.resize(page_size);
            result.page_size = page_size;
            result.extent = make_candidate_extent(result.extent.known_count, page_size,
                                                  !result.extent.complete);
        }
    }
    if (method.page_frame && page_index == 0 && page_offset == 0) {
        // The page keeps a page; the paging pool all it has.
        const int limit = paging_pool ? 0 : page_size;
        // Candidates at fixed places (candidate_placement.h), after the ranking: custom phrases
        // and the date and time, an English word, the translator's (a typo correction); emoji
        // follow their words before, so they never move one.
        // Around aux codes (issue #96) only what reads the pinyin with them: none of these.
        std::vector<SlotRequest> requests;
        if (!coded) requests = phrase_requests(request.input, method.builtin_dates);
        for (SlotRequest& slot_request : result.slot_requests) requests.push_back(std::move(slot_request));
        result.slot_requests.clear();
        // The English words the user picked for these letters go first or second. Not in the aux state (the code
        // orders its list), nor in a piece of the input read on its own.
        const bool place_picked =
            !aux_on && !coded && !direct_aux_pass_ && !literal_letters_part_ && !zhuyin_span_text_;
        const auto picked_slot = [&](const CandidateEntry& word) {
            return picked_english_slot(request.input, word, result.entries, result.set_aside);
        };
        if (method.english_words != EnglishWords::kNever && !coded) {
            SlotRequest english;
            english.priority = PlacementPriority::kEnglish;
            const bool valid_pinyin =
                std::any_of(result.entries.begin(), result.entries.end(), [&](const CandidateEntry& e) {
                    const auto* action = std::get_if<TextSelectionAction>(&e.selection);
                    return action && action->consumed_input_bytes == request.input.size();
                });
            if (english_candidate(request.input, valid_pinyin, &english.entry, &english.slot)) {
                if (place_picked) english.learned_slot = picked_slot(english.entry);
                requests.push_back(std::move(english));
            }
        }
        // Not with aux codes, nor for a piece of the input read on its own (zhuyin's and 中英混输's spans, the letters
        // before an uppercase one).
        if (pinyin_page && first_page && !aux_on && !coded && !direct_aux_pass_ && !literal_letters_part_ &&
            !zhuyin_span_text_) {
            if (std::optional<SlotRequest> own = own_word_request(request, result)) requests.push_back(std::move(*own));
        }
        if (!aux_on && !coded && !paging_pool) add_followers(limit, result, place_picked ? &state : nullptr, 0, &requests);
        // F2 中英混输 (english_sentence_lane.h): the English lane's sentence goes in last, below every request
        // (in the F1 aux state into the block or the tail like the others); not on the later pages (they keep
        // what the first page set aside).
        std::optional<EnglishLaneEntries> english_lane;
        if (pinyin_page && first_page && !coded) {
            english_lane = english_lane_for_page(request.input, runtime_->config(), active_pinyin_resources(),
                                                 runtime_->pinyin_dict(), translation_policy_.allow_partial_selection,
                                                 result, requests);
        }
        if (aux_on) {
            // F1: the block and the tail place their own: a request that matches takes its slot in
            // the block, one that does not its slot in the tail (an English word after the tail's
            // first word). Emoji follow their words as on the usual list (the page's words, as many):
            // a tail word's stay after it, a block word's lead the tail (they match only while no
            // letter follows the lead key, and then stay after their word).
            const int block_size =
                (std::clamp)(result.aux_block_size, 0, static_cast<int>(result.entries.size()));
            const int translated = static_cast<int>(result.entries.size());
            TranslationResult block;
            std::vector<CandidateEntry> tail;
            if (method.emoji_followers && !coded) {
                std::vector<std::string> words;
                words.reserve(result.entries.size());
                for (const CandidateEntry& entry : result.entries) words.push_back(entry.candidate.text);
                // The block takes no follower (none matches a code), but with the lead key alone (every
                // text matches) they stay after their words.
                if (!paging_pool) add_followers(0, result, nullptr, aux.aux.empty() ? 0 : block_size);
                // An entry that is not the next of `words` is an emoji of the word before it (an
                // emoji never has a listed text).
                std::vector<CandidateEntry> emoji;
                std::size_t word = 0;
                for (CandidateEntry& entry : result.entries) {
                    const bool is_word = word < words.size() && entry.candidate.text == words[word];
                    if (is_word) ++word;
                    if (static_cast<int>(word) > block_size) {
                        tail.push_back(std::move(entry));
                    } else if (is_word || aux_matches(aux, entry.candidate.text)) {
                        block.entries.push_back(std::move(entry));
                    } else {
                        emoji.push_back(std::move(entry));
                    }
                }
                tail.insert(tail.begin(), std::make_move_iterator(emoji.begin()), std::make_move_iterator(emoji.end()));
            } else {
                const auto split = result.entries.begin() + block_size;
                block.entries.assign(std::make_move_iterator(result.entries.begin()), std::make_move_iterator(split));
                tail.assign(std::make_move_iterator(split), std::make_move_iterator(result.entries.end()));
            }
            // F2: the English sentence is one more request (aux orders, it does not filter): it leads the
            // block when its text matches, else it takes its slot in the tail (F2 design §4.3, F1 part).
            std::string lane_text;
            if (english_lane && english_lane->first) {
                lane_text = english_lane->first->candidate.text;
                requests.push_back(english_lane_request(*english_lane));
            }
            std::vector<SlotRequest> block_requests;
            std::vector<SlotRequest> tail_requests;
            for (SlotRequest& slot_request : requests) {
                (aux_matches(aux, slot_request.entry.candidate.text) ? block_requests : tail_requests)
                    .push_back(std::move(slot_request));
            }
            place_slot_requests(std::move(block_requests), block.entries, 0);
            place_slot_requests(std::move(tail_requests), tail, 0);
            keep_followers_with_their_word(block.entries, lane_text);
            keep_followers_with_their_word(tail, lane_text);
            result.entries = std::move(block.entries);
            for (CandidateEntry& entry : tail) result.entries.push_back(std::move(entry));
            // Cut to the page only now; the extent counts what was cut (the translator's count and
            // what was put in), so the next page's prefix query brings it (design §4.1 step 4).
            const int placed = static_cast<int>(result.entries.size());
            int known = (std::max)(result.extent.known_count + placed - translated, placed);
            // The lane's entries the page does not show wait for the next pages (the pool has none).
            if (english_lane) known += set_aside_english_lane(std::move(english_lane->later), lane_text, limit, result);
            if (limit > 0 && placed > limit) {
                result.entries.resize(static_cast<std::size_t>(limit));
            }
            result.extent = make_candidate_extent(known, static_cast<int>(result.entries.size()),
                                                  !result.extent.complete);
        } else if (english_lane) {
            // As before F2 (design §4.3: the page without the lane, one entry put in): the typed text a page
            // that reads nothing offers stays, after the sentence.
            if (requests.empty() && typed_text_due(state, request.input, result)) {
                result.entries.push_back(typed_text_entry(request.input));
                result.extent = make_candidate_extent(1, 1, false);
            }
            if (place_picked) take_picked_word(*english_lane, picked_slot);
            place_with_english_lane(std::move(requests), std::move(*english_lane), limit, result);
        } else {
            // The classic paging pool is translated afresh without the first
            // page's groups. Remember any whole word the slot pass replaces
            // with a shortcut. A bare shortcut must not trigger a group.
            std::unordered_set<std::string> aliases;
            if (paging_pool && place_picked && !requests.empty() && WordFollowerTable::shared()) {
                std::unordered_set<std::string> shortcuts;
                for (const auto& r : requests) {
                    if (r.entry.candidate.source == CandidateSource::kPhrase)
                        shortcuts.insert(r.entry.candidate.text);
                }
                if (!shortcuts.empty()) {
                    for (const auto& e : result.entries) {
                        if (e.candidate.source != CandidateSource::kPinyin && e.candidate.source != CandidateSource::kWubi) continue;
                        const auto* select = std::get_if<TextSelectionAction>(&e.selection);
                        if (select && select->consumed_input_bytes == request.input.size() && shortcuts.erase(e.candidate.text))
                            aliases.insert(e.candidate.text);
                        if (shortcuts.empty()) break;
                    }
                }
            }
            place_slot_requests(std::move(requests), result.entries, limit);
            if (!aliases.empty()) {
                for (auto& e : result.entries) {
                    if (e.candidate.source == CandidateSource::kPhrase && aliases.erase(e.candidate.text))
                        e.follower_group = 1;  // only the presence of an anchor matters after the slot pass
                    if (aliases.empty()) break;
                }
            }
        }
        if (result.highlighted < 0 && !result.entries.empty()) result.highlighted = 0;
    }
    if (pinyin_page && first_page && method.typed_text) {
        // Nothing matched (neither pinyin nor an English word): offer the typed text itself (typed_text_due).
        const std::string& input = request.input;
        if (!aux_on && !coded && typed_text_due(state, input, result)) {
            result.entries.push_back(typed_text_entry(input));
            result.highlighted = 0;
            result.extent = make_candidate_extent(1, 1, false);
        }
    }
    if (aux_on) {
        // F1: the matching block first (it is: identity), how many; none is the error state: nothing
        // highlighted, Space, digits and punctuation commit nothing. (An empty list for the lead key alone
        // is no error: there is no code yet.)
        const std::size_t matched = aux_partition(
            result.entries, aux.table.get(), aux.aux, aux.scheme, aux.mode,
            [](const CandidateEntry& entry) -> const std::string& { return entry.candidate.text; });
        result.aux_block_size = static_cast<int>(matched);
        result.aux_error = false;
        result.highlighted = result.entries.empty() ? -1 : 0;
        if (matched == 0 && !(result.entries.empty() && aux.aux.empty())) result.set_aux_error();
        if (page_index == 0 && page_offset == 0) {
            lead_with_gathered_phrases(state, paging_pool ? 0 : page_size, result);
        }
    }
    // Issue #57 (2026-12-08 sweep): a short first page of long pinyin (C) fills with what its later pages add,
    // after the model and the plugins ranked it.
    if (pinyin_page && first_page && !aux_on && !literal_letters_part_ && result.segment_pages &&
        runtime_->config().advanced.later_page_segments && result.usable() &&
        static_cast<int>(result.entries.size()) < page_size) {
        fill_short_long_pinyin_page(state, deadline, trailing_ids, result);
    }
    // Z6 逐字式: the syllable's characters only.
    if (zhuyin_ && context_.zhuyin.by_char && &state == &context_.composition()) {
        result.entries.erase(std::remove_if(result.entries.begin(), result.entries.end(),
                                            [](const CandidateEntry& entry) {
                                                return !entry.candidate.word_follower && !is_one_character(entry.candidate.text);
                                            }),
                             result.entries.end());
        if (result.highlighted >= static_cast<int>(result.entries.size())) result.highlighted = result.entries.empty() ? -1 : 0;
    }
    return result;
}

bool Engine::only_exact_spelling_first(const std::string& input, bool by_lattice) const {
    // laya.exact_pinyin_first; and shuangpin + jianpin, two keys (user 2026-12-10: a syllable, or two
    // initials by the full-pinyin bridge: vg 正 / 中国): a candidate of the syllable they spell keeps
    // first place. Traditional, every pinyin method (2026-12-18): its choice head learned from lists
    // without extension words and would put 頭髮上 before 頭髮 for "toufa" (便當盒 before 便當 in shuangpin).
    // The candidate search needs it in shuangpin only, where a word's keys may be a syllable and two initials: elsewhere
    // such words are not read, and it would hold back 我們 for "wome". It prices what is not spelled exactly.
    const bool two_keys_spelled_first =
        pinyin_method().two_keys_spelled_first && input.size() == 2;
    const Config& config = runtime_->config();
    return config.laya.exact_pinyin_first || two_keys_spelled_first ||
           (types_traditional(config) && (pinyin_method().initials_kept || !by_lattice));
}

std::function<bool(const Candidate&)> Engine::exact_spelling(const std::string& input) const {
    const PinyinResourceSet* resources = active_pinyin_resources();
    if (!resources) return nullptr;
    // Every syllable in full (fuzzy readings with fuzzy pinyin on); an apostrophe typed is a boundary
    // (xi'an spells 西安, not 先).
    const PinyinQueryPolicy& policy = runtime_->pinyin_query_policy();
    TypedReadingOptions options;
    options.enable_fuzzy = policy.enable_fuzzy;
    options.fuzzy_groups = policy.fuzzy_groups;
    auto matcher = std::make_shared<const TypedReadingMatcher>(*resources, input, options);
    return [matcher](const Candidate& candidate) {
        return candidate.source == CandidateSource::kPinyin && matcher->matches(candidate.syllables);
    };
}

void Engine::rank_with_plugin(const CompositionState& state, TranslationResult& result,
                              const std::function<bool(const Candidate&)>& spells_exactly,
                              const SecondScores& second_scores) {
    const Config& config = runtime_->config();
    const std::string& input = state.active().input;
    const std::vector<std::size_t> compared = plugin_rank_entries(
        result, input, static_cast<std::size_t>((std::max)(2, config.laya_candidate_count())));
    const std::string key = continuation_key(state);
    // What the plugin put first for this very input and context, kept below while a changed
    // page (a continuation refresh) waits for its new answer.
    const std::string previous =
        rank_plugin_.shown_key == key && !rank_plugin_.shown.empty() ? rank_plugin_.shown.front() : std::string();
    rank_plugin_.forget_shown();
    // A composed sentence leads the page: the compose plugin's business, not a word's.
    const std::size_t lead = plugin_lead_entry(result, input);
    if (lead < result.entries.size() && result.entries[lead].candidate.origin == CandidateOrigin::kComposed) {
        return;
    }
    if (compared.size() < 2) return;

    std::shared_ptr<PluginRankQuery> query = make_plugin_query(state, result, compared, ContextRole::kRank);
    std::optional<PluginRankAnswer> answer = plugin_ranker_->cached(*query);
    std::vector<Score> second;  // 高级选词
    if (second_scores) {
        std::vector<std::string> texts;
        for (const std::size_t i : compared) texts.push_back(result.entries[i].candidate.text);
        second = second_scores(texts);
    }
    if (!answer) {
        rank_plugin_.work = std::move(query);
        rank_plugin_.work_key = key;
    }
    const bool plugin_scored = answer && answer->scores.size() == compared.size();
    const std::vector<Score> plugin_scores = plugin_scored ? answer->scores : std::vector<Score>();
    // Alone while the plugin has no answer, or no opinion on the page: then a word the 0.5B was not asked about (the
    // longer words of a table) keeps the first place, as in rank_with_choice.
    if (second.size() == compared.size() && (plugin_scored || second.front() || config.laya.promote_position == 2)) {
        if (!answer) answer.emplace();
        if (!plugin_scored) answer->scores.assign(compared.size(), std::nullopt);
        answer->scores = average_scores(answer->scores, second, config.uni.choice.other_weight);
    }
    if (!answer) {
        for (const std::size_t i : compared) {
            if (!previous.empty() && result.entries[i].candidate.text == previous) {
                rank_plugin_.shown_key = key;
                rank_plugin_.shown = {previous};
                put_plugin_pick_first(config, result, compared, i, rank_plugin_.shown_by, spells_exactly);
                break;
            }
        }
        return;
    }
    if (answer->scores.size() != compared.size()) return;
    std::vector<bool> exact(compared.size(), false);
    for (std::size_t k = 0; k < compared.size(); ++k) {
        exact[k] = spells_exactly && spells_exactly(result.entries[compared[k]].candidate);
    }
    const std::optional<std::size_t> pick = pick_plugin_candidate(*answer, exact);
    if (!pick) return;
    rank_plugin_.shown_key = key;
    rank_plugin_.shown = {result.entries[compared[*pick]].candidate.text};
    rank_plugin_.shown_by = picked_by(plugin_scores, *pick);
    put_plugin_pick_first(config, result, compared, compared[*pick], rank_plugin_.shown_by, spells_exactly);
}

std::shared_ptr<PluginRankQuery> Engine::make_plugin_query(const CompositionState& state,
                                                           const TranslationResult& result,
                                                           const std::vector<std::size_t>& compared,
                                                           ContextRole role) const {
    const Config& config = runtime_->config();
    const std::string& input = state.active().input;
    auto query = std::make_shared<PluginRankQuery>();
    const MethodTraits& method = method_traits_for(state.active().scheme);
    query->scheme = method.plugin_scheme;
    query->input = input;
    // The pinyin of the readings, in full pinyin too (the plugin is told syllables, not keys).
    if (method.model_reading != ModelReading::kNothing) {
        query->pinyin = model_pinyin(input, result, ModelReading::kSyllables);
    }
    // F4 (U-a): the role's number, context.rank or context.compose (0-1024).
    const int chars = role_chars(config, role);
    query->context = tail_chars(laya_context(state), static_cast<std::size_t>(chars));
    for (const std::size_t i : compared) {
        const Candidate& candidate = result.entries[i].candidate;
        query->candidates.push_back({candidate.text, candidate.origin == CandidateOrigin::kComposed});
    }
    query->profile = may_record();
    return query;
}

void Engine::compose_with_plugin(const CompositionState& state, TranslationResult& result,
                                 const std::function<bool(const Candidate&)>& spells_exactly,
                                 const TranslationRequest& request) {
    constexpr std::size_t kMaxInputBytes = 128;
    const std::string& input = state.active().input;
    const std::string key = continuation_key(state);
    const bool generates = plugin_composer_->generates();

    // Entries put back after the sentences the page has (the hints): the sentences the plugin wrote that
    // an earlier answer for this very key showed. `block` becomes the entries the plugin orders.
    auto put_back = [&](std::vector<std::size_t>* block, const std::vector<CandidateEntry>& generated) {
        for (const CandidateEntry& entry : generated) {
            if (block->empty() || block->size() >= kPluginMaxSentences) break;
            const bool present = std::any_of(result.entries.begin(), result.entries.end(),
                                             [&](const CandidateEntry& e) {
                                                 return e.candidate.text == entry.candidate.text;
                                             });
            if (present) continue;
            const std::size_t at = block->back() + 1;
            result.entries.insert(result.entries.begin() + static_cast<std::ptrdiff_t>(at), entry);
            block->push_back(at);
        }
    };

    // What the plugin ordered for this very input and context, kept below while a changed page (a
    // continuation refresh) waits for its new answer.
    const std::vector<std::string> previous =
        compose_plugin_.shown_key == key ? compose_plugin_.shown : std::vector<std::string>();
    const std::vector<CandidateEntry> previous_generated =
        compose_plugin_.shown_key == key ? compose_plugin_.generated : std::vector<CandidateEntry>();
    compose_plugin_.forget_shown();
    std::vector<std::size_t> compared = plugin_compose_entries(result, input);
    // A scoring plugin needs two sentences to choose between, a generator one to start from.
    if (compared.size() < (generates ? 1u : 2u) || input.size() > kMaxInputBytes) return;
    // Only a page led by a composed sentence: when a dictionary word covers the whole input first,
    // choosing it is the rank plugin's business.
    if (plugin_lead_entry(result, input) != compared.front()) return;

    // The page as it now is, the composer's sentences as the plugin saw them: `block` is what the
    // plugin orders, its slots in page order. Remembers the order shown and what the plugin wrote.
    auto texts_of = [&](const std::vector<std::size_t>& block) {
        std::vector<std::string> texts;
        for (const std::size_t i : block) texts.push_back(result.entries[i].candidate.text);
        return texts;
    };
    auto remember = [&](std::vector<std::string> order, std::vector<CandidateEntry> generated) {
        compose_plugin_.shown_key = key;
        compose_plugin_.shown = std::move(order);
        compose_plugin_.generated = std::move(generated);
    };
    std::shared_ptr<PluginRankQuery> query = make_plugin_query(state, result, compared, ContextRole::kCompose);
    const std::optional<PluginRankAnswer> answer = plugin_composer_->cached(*query);
    if (!answer) {
        compose_plugin_.work = std::move(query);
        compose_plugin_.work_key = key;
        if (!previous.empty()) {
            std::vector<std::size_t> block = compared;
            put_back(&block, previous_generated);
            bool named = false;
            for (const std::string& text : previous) {
                named = named || std::any_of(block.begin(), block.end(), [&](std::size_t i) {
                            return result.entries[i].candidate.text == text;
                        });
            }
            if (named) {
                put_plugin_order(result, block, plugin_order_by_texts(result, block, previous),
                                 RecommendedBy::kPluginCompose);
                std::vector<std::string> order = texts_of(block);
                result.extent.known_count += static_cast<int>(block.size() - compared.size());
                std::vector<CandidateEntry> kept;
                for (const CandidateEntry& entry : previous_generated) {
                    if (std::any_of(block.begin(), block.end(), [&](std::size_t i) {
                            return result.entries[i].candidate.text == entry.candidate.text;
                        })) {
                        kept.push_back(entry);
                    }
                }
                remember(std::move(order), std::move(kept));
            }
        }
        return;
    }

    // The hints' scores: the answer's when it has one per hint, else none (ignored, not an error).
    const std::size_t hints = compared.size();
    std::vector<std::optional<double>> hint_scores(hints);
    if (answer->scores.size() == hints) hint_scores = answer->scores;

    // The sentences the plugin wrote (compose answers only): kept when they read as the typed pinyin, are
    // not on the page yet (one that is a hint lends it its score when it has none), at most as many as
    // the block has room for.
    std::vector<CandidateEntry> proposals;
    std::vector<double> proposal_scores;
    const PinyinResourceSet* resources = active_pinyin_resources();
    if (!answer->sentences.empty() && resources) {
        // Read as typed, apostrophes included: the syllable graph takes them as the user's syllable
        // splits (xi'an is 西安, not 先).
        const std::string& typed = input;
        PinyinQueryPolicy policy = runtime_->pinyin_query_policy();
        Dict& dict = runtime_->pinyin_dict();
        std::unordered_map<std::string, std::unordered_set<std::string>> reads_by_syllable;
        const CharReads char_reads = [&](const std::string& character, const std::string& syllable) {
            // A letter of a letter word (我用U盘) reads as its letter unit (letter_units.h).
            if (character.size() == 1 && std::isalpha(static_cast<unsigned char>(character[0]))) {
                return syllable.size() == 1 &&
                       std::tolower(static_cast<unsigned char>(character[0])) == syllable[0];
            }
            auto found = reads_by_syllable.find(syllable);
            if (found == reads_by_syllable.end()) {
                std::unordered_set<std::string> characters;
                for (const Candidate& c : dict.lookup_by_syllables({syllable}, 4096)) {
                    if (is_one_character(c.text)) characters.insert(c.text);
                }
                found = reads_by_syllable.emplace(syllable, std::move(characters)).first;
            }
            return found->second.count(character) != 0;
        };
        const std::vector<ReadSentence> read = read_plugin_sentences(
            *resources, policy, char_reads, typed, answer->sentences);
        const CandidateEntry& lead = result.entries[compared.front()];
        const std::size_t room = hints < kPluginMaxSentences ? kPluginMaxSentences - hints : 0;
        for (const ReadSentence& sentence : read) {
            const auto hint = std::find_if(compared.begin(), compared.end(), [&](std::size_t i) {
                return result.entries[i].candidate.text == sentence.text;
            });
            if (hint != compared.end()) {
                std::optional<double>& own = hint_scores[static_cast<std::size_t>(hint - compared.begin())];
                if (!own || std::isnan(*own)) own = sentence.score;
                continue;
            }
            const bool on_page = std::any_of(result.entries.begin(), result.entries.end(), [&](const CandidateEntry& e) {
                return e.candidate.text == sentence.text;
            });
            // F1 aux state: a sentence that does not end with a matching character is not offered
            // (and takes no room from one that does).
            if (request.aux.active && !aux_matches(request.aux, sentence.text)) continue;
            if (on_page || proposals.size() >= room) continue;
            Candidate candidate;
            candidate.text = sentence.text;
            candidate.origin = CandidateOrigin::kComposed;
            candidate.source = CandidateSource::kPinyin;
            candidate.syllables = sentence.syllables;
            candidate.code = lead.candidate.code;
            candidate.input_code = lead.candidate.input_code;
            candidate.frequency = lead.candidate.frequency;
            candidate.composed_score = -1;
            candidate.source_frequency = 0;
            if (request.slots.on()) {
                // Its characters end where those of a hint with this reading do (else the first hint's).
                const auto reading = std::find_if(compared.begin(), compared.end(), [&](std::size_t i) {
                    return result.entries[i].candidate.syllables == sentence.syllables;
                });
                candidate.typed_ends =
                    (reading != compared.end() ? result.entries[*reading] : lead).candidate.typed_ends;
                if (!candidate_has_codes(request.slots, candidate, input.size())) continue;
            }
            proposals.push_back(make_text_candidate_entry(std::move(candidate), input.size(), lead.candidate.input_code));
            proposal_scores.push_back(sentence.score);
        }
    }
    if (hint_scores.size() != hints) return;

    std::vector<bool> exact;
    if (spells_exactly) {
        for (const std::size_t i : compared) exact.push_back(spells_exactly(result.entries[i].candidate));
        for (const CandidateEntry& entry : proposals) exact.push_back(spells_exactly(entry.candidate));
    }
    const std::vector<std::size_t> order = order_plugin_sentences(hint_scores, hints, proposal_scores, exact);
    if (order.empty()) return;  // no opinion: the page as the composer made it

    // The new sentences go right after the last hint; the plugin's order then takes the slots they form.
    std::vector<std::size_t> block = compared;
    std::size_t at = compared.back() + 1;
    for (const CandidateEntry& entry : proposals) {
        result.entries.insert(result.entries.begin() + static_cast<std::ptrdiff_t>(at), entry);
        block.push_back(at++);
    }
    put_plugin_order(result, block, order, RecommendedBy::kPluginCompose);
    std::vector<std::string> shown = texts_of(block);
    result.extent.known_count += static_cast<int>(proposals.size());
    remember(std::move(shown), std::move(proposals));
}

bool Engine::english_candidate(const std::string& input, bool valid_pinyin, CandidateEntry* entry, int* slot) const {
    const auto& ec = runtime_->config().english;
    if (!ec.mixed_in_chinese || static_cast<int>(input.size()) < ec.min_input) return false;
    if (!std::all_of(input.begin(), input.end(), [](char c) { return c >= 'a' && c <= 'z'; })) return false;
    // Only a word typed in full (exact match, rare words included); the best-scored spelling
    // when several differ in case ("us" / "US"). Else a word the user taught English mode
    // (issue #85, e.g. wokao), when learning is on as English mode needs it.
    std::string text;
    int score = 0;
    if (auto lexicon = EnglishLexicon::shared()) {
        const std::vector<EnglishWord> words = lexicon->lookup(input, 1, 0, true);
        if (!words.empty() && words[0].exact) {
            text = words[0].text;
            score = words[0].score;
        }
    }
    if (text.empty() && runtime_->config().candidate_learning) {
        if (auto learning = EnglishLearning::shared()) text = learning->user_word(input);
    }
    if (text.empty()) return false;

    // Valid pinyin (a Chinese candidate for the whole input): the word goes after the leading
    // (Laya-ranked) Chinese candidate, whichever that is. Otherwise (e.g. "hello", where the
    // pinyin candidates only cover a prefix) the word leads the page. A letter word is a candidate
    // only when the input spells it in full (letter_units.h): "upan" has U盘 first, the word second;
    // "up", "us", "it" have no letter word and keep the word first.
    // Shuangpin reads nearly any letters as syllables: a word only where it does not.
    if (valid_pinyin &&
        pinyin_method().english_words == EnglishWords::kWhereKeysReadNoPinyin) {
        return false;
    }
    Candidate c;
    c.text = std::move(text);
    c.source = CandidateSource::kEnglish;
    c.code = input;
    c.input_code = input;
    c.frequency = score;
    c.source_frequency = score;
    *slot = valid_pinyin ? (std::max)(0, ec.position_in_pinyin) + 1 : 1;
    *entry = make_text_candidate_entry(std::move(c), input.size(), input);
    mark_english_word(*entry);
    return true;
}

int Engine::picked_english_slot(const std::string& input, const CandidateEntry& word,
                                const std::vector<CandidateEntry>& page,
                                const std::vector<CandidateEntry>& set_aside) const {
    if (!runtime_->config().candidate_learning) return 0;
    const Dict& dict = runtime_->pinyin_dict();
    const RecentUse own = dict.recent_use(word.candidate, input);
    if (own.weight <= 0.0) return 0;
    // A Chinese candidate is looked up as it is learned (commit_learning.cc).
    const auto used_as_much = [&](const CandidateEntry& entry) {
        if (entry.candidate.source != CandidateSource::kPinyin || consumed_input(entry) != input.size() ||
            entry.candidate.text == word.candidate.text) {
            return false;
        }
        const auto& action = std::get<TextSelectionAction>(entry.selection);
        const std::string& learned_code = action.variants[action.primary_variant].input_code;
        const std::string& code = learned_code.empty() ? input : learned_code;
        return dict.recent_use(entry.candidate, without_separators(code)).weight >= own.weight;
    };
    const bool leads = own.confirmed && std::none_of(page.begin(), page.end(), used_as_much) &&
                       std::none_of(set_aside.begin(), set_aside.end(), used_as_much) &&
                       learned_words_recent_use(input, word.candidate.text) < own.weight;
    return leads ? 1 : 2;
}

double Engine::learned_words_recent_use(const std::string& input, const std::string& except_text) const {
    const PinyinResourceSet* pinyin = active_pinyin_resources();
    if (!pinyin) return 0.0;
    const PinyinQueryPolicy& policy = runtime_->pinyin_query_policy();
    TypedReadingOptions options;
    options.enable_fuzzy = policy.enable_fuzzy;
    options.fuzzy_groups = policy.fuzzy_groups;
    options.initials = policy.abbreviations;
    options.still_typing = true;
    const TypedReadingMatcher typed(*pinyin, input, options);
    return runtime_->pinyin_dict().highest_recent_use(
        typed.first_letters(), [&](std::string_view text, std::string_view syllables) {
            // Every syllable typed, the last one perhaps unfinished: not a word that goes on past the letters.
            const auto count = static_cast<std::size_t>(std::count(syllables.begin(), syllables.end(), ':')) + 1;
            return text != except_text && typed.matches(syllables, count);
        });
}

std::function<std::vector<CandidateEntry>(const CandidateEntry&)> Engine::followers_of(
    std::unordered_set<std::string>& taken, const CompositionState* state, int budget, bool* deferred,
    std::vector<CandidateEntry>* first, std::vector<SlotRequest>* requests) const {
    if (!runtime_) return {};
    const SymbolTable* symbols = runtime_->config().emoji_candidates && (!state || method_traits_for(state->active().scheme).emoji_followers)
                                     ? runtime_->symbol_table() : nullptr;
    // A private value can only be committed, never used to complete another segment.
    const auto table = state && !state->active().has_codes() && !state->active().aux_active &&
                               !literal_letters_part_ && !direct_aux_pass_ && !zhuyin_span_text_ &&
                               (!zhuyin_ || context_.zhuyin.by_char)
                           ? WordFollowerTable::shared() : nullptr;
    if (!symbols && !table) return {};
    const std::size_t bytes = state ? state->active().input.size() : 0;
    std::shared_ptr<const ScriptConverter> converter =
        types_traditional(runtime_->config()) ? ScriptConverter::shared() : nullptr;
    if (table && first) {
        const int page_size = (std::max)(1, runtime_->config().page_size);
        for (std::size_t i = 0; i < first->size() && i < static_cast<std::size_t>(page_size); ++i) {
            CandidateEntry& entry = (*first)[i];
            const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
            if (!action || action->consumed_input_bytes != bytes ||
                (entry.candidate.source != CandidateSource::kPinyin && entry.candidate.source != CandidateSource::kWubi)) continue;
            const std::string& word = entry.candidate.text;
            const std::string simple = converter ? converter->convert(word, ConvertDirection::kToSimplified) : word;
            const std::string& key = !table->lookup(word) && simple != word ? simple : word;
            if (!table->lookup(key)) continue;
            entry.follower_group = static_cast<std::uint8_t>(i + 1);
            entry.follower_position = static_cast<std::uint8_t>((std::min)(page_size, table->position(key)));
            if (!requests) continue;
            // Don't rely on the first page's bounded sample: the same phrase
            // can be the very last value in a large private list.
            for (auto& request : *requests) {
                if (request.entry.candidate.source != CandidateSource::kPhrase ||
                    !table->contains(key, request.entry.candidate.text)) continue;
                request.entry.candidate.word_follower = true;
                request.entry.fixed_follower = true;
            }
        }
    }
    const auto* aliases = first ? nullptr : &context_.paging_state().shortcut_anchors;
    return [symbols, converter, table, bytes, &taken, budget, deferred, aliases, per_word = first ? budget : 0](
               const CandidateEntry& entry) mutable {
        std::vector<CandidateEntry> out;
        // Another group may take a slot before this one. A large list at
        // the old first place must not exhaust its new neighbour's budget.
        if (per_word) budget = per_word;
        const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
        const bool pinyin = entry.candidate.source == CandidateSource::kPinyin;
        const bool alias = entry.candidate.source == CandidateSource::kPhrase && !is_follower(entry) &&
                           (entry.follower_group || (aliases && aliases->count(entry.candidate.text)));
        if (!action || (!pinyin && entry.candidate.source != CandidateSource::kWubi && !alias)) return out;
        const std::string& word = entry.candidate.text;
        const std::string simple = converter ? converter->convert(word, ConvertDirection::kToSimplified) : word;
        const auto append = [&](const std::vector<std::string>* texts, bool user) {
            if (!texts) return;
            for (const std::string& text : *texts) {
                if (user && !budget) {
                    if (deferred) *deferred = true;
                    break;
                }
                if (text == word || !taken.insert(text).second) continue;
                if (user) --budget;
                Candidate c;
                c.text = text;
                c.source = user ? CandidateSource::kPhrase : CandidateSource::kSymbol;
                c.word_follower = user;
                out.push_back(make_text_candidate_entry(std::move(c), action->consumed_input_bytes));
                out.back().follower_group = entry.follower_group;
            }
        };
        if (table && action->consumed_input_bytes == bytes) {
            const auto* exact = table->lookup(word);
            append(!exact && simple != word ? table->lookup(simple) : exact, true);
        }
        if (symbols && pinyin) append(symbols->emoji_for(simple), false);
        return out;
    };
}

void Engine::add_followers(int limit, TranslationResult& result, const CompositionState* state, int block,
                           std::vector<SlotRequest>* requests) const {
    // Issue #59 (user, 2026-12-08): no limit per word, at most page_size / 2 followers a page; what a page has
    // no room for opens the next page (lay_out_followers; translate_later_page lays out the later pages').
    std::unordered_set<std::string> taken;
    for (const CandidateEntry& entry : result.entries) taken.insert(entry.candidate.text);
    // Even a single word can have 100,000 alternatives. The next page is rebuilt
    // from the table, so bound each first-page group to one page plus evidence of overflow.
    const int budget = (std::max)({1, limit, runtime_->config().page_size}) + 1;
    const auto followers = followers_of(taken, state, budget, nullptr, &result.entries, requests);
    if (!followers) return;
    FollowerLayout layout;
    layout.page_size = (std::max)(1, runtime_->config().page_size);
    std::vector<std::uint8_t> in_block;
    if (block > 0) {
        in_block.assign(result.entries.size(), 0);
        for (int i = 0; i < block && i < static_cast<int>(in_block.size()); ++i) in_block[static_cast<std::size_t>(i)] = 1;
    }
    const std::size_t translated = result.entries.size();
    result.entries = lay_out_followers(std::move(result.entries), layout, followers, false,
                                       block > 0 ? &in_block : nullptr);
    const bool any = result.entries.size() != translated || !layout.pending.empty();
    // Words pushed out (and followers left for the next page) come on the next page, as after English words.
    bool more = !layout.pending.empty();
    // The slot pass needs all the original anchors, including hand-pinned
    // words displaced by the first group's followers. It cuts to limit.
    const bool groups = std::any_of(result.entries.begin(), result.entries.end(),
                                   [](const CandidateEntry& e) { return e.follower_group != 0; });
    if (limit > 0 && static_cast<int>(result.entries.size()) > limit) {
        if (!groups) result.entries.resize(static_cast<size_t>(limit));
        more = true;
    }
    if (any) {
        const int size = static_cast<int>(result.entries.size());
        const int kept = limit > 0 ? (std::min)(size, limit) : size;
        result.extent = make_candidate_extent((std::max)(result.extent.known_count, kept + (more ? 1 : 0)), kept,
                                              !result.extent.complete);
    }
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

RecommendedBy Engine::rank_english_with_plugin(const CompositionState& state, const std::string& typed,
                                               std::vector<EnglishWord>& words) {
    // The words the built-in model would compare (LayaRerank::apply_english): at least two, and typed
    // letters. The privacy and host gates are the rank stage's (chosen, a ranker the session may use,
    // allowed in this box, the host usable).
    if (words.size() < 2 || typed.empty() ||
        !stage_active(ModelScenario::kRank, /*plugin=*/true, state.active().scheme)) {
        return RecommendedBy::kNone;
    }
    const Config& config = runtime_->config();
    auto query = std::make_shared<PluginRankQuery>();
    query->scheme = "english";
    query->input = typed;
    query->profile = may_record();
    // F4 (D1): exactly context.rank, as for Chinese; the 1.5 times is the built-in English model's alone.
    const int chars = role_chars(config, ContextRole::kRank);
    query->context = tail_chars(laya_context(state), static_cast<std::size_t>(chars));
    for (const EnglishWord& word : words) query->candidates.push_back({word.text, false});
    std::optional<PluginRankAnswer> answer = plugin_ranker_->cached(*query);
    if (!answer) {
        // No answer yet: the question waits for the refresh path.
        rank_plugin_.work = std::move(query);
        rank_plugin_.work_key = continuation_key(state);
    }
    const std::vector<Score> plugin_scores =
        answer && answer->scores.size() == words.size() ? answer->scores : std::vector<Score>();
    if (const SecondScores second_scores = choice_for_english(state, typed)) {  // 高级选词, as in rank_with_plugin
        std::vector<std::string> texts;
        for (const EnglishWord& word : words) texts.push_back(word.text);
        const std::vector<Score> second = second_scores(texts);
        if (second.size() == words.size()) {
            if (!answer) answer.emplace();
            if (answer->scores.size() != words.size()) answer->scores.assign(words.size(), std::nullopt);
            answer->scores = average_scores(answer->scores, second, config.uni.choice.other_weight);
        }
    }
    if (!answer) return RecommendedBy::kNone;  // the dictionary order stays
    const std::vector<std::size_t> order = order_plugin_english(*answer, words.size());
    if (order.empty()) return RecommendedBy::kNone;  // no opinion
    std::vector<EnglishWord> ordered;
    ordered.reserve(words.size());
    for (const std::size_t i : order) ordered.push_back(std::move(words[i]));
    words = std::move(ordered);
    return picked_by(plugin_scores, order.front());
}

void Engine::refresh_english_candidates() {
    const std::string typed = context_.composition().active().input;
    const auto& ec = runtime_->config().english;
    context_read_.clear();
    rank_plugin_.forget_work();  // a question of an earlier word is not asked
    choice_page_.forget_work();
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
        // Who orders the completions: the rank plugin when the settings choose one (it replaces the
        // built-in model: no answer, no consent, a private box all leave the dictionary order, and the
        // model is not asked), else the built-in model.
        const bool plugin_serves = plugin_chosen(runtime_->config(), ModelScenario::kRank);
        const std::string first_before = words.empty() ? std::string() : words.front().text;
        // Issue #78: whose recommendation it is, and whether the model moved it first.
        RecommendedBy by = RecommendedBy::kNone;
        if (plugin_serves) {
            by = rank_english_with_plugin(context_.composition(), typed, words);
        } else if (LayaRerank::instance().apply_english(
                       runtime_->config(), laya_context(context_.composition()), typed, words, may_record(),
                       choice_for_english(context_.composition(), typed), &context_read_)) {
            by = RecommendedBy::kLayaWord;
        } else if (runtime_->config().laya.rank && choice_replaces_model() &&
                   rank_english_with_choice(context_.composition(), typed, words)) {
            by = RecommendedBy::kRule;
        }
        bool recommended = by != RecommendedBy::kNone;
        bool plugin_ranked = by == RecommendedBy::kPluginRank;
        bool promoted = recommended && !words.empty() && words.front().text != first_before;
        if (!recommended && !words.empty() && words.front().corrected) {
            recommended = true;  // only corrections: the best one is the recommendation
            by = RecommendedBy::kRule;
        }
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
                plugin_ranked = false;  // the learned pick, not the plugin's, is the recommendation
                by = RecommendedBy::kRule;
                promoted = false;
            }
        }
        if (recommended && !words.empty() && words.front().text == typed) {
            entries.front().candidate.recommended = true;  // the pick is what was typed
            entries.front().candidate.plugin_ranked = plugin_ranked;
            entries.front().candidate.recommended_by = by;
            entries.front().candidate.promoted = promoted;
        }
        int corrections = 0;
        for (size_t i = 0; i < words.size(); ++i) {
            const auto& w = words[i];
            if (static_cast<int>(entries.size()) >= count) break;
            if (w.text == typed) continue;  // already first
            if (w.corrected && corrections >= ec.correction_count) continue;
            entries.push_back(make_english_entry(w.text, typed, w.score));
            entries.back().candidate.recommended = recommended && i == 0;
            entries.back().candidate.plugin_ranked = plugin_ranked && i == 0;
            if (recommended && i == 0) {
                entries.back().candidate.recommended_by = by;
                entries.back().candidate.promoted = promoted;
            }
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
    if (!may_learn()) return;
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
    if (context_.shift_english()) return "";  // in Chinese input the next word brings its space (word_gap.h)
    return runtime_ && runtime_->config().english_spaced() ? " " : "";
}

bool Engine::words_spaced() const {
    // English mode spaces its words its own way (english_auto_space); Shift's inline ASCII in Chinese
    // input is no English mode.
    const bool english_mode = (english_composing_ && !context_.shift_english()) ||
                              (ascii_composer_.is_ascii_mode() && !ascii_composer_.is_temporary_ascii());
    return runtime_ && runtime_->config().mixed_spaced() && !english_mode;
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

bool Engine::completes_english(const OutputOptions& opts) const {
    // #120: "letters only" configures persistent English. It must not hide the
    // typed word in a Chinese composition started with Shift + letter.
    return runtime_ && runtime_->config().english.completion_in_ascii && !opts.full_shape &&
           EnglishLexicon::shared();
}

void Engine::offer_shift_english(const OutputOptions& opts) {
    const std::string& typed = context_.active_input();
    if (!context_.is_composing() || !context_.shift_english() || !completes_english(opts) ||
        !std::all_of(typed.begin(), typed.end(), [](unsigned char c) { return std::isalpha(c) != 0; })) {
        return;
    }
    english_composing_ = true;  // process_english_key takes the next keys
    refresh_english_candidates();
}

ProcessResult Engine::pick_english(int index) {
    const CandidateEntry* entry = context_.candidate_entry(index);
    if (!entry) return ProcessResult::ACCEPTED;
    const std::string word = entry->candidate.text;
    learn_english_commit(context_.active_input(), word);
    return commit_english(word + english_auto_space());
}

ProcessResult Engine::commit_english(std::string text) {
    if (context_.shift_english()) {  // an English word in Chinese input: 用 PPT
        SpacedText spaced(context_.word_spacing().on, context_.word_spacing().left);
        spaced.append(text, true, true);
        text = spaced.take();
    }
    reset_composition_state();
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
        // (Shift+letter in Chinese mode starts one too: offer_shift_english.)
        if (!english_word_mode_ || !letter || event.is_caps_lock() || !ascii_composer_.is_ascii_mode() ||
            ascii_composer_.is_temporary_ascii() || context_.is_composing() || !completes_english(opts)) {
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
    // PageUp / PageDown, as in Chinese mode. The character page keys (shortcuts.page_up /
    // page_down: - = , . [ ]) type through below as other punctuation does (issue #57:
    // "well-known", "x=1", "Hello, world").
    if (const PageKey page = page_key(event, context_);
        page != PageKey::kNone && (event.keycode == VK_PRIOR || event.keycode == VK_NEXT)) {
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
        return pick_english(digit);
    }
    // Any other printable key (punctuation, 0, numpad, shifted digits): the word and the
    // character, so ordinary English typing is never blocked. A punctuation mark goes after the
    // highlighted word, as Space does (the typed text unless the arrows moved; issue #28: no
    // space then); a digit after the typed text ("mp3").
    if (auto ch = normalize_ascii_key(event)) {
        const int h = (std::max)(0, context_.translation().highlighted);
        const CandidateEntry* entry = *ch >= '0' && *ch <= '9' ? nullptr : context_.candidate_entry(h);
        const std::string word = entry ? entry->candidate.text : typed;
        if (context_.shift_english()) {
            // In Chinese mode the word goes on as inline ASCII, without candidates: C++, name@x (the letters
            // after the mark would be pinyin otherwise). process_inline_ascii_composition types the key.
            if (word != typed) context_.set_preedit(word);
            english_composing_ = false;
            return std::nullopt;
        }
        learn_english_commit(typed, word);
        // What the key types in English's punctuation table (issue #62; the key itself by default).
        const std::string mark = key_value(*ch, opts, context_, true);
        // Issue #63: the symbol with its pair, or over the closer after the caret (a word before it).
        const std::optional<AutoPair> pair = opts.auto_pair && opts.caret.readable
                                                 ? auto_pair(mark, {}, true, opts.caret.after)
                                                 : std::nullopt;
        if (!pair) return commit_english(word + mark);
        const ProcessResult committed = commit_english(word + pair->open + pair->close);
        caret_shift_ = pair->caret_shift;
        return committed;
    }
    return ProcessResult::ACCEPTED;  // other non-text keys are ignored while a word is open
}

namespace {

// The first page as the later pages start from it: its entries, what its model or plugin set aside and
// how many the window showed.
uint64_t paging_lead_key(const Context& context, int visible_count) {
    uint64_t hash = 14695981039346656037ull;
    const auto mix = [&hash](const std::string& text) {
        for (const unsigned char c : text) {
            hash ^= c;
            hash *= 1099511628211ull;
        }
        hash ^= 0xffu;
        hash *= 1099511628211ull;
    };
    const TranslationResult& first = context.first_page_translation();
    for (const CandidateEntry& entry : first.entries) mix(paging_identity(entry));
    mix("|");
    for (const CandidateEntry& entry : first.set_aside) mix(paging_identity(entry));
    mix(std::to_string(context.first_page_shown(visible_count)));
    return hash;
}

}  // namespace

bool Engine::page_plugin_applied() const {
    const CompositionScheme scheme = context_.composition_scheme();
    const std::string key = continuation_key(context_.composition());
    return (!compose_plugin_.shown_key.empty() && compose_plugin_.shown_key == key &&
            stage_active(ModelScenario::kCompose, /*plugin=*/true, scheme)) ||
           (!rank_plugin_.shown_key.empty() && rank_plugin_.shown_key == key &&
            stage_active(ModelScenario::kRank, /*plugin=*/true, scheme));
}

bool Engine::paging_later_segments() const {
    return runtime_ && runtime_->config().advanced.later_page_segments &&
           context_.first_page_translation().segment_pages &&
           method_traits_for(context_.composition_scheme()).pinyin_readings;
}

bool Engine::paging_aux_state() const {
    if (!runtime_) return false;
    // Both ways of typing the code (user 2026-12-09): "shiR" pages like "shi`r" (its aux_error and block
    // carry on to the later pages).
    const AuxConstraint aux = effective_aux_constraint(runtime_->config(), context_.composition());
    return aux.on();
}

PagingKey Engine::paging_key(int visible_count) const {
    PagingKey key;
    key.revision = context_.composition().revision();
    key.input = context_.composition().active().input;
    key.lead = paging_lead_key(context_, visible_count);
    key.arranged = paging_later_segments();
    key.aux = paging_aux_state();
    return key;
}

bool Engine::paging_state_current(int visible_count, int target_offset) const {
    const PagingState& state = context_.paging_state();
    if (!state.built || !(state.key == paging_key(visible_count)) ||
        (state.key.arranged && state.caret != context_.composition().active().cursor)) {
        return false;
    }
    const int off = target_offset - state.seq_base;
    return off >= 0 && off <= static_cast<int>(state.seq.size());
}

bool Engine::build_paging_pool(const QueryDeadline& deadline, bool with_deadline, int size, uint32_t effort,
                               bool later_pages, TranslationResult& pool) {
    const QueryDeadline none;
    with_deadline = with_deadline && deadline.enabled;
    ++paging_stats_.builds;
    ++paging_stats_.key_builds;
    bool cut = false;
    if (with_deadline && deadline.expired()) {
        cut = true;  // the PageDown came past its deadline: not even started
        pool = TranslationResult{};
    } else {
        pool = translate_composition(context_.composition(), 0, 0, with_deadline ? deadline : none, size, effort,
                                     later_pages);
        if (with_deadline && paging_cut_builds_ > 0) {
            --paging_cut_builds_;
            cut = true;
        }
        if (with_deadline && deadline.expired() &&
            (!pool.usable() || pool.status != TranslationStatus::kSuccess || !pool.extent.complete)) {
            cut = true;
        }
    }
    if (cut) {
        // Not used: what a cut pool holds says nothing of the pool (T0 holds for complete scans only).
        ++paging_stats_.cuts;
        ++paging_stats_.key_cuts;
        ++context_.paging_state().cuts;
        if (trace_enabled_) trace_.deadline_exceeded = true;
        return false;
    }
    // A shortcut already shown can hide the matching natural word deep
    // in the pool. Recover it before admission removes duplicate texts.
    // This runs only when paging, never in the first-page keystroke path.
    if (pool.usable() && !paging_aux_state() && WordFollowerTable::shared()) {
        auto& found = context_.paging_state().shortcut_anchors;
        std::unordered_set<std::string> pending;
        const auto& first = context_.first_page_translation();
        for (const auto* entries : {&first.entries, &first.set_aside}) {
            for (const auto& e : *entries) {
                if (e.candidate.source == CandidateSource::kPhrase && !is_follower(e) &&
                    !e.follower_group && !found.count(e.candidate.text)) pending.insert(e.candidate.text);
            }
        }
        if (!pending.empty()) {
            for (const auto& e : pool.entries) {
                if (e.candidate.source != CandidateSource::kPinyin && e.candidate.source != CandidateSource::kWubi &&
                    !(e.candidate.source == CandidateSource::kPhrase && e.follower_group)) continue;
                const auto* select = std::get_if<TextSelectionAction>(&e.selection);
                if (select && select->consumed_input_bytes == context_.active_input().size() && pending.erase(e.candidate.text))
                    found.insert(e.candidate.text);
                if (pending.empty()) break;
            }
        }
    }
    return pool.usable();
}

void Engine::commit_paging_pool(const TranslationResult& pool, int size, uint32_t effort, bool grows) {
    PagingState& state = context_.paging_state();
    const bool more = pool.extent.state == CandidateExtentState::kHasMore;
    state.pool_size = size;
    state.pool_effort = effort;
    state.pool_scan_cut = !pool.extent.complete;
    // Wubi's pool grows while it holds less than there is: up to kPagingPoolMost, a cut scan up to
    // kPagingMostEffort (next_paging_pool). Pinyin's (and F1's) is all there is when built.
    const bool larger = more && size < kPagingPoolMost;
    const bool harder = state.pool_scan_cut && effort < kPagingMostEffort;
    state.pool_complete = !grows || (!larger && !harder);
    if (state.pool_complete && more) ++paging_stats_.capped;
    state.aux_error = pool.aux_error;
}

std::string Engine::original_keys(const CompositionState& state, const TranslationResult& first) const {
    const ActiveSegment& active = state.active();
    if (zhuyin_span_text_ || !method_traits_for(active.scheme).page_frame || active.phrase_gathered() ||
        first.aux_error) return {};
    if (zhuyin_) {
        const auto& z = context_.zhuyin;
        return z.by_char ? zhuyin_raw_keys(z, 0, z.syllables.size()) : std::string{};
    }
    return active.typed_text();
}

namespace {
bool commits_keys(const CandidateEntry& entry, const std::string& keys, std::size_t bytes) {
    const auto* text = std::get_if<TextSelectionAction>(&entry.selection);
    return text && text->consumed_input_bytes == bytes && text->text == keys && entry.candidate.text == keys;
}
}  // namespace

TranslationResult Engine::translate_first_page(const CompositionState& state, const QueryDeadline& deadline) {
    TranslationResult result = translate_composition(state, 0, 0, deadline);
    // Only a short list gets a new last item. A full bar, or one cut short by
    // the window, leaves the original for the start of the next page. Keep the
    // raw action out of the model, temporary auxiliary queries and paging pool.
    if (!runtime_ || !result.usable() || result.entries.empty() ||
        static_cast<int>(result.entries.size()) >= runtime_->config().page_size ||
        result.extent.state == CandidateExtentState::kHasMore || !result.set_aside.empty()) return result;
    const auto& active = state.active();
    // A real alternative (including a user's follower) can prevent auto-commit.
    // The choice of the typed keys alone must never prevent it.
    if (WubiInputPolicy::should_auto_commit(active.scheme, active.input, result, runtime_->config()) &&
        !has_gather_phrase(active.input)) return result;
    const auto keys = original_keys(state, result);
    if (keys.empty() || std::any_of(result.entries.begin(), result.entries.end(), [&](const CandidateEntry& entry) {
            return commits_keys(entry, keys, active.input.size());
        })) return result;
    result.entries.push_back(make_raw_input_entry(keys, active.input.size()));
    const int count = static_cast<int>(result.entries.size());
    result.extent = make_candidate_extent(count, count, !result.extent.complete);
    return result;
}

CandidatePresentationPage Engine::presentation_page() const {
    const auto& entries = context_.translation().entries;
    auto page = context_.translation().presentation_page();
    if (page.page_index || page.page_offset || entries.empty() || english_composing_ ||
        page.extent.state == CandidateExtentState::kHasMore) return page;
    const auto keys = original_keys(context_.composition(), context_.first_page_translation());
    if (!keys.empty() && std::none_of(entries.begin(), entries.end(), [&](const CandidateEntry& entry) {
            return commits_keys(entry, keys, context_.active_input().size());
        })) {
        const int size = static_cast<int>(entries.size());
        page.extent = make_candidate_extent(size + 1, size, !page.extent.complete);
    }
    return page;
}

void Engine::place_original_keys(int visible_count) {
    // Do this only on building the sequence after page one. The next page may itself
    // open a panel or cause a pool rebuild. Neither should add a second copy.
    if (context_.page_index() != 0 || visible_count <= 0) return;
    const std::string keys = original_keys(context_.composition(), context_.first_page_translation());
    if (keys.empty()) return;
    const std::size_t bytes = context_.active_input().size();
    const auto same = [&](const CandidateEntry& entry) { return commits_keys(entry, keys, bytes); };
    const auto& first = context_.translation().entries;
    if (std::any_of(first.begin(), first.begin() + visible_count, same)) return;
    PagingState& state = context_.paging_state();
    if (state.aux_error) return;
    // The original may already be a word, a shortcut or a follower further down.
    // Keep it once, with the raw action and without the previous item's learning.
    const auto existing = std::find_if(state.seq.begin(), state.seq.end(), same);
    if (existing != state.seq.end()) {
        const auto at = existing - state.seq.begin();
        if (static_cast<std::size_t>(at) < state.late_begin) --state.late_begin;
        state.seq.erase(existing);
        state.in_block.erase(state.in_block.begin() + at);
    }
    state.seq.insert(state.seq.begin(), make_raw_input_entry(keys, bytes));
    state.seen_texts.insert(keys);
    // The raw key is selectable before the rest of an auxiliary match block.
    // Keep the block contiguous so its boundary still marks the first nonmatch.
    const bool before_matches = state.key.aux && !state.in_block.empty() && state.in_block.front();
    state.in_block.insert(state.in_block.begin(), before_matches ? 1 : 0);
    if (state.key.arranged) ++state.late_begin;
}

TranslationResult Engine::translate_later_page(const QueryDeadline& deadline, int visible_count,
                                               int target_offset) {
    TranslationResult unavailable;
    unavailable.status = TranslationStatus::kFailed;
    unavailable.extent.state = CandidateExtentState::kIndeterminate;
    unavailable.extent.complete = false;
    // The page shown has candidates and the input is the one they were for (process_key turns pages
    // only while it is unchanged). The next page is a slice of Context::paging_state's seq (issue #57
    // §3.2b; later_pages.h has the design).
    if (!runtime_ || visible_count <= 0 || !context_.candidate_entry(visible_count - 1)) {
        return unavailable;
    }
    const int page_size = (std::max)(1, runtime_->config().page_size);
    const std::string& input = context_.composition().active().input;
    const std::size_t caret = context_.composition().active().cursor;
    const PagingKey key = paging_key(visible_count);
    const bool later = key.arranged;
    const bool aux = key.aux;
    // Only Wubi's pool grows (its snapshot's work grows with the size); pinyin's is the whole table at once.
    const MethodTraits& method = method_traits_for(context_.composition_scheme());
    const bool grows = method.paging_pool_grows;
    PagingState& state = context_.paging_state();
    const auto with_deadline = [&] { return state.cuts < kPagingDeadlineTries; };

    if (!paging_state_current(visible_count, target_offset)) {
        // A new seq, from the first page and the pool (long pinyin's also when the caret moved). Cuts of a
        // pool for this very page count on.
        const int cuts = !state.built && state.key == key ? state.cuts : 0;
        state = PagingState{};
        state.key = key;
        state.caret = caret;
        state.cuts = cuts;
        const int size = grows ? kPagingPool0 : kPagingPoolAll;
        TranslationResult pool;
        if (!build_paging_pool(deadline, with_deadline(), size, 0, later, pool)) {
            return unavailable;
        }
        state.built = true;
        state.seq_base = target_offset;
        commit_paging_pool(pool, size, 0, grows);
        PagingAdmission admission(state, input.size());
        for (const CandidateEntry& entry : context_.published_candidates(visible_count)) admission.see(entry);
        const TranslationResult& first_page = context_.first_page_translation();
        const std::size_t shown = static_cast<std::size_t>(
            (std::clamp)(context_.first_page_shown(visible_count), 0, static_cast<int>(first_page.entries.size())));
        if (reads_by_lattice(context_.composition())) {
            list_lattice_pages(first_page, shown, admission, std::move(pool));
        } else if (!later) {
            // Lead: what the first page's window had no room for, then what its model or plugin set aside.
            PagingSource lead;
            lead.wholes_by_pool = true;
            lead.entries.assign(first_page.entries.begin() + static_cast<std::ptrdiff_t>(shown),
                                first_page.entries.end());
            lead.entries.insert(lead.entries.end(), first_page.set_aside.begin(), first_page.set_aside.end());
            if (aux) {
                const AuxConstraint constraint =
                    effective_aux_constraint(runtime_->config(), context_.composition());
                const auto block = std::stable_partition(lead.entries.begin(), lead.entries.end(),
                                                         [&](const CandidateEntry& entry) {
                                                             return aux_matches(constraint, entry.candidate.text);
                                                         });
                lead.aux_block = static_cast<int>(block - lead.entries.begin());
            }
            if (first_page.plugin_ordered && !page_plugin_applied() && !first_page.set_aside.empty()) {
                // The plugin that ordered the first page went away (off, gone, a private box): what it set
                // aside comes in the translator's order.
                std::unordered_map<std::string, std::size_t> at;
                for (std::size_t i = 0; i < pool.entries.size(); ++i) at.emplace(paging_identity(pool.entries[i]), i);
                const auto rank = [&](const CandidateEntry& entry) {
                    const auto found = at.find(paging_identity(entry));
                    return found == at.end() ? pool.entries.size() : found->second;
                };
                const auto aside = lead.entries.end() - static_cast<std::ptrdiff_t>(first_page.set_aside.size());
                std::stable_sort(aside, lead.entries.end(), [&](const CandidateEntry& a, const CandidateEntry& b) {
                    return rank(a) < rank(b);
                });
            }
            PagingSource listed;
            listed.aux_block = pool.aux_block_size;
            listed.entries = std::move(pool.entries);
            std::vector<PagingSource> sources;
            sources.push_back(std::move(lead));
            sources.push_back(std::move(listed));
            order_later_pages(std::move(sources), admission, aux, state.seq, state.in_block);
        } else {
            // Long pinyin (C): the parts to pick one by one (arrange_long_pinyin_pages) for the caret where it is.
            state.seq = arrange_long_pinyin_pages(std::move(pool.entries), input, caret, first_page, shown, admission,
                                                  &state.late_begin);
            state.in_block.assign(state.seq.size(), 0);
        }
        // Reserve the raw slot before laying out emoji so that the per-page limit
        // is evaluated on the pages the user will actually see.
        place_original_keys(visible_count);
        if ((method.emoji_followers || WordFollowerTable::shared()) &&
            !make_slot_aux(runtime_->config(), context_.composition()).on()) {
            lay_out_paging_followers(visible_count, page_size, (std::max)(64, 2 * page_size));
        }
    }

    // Every emitted user alternative occupies a slot. Thus the first budget
    // slots are stable even when the table has more. Grow only as a reader
    // approaches the boundary, including when scrolling an expanded panel.
    const int needed = target_offset - state.seq_base + page_size;
    if (state.follower_window && needed >= state.follower_window) {
        lay_out_paging_followers(visible_count, page_size, (std::max)(needed + 1, 2 * state.follower_window));
    }

    // Wubi: grow the pool (next_paging_pool) while it is not complete and less than a page is left. Its new
    // entries go at the end of seq (the snapshot only grows: they follow the ones seq has). A growth cut by
    // the deadline: no short page in the middle; the next PageDown goes on from here.
    const auto left = [&] {
        return static_cast<int>(state.seq.size()) - (target_offset - state.seq_base);
    };
    while (!state.pool_complete && left() < page_size) {
        const PagingPoolStep step = next_paging_pool(state.pool_size, state.pool_effort, state.pool_scan_cut);
        TranslationResult pool;
        if (!build_paging_pool(deadline, with_deadline(), step.size, step.effort, later, pool)) {
            return unavailable;
        }
        PagingAdmission admission(state, input.size());
        const int previous_size = static_cast<int>(state.seq.size());
        const int budget = (std::max)(64, 2 * page_size);
        bool deferred = false;
        const auto followers = followers_of(state.seen_texts, &context_.composition(), budget, &deferred);
        for (std::size_t i = 0; i < pool.entries.size(); ++i) {
            CandidateEntry& entry = pool.entries[i];
            if (reads_part(entry, input.size()) || !admission.admit(entry)) continue;
            state.seq.push_back(std::move(entry));
            state.in_block.push_back(aux && static_cast<int>(i) < pool.aux_block_size ? 1 : 0);
            if (followers) {
                for (CandidateEntry& follower : followers(state.seq.back())) {
                    state.seq.push_back(std::move(follower));
                    state.in_block.push_back(0);
                }
            }
        }
        if (deferred) state.follower_window = previous_size + budget;
        commit_paging_pool(pool, step.size, step.effort, grows);
    }
    if (trace_enabled_ && deadline.expired()) {
        trace_.deadline_exceeded = true;
    }

    const int off = target_offset - state.seq_base;
    const int available = (std::max)(0, left());
    TranslationResult page;
    page.page_index = context_.page_index() + 1;
    page.page_offset = target_offset;
    page.page_size = page_size;
    const int count = (std::min)(page_size, available);
    const bool complete = state.pool_complete && !state.follower_window;
    const int known = state.seq_base + static_cast<int>(state.seq.size()) + (complete ? 0 : 1);
    page.extent = make_candidate_extent(known, target_offset + count, !complete);
    if (count == 0) return page;  // the end
    page.entries.assign(state.seq.begin() + off, state.seq.begin() + off + count);
    if (aux) {
        int block = 0;
        while (block < count && state.in_block[static_cast<std::size_t>(off + block)]) ++block;
        page.aux_block_size = block;
    }
    page.aux_error = state.aux_error;
    page.highlighted = state.aux_error ? -1 : 0;
    return page;
}

// Issue #69: the expanded candidate panel (dev/design/issue69/contract.md). A view of the pages:
// its grid reads the page shown and the paging seq as PageDown would (translate_later_page, which
// may build or grow the pool as the next PageDown would), never the page history, so the pages
// after the panel closes are the ones before it opened.

bool Engine::composition_only() const {
    // Zhuyin: the candidate window shows only when opened (Down, the second Space).
    if (zhuyin_ && context_.is_composing() && !context_.zhuyin.empty()) return !context_.zhuyin.window_open;
    return context_.is_composing() &&
           context_.composition_scheme() == CompositionScheme::kInlineAscii &&
           context_.shift_english() && context_.candidate_count() == 0;
}

bool Engine::expand_allowed() const {
    return expand_supported_ && runtime_ && runtime_->config().layout == "horizontal" &&
           runtime_->config().expand_on_down;
}

bool Engine::can_expand() const {
    // Pinyin, shuangpin and Wubi candidates; not English completion, symbols, U/V mode, raw
    // letters (CapsLock's append style) or aux codes matching nothing.
    if (wubi_edit_ || !context_.expand_allowed || !runtime_ || !context_.is_composing() || english_composing_ ||
        !method_traits_for(context_.composition_scheme()).page_frame ||
        context_.commit_source() == CommitSource::kRawCodePreserveCase ||
        context_.translation().aux_error) {
        return false;
    }
    const int visible = context_.selectable_candidate_count();
    if (visible <= 0) return false;
    if (context_.candidate_count() > visible) return true;
    // After the page shown: the seq says when it is built. Before, more may come even when the
    // page says it is the end (as PageDown, which pages the pool all the same: nv's rare
    // characters); Down then finds nothing and does what it did.
    const int next = context_.page_offset() + visible;
    if (paging_state_current(visible, next)) {
        const PagingState& state = context_.paging_state();
        return state.seq_base + static_cast<int>(state.seq.size()) > next || !state.pool_complete;
    }
    return true;
}

bool Engine::expanded_panel_current() const {
    const ExpandedPanelState& panel = context_.expanded_panel();
    return panel.open && context_.expand_allowed && context_.is_composing() &&
           !english_composing_ && context_.preedit_revision() == panel.composition_revision &&
           context_.preedit_cursor() == panel.caret &&
           context_.page_offset() == panel.row0_offset &&
           paging_lead_key(context_, panel.row0_count) == panel.lead;
}

void Engine::drop_stale_expanded_panel() {
    if (context_.expanded_panel().open && !expanded_panel_current()) {
        context_.close_expanded_panel();
    }
}

std::vector<CandidateEntry> Engine::read_candidates(int offset, int count, bool* ended) {
    std::vector<CandidateEntry> out;
    bool end = true;
    const auto& panel = context_.expanded_panel();
    const int visible = panel.open ? panel.row0_count : context_.selectable_candidate_count();
    const int page_offset = context_.page_offset();
    const int next = page_offset + visible;
    for (int i = (std::max)(offset, page_offset); i < next && static_cast<int>(out.size()) < count;
         ++i) {
        out.push_back(*context_.candidate_entry(i - page_offset));
    }
    if (runtime_ && visible > 0 && static_cast<int>(out.size()) < count &&
        context_.is_composing() && method_traits_for(context_.composition_scheme()).page_frame) {
        const QueryDeadline deadline = QueryDeadline::from_now(query_deadline_ms_);
        // The seq for the page after the one shown, built as that page's PageDown builds it.
        if (!paging_state_current(visible, next)) translate_later_page(deadline, visible, next);
        if (!paging_state_current(visible, next)) {
            end = false;  // not built in time: the next read builds it without the deadline
        } else {
            // From `offset` when the seq reaches it, else from the next page (Wubi grows on).
            int at = paging_state_current(visible, offset) ? (std::max)(offset, next) : next;
            while (static_cast<int>(out.size()) < count) {
                const TranslationResult page = translate_later_page(deadline, visible, at);
                if (!page.usable()) {
                    end = false;
                    break;
                }
                if (page.entries.empty()) break;  // the end
                for (const CandidateEntry& entry : page.entries) {
                    if (at >= offset && static_cast<int>(out.size()) < count) out.push_back(entry);
                    ++at;
                }
            }
        }
    }
    if (static_cast<int>(out.size()) >= count) end = false;  // more may come
    if (ended) *ended = end;
    return out;
}

void Engine::fill_expanded_cells(int row) {
    ExpandedPanelState& panel = context_.expanded_panel();
    if (row < 0 || row >= static_cast<int>(panel.row_first.size())) return;
    const int start = panel.row_first[static_cast<std::size_t>(row)];
    const int capacity = static_cast<int>(kExpandedCandidateCapacity);
    const int known_end = expanded_known_end(panel);
    const bool held = start == panel.cells_offset && !panel.cells.empty() &&
                      (static_cast<int>(panel.cells.size()) == capacity ||
                       (!panel.has_more && start + static_cast<int>(panel.cells.size()) == known_end));
    if (held) return;
    // One more than the cells: it tells whether the last row on screen ends there.
    bool ended = false;
    std::vector<CandidateEntry> cells = read_candidates(start, capacity + 1, &ended);
    // The comments as the bar shows them (aux code letters too), counted in their spans; the
    // view gives the window the same ones.
    std::vector<std::string> hints = shown_hints(cells);
    for (std::size_t i = 0; i < cells.size(); ++i) cells[i].hint = std::move(hints[i]);
    expanded_take_cells(panel, start, std::move(cells), ended);
}

bool Engine::open_expanded_panel() {
    if (context_.expanded_panel().open || !can_expand()) return false;
    ExpandedPanelState& panel = context_.expanded_panel();
    int visible = context_.selectable_candidate_count();
    // The bar may show more items than fit on the panel's first row. Build the
    // continuation from the actual row boundary. Clicks and keys read that same
    // sequence, and closing the panel restores the unchanged page.
    const int columns = (std::max)(1, runtime_->config().page_size);
    if (context_.page_index() == 0) {
        const std::string keys = original_keys(context_.composition(), context_.first_page_translation());
        if (!keys.empty()) {
            const auto& first = context_.translation().entries;
            const auto hints = shown_hints(first);
            const int count = expanded_first_row_count(visible, columns, [&](std::size_t i) {
                const auto& c = first[i].candidate;
                return expanded_candidate_units(c.text, hints[i], c.recommended);
            });
            const bool has_keys = std::any_of(first.begin(), first.begin() + count, [&](const CandidateEntry& entry) {
                return commits_keys(entry, keys, context_.active_input().size());
            });
            if (!has_keys) panel.first_row_limit = visible = count;
        }
    }
    panel.composition_revision = context_.preedit_revision();
    panel.caret = context_.preedit_cursor();
    panel.lead = paging_lead_key(context_, visible);
    if (!expanded_open(panel, runtime_->config().page_size, context_.page_offset(), visible,
                       [this](int row) { fill_expanded_cells(row); })) {
        // Everything fits in row 0, nothing after the page, or its pool cut by the deadline:
        // Down does what it did.
        return false;
    }
    highlight_page_as_panel();
    return true;
}

// A page candidate: the page's highlight follows, so it stays there when the panel closes.
void Engine::highlight_page_as_panel() {
    const ExpandedPanelState& panel = context_.expanded_panel();
    if (panel.highlighted < panel.grid_offset) {
        context_.set_highlighted(panel.highlighted - panel.row0_offset);
    }
}

bool Engine::move_expanded_row(int row) {
    if (!expanded_move_to_row(context_.expanded_panel(), row,
                              [this](int first) { fill_expanded_cells(first); })) {
        return false;
    }
    highlight_page_as_panel();
    return true;
}

bool Engine::step_expanded_highlight(int step) {
    if (!expanded_step(context_.expanded_panel(), step,
                       [this](int row) { fill_expanded_cells(row); })) {
        return false;
    }
    highlight_page_as_panel();
    return true;
}

bool Engine::select_grid_candidate(int index) {
    if (!runtime_) return false;
    // The open panel's numbering (the rows it showed), else the page's as it would open now.
    const ExpandedPanelState& panel = context_.expanded_panel();
    const bool open = expanded_panel_current();
    const int grid_offset = open ? panel.grid_offset
                                 : context_.page_offset() + context_.selectable_candidate_count();
    if (index < grid_offset) return false;
    // Its row is the page it would be on (one page a row): the pick reads as that page's. Only
    // while every page fills page_size: a horizontal page the window cut short (long candidates
    // at max_width) moves the later pages' starts, and the grid keeps page_size a row.
    const int columns = open ? panel.columns
                             : (std::clamp)(runtime_->config().page_size, 1,
                                            static_cast<int>(kCandidateCapacity));
    const int row_start = grid_offset + (index - grid_offset) / columns * columns;
    const std::vector<CandidateEntry> row = read_candidates(row_start, columns, nullptr);
    const int at = index - row_start;
    if (at >= static_cast<int>(row.size())) return false;
    CandidatePick pick;
    pick.index = at;
    pick.recommended = row[static_cast<std::size_t>(at)].candidate.recommended;
    for (std::size_t i = 0; i < row.size() && !pick.had_recommendation; ++i) {
        pick.had_recommendation = row[i].candidate.recommended;
        pick.plugin = row[i].candidate.plugin_ranked;
    }
    fill_query_recommendation(pick, row[static_cast<std::size_t>(at)].candidate);
    if (!dispatch_entry_selection(row[static_cast<std::size_t>(at)], pick,
                                  QueryDeadline::from_now(query_deadline_ms_))) {
        return false;
    }
    context_.close_expanded_panel();
    return true;
}

std::vector<CandidateEntry> Engine::peek_candidates(int offset, int count) {
    return read_candidates(offset, count, nullptr);
}

std::optional<CandidateEntry> Engine::candidate_at(int index) {
    if (index < context_.page_offset()) return std::nullopt;
    std::vector<CandidateEntry> read = read_candidates(index, 1, nullptr);
    if (read.empty()) return std::nullopt;
    return std::move(read.front());
}

bool Engine::learning_number_keys() const {
    if (!runtime_) return false;
    const Config& config = runtime_->config();
    return !config.chinese_gloss_target.empty() || !config.english_gloss_target.empty();
}

bool Engine::learning_number_keys_swapped() const {
    return learning_number_keys() && runtime_->config().digits_type_translation;
}

bool Engine::select_global(int index) {
    drop_stale_expanded_panel();
    const int offset = context_.page_offset();
    const int row0_count = context_.expanded_panel().open ? context_.expanded_panel().row0_count
                                                          : context_.selectable_candidate_count();
    if (index >= offset && index < offset + row0_count) {
        if (!select_candidate(index - offset)) return false;
        context_.close_expanded_panel();
        return true;
    }
    if (!select_grid_candidate(index)) return false;
    if (!context_.is_composing()) apply_commit_learning_plan();
    return true;
}

bool Engine::expanded_panel_action(ExpandedPanelAction action, int visible_candidate_count) {
    // 0: the window's count is not known for this presentation; the key's stays (the panel's
    // numbering was made with it).
    if (visible_candidate_count > 0) context_.visible_candidate_count = visible_candidate_count;
    context_.expand_allowed = expand_allowed();
    drop_stale_expanded_panel();
    const bool open = context_.expanded_panel().open;
    switch (action) {
    case ExpandedPanelAction::kOpen:
        return !open && open_expanded_panel();
    case ExpandedPanelAction::kClose:
        if (!open) return false;
        context_.close_expanded_panel();
        return true;
    case ExpandedPanelAction::kStepNext:
        return open && step_expanded_highlight(1);
    case ExpandedPanelAction::kStepPrevious:
        return open && step_expanded_highlight(-1);
    default:
        return false;
    }
}

ExpandedCandidateView Engine::expanded_candidate_view() const {
    const ExpandedPanelState& panel = context_.expanded_panel();
    const bool current = expanded_panel_current();
    if (current) {
        ExpandedCandidateView view = expanded_view(panel);
        view.allowed = context_.expand_allowed;
        return view;
    }
    ExpandedCandidateView view;
    // A panel gone stale reads as closed, one revision on (as closing it will make it).
    view.revision = panel.open ? panel.revision + 1 : panel.revision;
    view.allowed = context_.expand_allowed;
    view.expandable = can_expand();
    return view;
}

bool Engine::handle_expanded_key(const KeyEvent& event, ProcessResult* result) {
    if (event.is_key_up || is_modifier_key(event.keycode)) return false;
    drop_stale_expanded_panel();
    const ExpandedPanelState& panel = context_.expanded_panel();
    const bool plain = !event.is_shift() && !event.is_ctrl() && !event.is_alt();
    if (!panel.open) {
        // Closed: only Down opens it; every other key as before.
        if (!plain || event.keycode != VK_DOWN || !open_expanded_panel()) return false;
        *result = ProcessResult::ACCEPTED;
        return true;
    }
    const int row = expanded_row_of(panel, panel.highlighted);
    const PageKey page = event.is_ctrl() || event.is_alt() ? PageKey::kNone
                                                           : page_key(event, context_);
    // The number keys as the bar takes them: the number, and Ctrl+number in learning mode.
    // Shift+number is a symbol there (typed after the highlighted candidate), so it is below.
    const bool learning = learning_number_keys();
    const bool digit = !event.is_shift() && !event.is_alt() && (!event.is_ctrl() || learning) &&
                       event.keycode >= '0' && event.keycode <= '9';
    // A page candidate as its click (select_candidate), a later one as the page it is on.
    const auto commit = [&](int index) {
        if (!select_global(index)) return;
        if (!context_.is_composing()) *result = ProcessResult::COMMITTED;  // else a part taken
    };
    *result = ProcessResult::ACCEPTED;
    // Down and the page keys: a row on, the cell under the goal column; Up and PageUp: a row
    // back, Up from row 0 closes the panel. Left / Right, Tab and the wheel: a candidate on or
    // back, across rows.
    if ((plain && event.keycode == VK_DOWN) || page == PageKey::kNext) {
        move_expanded_row(row + 1);
    } else if (plain && event.keycode == VK_UP) {
        if (row == 0) {
            context_.close_expanded_panel();
        } else {
            move_expanded_row(row - 1);
        }
    } else if (page == PageKey::kPrevious) {
        if (row > 0) move_expanded_row(row - 1);
    } else if (plain && (event.keycode == VK_LEFT || event.keycode == VK_RIGHT)) {
        step_expanded_highlight(event.keycode == VK_LEFT ? -1 : 1);
    } else if (is_cycle_key(event)) {
        step_expanded_highlight(event.is_shift() ? -1 : 1);
    } else if (plain && event.keycode == VK_ESCAPE) {
        context_.close_expanded_panel();  // the second Esc clears the input
    } else if (digit) {
        // The highlighted row's candidates by their place in it; 0 the tenth. Past the row:
        // eaten. Row 0's page candidates are the bar's numbers: the keys go on as on the bar.
        const int at = event.keycode == '0' ? 9 : static_cast<int>(event.keycode - '1');
        const int index = at < expanded_row_size(panel, row)
                              ? panel.row_first[static_cast<std::size_t>(row)] + at
                              : -1;
        if (row == 0 && index >= 0 && index < panel.grid_offset) return false;
        // Learning mode as on the bar: Ctrl+number types the candidate's translation, the
        // number picks it; learning.digits_type_translation swaps them. The key-up and the
        // auto-repeat of a learning key are ours.
        const bool translate = learning && event.is_ctrl() != learning_number_keys_swapped();
        if (event.is_ctrl() || translate) handled_shortcut_key_ = event.keycode;
        if (index < 0) {
            // past the row: nothing
        } else if (translate) {
            translation_request_ = index;  // the server types it (commit_translation)
            *result = ProcessResult::COMMIT_TRANSLATION;
        } else {
            commit(index);
        }
    } else if (!event.is_ctrl() && !event.is_alt() && event.keycode == VK_SPACE) {
        // Shift+Space too (when it is not the full/half width switch, above): the processors
        // commit the highlight with it as with Space. A page candidate on row 0: the processors
        // commit the page's highlight (the same one).
        if (row == 0 && panel.highlighted < panel.grid_offset) return false;
        commit(panel.highlighted);
    } else {
        // Any other key closes it first, then does what it did. A symbol key commits the
        // highlighted candidate before the symbol: the panel's cell (expanded_choice_), not the
        // bar's.
        if (const CandidateEntry* cell = context_.expanded_highlight_cell()) expanded_choice_ = *cell;
        context_.close_expanded_panel();
        return false;
    }
    return true;
}

std::vector<CandidateEntry> Engine::arrange_long_pinyin_pages(std::vector<CandidateEntry> pool,
                                                              const std::string& input, std::size_t caret,
                                                              const TranslationResult& first_page, std::size_t shown,
                                                              PagingAdmission& admission, std::size_t* late) const {
    // The parts to pick one by one (arrange_later_pages over the pool) for the caret where it is. What the first
    // page set aside: its parts the pool lacks open the parts (the pool holds the translator's, T4), its
    // whole-input entries the pool lacks (a sentence only the model wrote) go last.
    std::vector<CandidateEntry> seq;
    if (late) *late = 0;
    const PinyinResourceSet* resources = active_pinyin_resources();
    LaterPagesInput arrange;
    arrange.input_bytes = input.size();
    arrange.caret = caret;
    arrange.page_size = (std::max)(1, runtime_ ? runtime_->config().page_size : 7);
    arrange.first_page = &first_page.entries;
    arrange.first_page_shown = static_cast<int>(shown);
    // Its parts the pool does not hold (the model or a plugin wrote them) open the second page's block.
    arrange.set_aside = &first_page.set_aside;
    if (resources) {
        arrange.spells_exactly = [resources, &input](const CandidateEntry& entry) {
            const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
            const std::size_t consumed = action ? action->consumed_input_bytes : input.size();
            return resources->matches_without_fuzzy(input.substr(0, consumed), entry.candidate.syllables);
        };
    }
    arrange.sentence_prefix = [this, &input](const CandidateEntry& sentence) {
        return sentence_prefix_entry(input, sentence);
    };
    // The extension words past the input's first few and the rare characters are not arranged: they
    // come last (user, 2026-12-08), after the sentences only the model wrote.
    std::vector<CandidateEntry> trailing = take_trailing_entries(
        pool, input.size(), admission.extension_words(),
        [&admission](const CandidateEntry& entry) { return admission.seen(entry); });
    // Issue #89: the last syllable only begun or a long input, the sentences the first page moved back open
    // the second page, in their order.
    if (resources && !zhuyin_ && !jyutping_ &&
        pinyin_internal::few_sentences(*resources, input, runtime_->pinyin_query_policy(),
                                       runtime_->config().long_input_syllables)) {
        for (const CandidateEntry& entry : first_page.set_aside) {
            if (!pinyin_internal::groupable_sentence(entry, input.size()) || !admission.admit(entry)) continue;
            seq.push_back(entry);
            if (late) ++*late;
        }
    }
    std::size_t late_at = 0;
    std::vector<CandidateEntry> arranged = arrange_later_pages(std::move(pool), arrange, &late_at);
    for (std::size_t i = 0; i < arranged.size(); ++i) {
        if (!admission.admit(arranged[i])) continue;
        if (late && i < late_at) ++*late;
        seq.push_back(std::move(arranged[i]));
    }
    for (const CandidateEntry& entry : first_page.set_aside) {
        if (reads_part(entry, input.size()) || is_extension_word(entry, input.size()) || is_rare_entry(entry) ||
            !admission.admit(entry)) {
            continue;
        }
        seq.push_back(entry);
    }
    std::stable_sort(trailing.begin(), trailing.end(), [&](const CandidateEntry& a, const CandidateEntry& b) {
        const bool ra = is_rare_entry(a);
        const bool rb = is_rare_entry(b);
        if (ra != rb) return rb;
        if (!ra) return a.candidate.frequency > b.candidate.frequency;
        return !reads_part(a, input.size()) && reads_part(b, input.size());
    });
    for (CandidateEntry& entry : trailing) {
        if (!admission.admit(entry)) continue;
        seq.push_back(std::move(entry));
    }
    return seq;
}

void Engine::fill_short_long_pinyin_page(const CompositionState& state, const QueryDeadline& deadline,
                                         const std::unordered_set<std::string>& trailing, TranslationResult& result) {
    const int page_size = (std::max)(1, runtime_->config().page_size);
    if (static_cast<int>(result.entries.size()) >= page_size) return;
    const std::string& input = state.active().input;
    // The pool the later pages arrange (as build_paging_pool builds it); the first page's trace stays its own.
    const QueryTrace trace = trace_;
    const PagingStats stats = paging_stats_;
    TranslationResult pool = translate_composition(state, 0, 0, deadline, kPagingPoolAll, 0, true);
    trace_ = trace;
    paging_stats_ = stats;
    if (!pool.usable() || (deadline.enabled && (deadline.expired() || pool.status != TranslationStatus::kSuccess ||
                                                !pool.extent.complete))) {
        return;
    }
    std::unordered_set<std::string> in_pool;
    for (const CandidateEntry& entry : pool.entries) in_pool.insert(paging_identity(entry));
    // The page without its trailing entries the pool holds (and their followers): they come again, in the later
    // pages' order, after what those pages add.
    TranslationResult page;
    page.entries.reserve(result.entries.size());
    page.set_aside = result.set_aside;
    bool dropped_word = false;
    for (const CandidateEntry& entry : result.entries) {
        if (is_follower(entry)) {
            if (!dropped_word) page.entries.push_back(entry);
            continue;
        }
        const std::string id = paging_identity(entry);
        dropped_word = trailing.count(id) != 0 && in_pool.count(id) != 0;
        if (!dropped_word) page.entries.push_back(entry);
    }
    PagingState scratch;
    PagingAdmission admission(scratch, input.size());
    for (const CandidateEntry& entry : page.entries) admission.see(entry);
    std::vector<CandidateEntry> seq = arrange_long_pinyin_pages(std::move(pool.entries), input, state.active().cursor,
                                                                page, page.entries.size(), admission);
    // Only when the later pages add something the page did not hold (else the page stays as it is).
    std::unordered_set<std::string> held;
    for (const CandidateEntry& entry : result.entries) held.insert(paging_identity(entry));
    const bool adds = std::any_of(seq.begin(), seq.end(), [&](const CandidateEntry& entry) {
        return held.count(paging_identity(entry)) == 0;
    });
    if (!adds) return;
    const std::size_t room = static_cast<std::size_t>(page_size) - (std::min)(page.entries.size(),
                                                                             static_cast<std::size_t>(page_size));
    const std::size_t taken = (std::min)(room, seq.size());
    for (std::size_t i = 0; i < taken; ++i) page.entries.push_back(std::move(seq[i]));
    const int count = static_cast<int>(page.entries.size());
    result.entries = std::move(page.entries);
    result.extent = make_candidate_extent(count + static_cast<int>(seq.size() - taken), count, !result.extent.complete);
    if (result.highlighted < 0 && !result.entries.empty() && !result.aux_error) result.highlighted = 0;
}

void Engine::lay_out_paging_followers(int visible_count, int page_size, int budget) {
    PagingState& state = context_.paging_state();
    auto shown = context_.published_candidates(visible_count);
    // On a wider pass, already published pages inside seq are laid out again below.
    if (static_cast<int>(shown.size()) > state.seq_base) shown.resize(state.seq_base);
    std::unordered_set<std::string> taken;
    for (const CandidateEntry& entry : shown) taken.insert(entry.candidate.text);
    // If the first row wrapped, preserve the *already resolved* order of
    // its hidden slots. Rebuilding their followers from scratch before a
    // hidden pin or a shortcut would undo the first-page reservations.
    const auto& first = context_.first_page_translation().entries;
    std::vector<CandidateEntry> held;
    if (!state.key.aux && shown.size() < first.size() &&
        std::any_of(first.begin(), first.end(), [](const CandidateEntry& e) { return e.follower_group != 0; })) {
        if (!state.seq.empty() && state.seq.front().raw_input) {
            held.push_back(state.seq.front());
            taken.insert(held.back().candidate.text);
        }
        for (std::size_t i = shown.size(); i < first.size(); ++i) {
            if (taken.insert(first[i].candidate.text).second) held.push_back(first[i]);
        }
        shown.insert(shown.end(), held.begin(), held.end());
    }
    // seq's own followers (the first page's that its window had no room for) are laid out again with the rest.
    std::vector<CandidateEntry> entries;
    std::vector<std::uint8_t> in_block;
    std::size_t late = 0;
    entries.reserve(state.seq.size());
    for (std::size_t i = 0; i < state.seq.size(); ++i) {
        if (i == state.late_begin) late = entries.size();
        if (is_follower(state.seq[i])) continue;
        if (!taken.insert(state.seq[i].candidate.text).second && !held.empty()) continue;
        entries.push_back(std::move(state.seq[i]));
        in_block.push_back(i < state.in_block.size() ? state.in_block[i] : 0);
    }
    if (state.late_begin >= state.seq.size()) late = entries.size();
    bool deferred = false;
    const auto followers = followers_of(taken, state.key.aux ? nullptr : &context_.composition(), budget, &deferred);
    FollowerLayout layout;
    layout.page_size = page_size;  // seq_base is a page's start
    layout.at = static_cast<int>(held.size()) % page_size;
    for (int i = 0; i < layout.at; ++i) {
        if (held[held.size() - 1 - i].candidate.source == CandidateSource::kSymbol) ++layout.followers;
    }
    if (state.key.aux) {
        const AuxConstraint aux = effective_aux_constraint(runtime_->config(), context_.composition());
        layout.block_takes_followers = aux.aux.empty();
    }
    if (followers) {
        // First what the pages shown left: their words' followers they did not show, in order.
        for (const CandidateEntry& entry : shown) {
            if (is_follower(entry)) continue;
            for (CandidateEntry& follower : followers(entry)) layout.pending.push_back(std::move(follower));
        }
    }
    // Pinyin's seq holds the whole pool (complete when built): the followers left after its last entry fill
    // the pages.
    state.seq = lay_out_followers(std::move(entries), layout, followers, true, &in_block,
                                  state.key.arranged ? &late : nullptr);
    if (!held.empty()) {
        late += held.size();
        in_block.insert(in_block.begin(), held.size(), 0);
        state.seq.insert(state.seq.begin(), std::make_move_iterator(held.begin()), std::make_move_iterator(held.end()));
    }
    state.in_block = std::move(in_block);
    state.follower_window = deferred ? budget : 0;
    for (const CandidateEntry& entry : state.seq) {
        if (entry.candidate.word_follower) state.seen_texts.insert(entry.candidate.text);
    }
    if (state.key.arranged) state.late_begin = late;
}

std::optional<CandidateEntry> Engine::sentence_prefix_entry(const std::string& input,
                                                            const CandidateEntry& sentence) const {
    const PinyinResourceSet* resources = active_pinyin_resources();
    if (!resources || !runtime_ || sentence.candidate.syllables.empty()) return std::nullopt;
    // The characters and their syllables.
    std::vector<std::string> characters;
    const std::string& text = sentence.candidate.text;
    for (std::size_t at = 0; at < text.size();) {
        std::size_t end = at + 1;
        while (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) ++end;
        characters.push_back(text.substr(at, end - at));
        at = end;
    }
    std::vector<std::string> syllables;
    for (std::size_t at = 0;;) {
        const std::size_t colon = sentence.candidate.syllables.find(':', at);
        syllables.push_back(sentence.candidate.syllables.substr(at, colon == std::string::npos ? std::string::npos : colon - at));
        if (colon == std::string::npos) break;
        at = colon + 1;
    }
    const std::size_t count = characters.size();
    if (count < 3 || syllables.size() != count) return std::nullopt;

    // The last word: the longest dictionary word (4 to 2 syllables) the sentence ends with, else the
    // last character.
    std::size_t last = 1;
    Dict& dict = runtime_->pinyin_dict();
    for (std::size_t k = (std::min)(static_cast<std::size_t>(4), count - 2); k >= 2 && last == 1; --k) {
        const std::vector<std::string> tail(syllables.end() - static_cast<std::ptrdiff_t>(k), syllables.end());
        std::string word;
        for (std::size_t i = count - k; i < count; ++i) word += characters[i];
        for (const Candidate& candidate : dict.lookup_by_syllables(tail, 64)) {
            if (candidate.text == word) {
                last = k;
                break;
            }
        }
    }
    const std::size_t kept = count - last;

    // Where the kept syllables end in the input: a path of the syllable graph spelling them, the rest
    // of the sentence's syllables spelling the rest of the input.
    const SyllableGraph graph = resources->syllable_graph(input, runtime_->pinyin_query_policy());
    const auto reach = [&](std::vector<std::size_t> positions, std::size_t from, std::size_t to) {
        for (std::size_t i = from; i < to && !positions.empty(); ++i) {
            std::vector<std::size_t> next;
            for (const std::size_t position : positions) {
                const auto edges = graph.find(position);
                if (edges == graph.end()) continue;
                for (const auto& [end, spelled] : edges->second) {
                    // A syllable typed in part only at the end of the input.
                    for (const SyllableEdge& edge : spelled) {
                        if (edge.syllable != syllables[i]) continue;
                        if (edge.type == kCompletionSpelling && end != input.size()) continue;
                        if (std::find(next.begin(), next.end(), end) == next.end()) next.push_back(end);
                        break;
                    }
                }
            }
            positions = std::move(next);
        }
        return positions;
    };
    std::vector<std::size_t> ends = reach({0}, 0, kept);
    std::sort(ends.begin(), ends.end());
    std::size_t consumed = 0;
    for (const std::size_t end : ends) {
        if (end == 0 || end >= input.size()) continue;
        const std::vector<std::size_t> whole = reach({end}, kept, count);
        if (std::find(whole.begin(), whole.end(), input.size()) != whole.end()) {
            consumed = end;
            break;
        }
    }
    if (consumed == 0) return std::nullopt;

    Candidate candidate;
    for (std::size_t i = 0; i < kept; ++i) candidate.text += characters[i];
    std::string joined;
    for (std::size_t i = 0; i < kept; ++i) {
        if (i) joined += ':';
        joined += syllables[i];
    }
    candidate.syllables = joined;
    candidate.source = CandidateSource::kPinyin;
    candidate.origin = CandidateOrigin::kComposed;
    candidate.frequency = sentence.candidate.frequency;
    std::string code = input.substr(0, consumed);
    code.erase(std::remove(code.begin(), code.end(), '\''), code.end());
    candidate.code = code;
    const std::string input_code =
        pinyin_method().keys_spell_pinyin
            ? std::string()
            : canonical_pinyin_key(std::vector<std::string>(syllables.begin(),
                                                            syllables.begin() + static_cast<std::ptrdiff_t>(kept)));
    return make_text_candidate_entry(std::move(candidate), consumed, input_code);
}

void Engine::align_finished_part(const std::string& input, std::size_t tail_letters, TranslationResult& result) const {
    const PinyinResourceSet* resources = active_pinyin_resources();
    if (!resources || tail_letters == 0 || tail_letters >= input.size()) return;
    const std::size_t consumed = input.size() - tail_letters;
    const auto first = std::find_if(result.entries.begin(), result.entries.end(), [&](const CandidateEntry& entry) {
        return pinyin_internal::groupable_sentence(entry, input.size());
    });
    // The translator's finished part: the first part, a composed one of the finished syllables.
    const auto part = std::find_if(result.entries.begin(), result.entries.end(), [&](const CandidateEntry& entry) {
        const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
        return action && action->consumed_input_bytes < input.size();
    });
    if (first == result.entries.end() || part == result.entries.end() ||
        part->candidate.origin != CandidateOrigin::kComposed ||
        std::get<TextSelectionAction>(part->selection).consumed_input_bytes != consumed) {
        return;
    }
    std::optional<Candidate> aligned = pinyin_internal::finished_part(
        *resources, runtime_->pinyin_query_policy(), first->candidate, input.substr(0, consumed), tail_letters);
    if (!aligned || aligned->text == part->candidate.text) return;
    const std::ptrdiff_t at = part - result.entries.begin();
    const std::string text = aligned->text;
    *part = make_text_candidate_entry(std::move(*aligned), consumed);
    // The same part listed further on goes.
    const auto same = std::find_if(result.entries.begin() + at + 1, result.entries.end(), [&](const CandidateEntry& entry) {
        const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
        return action && action->consumed_input_bytes == consumed && entry.candidate.text == text;
    });
    if (same != result.entries.end()) result.entries.erase(same);
}

bool Engine::finalize_selection(const CandidateEntry& entry) {
    const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    if (!action || action->consumed_input_bytes != context_.active_input().size()) {
        return false;
    }
    return context_.commit_entry(entry);
}

std::optional<char> Engine::uv_mode_trigger(const KeyEvent& event, const OutputOptions& opts) const {
    if (event.is_key_up || event.is_caps_lock() || !opts.chinese_mode || !runtime_ ||
        ascii_composer_.is_ascii_mode() ||
        (event.keycode != 'U' && event.keycode != 'V'))
        return std::nullopt;
    const auto& config = runtime_->config();
    const Config::AdvancedConfig& advanced = config.advanced;
    const bool v = event.keycode == 'V';
    if (!(v ? advanced.v_mode : advanced.u_mode)) return std::nullopt;
    // #143: Wubi reserves Shift+letter for English and lowercase for codes.
    // Only the very first letter of a temporary full-pinyin lookup is free.
    // Never replace a started lookup (e.g. lv) or take a disabled lead key.
    if (mode_ == InputMode::WUBI && config.table_traits.method == "wubi") {
        if (event.is_shift() || !UvModeProcessor::is_table_pinyin(context_) ||
            !table_keys_.pinyin_lead || context_.active_input().size() != 1 ||
            context_.active_input().front() != table_keys_.pinyin_lead) return std::nullopt;
        return normalize_ascii_key(event);
    }
    if (context_.is_composing()) return std::nullopt;
    const auto& method = method_traits_for(scheme_for_mode(mode_));
    if (!method.uv_modes || event.is_shift() == method.keys_spell_pinyin) return std::nullopt;
    return normalize_ascii_key(event);
}

// All the candidates of a U / V mode input (kept until the input changes, for the pages).
const std::vector<CandidateEntry>& Engine::uv_mode_entries(const std::string& typed, const std::string& input) {
    if (typed == uv_input_) return uv_entries_;
    uv_input_ = typed;
    uv_entries_.clear();
    const std::string rest = input.substr(1);
    std::vector<UvCandidate> found;
    if (input[0] == kVModePrefix) {
        found = v_mode_candidates(rest);
        for (UvCandidate& c : found) c.text = script_text(std::move(c.text));  // 贰 -> 貳 in Traditional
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
        // With no other keys, the mode hint's candidate types the prefix itself (issue #143).
        candidate.text = rest.empty() ? typed : std::move(c.text);
        // A symbol: committing it learns nothing.
        candidate.source = CandidateSource::kSymbol;
        candidate.code = input;
        candidate.input_code = input;
        CandidateEntry entry = make_text_candidate_entry(std::move(candidate), input.size(), input);
        entry.hint = std::move(c.comment);
        uv_entries_.push_back(std::move(entry));
    }
    // The letter words the input spells in full lead (U盘 for "upan", V站 for "vzhan"; docs/uv-mode.md),
    // then an English word typed in Chinese (very, user, update), as in pinyin: after the first word.
    std::vector<CandidateEntry> letter_words = letter_words_spelled_in_full(input, kUvLetterWords);
    const std::size_t lead = letter_words.size();
    uv_entries_.insert(uv_entries_.begin(), std::make_move_iterator(letter_words.begin()),
                       std::make_move_iterator(letter_words.end()));
    // #120 / #143: stay in U/V mode while offering English so that a later
    // digit, stroke or operator can still complete a lookup. Keep the mode's
    // first result (and the prefix hint) ahead of the English alternatives.
    const bool shifted_word = (typed.front() == 'U' || typed.front() == 'V') &&
        std::all_of(input.begin(), input.end(), [](char ch) { return ch >= 'a' && ch <= 'z'; });
    if (shifted_word) {
        const bool hint = rest.empty() && !uv_entries_.empty();
        const bool lookup = !rest.empty() && !uv_entries_.empty();
        const int limit = 2 * (std::max)(1, runtime_->config().page_size);
        std::vector<CandidateEntry> words;
        if (!hint) words.push_back(make_english_entry(typed, typed, 0));
        if (uv_complete_english_) {
            if (auto lexicon = EnglishLexicon::shared()) {
                const auto learning = runtime_->config().candidate_learning ? EnglishLearning::shared() : nullptr;
                const auto& ec = runtime_->config().english;
                const auto pool = build_english_pool(*lexicon, learning.get(), typed, ec, limit);
                int corrections = 0;
                for (const auto& word : pool.words) {
                    if (static_cast<int>(words.size()) >= (lookup ? 3 : limit)) break;
                    if (word.text == typed || (word.corrected && ++corrections > ec.correction_count)) continue;
                    words.push_back(make_english_entry(word.text, typed, word.score));
                }
            }
        }
        const auto at = uv_entries_.empty() ? 0 : 1;
        uv_entries_.insert(uv_entries_.begin() + at, std::make_move_iterator(words.begin()),
                           std::make_move_iterator(words.end()));
        return uv_entries_;
    }
    CandidateEntry english;
    int slot = 0;
    if (input.size() > 1 && english_candidate(input, false, &english, &slot)) {
        std::size_t at = lead > 0 ? lead : (uv_entries_.size() > 1 ? 1 : uv_entries_.size());
        const int picked = picked_english_slot(input, english, uv_entries_, {});
        if (picked > 0) at = (std::min)(at, static_cast<std::size_t>(picked - 1));
        uv_entries_.insert(uv_entries_.begin() + static_cast<std::ptrdiff_t>(at), std::move(english));
    }
    return uv_entries_;
}

std::vector<CandidateEntry> Engine::letter_words_spelled_in_full(const std::string& input, std::size_t limit) const {
    std::vector<CandidateEntry> out;
    const PinyinResourceSet* resources = active_pinyin_resources();
    if (!resources || !method_traits_for(scheme_for_mode(mode_)).letter_words_lead || limit == 0) return out;
    Dict& dict = runtime_->pinyin_dict();
    SyllabifierOptions options;
    options.enable_fuzzy = false;
    options.collect_path_metadata = true;  // the input lengths (path_consumes_entire_input)
    std::vector<Candidate> words;
    for (const SegmentedPath& path : resources->segment(input, nullptr, options).paths) {
        // A reading with a letter unit has every unit typed in full (Syllabifier, letter_units.h).
        if (!path_consumes_entire_input(input, path) || !path_has_letter_unit(path)) continue;
        std::vector<uint32_t> ids;
        for (const std::string& syllable : path.syllables) ids.push_back(dict.syllable_to_id(syllable));
        if (std::find(ids.begin(), ids.end(), UINT32_MAX) != ids.end()) continue;
        // Whole words only (exact_only), none going on past the input.
        for (Candidate& word : dict.lookup_by_ids(ids, static_cast<int>(limit), nullptr, nullptr, true)) {
            words.push_back(std::move(word));
        }
    }
    dict.filter_disabled_system_candidates(words);
    std::stable_sort(words.begin(), words.end(), [](const Candidate& a, const Candidate& b) {
        return a.source_frequency > b.source_frequency;
    });
    std::unordered_set<std::string> taken;
    for (Candidate& word : words) {
        if (out.size() == limit) break;
        if (!taken.insert(word.text).second) continue;
        // A pinyin word: choosing it learns it under the letters typed.
        word.source = CandidateSource::kPinyin;
        word.code = input;
        word.input_code = input;
        out.push_back(make_text_candidate_entry(std::move(word), input.size(), input));
    }
    return out;
}

// A page of a fixed list (U / V mode, temporary pinyin).
static TranslationResult page_of_list(const std::vector<CandidateEntry>& all, int page_size, int page_index,
                                      int page_offset) {
    TranslationResult result;
    result.page_size = page_size;
    result.page_index = page_index;
    result.page_offset = page_offset > 0 ? page_offset : page_index * result.page_size;
    const int total = static_cast<int>(all.size());
    const int end = (std::min)(result.page_offset + result.page_size, total);
    for (int i = result.page_offset; i < end; ++i) result.entries.push_back(all[static_cast<std::size_t>(i)]);
    result.extent = make_candidate_extent(total, (std::max)(end, result.page_offset), false);
    if (!result.entries.empty()) result.highlighted = 0;
    return result;
}

// Issue #62 Z5: the zhuyin sentence and the window's words at the caret (zhuyin_input.h).
namespace {

// How many syllables zhuyin keys hold (the pieces between ').
std::size_t zhuyin_key_syllables(std::string_view keys) {
    std::size_t count = 0;
    bool in_piece = false;
    for (char ch : keys) {
        if (ch != '\'' && !in_piece) ++count;
        in_piece = ch != '\'';
    }
    return count;
}

std::size_t utf8_chars(const std::string& text) {
    return static_cast<std::size_t>(
        std::count_if(text.begin(), text.end(), [](char ch) { return (static_cast<unsigned char>(ch) & 0xC0) != 0x80; }));
}

}  // namespace

TranslationResult Engine::translate_zhuyin_span(std::size_t first, std::size_t count, const std::string& before,
                                                const QueryDeadline& deadline, int paging) {
    const ZhuyinComposition& zhuyin = context_.zhuyin;
    const std::string keys = zhuyin_keys(zhuyin, first, count);
    std::vector<uint8_t> tones;
    for (std::size_t i = first; i < first + count && i < zhuyin.syllables.size(); ++i) {
        tones.push_back(zhuyin.syllables[i].tone);
    }
    if (std::all_of(tones.begin(), tones.end(), [](uint8_t tone) { return tone == 0; })) tones.clear();
    const std::vector<std::string> typed = zhuyin_typed(zhuyin, first, count);
    const std::string text = zhuyin_model_text(zhuyin, first, count);  // the model's word choice reads it
    // The text before is a confirmed part of the state: the model reads it as the context (laya_context).
    CompositionState state;
    if (!before.empty()) {
        TextSelectionAction left;
        left.text = before;
        left.consumed_input_bytes = 1;
        left.variants.resize(1);
        if (!state.set_active_input("'" + keys, keys.size() + 1) || !state.confirm_prefix(left)) state = {};
    }
    if (!state.is_composing() && !state.set_active_input(keys, keys.size())) return {};
    zhuyin_span_keys_ = &typed;
    TranslationResult result = translate_run(state, tones, text, deadline, paging);
    zhuyin_span_keys_ = nullptr;
    return result;
}

TranslationResult Engine::translate_run(const CompositionState& state, const std::vector<uint8_t>& tones,
                                        const std::string& model_text, const QueryDeadline& deadline, int paging) {
    zhuyin_span_tones_ = &tones;
    zhuyin_span_text_ = &model_text;
    TranslationResult result = translate_composition(state, 0, 0, deadline, paging);
    zhuyin_span_tones_ = nullptr;
    zhuyin_span_text_ = nullptr;
    return result;
}

std::vector<ZhuyinComposition::Piece> Engine::compose_zhuyin_run(std::size_t first, std::size_t last,
                                                                 std::string before, const QueryDeadline& deadline,
                                                                 const TranslationResult* head) {
    const ZhuyinComposition& zhuyin = context_.zhuyin;
    std::vector<ZhuyinComposition::Piece> pieces;
    const std::string page_read = context_read_;  // the candidates shown stay the page's, not these pieces'
    for (std::size_t at = first; at < last;) {
        const TranslationResult translated =
            at == first && head != nullptr ? *head : translate_zhuyin_span(at, last - at, before, deadline);
        const std::string keys = zhuyin_keys(zhuyin, at, last - at);  // the keys the translation read
        ZhuyinComposition::Piece piece{at, 1, zhuyin.syllables[at].shown};  // nothing reads it: its symbols
        for (const CandidateEntry& entry : translated.entries) {
            const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
            if (action == nullptr || action->text.empty() || action->consumed_input_bytes > keys.size()) continue;
            const std::size_t read = zhuyin_key_syllables(std::string_view(keys).substr(0, action->consumed_input_bytes));
            if (read == 0 || at + read > last) continue;
            piece = {at, read, action->text};
            break;
        }
        pieces.push_back(piece);
        before += piece.text;
        at += piece.count;
    }
    context_read_ = page_read;
    return pieces;
}

void Engine::list_zhuyin_picks(const QueryDeadline& deadline) {
    ZhuyinComposition& zhuyin = context_.zhuyin;
    zhuyin.picks.clear();
    zhuyin.pick_first = 0;
    zhuyin.pick_history.clear();
    zhuyin_pick_entries_.clear();
    const Config& config = runtime_->config();
    const std::size_t size = zhuyin.syllables.size();
    const std::size_t caret = std::min(zhuyin.caret, size);
    // The words of the marked word, from its first syllable; without one 选字从: the words ending at the caret, or
    // starting there; the other side at either end.
    const ZhuyinComposition::Piece* word = zhuyin_marked_word(zhuyin);
    bool before = config.input_methods.zhuyin.select_from != "after";
    if (before && caret == 0) before = false;
    if (!before && caret == size) before = true;
    if (word != nullptr) before = false;
    const std::size_t start = word != nullptr ? word->first : caret;
    const std::size_t room = word != nullptr ? word->count : before ? caret : size - caret;
    const std::size_t most = static_cast<std::size_t>(config.zhuyin_pick_max_syllables);
    const std::vector<std::string> cells = zhuyin_cells(zhuyin);
    const std::string page_read = context_read_;
    std::string list_read;  // what the model read for the first words listed that it ordered
    std::unordered_set<std::string> listed;
    for (std::size_t length = word != nullptr ? room : std::min(room, most); length > 0; --length) {
        if (length > most && length != room) continue;
        const std::size_t first = before ? caret - length : start;
        // A word never reads across a break (Tab).
        if (std::any_of(zhuyin.breaks.begin(), zhuyin.breaks.end(),
                        [&](std::size_t cut) { return first < cut && cut < first + length; })) {
            continue;
        }
        std::string left;
        for (std::size_t i = 0; i < first; ++i) left += cells[i];
        const std::string keys = zhuyin_keys(zhuyin, first, length);
        const std::size_t picks_before = zhuyin.picks.size();
        std::vector<CandidateEntry> entries = translate_zhuyin_span(first, length, left, deadline).entries;
        if (length == 1) {  // one syllable: its characters past the first page too
            const bool all = runtime_->lattice_source() && !zhuyin.syllables[first].keys.empty();  // by the search
            TranslationResult more =
                translate_zhuyin_span(first, 1, left, deadline, all ? kPagingPoolAll : config.zhuyin_pick_char_limit);
            for (CandidateEntry& entry : more.entries) entries.push_back(std::move(entry));
        }
        for (CandidateEntry& entry : entries) {
            const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
            // Words of the dictionary and the user's, not sentences composed over several syllables; the marked word
            // itself may be composed.
            const bool composed = length > 1 && entry.candidate.origin == CandidateOrigin::kComposed;
            if (action == nullptr || (composed && (word == nullptr || action->text != word->text)) ||
                action->consumed_input_bytes != keys.size() ||
                utf8_chars(action->text) != length || !listed.insert(action->text).second) {
                continue;
            }
            zhuyin.picks.push_back({first, length, action->text, *action});
            zhuyin_pick_entries_.push_back(std::move(entry));
        }
        if (list_read.empty() && zhuyin.picks.size() > picks_before) list_read = context_read_;
    }
    zhuyin_add_raw_pick(zhuyin, zhuyin_pick_entries_, config.page_size);
    context_read_ = zhuyin.picks.empty() ? page_read : list_read;
}

void Engine::refresh_zhuyin(bool input_changed, const QueryDeadline& deadline) {
    ZhuyinComposition& zhuyin = context_.zhuyin;
    if (input_changed) zhuyin_picks_shown_ = false;  // the key translated the whole input again
    if (!zhuyin.window_open && zhuyin_picks_shown_) {
        // Shut: the whole input's candidates again (Enter commits the first, learned, when it is the sentence).
        zhuyin_picks_shown_ = false;
        TranslationResult translated = translate_current_composition(deadline);
        if (translated.usable()) {
            context_.update_translation(std::move(translated));
        } else {
            context_.clear_translation();
        }
    }
    const std::size_t size = zhuyin.syllables.size();
    if (zhuyin.by_char || zhuyin.keys_are_typing || zhuyin_active_count(zhuyin, context_.composition()) != size) {
        zhuyin.sentence.clear();
        zhuyin.sentence_key.clear();
    } else {
        // The sentence: from the whole input's candidates while nothing is picked or cut (the list the
        // key made), else run by run, the words picked as they are.
        const bool plain = zhuyin.locks.empty() && zhuyin.breaks.empty();
        std::string key;
        for (const auto& syllable : zhuyin.syllables) key += syllable.pinyin + std::to_string(syllable.tone) + syllable.keys + '\'';
        for (const auto& lock : zhuyin.locks) {
            key += '|' + std::to_string(lock.first) + ',' + std::to_string(lock.count) + ',' + lock.text;
        }
        for (std::size_t cut : zhuyin.breaks) key += '/' + std::to_string(cut);
        const bool out_of_time = key == zhuyin.sentence_key && context_.translation().entries.empty();
        if (plain && !zhuyin_picks_shown_ && !out_of_time) {
            zhuyin.sentence = compose_zhuyin_run(0, size, {}, deadline, &context_.translation());
            zhuyin.sentence_key = key;
        } else if (key != zhuyin.sentence_key) {
            std::vector<ZhuyinComposition::Piece> sentence;
            std::string text;
            for (const auto& run : zhuyin_runs(zhuyin)) {
                std::vector<ZhuyinComposition::Piece> pieces{run};
                if (run.text.empty()) pieces = compose_zhuyin_run(run.first, run.first + run.count, text, deadline, nullptr);
                for (auto& piece : pieces) {
                    text += piece.text;
                    sentence.push_back(std::move(piece));
                }
            }
            zhuyin.sentence = std::move(sentence);
            zhuyin.sentence_key = key;
        }
    }
    if (!zhuyin.by_word) {
        zhuyin.words.clear();
        zhuyin.word_ends.clear();
    } else if (zhuyin.picks.empty()) {
        cut_zhuyin_words();
    }
    // The window's words at the caret (整句式), a page of them shown.
    if (zhuyin.window_open && !zhuyin.by_char) {
        if (zhuyin.picks.empty()) {
            list_zhuyin_picks(deadline);
            zhuyin_picks_shown_ = false;
            if (zhuyin.picks.empty()) zhuyin.window_open = false;  // nothing to list: it stays shut
        }
        if (!zhuyin.picks.empty() && (!zhuyin_picks_shown_ || zhuyin_shown_first_ != zhuyin.pick_first)) {
            const int page_size = std::max(runtime_->config().page_size, 1);
            const int first = static_cast<int>(zhuyin.pick_first);
            const int index = static_cast<int>(zhuyin.pick_history.size());
            // The window can fit fewer words than the configured page size. Move
            // the original and its lock together, leaving all other words in order.
            if (index == 1 && first < page_size) zhuyin_add_raw_pick(zhuyin, zhuyin_pick_entries_, first);
            const bool back = zhuyin_picks_shown_ && zhuyin.pick_first < zhuyin_shown_first_;
            const int limit = back ? static_cast<int>(zhuyin_shown_first_ - zhuyin.pick_first) : page_size;
            TranslationResult page = page_of_list(zhuyin_pick_entries_, limit, index, first);
            page.page_size = page_size;
            context_.update_translation(std::move(page));
            zhuyin_picks_shown_ = true;
            zhuyin_shown_first_ = zhuyin.pick_first;
        }
    }
}

TranslationResult Engine::translate_uv_mode(const std::string& typed, int page_index, int page_offset) {
    if (typed.empty()) return page_of_list({}, runtime_->config().page_size, page_index, page_offset);
    std::string input = typed;
    std::transform(input.begin(), input.end(), input.begin(), uv_lookup_key);
    TranslationResult result =
        page_of_list(uv_mode_entries(typed, input), runtime_->config().page_size, page_index, page_offset);
    result.letter_labels = input[0] == kVModePrefix && v_mode_letters_choose(input.substr(1)) &&
                           !result.entries.empty();
    return result;
}

bool Engine::table_pinyin_trigger(const KeyEvent& event, const OutputOptions& opts) const {
    return mode_ == InputMode::WUBI && lookup_translator_ && table_keys_.pinyin_lead != 0 && opts.chinese_mode &&
           !ascii_composer_.is_ascii_mode() && !context_.is_composing() &&
           plain_key_char(event) == table_keys_.pinyin_lead;
}

// The words of the pinyin after the lead key, whole input only (one word or character is looked
// up, no sentences), each with its shortest code in the table as its hint (key names shown; a
// dash when the table has no code for it). Choosing one learns nothing: no pinyin learning, no
// table frequency (the candidates are symbols to the commit).
const std::vector<CandidateEntry>& Engine::table_pinyin_entries(const std::string& input) {
    if (input == table_pinyin_input_) return table_pinyin_entries_;
    table_pinyin_input_ = input;
    table_pinyin_entries_.clear();
    const std::string pinyin = input.substr(1);
    Dict* table = runtime_->wubi_dict();
    if (pinyin.empty() || !lookup_translator_ || !table) return table_pinyin_entries_;
    const CandidateStoreView store = table->candidate_store();
    table_reverse_.build(store);
    scratch_.reset_for_query();
    TranslationRequest request;
    request.scheme = CompositionScheme::kPinyin;
    request.input = pinyin;
    request.page_size = runtime_->config().tables_pinyin_lookup_candidates;
    request.policy = translation_policy_;
    request.scratch = &scratch_;
    std::unordered_set<std::string> taken;
    for (const CandidateEntry& found : lookup_translator_->translate(request).entries) {
        const auto* action = std::get_if<TextSelectionAction>(&found.selection);
        if (!action || action->consumed_input_bytes != pinyin.size() ||
            !taken.insert(found.candidate.text).second) {
            continue;
        }
        Candidate candidate;
        candidate.text = found.candidate.text;
        candidate.source = CandidateSource::kSymbol;
        candidate.code = input;
        candidate.input_code = input;
        CandidateEntry entry = make_text_candidate_entry(std::move(candidate), input.size(), input);
        const std::string code = table_reverse_.code(store, entry.candidate.text);
        entry.hint = code.empty() ? std::string("\xE2\x80\x94") : table_display_code(code, table_keys_);
        table_pinyin_entries_.push_back(std::move(entry));
    }
    return table_pinyin_entries_;
}

TranslationResult Engine::translate_table_pinyin(const std::string& input, int page_index, int page_offset) {
    static const std::vector<CandidateEntry> kNothing;
    const std::vector<CandidateEntry>& all = input.empty() ? kNothing : table_pinyin_entries(input);
    return page_of_list(all, runtime_->config().page_size, page_index, page_offset);
}

// The / menu's date, time and weekday: always there (the custom phrase switches are for typing).
std::vector<SymbolCategory> Engine::time_symbol_categories(const std::string& input) {
    const std::tm now = phrase_time(input);
    std::vector<SymbolCategory> categories = {
        {"rq", "日期", builtin_time_phrases(BuiltinTime::kDate, now)},
        {"sj", "时间", builtin_time_phrases(BuiltinTime::kTime, now)},
        {"xq", "星期", builtin_time_phrases(BuiltinTime::kWeek, now)}};
    for (SymbolCategory& category : categories) {
        category.name = script_text(std::move(category.name));
        for (std::string& text : category.candidates) text = script_text(std::move(text));
    }
    return categories;
}

std::tm Engine::phrase_time(const std::string& input) {
    if (input != phrase_time_input_ || phrase_time_input_.empty()) {
        const std::time_t now = std::time(nullptr);
        localtime_s(&phrase_time_, &now);
        phrase_time_input_ = input;
    }
    return phrase_time_;
}

// The letters as typed, the syllable separators left out: what a phrase's code is compared with.
static std::string phrase_code(const std::string& input) {
    std::string code = input;
    code.erase(std::remove(code.begin(), code.end(), '\''), code.end());
    return code;
}

// A phrase asking for its place: its first line shown, the whole text committed.
static SlotRequest phrase_request(const std::string& text, const std::string& code, std::size_t input_bytes, int slot,
                                  PlacementPriority priority) {
    Candidate c;
    const std::size_t line_end = text.find('\n');
    c.text = line_end == std::string::npos ? text : text.substr(0, line_end) + "…";
    if (priority == PlacementPriority::kTemplate && line_end != std::string::npos) {
        // Distinguish outputs such as "通知\n甲" and "通知\n乙" even when
        // their first lines are identical. Keep the full text in the action.
        const auto start = text.find_first_not_of("\n\t ", line_end);
        if (start != std::string::npos) {
            auto len = (std::min)(text.find('\n', start) - start, kCandidateCommentCapacity - 1);
            len = (std::min)(len, text.size() - start);
            while (len && start + len < text.size() && (text[start + len] & 0xc0) == 0x80) --len;
            c.comment = text.substr(start, len);
        }
    }
    c.source = CandidateSource::kPhrase;
    c.code = code;
    c.input_code = code;
    SlotRequest request;
    request.entry = make_text_candidate_entry(std::move(c), input_bytes, code);
    std::string committed;
    for (char ch : text) {
        if (ch == '\n') committed += "\r\n";
        else committed += ch;
    }
    std::get<TextSelectionAction>(request.entry.selection).text = std::move(committed);
    request.slot = slot;
    request.priority = priority;
    return request;
}

// Match complete syllables of the active double-pinyin scheme, including imported layouts.
// Do not reuse the top candidate's reading: it may be fuzzy, abbreviated or a correction.
static std::string relative_from_keys(const std::string& input, const PinyinResourceSet* resources,
                                      const std::tm& now) {
    if (!resources || resources->kind() != PinyinSchemeKind::kShuangpin) {
        return relative_date_phrase(input, now);
    }
    if (input.size() < 4 || input.size() > 16) return {};
    std::string reading;
    std::size_t paths = 0;
    const auto resolve = [&](auto&& self, std::size_t offset) -> std::string {
        if (++paths > 48) return {};
        if (offset == input.size()) return relative_date_phrase(reading, now);
        if (input[offset] == '\'') {
            if (!offset || offset + 1 == input.size() || input[offset - 1] == '\'') return {};
            return self(self, offset + 1);
        }
        for (const auto& spelling : resources->spellings().prefix_search(std::string_view(input).substr(offset), false)) {
            if (spelling.type != kNormalSpelling || !spelling.input_key_len) continue;
            const auto before = reading.size();
            if (before) reading += '\'';
            reading += spelling.syllable;
            auto result = self(self, offset + spelling.input_key_len);
            if (!result.empty()) return result;
            reading.resize(before);
        }
        return {};
    };
    return resolve(resolve, 0);
}

std::vector<SlotRequest> Engine::phrase_requests(const std::string& input, bool builtin_dates) {
    const Config& config = runtime_->config();
    if (!config.phrases.enable) return {};
    const std::string code = phrase_code(input);
    // Microsoft and Sogou use ';' in valid double-pinyin spellings (e.g. m; for ming).
    const bool user_code = is_valid_custom_phrase_code(code);
    std::vector<SlotRequest> requests;
    if (user_code) requests = user_phrase_requests(code, input);
    if (!requests.empty()) return requests;  // the user's own rq / sj / xq replace the built-in ones
    if (builtin_dates && config.phrases.builtin_date && code.size() >= 4 && code.size() <= 17) {
        const std::string text = relative_from_keys(input, active_pinyin_resources(), phrase_time(input));
        if (!text.empty()) {
            requests.push_back(phrase_request(script_text(text), code, input.size(), 2, PlacementPriority::kBuiltinPhrase));
            return requests;
        }
    }
    // Pinyin read as 日期 / 时间 / 星期 (riqi, rq, shijian, shij, sj, xq ...).
    const BuiltinTime kind = builtin_dates && user_code ? builtin_time_for(code) : BuiltinTime::kNone;
    const bool enabled = (kind == BuiltinTime::kDate && config.phrases.builtin_date) ||
                         (kind == BuiltinTime::kTime && config.phrases.builtin_time) ||
                         (kind == BuiltinTime::kWeek && config.phrases.builtin_week);
    const std::vector<std::string> texts =
        enabled ? builtin_time_phrases(kind, phrase_time(input)) : std::vector<std::string>();
    // Second on the page and after: the first stays the pinyin's own.
    int slot = 2;
    for (const std::string& text : texts) {
        requests.push_back(
            phrase_request(script_text(text), code, input.size(), slot++, PlacementPriority::kBuiltinPhrase));
    }
    return requests;
}

std::optional<SlotRequest> Engine::own_word_request(const TranslationRequest& request,
                                                    const TranslationResult& result) const {
    const Config& config = runtime_->config();
    const std::string& input = request.input;
    const std::size_t min_syllables = static_cast<std::size_t>(config.own_word_min_syllables);
    const PinyinResourceSet* pinyin = active_pinyin_resources();
    if (min_syllables == 0 || input.size() < min_syllables || !pinyin || result.entries.empty()) return std::nullopt;

    const PinyinQueryPolicy& policy = runtime_->pinyin_query_policy();
    TypedReadingOptions options;
    options.enable_fuzzy = policy.enable_fuzzy;
    options.fuzzy_groups = policy.fuzzy_groups;
    const TypedReadingMatcher in_full(*pinyin, input, options);
    options.still_typing = true;
    options.initials = policy.abbreviations;
    const TypedReadingMatcher begins(*pinyin, input, options);
    const std::shared_ptr<const ZhuyinTones> tones = request.tones.empty() ? nullptr : ZhuyinTones::shared();
    const std::optional<Candidate> word = runtime_->pinyin_dict().begun_own_word(
        static_cast<std::size_t>(config.own_word_min_chars), config.own_word_min_uses, config.candidate_learning,
        begins.first_letters(),
        [&](std::string_view text, std::string_view syllables) {
            return begins.matches(syllables, min_syllables) && !in_full.matches(syllables) &&
                   (!tones || takes_zhuyin_tones(text, syllables, input, request.tones, *tones));
        });
    if (!word) return std::nullopt;

    SlotRequest own;
    // Further back on the page: that candidate itself, with its star.
    const auto ranked = std::find_if(result.entries.begin(), result.entries.end(), [&](const CandidateEntry& entry) {
        return entry.candidate.text == word->text && consumed_input(entry) == input.size();
    });
    own.entry = ranked != result.entries.end() ? *ranked : make_text_candidate_entry(*word, input.size());
    // Learned under its whole reading, not the keys typed: under those it would come first the next time.
    if (auto* action = std::get_if<TextSelectionAction>(&own.entry.selection)) {
        for (CandidateCanonicalVariant& variant : action->variants) variant.input_code = word->code;
    }
    own.slot = 2;
    own.priority = PlacementPriority::kOwnWord;
    own.never_first = true;
    return own;
}

std::vector<SlotRequest> Engine::user_phrase_requests(const std::string& code, const std::string& input) {
    std::vector<SlotRequest> requests;
    const auto table = CustomPhraseTable::shared();
    const std::vector<CustomPhrase>* phrases = table ? table->lookup(code) : nullptr;
    if (!phrases) return requests;
    const std::tm now = phrase_time(input);
    const auto add = [&](const std::string& text, int slot, PlacementPriority priority) {
        requests.push_back(phrase_request(phrase_script_text(text), code, input.size(), slot, priority));
        // The anchor may be on a page the user never opens. Apply the
        // stricter commit protection without scanning that page on every key.
        auto& entry = requests.back().entry;
        const auto& action = std::get<TextSelectionAction>(entry.selection);
        if (action.text == entry.candidate.text && WordFollowerTable::shared_contains_value(action.text)) {
            entry.candidate.word_follower = true;
            entry.fixed_follower = true;
        }
    };
    // Existing explicit positions win. Bound work even for a file containing many programs
    // on one key. Failed outputs never hide built-in dates or ordinary candidates.
    int programs = 0;
    for (const CustomPhrase& phrase : *phrases) {
        if (!phrase.is_template()) {
            add(expand_custom_phrase(phrase.text, now), phrase.position, PlacementPriority::kUserPhrase);
        } else if (programs++ < 32) {
            for (const auto& text : evaluate_phrase_template(phrase.program, now)) {
                if (!is_blank_custom_phrase(text)) add(text, phrase.position, PlacementPriority::kTemplate);
            }
        }
    }
    return requests;
}

std::optional<int> Engine::tapped_candidate(const KeyEvent& event) const {
    if (!event.is_key_up || !runtime_) return std::nullopt;
    const Config& config = runtime_->config();
    int position = 0;
    switch (event.keycode) {
    case VK_SHIFT:
    case VK_LSHIFT:
        if (config.select_second_third == "shift") position = 1;
        break;
    case VK_RSHIFT:
        if (config.select_second_third == "shift") position = 2;
        break;
    case VK_CONTROL:
    case VK_LCONTROL:
        if (config.select_second_third == "ctrl") position = 1;
        break;
    case VK_RCONTROL:
        if (config.select_second_third == "ctrl") position = 2;
        break;
    default:
        break;
    }
    if (position == 0) return std::nullopt;
    switch (ascii_composer_.release_of(event.keycode, config.shortcut_hold_ms)) {
    case ModifierRelease::kTap: return position;
    case ModifierRelease::kOther: return kNoCandidate;
    default: return std::nullopt;
    }
}

std::optional<int> Engine::picked_by_key(const KeyEvent& event, const OutputOptions& opts) const {
    const CompositionScheme scheme = context_.composition_scheme();
    // English being typed, in English mode or among Chinese, has no use for these keys.
    if (!runtime_ || !context_.is_composing() || english_composing_ || voice_capture_ ||
        scheme == CompositionScheme::kInlineAscii) {
        return std::nullopt;
    }
    // Nothing to pick from: the key is as always. Zhuyin shows its candidates only in the open window.
    if (context_.selectable_candidate_count() == 0 || (context_.composing_zhuyin() && !context_.zhuyin.window_open)) {
        return std::nullopt;
    }
    if (event.is_key_up) return tapped_candidate(event);
    if (runtime_->config().select_second_third != "semicolon_quote" || opts.ends_word_editing) return std::nullopt;
    const char key = plain_key_char(event);
    if (key != ';' && key != '\'') return std::nullopt;
    // The input method's own use of the key goes first. U and V mode read marks, zhuyin's layouts too.
    bool own_key = false;
    if (zhuyin_ || scheme == CompositionScheme::kUvMode) {
        own_key = true;
    } else if (scheme == CompositionScheme::kTablePinyin) {
        own_key = key == '\'';  // between two syllables
    } else if (scheme == CompositionScheme::kWubi) {
        own_key = table_keys_.is_code(key) || table_keys_.select_index(key) >= 0;
    } else if (scheme == CompositionScheme::kPinyin) {
        // Shuangpin takes ; in every scheme; one without a final on it has no use for it.
        const bool aux_open = context_.aux_active() || context_.correcting();
        const bool unused = key == ';' && shuangpin_input() && !aux_open &&
                            !active_pinyin_resources()->types_semicolon();
        own_key = !unused && processor_->accepts_code_key(event, context_);
    }
    if (own_key) return std::nullopt;
    return key == ';' ? 1 : 2;
}

ProcessResult Engine::pick_by_position(int position, const OutputOptions& opts) {
    if (position == kNoCandidate) return ProcessResult::ACCEPTED;
    if (context_.composing_zhuyin()) {
        // The number itself.
        KeyEvent number;
        number.keycode = static_cast<uint32_t>('1' + position);
        const ProcessResult result = process_key_event(number, opts, context_.visible_candidate_count);
        handled_shortcut_key_ = 0;  // no key-up of the number will come
        return result;
    }
    drop_stale_expanded_panel();
    const ExpandedPanelState& panel = context_.expanded_panel();
    int index = -1;  // global
    if (panel.open) {
        const int row = expanded_row_of(panel, panel.highlighted);
        if (position < expanded_row_size(panel, row)) {
            index = panel.row_first[static_cast<std::size_t>(row)] + position;
        }
    } else if (position < context_.selectable_candidate_count() &&
               (!context_.aux_error() || position == context_.aux_error_literal_index())) {
        index = context_.page_offset() + position;
    }
    if (index < 0) return ProcessResult::ACCEPTED;
    if (!wubi_edit_ && learning_number_keys_swapped()) {
        translation_request_ = index;  // the server types it (commit_translation)
        return ProcessResult::COMMIT_TRANSLATION;
    }
    const bool picked = select_global(index);
    return picked && !context_.is_composing() ? ProcessResult::COMMITTED : ProcessResult::ACCEPTED;
}

bool Engine::has_gather_phrase(const std::string& input) const {
    if (!runtime_ || !runtime_->config().phrases.enable) return false;
    const auto table = CustomPhraseTable::shared();
    return table && table->lookup(phrase_code(input) + kGatherCodeMark) != nullptr;
}

std::optional<ProcessResult> Engine::process_phrase_gather_key(const KeyEvent& event, bool method_key) {
    if (event.is_key_up) return std::nullopt;
    const uint32_t vk = event.keycode;
    const bool gather_key = vk == phrase_gather_vk_ && !event.is_shift();
    const ActiveSegment& active = context_.composition().active();
    if (active.phrase_gathered()) {
        // As after a gathered aux code: letters and the key again do nothing (a comma commits and types a
        // comma), Backspace goes back to the letters.
        const bool letter = vk >= 'A' && vk <= 'Z';
        if (vk == VK_BACK) {
            context_.erase_aux();
        } else if (!letter && !(gather_key && vk != VK_OEM_COMMA)) {
            return std::nullopt;
        }
        return ProcessResult::ACCEPTED;
    }
    // Zhuyin's keys spell syllables, not a phrase's letters.
    if (!gather_key || method_key || zhuyin_ || active.has_codes() || active.cursor != active.input.size() ||
        !method_traits_for(active.scheme).page_frame ||
        context_.commit_source() == CommitSource::kRawCodePreserveCase || !has_gather_phrase(active.input) ||
        !context_.gather_aux(aux_lead_char(vk), 0)) {
        return std::nullopt;
    }
    return ProcessResult::ACCEPTED;
}

bool Engine::moves_by_character(const KeyEvent& event) const {
    return !event.is_key_up && event.is_ctrl() && !event.is_alt() && !event.is_shift() &&
           (event.keycode == VK_LEFT || event.keycode == VK_RIGHT) && mode_ == InputMode::PINYIN && !zhuyin_ &&
           context_.is_composing() && context_.composition_scheme() == CompositionScheme::kPinyin;
}

Engine::ShownReading Engine::reading_of(const CandidateEntry& entry) const {
    if (entry.raw_input || entry.candidate.word_follower) return {};
    const auto* pinyin = dynamic_cast<const PinyinTranslator*>(translator_.get());
    const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    ShownReading reading;
    if (!pinyin || !runtime_ || !action) return reading;
    const std::string& input = context_.active_input();
    reading.ends = pinyin->character_ends(input, *action, entry.candidate,
                                          make_slot_aux(runtime_->config(), context_.composition()));
    if (reading.ends.empty()) return reading;
    reading.text = entry.candidate.text;
    const std::size_t end = reading.ends.back();
    std::size_t begin = reading.ends.size() > 1 ? reading.ends[reading.ends.size() - 2] : 0;
    while (begin < end && input[begin] == '\'') ++begin;
    const std::string syllable = entry.candidate.syllables.substr(entry.candidate.syllables.rfind(':') + 1);
    reading.unfinished = end - begin < (pinyin_style_ == PinyinStyle::kShuangpin ? 2 : syllable.size());
    if (reading.unfinished) return reading;
    // A model's sentence may have read it so with the candidate's syllable as typed.
    const std::string last = utf8_characters(reading.text).back();
    const std::vector<Candidate> read = runtime_->pinyin_dict().lookup_by_syllables({syllable}, 4096);
    reading.unfinished = std::none_of(read.begin(), read.end(), [&](const Candidate& c) { return c.text == last; });
    return reading;
}

Engine::ShownReading Engine::shown_reading_to(std::size_t reach) const {
    const auto reads_to = [&](const CandidateEntry* entry) {
        ShownReading reading = entry ? reading_of(*entry) : ShownReading();
        return !reading.ends.empty() && reading.ends.back() >= reach ? reading : ShownReading();
    };
    // The panel's highlight when this key closed it.
    ShownReading shown = reads_to(expanded_choice_ ? &*expanded_choice_ : context_.highlighted_entry());
    for (int i = 0; shown.ends.empty() && i < context_.candidate_count(); ++i) {
        shown = reads_to(context_.candidate_entry(i));
    }
    return shown;
}

std::vector<KeptCharacter> Engine::corrected_characters(const CandidateEntry* chosen) const {
    const ActiveSegment& active = context_.composition().active();
    std::vector<AuxMark> open = active.aux_marks;
    if (active.aux_active) open.push_back(active.trailing_mark());
    open.erase(std::remove_if(open.begin(), open.end(),
                              [](const AuxMark& mark) {
                                  return !mark.corrected || !mark.corrected->empty() || mark.code.empty();
                              }),
               open.end());
    if (open.empty()) return {};
    const std::vector<KeptCharacter> taken =
        chosen ? characters_kept(reading_of(*chosen), 0) : std::vector<KeptCharacter>();
    const std::vector<KeptCharacter> shown =
        characters_kept(shown_reading_to(letters_end(active.input, open.back().at)), 0);
    const SlotAuxConstraint table = slot_aux_table(runtime_->config());
    std::vector<KeptCharacter> corrected;
    for (const AuxMark& mark : open) {
        for (const auto* characters : {&taken, &shown}) {
            const auto character = std::find_if(characters->begin(), characters->end(), [&](const KeptCharacter& c) {
                return c.at == letters_end(active.input, mark.at);
            });
            // One without the code is shown when no character has it.
            if (character == characters->end() || !has_codes(table, character->text, {mark.code})) continue;
            corrected.push_back({mark.at, character->text});
            break;
        }
    }
    return corrected;
}

std::vector<KeptCharacter> Engine::characters_kept(const ShownReading& shown, std::size_t end) {
    std::vector<KeptCharacter> kept;
    const std::vector<std::string> characters = utf8_characters(shown.text);
    if (characters.size() != shown.ends.size()) return kept;
    std::size_t begin = 0;
    for (std::size_t i = 0; i < characters.size(); ++i) {
        // Not a letter (U盘), nor the characters a word goes on with past the letters typed.
        const bool typed = shown.ends[i] > begin && characters[i].size() > 1 &&
                           !(shown.unfinished && shown.ends[i] == shown.ends.back());
        if (typed && shown.ends[i] != end) kept.push_back({shown.ends[i], characters[i]});
        begin = shown.ends[i];
    }
    return kept;
}

std::optional<ProcessResult> Engine::process_character_key(const KeyEvent& event) {
    const std::string& input = context_.active_input();
    const std::size_t cursor = context_.preedit_cursor();
    if (moves_by_character(event)) {
        const bool back = event.keycode == VK_LEFT;
        const bool at_edge = cursor == (back ? 0 : input.size());
        const std::vector<std::uint16_t> ends =
            at_edge ? std::vector<std::uint16_t>() : shown_reading_to(back ? cursor : cursor + 1).ends;
        if (ends.empty()) {  // not known, into the part before, or at the end already: as without Ctrl
            back ? context_.move_preedit_cursor_left() : context_.move_preedit_cursor_right();
        } else if (back) {
            const auto next = std::lower_bound(ends.begin(), ends.end(), cursor);
            context_.move_preedit_cursor_to(next == ends.begin() ? 0 : *(next - 1));
        } else {
            const auto next = std::upper_bound(ends.begin(), ends.end(), cursor);
            context_.move_preedit_cursor_to(next == ends.end() ? input.size() : *next);
        }
        return ProcessResult::ACCEPTED;
    }
    const auto* processor = dynamic_cast<const PinyinProcessor*>(processor_.get());
    if (!processor || !processor->lead_corrects(event, context_)) return std::nullopt;
    // The character whose syllable the cursor is in or right after (an apostrophe is of the syllable before
    // it); at the very front the first one.
    const std::size_t from = (std::max)(letters_end(input, cursor), std::size_t{1});
    std::size_t end = 0;
    const ShownReading shown = shown_reading_to(from);
    const std::vector<std::uint16_t>& ends = shown.ends;
    if (!ends.empty()) end = *std::lower_bound(ends.begin(), ends.end(), from);
    // Its code, which may be after the apostrophe. With no candidate read so far (a code that no character
    // has), the code the cursor is at.
    std::size_t at = end;
    for (const AuxMark& mark : context_.composition().active().aux_marks) {
        if (letters_end(input, mark.at) == (end != 0 ? end : from)) at = mark.at;
    }
    if (at == 0) return std::nullopt;
    if (at == letters_end(input, input.size())) at = input.size();
    context_.enter_aux_at(aux_lead_char(event.keycode), at, characters_kept(shown, end));
    return ProcessResult::ACCEPTED;
}

std::vector<CandidateEntry> Engine::gathered_phrase_entries(const CompositionState& state) {
    std::vector<CandidateEntry> entries;
    const ActiveSegment& active = state.active();
    if (!active.aux_gathered || !active.aux_marks.empty() || !runtime_->config().phrases.enable) return entries;
    place_slot_requests(
        user_phrase_requests(phrase_code(active.input + active.aux) + kGatherCodeMark, active.input), entries, 0);
    return entries;
}

TranslationResult Engine::translate_gathered_phrases(const CompositionState& state, int page_size, int page_index,
                                                     int page_offset) {
    return page_of_list(gathered_phrase_entries(state), page_size, page_index, page_offset);
}

void Engine::lead_with_gathered_phrases(const CompositionState& state, int limit, TranslationResult& result) {
    std::vector<CandidateEntry> page = gathered_phrase_entries(state);
    if (page.empty()) return;
    const std::size_t phrases = page.size();
    const std::size_t block = static_cast<std::size_t>(result.aux_block_size);
    std::size_t matched = phrases;
    std::size_t ranked = 0;
    for (std::size_t i = 0; i < result.entries.size(); ++i) {
        CandidateEntry& entry = result.entries[i];
        const bool listed = std::any_of(page.begin(), page.begin() + static_cast<std::ptrdiff_t>(phrases),
                                        [&](const CandidateEntry& phrase) {
                                            return same_slot_text(phrase, entry);
                                        });
        if (listed) continue;  // shown once
        if (i < block) ++matched;
        ++ranked;
        page.push_back(std::move(entry));
    }
    const int known = result.extent.known_count + static_cast<int>(phrases + ranked) -
                      static_cast<int>(result.entries.size());
    if (limit > 0 && page.size() > static_cast<std::size_t>(limit)) page.resize(static_cast<std::size_t>(limit));
    result.entries = std::move(page);
    result.aux_block_size = static_cast<int>((std::min)(matched, result.entries.size()));
    result.aux_error = false;
    result.highlighted = 0;
    result.extent = make_candidate_extent(known, static_cast<int>(result.entries.size()), !result.extent.complete);
}

std::string Engine::script_text(std::string text) const {
    if (!runtime_ || !types_traditional(runtime_->config())) return text;
    return ScriptConverter::shared()->traditional_text(text, hant_variant(runtime_->config()));
}

std::string Engine::phrase_script_text(std::string text) const {
    if (!runtime_ || !types_traditional(runtime_->config())) return text;
    const std::shared_ptr<const ScriptConverter> converter = ScriptConverter::shared();
    if (!converter->written_simplified(text)) return text;
    return converter->traditional_text(text, hant_variant(runtime_->config()));
}

const MethodTraits& Engine::method_traits_for(CompositionScheme scheme) const {
    const bool hant = runtime_ && types_traditional(runtime_->config());
    return method_traits(input_method(scheme, shuangpin_input(), zhuyin_, jyutping_, hant));
}

const MethodTraits& Engine::pinyin_method() const { return method_traits_for(CompositionScheme::kPinyin); }

std::optional<FuzzyPinyin> Engine::fuzzy_pinyin(CompositionScheme scheme) const {
    const PinyinResourceSet* resources = active_pinyin_resources();
    const PinyinQueryPolicy policy = runtime_->pinyin_query_policy();
    // The cost of a fuzzy reading is counted on the letters typed (full pinyin only).
    if (!resources || !policy.enable_fuzzy || !method_traits_for(scheme).keys_spell_pinyin) return {};
    return FuzzyPinyin(*resources, policy.fuzzy_groups,
                       fuzzy_group_units(policy, runtime_->learning_dict().fuzzy_picks()));
}

void Engine::apply_commit_learning_plan() {
    wubi_choices_.clear();
    learn(context_.take_commit_learning_plan());
}

void Engine::learn(const CommitLearningPlan& plan) {
    if (!may_learn()) {
        trace_learning(may_record() ? "off" : "private", trace_.session_id);
        return;
    }
    if (plan.empty()) {
        trace_learning("nothing", trace_.session_id);
        return;
    }
    last_learning_ = {};
    note_table_pick(plan);
    // Fuzzy pinyin: the syllables committed through a fuzzy spelling, or typed as read, per group (FuzzyPicks).
    // Counted in memory only: the candidate preference saver writes learning_fuzzy.txt
    // (Dict::save_candidate_preferences).
    // Jyutping's lazy pairs cost what jyutping.lazy_penalty says: nothing is counted (and the picks' groups
    // are Mandarin pinyin's).
    const std::optional<FuzzyPinyin> fuzzy =
        runtime_->pinyin_query_policy().fixed_fuzzy_units < 0.0 ? fuzzy_pinyin(CompositionScheme::kPinyin) : std::nullopt;
    if (fuzzy) {
        FuzzyPicks& picks = runtime_->learning_dict().fuzzy_picks();
        // A sentence picked word by word comes as its words and once more whole (commit_learning.cc): count it
        // once, as the whole.
        const bool whole = std::any_of(plan.candidate_preferences.begin(), plan.candidate_preferences.end(),
                                       [](const CandidatePreferenceLearningEvent& event) {
                                           return event.candidate.origin == CandidateOrigin::kComposed;
                                       });
        for (const CandidatePreferenceLearningEvent& event : plan.candidate_preferences) {
            if (event.target != LearningTarget::kPinyin || event.candidate.source != CandidateSource::kPinyin) continue;
            if (whole && event.candidate.origin != CandidateOrigin::kComposed) continue;
            fuzzy->count_commit(picks, event.typed_code, event.candidate.syllables);
        }
    }
    for (const CandidatePreferenceLearningEvent& event : plan.candidate_preferences) {
        std::shared_ptr<Dict> dictionary;
        if (event.target == LearningTarget::kPinyin || event.target == LearningTarget::kEnglish) {
            dictionary = runtime_->pinyin_dict_ptr();
        } else if (event.target == LearningTarget::kWubi) {
            dictionary = runtime_->wubi_dict_ptr();
        }
        CandidatePreferenceReceipt receipt;
        if (dictionary && event.candidate.source != CandidateSource::kSymbol &&
            event.candidate.source != CandidateSource::kPhrase &&
            dictionary->record_candidate_preference(event.candidate, event.typed_code,
                                                    &receipt)) {
            last_learning_.receipts.emplace_back(dictionary, std::move(receipt));
        }
    }
    const std::size_t learned = last_learning_.receipts.size();
    trace_learning(plan.candidate_preferences.empty()              ? "nothing"
                   : learned == plan.candidate_preferences.size() ? "learned"
                   : learned == 0                                 ? "refused"
                                                                  : "partly",
                   trace_.session_id);
    // Issue #64: letters committed as typed while a correction was shown are not corrected again.
    // In memory only, as the fuzzy picks (written with the candidate preferences).
    if (!plan.typo_suppression.empty() && runtime_->learning_dict().typo_suppressions().add(plan.typo_suppression)) {
        last_learning_.typo_suppression = plan.typo_suppression;
    }
    // Issue #126: the other reading of these keys than the one shown first was picked. In memory only too.
    if (!plan.aux_choice.empty() && runtime_->config().advanced.aux_direct_first) {
        TypoSuppressions& picked = runtime_->learning_dict().typo_suppressions();
        last_learning_.aux_choice = plan.aux_choice;
        last_learning_.aux_was_first = picked.set(plan.aux_choice, TypoSuppressions::Kind::kAuxFirst, false);
        last_learning_.usual_was_first = picked.set(plan.aux_choice, TypoSuppressions::Kind::kUsualFirst, false);
        picked.set(plan.aux_choice, plan.aux_reading_picked ? TypoSuppressions::Kind::kAuxFirst
                                                            : TypoSuppressions::Kind::kUsualFirst, true);
    }
    last_learning_.armed = !last_learning_.receipts.empty() || !last_learning_.typo_suppression.empty() ||
                           !last_learning_.aux_choice.empty();
}

void Engine::revoke_last_commit_learning() {
    CommitLearningSession session = std::move(last_learning_);
    last_learning_ = {};
    trace_learning("taken_back", trace_.session_id);
    for (const auto& [dictionary, receipt] : session.receipts) {
        if (auto live = dictionary.lock()) live->revoke_candidate_preference(receipt);
    }
    TypoSuppressions& inputs = runtime_->learning_dict().typo_suppressions();
    if (!session.typo_suppression.empty()) inputs.remove(session.typo_suppression);
    if (!session.aux_choice.empty()) {
        inputs.set(session.aux_choice, TypoSuppressions::Kind::kAuxFirst, session.aux_was_first);
        inputs.set(session.aux_choice, TypoSuppressions::Kind::kUsualFirst, session.usual_was_first);
    }
}

void Engine::note_table_pick(const CommitLearningPlan& plan) {
    table_run_.pick.clear();
    // One character of the table, picked alone (a word or a sentence ends the run when committed).
    if (plan.candidate_preferences.size() != 1) return;
    const CandidatePreferenceLearningEvent& event = plan.candidate_preferences.front();
    if (event.target != LearningTarget::kWubi || event.candidate.source != CandidateSource::kWubi) return;
    const std::string& text = event.candidate.text;
    const unsigned char lead = text.empty() ? 0 : static_cast<unsigned char>(text[0]);
    const std::size_t length = lead < 0xC0 ? 0 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
    if (length != 0 && text.size() == length) table_run_.pick = text;
}

void Engine::note_table_commit(const std::string& text) {
    std::string pick = std::move(table_run_.pick);
    table_run_.pick.clear();
    Dict* dict = runtime_ ? runtime_->wubi_dict() : nullptr;
    // The character alone, or with the mark whose key committed it (丁，): the mark ends the run.
    if (!pick.empty() && text.compare(0, pick.size(), pick) == 0 && dict && may_record()) {
        if (table_run_.dict != dict) table_run_ = {dict, {}, 0, {}};  // another table: a new run
        // Past the longest word only counted (it makes none).
        if (table_run_.chars++ < runtime_->config().tables_auto_word_max_chars) table_run_.text += pick;
        if (text.size() > pick.size()) end_table_run(true);
        return;
    }
    if (!text.empty()) end_table_run(true);
}

void Engine::end_table_run(bool make_word) {
    TableWordRun run = std::move(table_run_);
    table_run_ = {};
    if (!make_word || !run.dict || !may_learn() || run.dict != runtime_->wubi_dict()) return;
    const Config& config = runtime_->config();
    if (run.chars < config.tables_auto_word_min_chars || run.chars > config.tables_auto_word_max_chars) return;
    if (const std::shared_ptr<TableWords> words = run.dict->table_words()) {
        if (words->make_word(*run.dict, run.text)) {
            CXXIME_LOG(L"Engine: table word made (%d characters)", run.chars);
        }
    }
}

bool Engine::replace_active_input(const ReplaceActiveInputAction& action,
                                  const QueryDeadline& deadline) {
    CompositionState next = context_.composition();
    if (!next.replace_active_input(action)) {
        return false;
    }
    TranslationResult translated = translate_first_page(next, deadline);
    if (!translated.usable() || !derive_composition_presentation(next).fits_transport()) {
        return false;
    }
    context_.replace_composition(std::move(next), std::move(translated));
    return true;
}

bool Engine::dispatch_candidate_selection(int index, const QueryDeadline& deadline, bool lock) {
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
    fill_query_recommendation(pick, current->candidate);
    return dispatch_entry_selection(*current, pick, deadline, lock);
}

void Engine::fill_query_recommendation(CandidatePick& pick, const Candidate& chosen) const {
    // A later part of a long input (its beginning picked already) is not counted again.
    if (context_.composition().has_converted_segments()) return;
    const TranslationResult& first = context_.first_page_translation();
    if (first.page_offset != 0) return;
    for (const CandidateEntry& entry : first.entries) {
        if (!entry.candidate.recommended) continue;
        pick.query_by = entry.candidate.recommended_by;
        pick.query_promoted = entry.candidate.promoted;
        pick.query_picked = entry.candidate.text == chosen.text;
        return;
    }
}

bool Engine::dispatch_entry_selection(const CandidateEntry& chosen, const CandidatePick& pick,
                                      const QueryDeadline& deadline, bool lock) {
    // A selection that fails leaves no pick behind: it would count as the next key's pick.
    last_pick_ = pick;
    if (select_entry(chosen, deadline, lock)) return true;
    last_pick_.reset();
    return false;
}

bool Engine::select_entry(const CandidateEntry& chosen, const QueryDeadline& deadline, bool lock) {
    if (lock && (chosen.candidate.word_follower || chosen.raw_input)) return false;
    CandidateEntry entry = chosen;  // `chosen` may be in the candidate list, which a commit frees
    if (const auto* replacement = std::get_if<ReplaceActiveInputAction>(&entry.selection)) {
        return !lock && replace_active_input(*replacement, deadline);
    }
    const auto& action = std::get<TextSelectionAction>(entry.selection);
    if (!lock && action.consumed_input_bytes == context_.active_input().size()) {
        return finalize_selection(entry);
    }

    CompositionState next = context_.composition();
    next.note_corrected(corrected_characters(&entry));
    std::vector<std::uint16_t> ends;  // for Tab to let the last character go
    const auto* pinyin = context_.tab_locks ? dynamic_cast<const PinyinTranslator*>(translator_.get()) : nullptr;
    if (pinyin) {
        ends = pinyin->character_ends(next.active().input, action, entry.candidate,
                                      make_slot_aux(runtime_->config(), next));
    }
    if (!(lock ? next.lock(action, std::move(ends)) : next.confirm_prefix(action, std::move(ends)))) {
        return false;
    }
    // Choices are relative to the active input. Even repeated codes must move
    // by the exact prefix selected, before translating the remaining groups.
    auto before = std::move(wubi_choices_);
    if (!before.empty()) {
        auto first = before.begin();
        for (std::size_t bytes = 0; first != before.end() && bytes < action.consumed_input_bytes; ++first)
            bytes += first->word.code.size();
        wubi_choices_.assign(first, before.end());
    }
    TranslationResult translated = translate_first_page(next, deadline);
    const CompositionPresentation presentation = derive_composition_presentation(next);
    if (!translated.usable() || !presentation.fits_transport()) {
        wubi_choices_ = std::move(before);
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
    if (style == PinyinStyle::kInitials) style = PinyinStyle::kFull;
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
    lattice_.reset();  // of the runtime before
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
    zhuyin_ = false;
    jyutping_ = false;
    context_.tab_locks = mode == InputMode::PINYIN && config.tab_key == "lock";
    context_.set_ime_scheme(scheme_for_mode(mode_));
    table_keys_ = table_keys(config);
    lookup_translator_.reset();
    direct_aux_reader_ = {};
    direct_aux_shown_ = {};
    table_pinyin_input_.clear();
    table_pinyin_entries_.clear();
    phrase_gather_vk_ = VK_OEM_2;  // "/": a method without a gather key
    if (mode == InputMode::WUBI) {
        auto wubi_processor = std::make_unique<WubiProcessor>();
        wubi_processor->set_table_keys(table_keys_);
        wubi_processor->set_sentence_input(config.wubi_sentence_input());
        processor_ = std::move(wubi_processor);
        auto wubi_trans = std::make_unique<WubiTranslator>();
        wubi_trans->set_dict(wubi_dict);
        wubi_trans->set_sentence_input(config.wubi_sentence_input());
        wubi_trans->set_single_characters_only(config.table.words == "chars");
        translator_ = std::move(wubi_trans);
        // Temporary pinyin (issue #76): full pinyin, as configured for fuzzy sounds, nothing else.
        if (table_keys_.pinyin_lead != 0) {
            auto lookup = std::make_unique<PinyinTranslator>();
            lookup->set_dict(&pinyin_dict);
            lookup->bind_pinyin(runtime_->pinyin_resources_ptr(), runtime_->pinyin_query_policy());
            if (pinyin_dict.has_short_cache()) lookup->set_short_cache(&pinyin_dict.short_cache());
            lookup->set_typo_correction_enabled(false);
            lookup->set_sentence_composition_enabled(false);
            lookup->set_candidate_learning_enabled(false);
            lookup_translator_ = std::move(lookup);
        }
    } else {
        // Full pinyin, initials (full pinyin's spellings, one letter a syllable) or shuangpin
        // (its scheme's spellings; ';' is a key once typing has started).
        const auto resources = active_pinyin_resources_ptr();
        const bool shuangpin = resources && resources->kind() == PinyinSchemeKind::kShuangpin;
        // Issue #62 J2: a jyutping runtime's own scheme (method_config).
        jyutping_ = resources && resources->kind() == PinyinSchemeKind::kJyutping;
        // Issue #62 Z4: zhuyin's keys are written as Traditional full pinyin (zhuyin_input.h).
        const ZhuyinLayout* zhuyin_layout =
            config.script == Language::kHant && config.method == "zhuyin" && !shuangpin
                ? shipped_zhuyin_layout(config.input_methods.zhuyin.layout)
                : nullptr;
        zhuyin_ = zhuyin_layout != nullptr;
        if (zhuyin_layout) {
            processor_ = std::make_unique<ZhuyinProcessor>(*zhuyin_layout, config.input_methods.zhuyin);
        } else {
            auto pinyin_processor = std::make_unique<PinyinProcessor>();
            pinyin_processor->set_shuangpin_enabled(shuangpin);
            AuxScheme aux_scheme = AuxScheme::kComponents;
            const bool aux_scheme_valid = parse_aux_scheme(config.advanced.aux_code_scheme, &aux_scheme);
            pinyin_processor->set_aux_key_policy(config.advanced.aux_code && aux_scheme_valid,
                                                 aux_lead_vk(config.advanced.aux_code_key), aux_scheme,
                                                 config.advanced.aux_code_scheme);
            // Issue #93: shuangpin's gather key (its direct aux codes).
            const auto gather = aux_lead_vk(config.advanced.aux_gather_key);
            pinyin_processor->set_gather_key(shuangpin && config.advanced.aux_direct, gather,
                [this, gather](const CompositionState& state) {
                    if (!runtime_ || !letters_inside(runtime_->config().advanced) ||
                        runtime_->config().advanced.aux_direct_slots <= 0) {
                        return false;
                    }
                    if (reads_by_lattice(state)) {
                        const ActiveSegment& active = state.active();
                        const std::size_t begin = active.last_mark();
                        return direct_aux_reader_.reads_with_letters(active.input.substr(begin, active.input.size() - begin - 2),
                                                                     slot_aux_table(runtime_->config()));
                    }
                    CompositionState proposed = state;
                    return proposed.gather_aux(aux_lead_char(gather), 2) &&
                           !mixed_gather_readings(proposed.active(), runtime_->config(), direct_aux_reader_).empty();
                });
            // The other pinyin methods' "/" gives way to the lead key as the gather key does.
            std::string phrase_gather_key = shuangpin ? config.advanced.aux_gather_key : "/";
            if (config.advanced.aux_code) normalize_aux_gather_key(config.advanced.aux_code_key, phrase_gather_key);
            phrase_gather_vk_ = aux_lead_vk(phrase_gather_key);
            processor_ = std::move(pinyin_processor);
        }
        auto pinyin_trans = std::make_unique<PinyinTranslator>();
        // The keys zhuyin writes are never mistyped pinyin; jyutping is no Mandarin pinyin to correct.
        if (zhuyin_ || jyutping_) pinyin_trans->set_typo_correction_enabled(false);
        if (jyutping_ && config.input_methods.jyutping.colloquial_first) {
            pinyin_trans->set_colloquial_boost(config.jyutping_colloquial_boost);
        }
        if (types_traditional(config)) pinyin_trans->set_extension_extra_chars(config.hant_extension_extra_chars);
        pinyin_trans->set_dict(&pinyin_dict);
        PinyinQueryPolicy policy = runtime_->pinyin_query_policy();
        pinyin_trans->bind_pinyin(resources, policy);
        pinyin_trans->set_typo_composer_weight(config.typo_composer_weight);
        pinyin_trans->set_unfinished_tail_rules(!zhuyin_ && !jyutping_, config.unfinished_prefix_sentence,
                                                config.long_input_syllables);
        if (pinyin_dict.has_short_cache()) {
            pinyin_trans->set_short_cache(&pinyin_dict.short_cache());
        }
        if (shuangpin) {
            // Shuangpin + jianpin (user 2026-12-10): keys typed alone read through full pinyin too.
            pinyin_trans->set_shuangpin_bridge(runtime_->pinyin_resources_ptr(), runtime_->pinyin_query_policy());
        }
        translator_ = std::move(pinyin_trans);
        if (shuangpin) direct_aux_reader_ = DirectAuxReader(&pinyin_dict, resources.get(), policy);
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
