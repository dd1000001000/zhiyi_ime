// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "mixed_session.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>

#include <windows.h>

#include "../../engine/src/zhuyin_layout.h"
#include "../../engine/src/zhuyin_processor.h"
#include "memory_store.h"

namespace {

using cxxime::MixedGroup;
using cxxime::MixedInput;
using cxxime::MixedReading;
using cxxime::MixedSentence;
using cxxime::MixedUnit;
using Kind = MixedUnit::Kind;

constexpr std::size_t kListWords = 90;       // words of a group listed at most
constexpr std::size_t kModelInputChars = 256;  // what build_prompt keeps of Prompt::input (the limit of the training)
constexpr std::size_t kFullInputChars = 248;   // the line is full: one more key can add several characters
constexpr int kLongPartsMs = 10;             // the engine's sentence reads short parts after it: about 60 ms for one Tab
constexpr std::size_t kSurelyShort = 100;    // a line of fewer bytes never comes near it
constexpr std::size_t kRunBytes = 60;        // the engine composes at most kMaxInputCodeLength bytes at once
// A client without kClientCapabilityLongText reads 255 bytes: a key makes at most 3, a space between two languages 1.
constexpr std::size_t kShortLineKeys = 80;
constexpr std::size_t kShortTextBytes = 255;

bool is_syllable(const MixedUnit& unit) { return unit.kind == Kind::kSyllable || unit.kind == Kind::kInitial; }

std::size_t code_points(const std::string& text) {
    return static_cast<std::size_t>(
        std::count_if(text.begin(), text.end(), [](unsigned char c) { return (c & 0xC0) != 0x80; }));
}

bool number_pad_key(std::uint32_t vk) { return vk >= VK_NUMPAD0 && vk <= VK_DIVIDE; }

// The line ends with http or https: a : behind it belongs to a link.
bool begins_link(const std::string& line) {
    std::size_t begin = line.size();
    while (begin > 0 && std::isalnum(static_cast<unsigned char>(line[begin - 1]))) --begin;
    const std::string word = line.substr(begin);
    return word == "http" || word == "https";
}

bool layout_has(const cxxime::ZhuyinLayout& layout, char key) {
    return std::any_of(layout.keys.begin(), layout.keys.end(), [&](const auto& k) { return k.key == key; }) ||
           std::any_of(layout.tones.begin(), layout.tones.end(), [&](const auto& tone) { return tone.first == key; });
}

// 注音: what a key that is none of the layout's puts into the line: its full-width mark (the key itself with English
// punctuation). The second half of a pair when the first one stands open in the line.
std::string punctuation_mark(char ch, const cxxime::OutputOptions& opts, const std::string& line) {
    const std::string key(1, ch);
    if (!opts.chinese_punct || !opts.punct_mapping || (ch == ':' && begins_link(line))) return key;
    const auto& table = opts.full_shape ? opts.punct_mapping->full_shape : opts.punct_mapping->half_shape;
    const auto found = table.find(key);
    if (found == table.end()) return key;
    const cxxime::PunctEntry& entry = found->second;
    switch (entry.type) {
    case cxxime::PunctType::COMMIT:
        return entry.commit;
    case cxxime::PunctType::ALTERNATIVES:
        return entry.alternatives.front();
    case cxxime::PunctType::PAIR: {
        const std::size_t open = line.rfind(entry.pair[0]);
        const std::size_t close = line.rfind(entry.pair[1]);
        const bool is_open = open != std::string::npos && (close == std::string::npos || close < open);
        return entry.pair[is_open ? 1 : 0];
    }
    }
    return key;
}

// The candidate for keys put in as typed, or for a word with letters around it: never learned (kPhrase).
cxxime::CandidateEntry plain_entry(const std::string& text) {
    cxxime::Candidate candidate;
    candidate.text = text;
    candidate.source = cxxime::CandidateSource::kPhrase;
    return cxxime::make_text_candidate_entry(std::move(candidate), 0);
}

cxxime::MixedView::Notice view_notice(MixedInput::Notice notice) {
    switch (notice) {
    case MixedInput::Notice::kLoading: return cxxime::MixedView::Notice::kLoading;
    case MixedInput::Notice::kNotUsed: return cxxime::MixedView::Notice::kNotUsed;
    case MixedInput::Notice::kNone:
    default: return cxxime::MixedView::Notice::kNone;
    }
}

}  // namespace

void MixedSession::prepare(const Setup& setup) {
    if (composing()) {
        setup_.use_model = setup.use_model;
        setup_.model_loaded = setup.model_loaded;
        setup_.can_refresh = setup.can_refresh;
        return;
    }
    const std::shared_ptr<const cxxime::EnglishLexicon> english = cxxime::EnglishLexicon::shared();
    const bool same = reader_ && setup.resources.runtime == setup_.resources.runtime && setup.script == setup_.script &&
                      setup.method == setup_.method && setup.long_text == setup_.long_text && english == english_;
    setup_ = setup;
    if (same) return;

    const cxxime::Config& config = this->config();
    english_ = english;
    tones_ = nullptr;
    layout_ = nullptr;
    scheme_ = cxxime::MixedScheme::kPinyin;
    if (setup.method == "shuangpin") {
        scheme_ = cxxime::MixedScheme::kShuangpin;
    } else if (setup.method == "jyutping") {
        scheme_ = cxxime::MixedScheme::kJyutping;
    } else if (setup.method == "zhuyin") {
        scheme_ = cxxime::MixedScheme::kZhuyin;
        layout_ = cxxime::shipped_zhuyin_layout(config.input_methods.zhuyin.layout);
        tones_ = cxxime::ZhuyinTones::shared();
    }
    reader_ = std::make_unique<cxxime::MixedKeyReader>(
        scheme_, setup.engine->active_pinyin_resources(), &setup.resources.runtime->pinyin_dict(), english_.get(), layout_,
        tones_.get(),
        cxxime::MixedOptions{config.mixed.english_bias, config.mixed.unknown_english, config.mixed.unknown_english_letter,
                             config.mixed.tie_band});
    const cxxime::PinyinQueryPolicy policy = setup.resources.runtime->pinyin_query_policy();
    const bool mandarin = scheme_ == cxxime::MixedScheme::kPinyin || scheme_ == cxxime::MixedScheme::kShuangpin;
    fuzzy_.reset();  // the groups of 粵拼 are its lazy sounds
    if (mandarin && policy.enable_fuzzy && setup.resources.runtime->pinyin_resources_ptr()) {
        fuzzy_ = std::make_unique<cxxime::MixedFuzzy>(setup.resources.runtime->pinyin_resources(),
                                                      setup.resources.runtime->pinyin_dict(), policy.fuzzy_groups,
                                                      config.mixed.fuzzy_cost);
    }
    words_ = cxxime::WordCounts::shared(setup.script == cxxime::Language::kHant);
    space_ = config.input_methods.mixed_settings.space;
    std::size_t max_keys = static_cast<std::size_t>(config.mixed.max_keys);
    if (!setup.long_text) max_keys = (std::min)(max_keys, kShortLineKeys);
    input_ = MixedInput(max_keys, space_, (std::min)(config.page_size, 10));
    work_.reset();  // generations are counted anew
}

// ---- Keys ----

std::optional<MixedSession::LineKey> MixedSession::line_key(const cxxime::KeyEvent& event,
                                                           const cxxime::OutputOptions& opts) const {
    using Key = MixedInput::Key;
    const bool shift = event.is_shift();
    switch (event.keycode) {
    case VK_SPACE: return LineKey{Key::kSpace};
    case VK_TAB: return LineKey{shift ? Key::kShiftTab : Key::kTab};
    case VK_RETURN: return LineKey{shift ? Key::kShiftEnter : Key::kEnter};
    case VK_BACK: return LineKey{shift ? Key::kShiftBackspace : Key::kBackspace};
    case VK_DELETE: return LineKey{Key::kDelete};
    case VK_ESCAPE: return LineKey{Key::kEscape};
    case VK_LEFT: return LineKey{Key::kLeft};
    case VK_RIGHT: return LineKey{Key::kRight};
    case VK_HOME: return LineKey{Key::kHome};
    case VK_END: return LineKey{Key::kEnd};
    case VK_UP: return LineKey{Key::kUp};
    case VK_DOWN: return LineKey{Key::kDown};
    case VK_PRIOR: return LineKey{Key::kPageUp};
    case VK_NEXT: return LineKey{Key::kPageDown};
    default: break;
    }
    const std::optional<char> typed = cxxime::normalize_ascii_key(event);
    if (!typed) return std::nullopt;
    const bool letter_or_digit = std::isalnum(static_cast<unsigned char>(*typed)) != 0;
    if (number_pad_key(event.keycode)) return LineKey{Key::kNumberPad, std::string(1, *typed), letter_or_digit};
    const bool symbol_of_layout = layout_ && !shift && layout_has(*layout_, *typed);
    if (layout_ && !letter_or_digit && !symbol_of_layout) {
        return LineKey{Key::kText, punctuation_mark(*typed, opts, input_.line().substr(0, input_.caret())), false};
    }
    return LineKey{Key::kText, std::string(1, *typed), letter_or_digit || symbol_of_layout};
}

MixedSession::Outcome MixedSession::key(const cxxime::KeyEvent& event, const cxxime::OutputOptions& opts) {
    using Key = MixedInput::Key;
    if (!reader_) return {};
    const std::optional<LineKey> typed = line_key(event, opts);
    if (!typed) return {};
    const bool was_composing = composing();
    // Enter puts the letters in as they are shown (注音: ㄅㄆㄇ), Shift+Enter as they were typed.
    std::string letters;
    if (typed->key == Key::kEnter && input_.state() == MixedInput::State::kLetters) letters = shown().text;
    input_.clear_changed();
    Outcome outcome = input_.key(typed->key, typed->text, typed->starts);
    if (!outcome.handled) return outcome;
    if (outcome.what == MixedInput::Do::kCommit && !letters.empty()) outcome.commit = letters;
    if (!was_composing && composing()) {
        if (!typed->text.empty()) {  // a line brought back by Shift+Backspace stands where it stood
            left_ = opts.caret.before_known() ? cxxime::caret_edge(opts.caret.before) : cxxime::TextEdge{};
        }
        read_ahead_due_ = true;
        notes_.clear();
    }
    if (was_composing && !composing() && (event.keycode == VK_BACK || event.keycode == VK_DELETE)) {
        swallowed_key_ = event.keycode;
    }
    after_input(outcome.what);
    if (input_.state() == MixedInput::State::kLetters) {
        // build_prompt would cut a longer input without a word.
        input_.set_full(input_.line().size() >= kSurelyShort &&
                        code_points(cxxime::mixed_model_input(reader_->read(input_.line(), input_.number_pad()), scheme_)) >=
                            kFullInputChars);
    }
    return outcome;
}

MixedSession::Outcome MixedSession::pick(int index) {
    if (!reader_) return {};
    input_.clear_changed();
    return picked(input_.pick(index));
}

MixedSession::Outcome MixedSession::pick_word(int index) {
    if (!reader_) return {};
    input_.clear_changed();
    return picked(input_.pick_word(index));
}

MixedSession::Outcome MixedSession::picked(Outcome outcome) {
    if (outcome.handled) after_input(outcome.what);
    return outcome;
}

MixedSession::Outcome MixedSession::panel(cxxime::ExpandedPanelAction action) {
    input_.clear_changed();
    return input_.panel(action);
}

void MixedSession::after_input(MixedInput::Do what) {
    if (what == MixedInput::Do::kConvert || what == MixedInput::Do::kRewrite) convert();
    if (what == MixedInput::Do::kOpenList) open_list();
    // A pick took the line out from under the model that was loading, and nothing is to be written again.
    if (input_.notice() == MixedInput::Notice::kLoading && !asking()) {
        input_.converted(input_.generation(), {input_.groups(), input_.reading()}, MixedInput::Notice::kNone);
    }
}

MixedSession::Outcome MixedSession::take_due_commit(const cxxime::KeyEvent* event, const cxxime::OutputOptions& opts) {
    if (!input_.commit_waits()) return {};
    if (event && input_.state() == MixedInput::State::kConverting) {
        const std::optional<LineKey> typed = line_key(*event, opts);
        if (typed && !typed->text.empty()) use_engine_sentence(MixedInput::Notice::kNotUsed);
    }
    Outcome outcome = input_.take_due_commit();
    if (outcome.handled) work_.reset();
    return outcome;
}

MixedSession::Outcome MixedSession::take_shown() {
    if (!composing()) return {};
    Outcome outcome;
    outcome.handled = true;
    outcome.what = MixedInput::Do::kCommit;
    outcome.commit = shown().text;
    outcome.as_typed = input_.groups().empty();
    for (const MixedGroup& group : input_.groups()) {
        if (group.picked) outcome.picked.push_back(*group.picked);
    }
    input_.take_shown();
    work_.reset();
    return outcome;
}

void MixedSession::clear() {
    input_.clear(false);
    work_.reset();
    read_ahead_due_ = false;
    swallowed_key_ = 0;  // its key-up may go to another window
}

void MixedSession::release_old(const std::shared_ptr<const cxxime::EngineRuntimeState>& runtime) {
    if (composing() || setup_.resources.runtime == runtime) return;
    reader_.reset();  // they read the dictionaries of the runtime
    fuzzy_.reset();
    words_.reset();
    setup_.resources = {};
    read_ahead_due_ = false;
}

bool MixedSession::swallows(const cxxime::KeyEvent& event) {
    if (swallowed_key_ == 0) return false;
    if (!event.is_key_up && event.keycode == swallowed_key_) return true;
    swallowed_key_ = 0;
    return false;
}

// ---- Reading the line ----

MixedSession::Rest MixedSession::read_rest(const std::vector<MixedGroup>& kept,
                                           const std::vector<std::size_t>& flipped) const {
    // Only the keys behind the kept groups are read: these keep their units whatever was typed after them.
    const std::size_t begin = kept.empty() ? 0 : kept.back().end;
    const std::string& line = input_.line();
    const std::vector<bool>& pad = input_.number_pad();
    const std::vector<bool> pad_rest(pad.begin() + static_cast<std::ptrdiff_t>((std::min)(begin, pad.size())), pad.end());
    Rest rest;
    rest.reading = reader_->read(line.substr(begin), pad_rest, flipped);
    for (const cxxime::MixedDoubt& doubt : rest.reading.doubts) rest.doubts.push_back(doubt.chunk);
    if (fuzzy_) fuzzy_->read(&rest.reading);
    if (kept.empty()) return rest;
    std::size_t chunk = 0;
    for (const MixedUnit& unit : input_.reading().units) {
        if (unit.end > begin) break;
        ++rest.first_unit;
        chunk = unit.chunk + 1;
    }
    // Without a space there the chunk goes on.
    if (chunk > 0 && begin < line.size() && line[begin] != ' ') --chunk;
    for (MixedUnit& unit : rest.reading.units) {
        unit.begin += begin;
        unit.end += begin;
        unit.chunk += chunk;
    }
    return rest;
}

MixedReading MixedSession::whole(const std::vector<MixedGroup>& kept, const Rest& rest) const {
    if (kept.empty()) return rest.reading;
    MixedReading all;
    const std::vector<MixedUnit>& units = input_.reading().units;
    all.units.assign(units.begin(), units.begin() + static_cast<std::ptrdiff_t>(rest.first_unit));
    all.units.insert(all.units.end(), rest.reading.units.begin(), rest.reading.units.end());
    return all;
}

std::vector<MixedUnit> MixedSession::units_of(const MixedGroup& group) const {
    std::vector<MixedUnit> units;
    for (const MixedUnit& unit : input_.reading().units) {
        if (unit.begin >= group.begin && unit.end <= group.end) units.push_back(unit);
    }
    if (!units.empty() && units.front().begin == group.begin && units.back().end == group.end) return units;
    // The sentence shown was made from another reading of this chunk (the tie-break): its keys alone.
    units = reader_->read(input_.line().substr(group.begin, group.end - group.begin)).units;
    for (MixedUnit& unit : units) {
        unit.begin += group.begin;
        unit.end += group.begin;
    }
    return units;
}

cxxime::MixedRun MixedSession::run_of(const std::vector<MixedUnit>& units, std::size_t begin, std::size_t end) const {
    cxxime::MixedRun run;
    for (std::size_t i = begin; i < end; ++i) {
        const MixedUnit& unit = units[i];
        if (!run.keys.empty() && scheme_ != cxxime::MixedScheme::kShuangpin) run.keys += '\'';
        run.keys += unit.engine;
        if (scheme_ == cxxime::MixedScheme::kZhuyin) {
            run.tones.push_back(unit.tone);
            if (!run.model_text.empty()) run.model_text += ' ';
            run.model_text += cxxime::pinyin_to_zhuyin(unit.reading);
            if (unit.tone != cxxime::kSpaceTone) run.model_text += cxxime::zhuyin_tone_mark(unit.tone);
        }
    }
    run.syllables = end - begin;
    return run;
}

std::string MixedSession::before_caret() const {
    return setup_.engine->laya_context(static_cast<std::size_t>(config().mixed.before_chars));
}

std::string MixedSession::joined(std::size_t groups) const {
    return cxxime::join_mixed(input_.groups(), 0, groups, space_);
}

// ---- Converting ----

cxxime::uni::Prompt MixedSession::prompt_around() const {
    cxxime::uni::Prompt prompt;
    if (setup_.script == cxxime::Language::kHans) prompt.tag = cxxime::uni::kTagPinyin;
    else if (scheme_ == cxxime::MixedScheme::kZhuyin) prompt.tag = cxxime::uni::kTagZhuyin;
    else if (scheme_ == cxxime::MixedScheme::kJyutping) prompt.tag = cxxime::uni::kTagJyutping;
    else prompt.tag = cxxime::uni::kTagHantPinyin;
    prompt.before = before_caret();
    prompt.before.erase(prompt.before.find_last_not_of(' ') + 1);  // as in the training; line breaks stay
    prompt.after = setup_.engine->text_after_caret(config().mixed.after_chars);
    return prompt;
}

cxxime::MemoryScheme MixedSession::note_scheme() const {
    if (scheme_ == cxxime::MixedScheme::kJyutping) return cxxime::MemoryScheme::kJyutping;
    if (scheme_ == cxxime::MixedScheme::kZhuyin) return cxxime::MemoryScheme::kZhuyin;
    return cxxime::MemoryScheme::kPinyin;
}

// Reading many long notes takes longer than a key may: begun with the line, it is done when Tab comes.
void MixedSession::prepare_notes() const {
    const auto& runtime = setup_.resources.runtime;
    MemoryStore::instance().prepare({runtime, &runtime->pinyin_dict()}, note_scheme());
}

// 记忆: the global notes and those that fit the readings of the whole line.
void MixedSession::add_notes(const MixedReading& all, cxxime::uni::Prompt* prompt) {
    MemoryStore& store = MemoryStore::instance();
    cxxime::MemoryQuery query;
    query.scheme = note_scheme();
    query.dict = &setup_.resources.runtime->pinyin_dict();
    const bool too_long = code_points(prompt->before) >= too_long_for_notes_;
    query.most_chars = too_long ? 0 : static_cast<std::size_t>(config().mixed.note_chars);
    query.wait = false;
    for (const MixedUnit& unit : all.units) query.units.push_back({unit.reading, unit.kind == Kind::kInitial});
    const std::uint64_t revision = store.revision();
    cxxime::FoundMemories found = store.find(query);
    prepare_notes();  // edited while the line was typed: read for the next question
    cxxime::Config::UniConfig::Memory limits = config().uni.memory;
    int most = config().mixed.note_chars;
    for (const std::string& note : found.pinned) most += static_cast<int>(code_points(note));
    limits.prompt_chars = (std::min)(limits.prompt_chars, most);
    const cxxime::FoundMemories& notes = notes_.next(std::move(found), prompt->tag, prompt->before, revision, limits);
    prompt->pinned = notes.pinned;
    prompt->recalled = notes.recalled;
}

void MixedSession::convert() {
    // Tab: the letters wait for the sentence. Else the rest behind a picked word is written again while the old one stands.
    const bool waiting = input_.state() == MixedInput::State::kConverting;
    if (!setup_.use_model || !setup_.can_refresh) {
        work_.reset();
        if (waiting) use_engine_sentence(MixedInput::Notice::kNotUsed);
        return;
    }
    Work work;
    work.request = ++last_request_;
    const std::vector<MixedGroup>& groups = input_.groups();
    work.kept.assign(groups.begin(), groups.begin() + static_cast<std::ptrdiff_t>((std::min)(input_.kept_groups(), groups.size())));
    work.rest = read_rest(work.kept, {});
    work.doubts = work.rest.doubts;
    if (work.doubts.size() > static_cast<std::size_t>(config().mixed.tie_max)) {
        work.doubts.resize(static_cast<std::size_t>(config().mixed.tie_max));
    }
    const MixedReading all = whole(work.kept, work.rest);
    work.prompt = prompt_around();
    work.prompt.input = cxxime::mixed_model_input(all, scheme_);
    if (work.rest.reading.units.empty() || code_points(work.prompt.input) > kModelInputChars) {
        work_.reset();
        if (waiting) use_engine_sentence(MixedInput::Notice::kNotUsed);
        return;
    }
    // For every question about this line the same ones: they stand before the input, which is then all that is read anew.
    work.prompt.words = setup_.engine->mixed_told_words(all, static_cast<std::size_t>(config().mixed.user_words),
                                                        static_cast<std::size_t>(config().mixed.dictionary_words));
    add_notes(all, &work.prompt);
    work.prompt.written = cxxime::join_mixed(work.kept, 0, work.kept.size(), true);
    work.late = !setup_.model_loaded;
    // The engine's sentence at once, the model's when it is loaded.
    if (work.late && waiting) use_engine_sentence(MixedInput::Notice::kLoading);
    work.generation = input_.generation();
    work.asked = Clock::now();
    work.deadline = work.asked + std::chrono::milliseconds(work.late ? config().mixed.late_ms : config().mixed.timeout_ms);
    work_ = std::move(work);
}

bool MixedSession::asking() const { return work_ && work_->generation == input_.generation(); }

std::optional<MixedSession::Ask> MixedSession::take_ask() {
    if (!asking()) {
        work_.reset();
        return std::nullopt;
    }
    if (!work_->due) return std::nullopt;
    work_->due = false;
    Ask ask;
    ask.request = work_->request;
    ask.prompt = work_->prompt;
    ask.max_tokens = static_cast<int>(2 * (work_->rest.first_unit + work_->rest.reading.units.size()) + 16);
    auto left = std::chrono::duration_cast<std::chrono::milliseconds>(work_->deadline - Clock::now()).count();
    // Leaves time for ask_without_notes.
    if (notes_can_be_dropped(*work_)) left = (std::min)(left, decltype(left){config().mixed.note_ms});
    ask.timeout_ms = static_cast<int>((std::max)(left, decltype(left){1}));
    return ask;
}

std::optional<cxxime::uni::Prompt> MixedSession::take_read_ahead() {
    if (!std::exchange(read_ahead_due_, false) || !setup_.use_model || !setup_.can_refresh) return std::nullopt;
    cxxime::uni::Prompt prompt = prompt_around();
    prompt.pinned = MemoryStore::instance().find({}).pinned;  // the found ones are known at Tab
    prepare_notes();
    return prompt;
}

bool MixedSession::answered(std::uint64_t request, const cxxime::uni::Written& written) {
    if (!work_ || work_->request != request) return false;
    if (!asking()) {
        work_.reset();
        return false;
    }
    Work& work = *work_;
    const bool usable = written.status == cxxime::uni::Status::kOk && written.ended;
    if (usable) {
        double ln_p = 0;
        for (const cxxime::uni::Token& token : written.tokens) ln_p += std::log((std::max)(token.probability, 1e-9f));
        std::optional<MixedSentence> sentence = sentence_of(work, written);
        if (sentence && (!work.best || ln_p > work.best_ln_p)) {
            work.best = std::move(sentence);
            work.best_ln_p = ln_p;
            work.best_flipped = work.flipped;
        }
    }
    if (usable && (ask_next_doubt(work) || ask_standard(work))) return false;
    if (written.status == cxxime::uni::Status::kTimeout && !work.best && ask_without_notes(work, written.waited_ms)) return false;
    Work done = std::move(work);
    work_.reset();
    finish(std::move(done));
    return true;
}

// There is a sentence already and the line is to be asked another way: all such questions together get only tie_ms, and none
// is put where one answer takes longer.
bool MixedSession::ask_again(Work& work) {
    const Clock::time_point now = Clock::now();
    if (!work.asked_again) {
        const std::chrono::milliseconds limit(config().mixed.tie_ms);
        if (!work.late && now - work.asked > limit) return false;  // late: the time was the loading
        work.asked_again = true;
        work.late = false;
        work.deadline = now + limit;
    }
    if (now >= work.deadline) return false;
    work.prompt.input = cxxime::mixed_model_input(whole(work.kept, work.rest), scheme_);
    if (code_points(work.prompt.input) > kModelInputChars) return false;
    work.request = ++last_request_;
    work.due = true;
    return true;
}

// 双拼 chunks that could be both: one more is read the other way, and stays so when the model finds that likelier.
bool MixedSession::ask_next_doubt(Work& work) {
    if (work.next_doubt >= work.doubts.size()) return false;
    work.flipped = work.best_flipped;
    work.flipped.push_back(work.doubts[work.next_doubt++]);
    work.rest = read_rest(work.kept, work.flipped);
    return ask_again(work);
}

// 模糊音, at the end: the best reading so far with the syllables that make the likeliest words, when these are others.
bool MixedSession::ask_standard(Work& work) {
    if (!fuzzy_ || std::exchange(work.asked_standard, true)) return false;
    work.flipped = work.best_flipped;
    work.rest = read_rest(work.kept, work.flipped);
    bool differs = false;
    for (MixedUnit& unit : work.rest.reading.units) {
        if (unit.standard.empty()) continue;
        unit.model = unit.standard;
        differs = true;
    }
    return differs && ask_again(work);
}

// A long text takes a slow computer too long to read again behind the found notes. Without them it was read ahead. A short
// one makes no difference.
bool MixedSession::notes_can_be_dropped(const Work& work) const {
    return !work.late && !work.prompt.recalled.empty() &&
           code_points(work.prompt.before) >= static_cast<std::size_t>(config().mixed.note_text_chars);
}

bool MixedSession::ask_without_notes(Work& work, int waited_ms) {
    if (!notes_can_be_dropped(work) || Clock::now() >= work.deadline) return false;
    // Not because it stood behind another request (改错): lines after as much text do not try again.
    const bool slow = waited_ms < config().mixed.note_ms / 2;
    if (slow) too_long_for_notes_ = (std::min)(too_long_for_notes_, code_points(work.prompt.before));
    notes_.clear();
    work.prompt.recalled.clear();
    work.request = ++last_request_;
    work.due = true;
    return true;
}

void MixedSession::finish(Work work) {
    if (work.best) {
        input_.converted(work.generation, std::move(*work.best), MixedInput::Notice::kNone);
    } else if (input_.state() == MixedInput::State::kConverting) {
        use_engine_sentence(MixedInput::Notice::kNotUsed);
    } else if (input_.notice() == MixedInput::Notice::kLoading) {  // the engine's sentence stays
        input_.converted(work.generation, {input_.groups(), input_.reading()}, MixedInput::Notice::kNotUsed);
    }
}

std::optional<MixedSentence> MixedSession::sentence_of(const Work& work, const cxxime::uni::Written& written) const {
    cxxime::MixedWritten text;
    text.text = written.text;
    for (const cxxime::uni::Token& token : written.tokens) text.tokens.emplace_back(token.text, token.probability);
    std::optional<MixedSentence> sentence = aligned(work.kept, work.rest, text, config().mixed.max_marks);
    if (sentence && !setup_.long_text &&
        cxxime::join_mixed(sentence->groups, 0, sentence->groups.size(), space_).size() >
            kShortTextBytes) {
        return std::nullopt;
    }
    return sentence;
}

// `written` for the keys behind the kept groups, cut into groups that follow them.
std::optional<MixedSentence> MixedSession::aligned(const std::vector<MixedGroup>& kept, const Rest& rest,
                                                   const cxxime::MixedWritten& written, int max_marks) const {
    const cxxime::PinyinResourceSet* resources = setup_.engine->active_pinyin_resources();
    if (!resources) return std::nullopt;
    cxxime::Dict& dict = setup_.resources.runtime->pinyin_dict();
    const std::shared_ptr<const cxxime::CharReadings> readings = cxxime::CharReadings::of(dict, *resources);
    const cxxime::Config::MixedConfig& numbers = config().mixed;
    const cxxime::MixedMarks marks{before_caret().empty() ? numbers.unsure_no_context : numbers.unsure, max_marks};
    std::optional<MixedSentence> sentence =
        cxxime::align_mixed(rest.reading, input_.line(), written, scheme_, dict, *readings,
                            {words_, setup_.resources.runtime->config().candidate_learning}, marks);
    if (!sentence) return std::nullopt;
    for (MixedGroup& group : sentence->groups) group.first += rest.first_unit;
    sentence->groups.insert(sentence->groups.begin(), kept.begin(), kept.end());
    sentence->reading = whole(kept, rest);
    return sentence;
}

void MixedSession::use_engine_sentence(MixedInput::Notice notice) {
    const std::vector<MixedGroup>& groups = input_.groups();
    const std::vector<MixedGroup> kept(
        groups.begin(), groups.begin() + static_cast<std::ptrdiff_t>((std::min)(input_.kept_groups(), groups.size())));
    const Rest rest = read_rest(kept, {});
    MixedSentence sentence = engine_sentence(kept, rest);
    // Nothing was converted (3.5, a name): that the model is missing is no news.
    const auto without_spaces = [](std::string text) {
        text.erase(std::remove(text.begin(), text.end(), ' '), text.end());
        return text;
    };
    if (notice == MixedInput::Notice::kNotUsed &&
        without_spaces(cxxime::join_mixed(sentence.groups, kept.size(), sentence.groups.size(), space_)) ==
            without_spaces(input_.line().substr(kept.empty() ? 0 : kept.back().end))) {
        notice = MixedInput::Notice::kNone;
    }
    input_.converted(input_.generation(), std::move(sentence), notice);
}

// The Chinese parts by the engine, the rest as typed; groups by the same rules as the model's sentence.
MixedSentence MixedSession::engine_sentence(const std::vector<MixedGroup>& kept, const Rest& rest) const {
    const std::vector<MixedUnit>& units = rest.reading.units;
    const std::string before =
        before_caret() + cxxime::join_mixed(kept, 0, kept.size(), space_);
    const cxxime::QueryDeadline soon = cxxime::QueryDeadline::from_now(kLongPartsMs);
    cxxime::MixedWritten written;
    std::vector<MixedGroup> parts;
    for (std::size_t i = 0; i < units.size();) {
        std::size_t end = i + 1;
        MixedGroup part;
        if (is_syllable(units[i])) {
            std::size_t bytes = units[i].engine.size();
            while (end < units.size() && is_syllable(units[end]) && bytes + 1 + units[end].engine.size() <= kRunBytes) {
                bytes += 1 + units[end++].engine.size();
            }
            part.text = setup_.engine->mixed_sentence(run_of(units, i, end), before + written.text, soon);
        } else {
            part.text = input_.line().substr(units[i].begin, units[i].end - units[i].begin);
            part.symbol = units[i].kind == Kind::kSymbol;
        }
        // No model wrote these spaces: beside Chinese the rule of 中文, between English words always, else as typed.
        const std::string& left_text = !written.text.empty() ? written.text : kept.empty() ? written.text : kept.back().text;
        const cxxime::TextEdge left = cxxime::last_edge(left_text, true), right = cxxime::first_edge(part.text, true);
        if (cxxime::is_han(left.ch) || cxxime::is_han(right.ch)) {
            part.space_before = cxxime::word_gap(left, right);
        } else if (left.ch != 0) {
            const bool words = i > 0 && units[i].kind == Kind::kEnglish && units[i - 1].kind == Kind::kEnglish;
            part.space_before = words || input_.line()[units[i].begin - 1] == ' ';
        }
        part.first = rest.first_unit + i;
        part.count = end - i;
        part.begin = units[i].begin;
        part.end = units[end - 1].end;
        if (part.space_before) written.text += ' ';
        written.text += part.text;
        parts.push_back(std::move(part));
        i = end;
    }
    if (std::optional<MixedSentence> sentence = aligned(kept, rest, written, 0)) return std::move(*sentence);
    MixedSentence sentence{kept, whole(kept, rest)};
    sentence.groups.insert(sentence.groups.end(), parts.begin(), parts.end());
    return sentence;
}

// ---- The words of a group ----

void MixedSession::open_list() {
    const int focus = input_.focus();
    if (focus < 0 || static_cast<std::size_t>(focus) >= input_.groups().size()) return;
    const MixedGroup& group = input_.groups()[static_cast<std::size_t>(focus)];
    const std::string typed = input_.line().substr(group.begin, group.end - group.begin);
    std::vector<MixedUnit> units = units_of(group);
    if (std::none_of(units.begin(), units.end(), is_syllable)) {
        // Taken for English: its Chinese words, when it can be read so.
        units = reader_->read(typed, {}, {0}).units;
        for (MixedUnit& unit : units) {
            unit.begin += group.begin;
            unit.end += group.begin;
        }
    }
    std::vector<cxxime::CandidateEntry> words;
    const auto first = std::find_if(units.begin(), units.end(), is_syllable);
    if (first != units.end()) {
        // Letters typed together with the Chinese (3dian) stay around it.
        const auto last = std::find_if_not(first, units.end(), is_syllable);
        const std::string& line = input_.line();
        const std::string prefix = line.substr(group.begin, first->begin - group.begin);
        const std::string suffix = line.substr((last - 1)->end, group.end - (last - 1)->end);
        const std::string before = before_caret() + joined(static_cast<std::size_t>(focus)) + prefix;
        words = setup_.engine->mixed_words(
            run_of(units, static_cast<std::size_t>(first - units.begin()), static_cast<std::size_t>(last - units.begin())),
            before, kListWords);
        if (!prefix.empty() || !suffix.empty()) {
            for (cxxime::CandidateEntry& word : words) word = plain_entry(prefix + word.candidate.text + suffix);
        }
    }
    words.erase(std::remove_if(words.begin(), words.end(), [&](const auto& word) { return word.candidate.text == typed; }),
                words.end());
    if (!words.empty() || group.text != typed) words.push_back(plain_entry(typed));
    input_.list(std::move(words));
}

// ---- What is shown ----

cxxime::MixedView::Span MixedSession::span_of(std::size_t group) const {
    const std::size_t end = joined(group + 1).size();
    return {end - input_.groups()[group].text.size(), end};
}

MixedSession::Shown MixedSession::shown() const {
    Shown shown;
    if (!reader_ || !composing()) return shown;
    const std::vector<MixedGroup>& groups = input_.groups();
    shown.text = joined(groups.size());
    if (input_.state() == MixedInput::State::kConverted || input_.state() == MixedInput::State::kList) {
        const int focus = input_.focus();
        if (focus >= 0 && static_cast<std::size_t>(focus) < groups.size()) {
            shown.focus = span_of(static_cast<std::size_t>(focus));
            shown.caret = shown.focus.begin;
        }
        return shown;
    }
    std::vector<std::size_t> map;
    const std::string keys = reader_->shown(input_.line(), input_.number_pad(), &map);
    const std::size_t tail = groups.empty() ? 0 : map[input_.tail()];
    shown.caret = shown.text.size() + (std::max)(map[input_.caret()], tail) - tail;
    shown.text += keys.substr(tail);
    return shown;
}

cxxime::CandidatePresentationPage MixedSession::page() const {
    if (input_.state() != MixedInput::State::kList) return {};
    const std::vector<cxxime::CandidateEntry>& words = input_.words();
    cxxime::TranslationResult result;
    result.page_size = (std::min)(config().page_size, 10);
    result.page_index = input_.page();
    result.page_offset = result.page_index * result.page_size;
    result.highlighted = input_.highlighted();
    result.extent.known_count = static_cast<int>(words.size());
    result.extent.state = cxxime::CandidateExtentState::kExhausted;
    result.extent.complete = true;
    for (std::size_t i = static_cast<std::size_t>(result.page_offset);
         i < words.size() && result.entries.size() < static_cast<std::size_t>(result.page_size); ++i) {
        result.entries.push_back(words[i]);
    }
    return result.presentation_page();
}

cxxime::MixedView MixedSession::view(std::uint64_t candidate_revision) const {
    using View = cxxime::MixedView;
    View view;
    view.candidate_revision = candidate_revision;
    if (!reader_ || !composing()) return view;
    const Shown shown = this->shown();
    const MixedInput::State state = input_.state();
    const bool converted = state == MixedInput::State::kConverted || state == MixedInput::State::kList;
    view.open = true;
    view.text = shown.text;
    view.caret = converted ? std::string::npos : shown.caret;
    view.focus = shown.focus;
    view.notice = view_notice(input_.notice());
    if (converted) view.hint = state == MixedInput::State::kList ? View::Hint::kNone : View::Hint::kConverted;
    else view.hint = View::Hint::kConvert;

    const std::vector<MixedGroup>& groups = input_.groups();
    if (groups.empty()) return view;
    std::vector<std::size_t> map;
    const std::string keys = reader_->shown(input_.line(), input_.number_pad(), &map);
    if (converted) view.keys = keys;
    if (converted && input_.focus() >= 0 && static_cast<std::size_t>(input_.focus()) < groups.size()) {
        const MixedGroup& group = groups[static_cast<std::size_t>(input_.focus())];
        view.focused_keys = {map[group.begin], map[group.end]};
    }
    for (std::size_t i = 0; i < groups.size(); ++i) {
        const View::Span span = span_of(i);
        view.groups.push_back(span.begin);
        if (groups[i].unsure) view.unsure.push_back(span);
        if (groups[i].fixed) view.fixed.push_back(span);
        if (groups[i].changed) view.changed.push_back(span);
    }
    return view;
}
