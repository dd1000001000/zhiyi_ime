// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "mixed_session.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <numeric>
#include <sstream>
#include <utility>

#include <windows.h>

#include <cxxime/context_budget.h>
#include <cxxime/input_limits.h>
#include <cxxime/processor.h>
#include <cxxime/script_convert.h>
#include <cxxime/steady_text.h>

#include "../../engine/src/zhuyin_layout.h"
#include "../../engine/src/zhuyin_processor.h"
#include "memory_store.h"
#include "model_trace.h"

namespace {

using cxxime::MixedGroup;
using cxxime::MixedInput;
using cxxime::MixedReading;
using cxxime::MixedSentence;
using cxxime::MixedUnit;
using Kind = MixedUnit::Kind;

constexpr std::size_t kListWords = 1500;     // words of a group listed at most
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

std::size_t place_of(const MixedInput::List& list, const std::string& text) {
    const auto found = std::find_if(list.words.begin(), list.words.end(),
                                    [&](const cxxime::CandidateEntry& word) { return word.candidate.text == text; });
    return static_cast<std::size_t>(found - list.words.begin());
}

// Among the first `count` words.
bool has_word(const MixedInput::List& list, const std::string& text, std::size_t count = static_cast<std::size_t>(-1)) {
    return place_of(list, text) < (std::min)(count, list.words.size());
}

// The word to the place `to`; one that is not listed is put in as it stands and ends at `end`.
void move_word(MixedInput::List* list, const std::string& text, std::size_t end, std::size_t to) {
    const auto place = [](auto& all, std::size_t at) { return all.begin() + static_cast<std::ptrdiff_t>(at); };
    cxxime::CandidateEntry word = cxxime::plain_entry(text);
    if (const std::size_t at = place_of(*list, text); at < list->words.size()) {
        if (list->ends[at] >= end) word = std::move(list->words[at]);
        list->words.erase(place(list->words, at));
        list->ends.erase(place(list->ends, at));
    }
    to = (std::min)(to, list->words.size());
    list->words.insert(place(list->words, to), std::move(word));
    list->ends.insert(place(list->ends, to), end);
}

// `more` behind the units; without a space between them the chunk goes on.
void append_units(std::vector<MixedUnit>* units, std::vector<MixedUnit> more) {
    if (!units->empty() && !more.empty()) {
        const std::size_t old = more.front().chunk;
        const std::size_t first = units->back().chunk + (units->back().end < more.front().begin ? 1 : 0);
        for (MixedUnit& unit : more) unit.chunk = unit.chunk - old + first;
    }
    units->insert(units->end(), std::make_move_iterator(more.begin()), std::make_move_iterator(more.end()));
}

bool has_han(const std::string& text) {
    for (std::size_t at = 0; at < text.size();) {
        if (cxxime::is_han(cxxime::utf8_code_point_at(text, &at))) return true;
    }
    return false;
}

std::string without_spaces(std::string text) {
    text.erase(std::remove(text.begin(), text.end(), ' '), text.end());
    return text;
}

cxxime::MixedView::Notice view_notice(MixedInput::Notice notice) {
    switch (notice) {
    case MixedInput::Notice::kLoading: return cxxime::MixedView::Notice::kLoading;
    case MixedInput::Notice::kNotUsed: return cxxime::MixedView::Notice::kNotUsed;
    case MixedInput::Notice::kStarting: return cxxime::MixedView::Notice::kStarting;
    case MixedInput::Notice::kNone:
    default: return cxxime::MixedView::Notice::kNone;
    }
}

}  // namespace

void MixedSession::prepare(const Setup& setup) {
    if (composing()) {
        setup_.use_model = setup.use_model && !setup_.ordinary;
        setup_.model_loaded = setup.model_loaded;
        setup_.no_model = setup.no_model;
        setup_.own_model = setup.own_model;
        setup_.can_refresh = setup.can_refresh;
        return;
    }
    const std::shared_ptr<const cxxime::EnglishLexicon> english = cxxime::EnglishLexicon::shared();
    const bool same = setup.resources.runtime == setup_.resources.runtime && setup.script == setup_.script &&
                      setup.method == setup_.method && setup.long_text == setup_.long_text && english == english_ &&
                      setup.ordinary == setup_.ordinary && setup.reads_code == setup_.reads_code;
    setup_ = setup;
    setup_.use_model = setup.use_model && !setup.ordinary;
    if (same) return;

    const cxxime::Config& config = this->config();
    english_ = english;
    tones_ = nullptr;
    layout_ = nullptr;
    scheme_ = cxxime::MixedScheme::kPinyin;
    if (setup.script == cxxime::Language::kEnglish) {
        scheme_ = cxxime::MixedScheme::kEnglish;
    } else if (setup.method == "shuangpin") {
        scheme_ = cxxime::MixedScheme::kShuangpin;
    } else if (setup.method == "jyutping") {
        scheme_ = cxxime::MixedScheme::kJyutping;
    } else if (setup.method == "zhuyin") {
        scheme_ = cxxime::MixedScheme::kZhuyin;
        layout_ = cxxime::shipped_zhuyin_layout(config.input_methods.zhuyin.layout);
        tones_ = cxxime::ZhuyinTones::shared();
    }
    words_ = cxxime::WordCounts::shared(setup.script == cxxime::Language::kHant);
    work_.reset();  // generations are counted anew
    reader_.reset();
    fuzzy_.reset();
    if (setup.ordinary) {
        space_ = true;  // Engine::cut_words sets those that are wanted
        input_ = MixedInput(cxxime::kMaxInputCodeLength, space_, (std::min)(config.page_size, 10));
        return;
    }
    const cxxime::PinyinQueryPolicy policy = setup.resources.runtime->pinyin_query_policy();
    const bool mandarin = scheme_ == cxxime::MixedScheme::kPinyin || scheme_ == cxxime::MixedScheme::kShuangpin;
    cxxime::MixedOptions options{config.mixed.english_bias, config.mixed.unknown_english, config.mixed.unknown_english_letter,
                                 config.mixed.tie_band};
    options.code = setup.reads_code;
    if (mandarin && policy.enable_fuzzy) options.fuzzy_groups = policy.fuzzy_groups;
    reader_ = std::make_unique<cxxime::MixedKeyReader>(
        scheme_, setup.engine->active_pinyin_resources(), &setup.resources.runtime->pinyin_dict(), english_.get(), layout_,
        tones_.get(), options);
    // The groups of 粵拼 are its lazy sounds.
    if (mandarin && policy.enable_fuzzy && setup.resources.runtime->pinyin_resources_ptr()) {
        fuzzy_ = std::make_unique<cxxime::MixedFuzzy>(setup.resources.runtime->pinyin_resources(),
                                                      setup.resources.runtime->pinyin_dict(), policy.fuzzy_groups,
                                                      config.mixed.fuzzy_cost);
    }
    space_ = config.input_methods.mixed_settings.space;
    std::size_t max_keys = static_cast<std::size_t>(config.mixed.max_keys);
    if (!setup.long_text) max_keys = (std::min)(max_keys, kShortLineKeys);
    input_ = MixedInput(max_keys, space_, (std::min)(config.page_size, 10), scheme_ != cxxime::MixedScheme::kZhuyin);
}

MixedSession::Letters MixedSession::take_letters() {
    const bool converted = input_.state() != MixedInput::State::kLetters || !input_.groups().empty();
    Letters letters{input_.line(), input_.number_pad(), converted, input_.typed_bytes()};
    clear();
    return letters;
}

void MixedSession::read_anew(Letters letters) {
    input_.take_line(std::move(letters.line), std::move(letters.number_pad), std::move(letters.typed_bytes));
    begin_line();
    if (letters.converted) after_input(input_.key(MixedInput::Key::kTab));
}

void MixedSession::begin_line() {
    read_ahead_tag_ = tag(true);  // most lines hold some
    read_ahead_due_ = true;
    notes_.clear();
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
    if (setup_.ordinary && input_.state() == MixedInput::State::kList) {
        switch (cxxime::page_key(event, setup_.engine->context())) {
        case cxxime::PageKey::kPrevious: return LineKey{Key::kPageUp};
        case cxxime::PageKey::kNext: return LineKey{Key::kPageDown};
        default: break;
        }
    }
    const std::optional<char> typed = cxxime::normalize_ascii_key(event);
    if (!typed) return std::nullopt;
    const bool letter_or_digit = std::isalnum(static_cast<unsigned char>(*typed)) != 0;
    // In word editing the number pad picks a word too: nothing is typed with it there.
    const bool picks = setup_.ordinary && std::isdigit(static_cast<unsigned char>(*typed));
    if (number_pad_key(event.keycode) && !picks) return LineKey{Key::kNumberPad, std::string(1, *typed), letter_or_digit};
    const bool symbol_of_layout = layout_ && !shift && layout_has(*layout_, *typed);
    if (layout_ && !letter_or_digit && !symbol_of_layout) {
        return LineKey{Key::kText, punctuation_mark(*typed, opts, input_.line().substr(0, input_.caret())), false, *typed};
    }
    return LineKey{Key::kText, std::string(1, *typed), letter_or_digit || symbol_of_layout};
}

MixedSession::WordKey MixedSession::word_key(const cxxime::KeyEvent& event) const {
    using Key = MixedInput::Key;
    if (event.is_ctrl() || event.is_alt()) return WordKey::kOther;
    const std::optional<LineKey> typed = line_key(event, {});
    if (!typed || typed->key == Key::kShiftEnter) return WordKey::kOther;
    const char ch = typed->text.empty() ? '\0' : typed->text[0];
    const bool digit = ch >= '0' && ch <= '9';
    switch (input_.state()) {
    case MixedInput::State::kCorrecting: {
        const bool letter = std::isalpha(static_cast<unsigned char>(ch)) || ch == '\'' ||
                            (ch == ';' && scheme_ == cxxime::MixedScheme::kShuangpin);
        return typed->key == Key::kSpace || (ch != '\0' && !letter) ? WordKey::kEaten : WordKey::kOwn;
    }
    case MixedInput::State::kList: return ch == '\0' || digit ? WordKey::kOwn : WordKey::kOther;
    default: break;
    }
    if (digit) return WordKey::kEaten;
    switch (typed->key) {
    case Key::kLeft:
    case Key::kRight:
    case Key::kHome:
    case Key::kEnd:
    case Key::kUp:
    case Key::kDown:
    case Key::kEscape:
    case Key::kBackspace:
    case Key::kShiftBackspace:
    case Key::kDelete: return WordKey::kOwn;
    default: return WordKey::kOther;
    }
}

MixedSession::Outcome MixedSession::key(const cxxime::KeyEvent& event, const cxxime::OutputOptions& opts) {
    using Key = MixedInput::Key;
    if (!setup_.engine) return {};
    const std::optional<LineKey> typed = line_key(event, opts);
    if (!typed) return {};
    if (setup_.ordinary && word_key(event) == WordKey::kEaten) {
        Outcome eaten;
        eaten.handled = true;
        return eaten;
    }
    const bool was_composing = composing();
    // Enter puts the letters in as they are shown (注音: ㄅㄆㄇ), Shift+Enter as they were typed.
    std::string letters;
    if (typed->key == Key::kEnter && input_.state() == MixedInput::State::kLetters) letters = shown().text;
    input_.clear_changed();
    const auto apply = [&] { return input_.key(typed->key, typed->text, typed->starts, typed->original_key); };
    Outcome outcome = apply();
    if (outcome.what == MixedInput::Do::kMoreWords) {
        add_words();
        outcome = apply();
    } else if (outcome.what == MixedInput::Do::kNoWait) {
        use_engine_sentence(task(), MixedInput::Notice::kNotUsed);
        outcome = apply();
    }
    if (!outcome.handled) return outcome;
    if (outcome.what == MixedInput::Do::kCommit && !letters.empty()) outcome.commit = letters;
    if (!was_composing && composing()) {
        if (!typed->text.empty()) {  // a line brought back by Shift+Backspace stands where it stood
            left_ = opts.caret.before_known() ? cxxime::caret_edge(opts.caret.before) : cxxime::TextEdge{};
        }
        begin_line();
    }
    if (was_composing && !composing() && (event.keycode == VK_BACK || event.keycode == VK_DELETE)) {
        swallowed_key_ = event.keycode;
    }
    outcome = after_input(std::move(outcome));
    const bool word_ends = typed->key == Key::kSpace ||
                           (!typed->text.empty() && !std::isalnum(static_cast<unsigned char>(typed->text[0])));
    if (word_ends && input_.state() == MixedInput::State::kLetters) {
        // The tag is the first thing in the prompt: behind another one the text before the caret has to be read anew.
        std::string now = tag(cxxime::has_chinese(reader_->read(input_.line(), input_.number_pad())));
        read_ahead_due_ = read_ahead_due_ || now != read_ahead_tag_;
        read_ahead_tag_ = std::move(now);
    }
    if (input_.state() == MixedInput::State::kLetters || input_.state() == MixedInput::State::kCorrecting) {
        // build_prompt would cut a longer input without a word.
        input_.set_full(input_.line().size() >= kSurelyShort &&
                        code_points(cxxime::mixed_model_input(reader_->read(input_.line(), input_.number_pad()), scheme_)) >=
                            kFullInputChars);
    }
    return outcome;
}

MixedSession::Outcome MixedSession::pick(int index) {
    if (!setup_.engine) return {};
    input_.clear_changed();
    return after_input(input_.pick(index));
}

MixedSession::Outcome MixedSession::pick_word(int index) {
    if (!setup_.engine) return {};
    input_.clear_changed();
    return after_input(input_.pick_word(index));
}

MixedSession::Outcome MixedSession::panel(cxxime::ExpandedPanelAction action) {
    input_.clear_changed();
    Outcome outcome = input_.panel(action);
    if (outcome.what != MixedInput::Do::kMoreWords) return outcome;
    add_words();
    return input_.panel(action);
}

MixedSession::Outcome MixedSession::after_input(Outcome outcome) {
    if (!outcome.handled) return outcome;
    if (outcome.cut) {
        MixedSentence sentence{input_.groups(), input_.reading()};
        cut(&sentence, input_.line());
        input_.cut(std::move(sentence.groups));
    }
    if (outcome.what == MixedInput::Do::kConvert || outcome.what == MixedInput::Do::kRewrite) convert();
    if (outcome.what == MixedInput::Do::kOpenList) open_list();
    // A pick took the line out from under the model that was loading, and nothing is to be written again.
    if (input_.notice() == MixedInput::Notice::kLoading && !asking()) {
        input_.converted(input_.generation(), {input_.groups(), input_.reading()}, MixedInput::Notice::kNone);
    }
    return outcome;
}

MixedSession::Outcome MixedSession::take_due_commit(const cxxime::KeyEvent* event, const cxxime::OutputOptions& opts) {
    if (!input_.commit_waits()) return {};
    if (event && input_.state() == MixedInput::State::kConverting) {
        const std::optional<LineKey> typed = line_key(*event, opts);
        if (typed && !typed->text.empty()) use_engine_sentence(task(), MixedInput::Notice::kNotUsed);
    }
    Outcome outcome = input_.take_due_commit();
    if (outcome.handled) drop_work();
    return outcome;
}

MixedSession::Outcome MixedSession::take_shown() {
    // Corrected letters go in as words, by the engine at once.
    if (input_.state() == MixedInput::State::kCorrecting) input_.key(MixedInput::Key::kTab);
    if (input_.correcting()) use_engine_sentence(task(), MixedInput::Notice::kNone);
    if (!composing()) return {};
    const std::string text = shown().text;
    Outcome outcome = input_.take_shown();
    outcome.commit = text;
    drop_work();
    return outcome;
}

void MixedSession::clear() {
    input_.clear(false);
    drop_work();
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

MixedReading MixedSession::read(const std::string& keys, const std::vector<bool>& number_pad,
                                const std::vector<std::size_t>& flipped) const {
    if (setup_.ordinary) return setup_.engine->convert_words(keys, {}).reading;
    return reader_->read(keys, number_pad, flipped);
}

MixedReading MixedSession::read_keys(std::size_t begin, std::size_t end, const std::vector<std::size_t>& flipped) const {
    const std::vector<bool>& pad = input_.number_pad();
    MixedReading reading = read(input_.line().substr(begin, end - begin),
                                         {pad.begin() + static_cast<std::ptrdiff_t>(begin),
                                          pad.begin() + static_cast<std::ptrdiff_t>(end)},
                                         flipped);
    for (MixedUnit& unit : reading.units) {
        unit.begin += begin;
        unit.end += begin;
    }
    return reading;
}

// Only the keys of the part are read: the groups around it keep their units.
MixedSession::Rest MixedSession::read_rest(const Part& part, const std::vector<std::size_t>& flipped) const {
    Rest rest;
    rest.reading = read_keys(part.begin, part.end, flipped);
    for (const cxxime::MixedDoubt& doubt : rest.reading.doubts) rest.doubts.push_back(doubt.chunk);
    if (fuzzy_) fuzzy_->read(&rest.reading);
    return rest;
}

// Behind kept groups the model goes on writing; corrected letters it gets alone.
MixedReading MixedSession::asked(const Part& part, const Rest& rest) const {
    if (part.front.groups.empty() || !part.was.empty()) return rest.reading;
    MixedReading all = part.front.reading;
    append_units(&all.units, rest.reading.units);
    return all;
}

MixedSession::Task MixedSession::task() const {
    Task task;
    if (!input_.correcting()) {
        task.sentence.groups = input_.kept();
        const std::size_t begin = task.sentence.groups.empty() ? 0 : task.sentence.groups.back().end;
        for (const MixedUnit& unit : input_.reading().units) {
            if (unit.end <= begin) task.sentence.reading.units.push_back(unit);
        }
        task.parts.push_back({begin, input_.line().size()});
        return task;
    }
    task.sentence = input_.corrected();
    const std::vector<MixedGroup>& groups = task.sentence.groups;
    // In word editing an English word is read by itself.
    const auto together = [](const MixedGroup& a, const MixedGroup& b) { return !a.english && !b.english; };
    // wo|ihuan with an x typed behind wo: read together, a syllable goes over the border. Not into a picked word.
    const auto crossed = [&](std::size_t begin, std::size_t border, std::size_t end, const MixedGroup& beside) {
        if (std::any_of(beside.pieces.begin(), beside.pieces.end(), [](const cxxime::MixedPiece& piece) { return piece.fixed; })) {
            return false;
        }
        const std::vector<MixedUnit> units = read_keys(begin, end, {}).units;
        return std::any_of(units.begin(), units.end(),
                           [&](const MixedUnit& unit) { return unit.begin < border && border < unit.end; });
    };
    for (std::size_t first = 0, last = 0; first < groups.size(); first = last + 1) {
        last = first;
        if (!groups[first].changed) continue;
        while (last + 1 < groups.size() && groups[last + 1].changed && together(groups[last], groups[last + 1])) ++last;
        MixedInput::Letters part{groups[first].begin, groups[last].end};
        if (last + 1 < groups.size() && together(groups[last], groups[last + 1]) &&
            crossed(part.begin, part.end, groups[last + 1].end, groups[last + 1])) {
            part.end = groups[last + 1].end;
        }
        const std::size_t done = task.parts.empty() ? 0 : task.parts.back().end;
        if (first > 0 && groups[first - 1].begin >= done && together(groups[first - 1], groups[first]) &&
            crossed(groups[first - 1].begin, part.begin, part.end, groups[first - 1])) {
            part.begin = groups[first - 1].begin;
        }
        task.parts.push_back(part);
    }
    return task;
}

MixedSession::Part MixedSession::first_part(const Task& task) const {
    Part part;
    part.begin = task.parts.front().begin;
    part.end = task.parts.front().end;
    part.last = task.parts.size() == 1;
    for (const MixedGroup& group : task.sentence.groups) {
        if (group.end <= part.begin) part.front.groups.push_back(group);
        else if (group.begin >= part.end) part.behind.groups.push_back(group);
        else part.was.push_back(group);
    }
    for (const MixedUnit& unit : task.sentence.reading.units) {
        if (unit.end <= part.begin) part.front.reading.units.push_back(unit);
        else if (unit.begin >= part.end) part.behind.reading.units.push_back(unit);
    }
    if (part.was.empty()) return part;
    // Up to the next part, whose old words are wrong.
    std::size_t right = 0;
    while (right < part.behind.groups.size() && (part.last || part.behind.groups[right].begin < task.parts[1].begin)) ++right;
    part.after = cxxime::join_mixed(part.behind.groups, 0, right, true);
    if (part.last) part.after += setup_.engine->text_after_caret(config().mixed.after_chars);
    return part;
}

std::vector<MixedUnit> MixedSession::units_of(const MixedReading& reading, const std::string& line, std::size_t begin,
                                              std::size_t end) const {
    std::vector<MixedUnit> units;
    for (const MixedUnit& unit : reading.units) {
        if (unit.begin >= begin && unit.end <= end) units.push_back(unit);
    }
    if (!units.empty() && units.front().begin == begin && units.back().end == end) return units;
    // The sentence shown was made from another reading of this chunk (the tie-break), or a word was picked that ends inside
    // a unit: these keys alone.
    units = read(line.substr(begin, end - begin)).units;
    for (MixedUnit& unit : units) {
        unit.begin += begin;
        unit.end += begin;
    }
    return units;
}

MixedSession::Typed MixedSession::typed(const MixedReading& reading, const std::string& line, std::size_t begin,
                                        std::size_t end) const {
    Typed typed;
    if (scheme_ == cxxime::MixedScheme::kEnglish) {
        std::size_t at = begin;
        const auto letter = [&](std::size_t i) { return i < end && std::isalpha(static_cast<unsigned char>(line[i])) != 0; };
        while (at < end && !letter(at)) ++at;
        typed.begin = at;
        for (; letter(at) || (at > typed.begin && at < end && line[at] == '\'' && letter(at + 1)); ++at) {
            typed.run.keys += line[at];
            typed.ends.push_back(at + 1);
        }
        return typed;
    }
    std::vector<MixedUnit> units = units_of(reading, line, begin, end);
    if (scheme_ == cxxime::MixedScheme::kZhuyin) {
        if (std::none_of(units.begin(), units.end(), is_syllable)) {
            // Taken for English: its Chinese words, when it can be read so.
            units = reader_->read(line.substr(begin, end - begin), {}, {0}).units;
            for (MixedUnit& unit : units) {
                unit.begin += begin;
                unit.end += begin;
            }
        }
        const auto first = std::find_if(units.begin(), units.end(), is_syllable);
        const auto last = std::find_if_not(first, units.end(), is_syllable);
        if (first == last) return typed;
        typed.run = run_of(units, static_cast<std::size_t>(first - units.begin()), static_cast<std::size_t>(last - units.begin()));
        typed.begin = first->begin;
        typed.more = std::any_of(last, units.end(), is_syllable);
        for (auto unit = first; unit != last; ++unit) {
            if (unit != first) typed.ends.push_back((unit - 1)->end);  // the ' between two syllables
            typed.ends.insert(typed.ends.end(), unit->engine.size(), unit->end);
        }
        return typed;
    }
    const auto letter = [](char c) { return c >= 'a' && c <= 'z'; };
    std::size_t at = begin;
    while (at < end && !std::isalpha(static_cast<unsigned char>(line[at]))) ++at;
    typed.begin = at;
    for (; at < end && !std::isdigit(static_cast<unsigned char>(line[at])); ++at) {
        const char c = line[at];
        if (c >= 'A' && c <= 'Z') return {};  // a word with a capital is no pinyin
        const bool key = letter(c) || c == '\'' || (c == ';' && scheme_ == cxxime::MixedScheme::kShuangpin);
        if (!key && c != ' ') break;
        if (!key) continue;  // keys that made nothing went with the word before the space
        typed.run.keys += c;
        typed.ends.push_back(at + 1);
    }
    while (!typed.run.keys.empty() && typed.run.keys.back() == '\'') {
        typed.run.keys.pop_back();
        typed.ends.pop_back();
    }
    typed.run.syllables = 1;
    typed.more = std::any_of(units.begin(), units.end(),
                             [&](const MixedUnit& unit) { return unit.begin >= at && is_syllable(unit); });
    return typed;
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
    const std::size_t chars = static_cast<std::size_t>(config().mixed.before_chars);
    return cxxime::steady_text(setup_.engine->laya_context(chars), chars, &text_start_);
}

std::string MixedSession::before_caret_for_model() const {
    if (!setup_.own_model) return before_caret();
    return setup_.engine->laya_context(static_cast<std::size_t>(cxxime::convert_chars(config())));  // steady_text: the plugin host
}

std::string MixedSession::joined(std::size_t groups) const {
    return cxxime::join_mixed(input_.groups(), 0, groups, space_);
}

// ---- Converting ----

const char* MixedSession::tag(bool chinese) const {
    if (!chinese || scheme_ == cxxime::MixedScheme::kEnglish) return cxxime::uni::kTagEnglish;
    if (setup_.script == cxxime::Language::kHans) return cxxime::uni::kTagPinyin;
    if (scheme_ == cxxime::MixedScheme::kZhuyin) return cxxime::uni::kTagZhuyin;
    if (scheme_ == cxxime::MixedScheme::kJyutping) return cxxime::uni::kTagJyutping;
    return cxxime::uni::kTagHantPinyin;
}

void MixedSession::set_input(const MixedReading& asked, bool own, cxxime::uni::Prompt* prompt) const {
    prompt->tag = tag(cxxime::has_chinese(asked));
    prompt->input = own ? cxxime::mixed_plugin_input(asked, scheme_) : cxxime::mixed_model_input(asked, scheme_);
}

cxxime::uni::Prompt MixedSession::prompt_around() const {
    cxxime::uni::Prompt prompt;
    prompt.before = before_caret_for_model();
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
    const bool too_long = !setup_.own_model && code_points(prompt->before) >= too_long_for_notes_;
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

void MixedSession::trace_unused(const char* reason, Clock::time_point asked) const {
    trace_model_unused("convert", reason, asked, setup_.session_id);
}

void MixedSession::drop_work() {
    if (work_) trace_unused("cancelled", work_->asked);
    work_.reset();
}

void MixedSession::convert() {
    // Tab: the letters wait for the sentence. Else the rest behind a picked word is written again while the old one stands.
    const bool waiting = input_.state() == MixedInput::State::kConverting;
    Task task = this->task();
    drop_work();
    if (!task.parts.empty() && !setup_.ordinary) {
        if (setup_.use_model && setup_.can_refresh) work_ = work_on(task);
        else trace_unused(setup_.use_model ? "old_client" : setup_.no_model);
    }
    if (!waiting) {
        // The user's own model takes a while: said here too.
        if (work_ && work_->own) {
            input_.converted(input_.generation(), {input_.groups(), input_.reading()}, MixedInput::Notice::kLoading);
        }
        return;
    }
    if (task.parts.empty()) {  // only spaces were corrected, or whole words deleted
        cut(&task.sentence, input_.line());
        use_sentence(std::move(task.sentence), MixedInput::Notice::kNone);
    } else if (!work_) {
        use_engine_sentence(std::move(task), MixedInput::Notice::kNotUsed);
    } else if (work_->late) {  // the engine's sentence at once, the model's when it is loaded
        use_engine_sentence(std::move(task), MixedInput::Notice::kLoading);
    }
}

std::optional<MixedSession::Work> MixedSession::work_on(Task task) {
    Work work;
    work.request = ++last_request_;
    work.own = setup_.own_model;
    work.part = first_part(task);
    work.task = std::move(task);
    const Part& part = work.part;
    work.rest = read_rest(part, {});
    work.doubts = work.rest.doubts;
    if (work.doubts.size() > static_cast<std::size_t>(config().mixed.tie_max)) {
        work.doubts.resize(static_cast<std::size_t>(config().mixed.tie_max));
    }
    if (work.own) work.doubts.clear();
    // The user's own model does not know of a sentence begun: what is fixed is text before the caret to it.
    const MixedReading all = work.own ? work.rest.reading : asked(part, work.rest);
    const std::string front = cxxime::join_mixed(part.front.groups, 0, part.front.groups.size(), true);
    work.prompt = prompt_around();
    if (part.was.empty() && !work.own) {
        work.prompt.written = front;
    } else if (!front.empty()) {
        work.prompt.before = before_caret_for_model() + front;
    }
    if (!part.was.empty()) work.prompt.after = part.after;
    set_input(all, work.own, &work.prompt);
    if (work.rest.reading.units.empty()) return std::nullopt;
    if (!work.own && code_points(work.prompt.input) > kModelInputChars) {
        trace_unused("too_long");
        return std::nullopt;
    }
    // For every question about this line the same ones: they stand before the input, which is then all that is read anew.
    work.prompt.words = setup_.engine->mixed_told_words(all, static_cast<std::size_t>(config().mixed.user_words),
                                                        static_cast<std::size_t>(config().mixed.dictionary_words));
    add_notes(all, &work.prompt);
    work.late = work.own || !setup_.model_loaded;
    work.generation = input_.generation();
    work.asked = Clock::now();
    work.deadline = work.asked + std::chrono::milliseconds(work.late ? config().mixed.late_ms : config().mixed.timeout_ms);
    return work;
}

bool MixedSession::asking() const { return work_ && work_->generation == input_.generation(); }

std::optional<MixedSession::Ask> MixedSession::take_ask() {
    if (!asking()) {
        drop_work();
        return std::nullopt;
    }
    if (!work_->due) return std::nullopt;
    work_->due = false;
    Ask ask;
    ask.request = work_->request;
    ask.own = work_->own;
    ask.prompt = work_->prompt;
    const std::vector<MixedUnit> units = asked(work_->part, work_->rest).units;
    std::size_t most = 2 * units.size() + 16;
    for (const MixedUnit& unit : units) most += unit.kind == Kind::kRaw ? unit.model.size() : 0;  // =XLOOKUP(E$3,$A$2) is one
    ask.max_tokens = static_cast<int>(most);
    auto left = std::chrono::duration_cast<std::chrono::milliseconds>(work_->deadline - Clock::now()).count();
    // Leaves time for ask_without_notes.
    if (notes_can_be_dropped(*work_)) left = (std::min)(left, decltype(left){config().mixed.note_ms});
    ask.timeout_ms = static_cast<int>((std::max)(left, decltype(left){1}));
    return ask;
}

std::optional<cxxime::uni::Prompt> MixedSession::take_read_ahead() {
    if (!std::exchange(read_ahead_due_, false) || !setup_.use_model || !setup_.can_refresh) return std::nullopt;
    cxxime::uni::Prompt prompt = prompt_around();
    prompt.tag = read_ahead_tag_;
    prompt.pinned = MemoryStore::instance().find({}).pinned;  // the found ones are known at Tab
    prepare_notes();
    return prompt;
}

bool MixedSession::answered(std::uint64_t request, const cxxime::uni::Written& written) {
    if (!work_ || work_->request != request) return false;
    if (!asking()) {
        drop_work();
        return false;
    }
    Work& work = *work_;
    unfit_ = false;
    const bool usable = written.status == cxxime::uni::Status::kOk && written.ended;
    if (usable) {
        double ln_p = 0;
        for (const cxxime::uni::Token& token : written.tokens) ln_p += std::log((std::max)(token.probability, 1e-9f));
        std::optional<MixedSentence> sentence = sentence_of(work, written);
        unfit_ = work.own && !sentence;
        if (sentence && (!work.best || ln_p > work.best_ln_p)) {
            work.best = std::move(sentence);
            work.best_ln_p = ln_p;
            work.best_flipped = work.flipped;
        } else if (sentence) {
            trace_unused("worse", work.asked);
        }
    }
    if (!work.asked_again) {  // the first answer's: the others get only tie_ms
        const bool empty = written.text.find_first_not_of(' ') == std::string::npos;
        work.unused = usable                                         ? empty ? "empty" : "unfit"
                      : written.status == cxxime::uni::Status::kOk ? "cut"
                                                                     : unused_reason(written.status);
    }
    if (usable && (ask_next_doubt(work) || ask_standard(work))) return false;
    if (written.status == cxxime::uni::Status::kTimeout && !work.best && ask_without_notes(work, written.waited_ms)) return false;
    Work done = std::move(work);
    work_.reset();
    const bool starting = done.own && written.status == cxxime::uni::Status::kLoading;
    finish(std::move(done), starting ? MixedInput::Notice::kStarting : MixedInput::Notice::kNotUsed);
    return !work_;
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
    set_input(asked(work.part, work.rest), work.own, &work.prompt);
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
    work.rest = read_rest(work.part, work.flipped);
    return ask_again(work);
}

// 模糊音, at the end: the best reading so far with the syllables that make the likeliest words, when these are others.
bool MixedSession::ask_standard(Work& work) {
    if (!fuzzy_ || work.own || std::exchange(work.asked_standard, true)) return false;
    work.flipped = work.best_flipped;
    work.rest = read_rest(work.part, work.flipped);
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

// `not_used`: what is said when the engine's sentence stays.
void MixedSession::finish(Work work, MixedInput::Notice not_used) {
    Task& task = work.task;
    if (work.best) {
        task.sentence = std::move(*work.best);
        task.parts.erase(task.parts.begin());
        if (task.parts.empty()) {
            input_.converted(work.generation, std::move(task.sentence), MixedInput::Notice::kNone);
            return;
        }
        work_ = work_on(task);
        if (work_) return;
    } else {
        trace_unused(work.unused, work.asked);
    }
    if (input_.state() == MixedInput::State::kConverting) {
        use_engine_sentence(std::move(task), not_used);
    } else if (input_.notice() == MixedInput::Notice::kLoading) {  // the engine's sentence stays
        input_.converted(work.generation, {input_.groups(), input_.reading()}, not_used);
    }
}

std::optional<MixedSentence> MixedSession::sentence_of(const Work& work, const cxxime::uni::Written& written) const {
    cxxime::MixedWritten text;
    text.text = written.text;
    // A plugin may write the other script whatever it is asked for; the built-in model was trained not to.
    if (work.own && setup_.script == cxxime::Language::kHant) {
        const auto converter = cxxime::ScriptConverter::shared();
        if (converter->written_simplified(text.text)) {
            const std::string variant = cxxime::hant_variant_for(config().input_methods, setup_.method);
            text.text = converter->traditional_text(text.text, cxxime::parse_variant(variant).value_or(cxxime::Variant::kGeneric));
        }
    } else if (work.own && setup_.script == cxxime::Language::kHans) {  // leaves Simplified text as it is
        text.text = cxxime::ScriptConverter::shared()->convert(text.text, cxxime::ConvertDirection::kToSimplified);
    }
    const std::vector<MixedGroup>& front = work.part.front.groups;
    if (work.own && work.part.was.empty() && !front.empty()) {  // it need not write the space it begins with
        text.text.erase(0, text.text.find_first_not_of(' '));
        if (space_between(front.back().text, text.text, work.rest.reading.units, 0)) text.text.insert(0, 1, ' ');
    }
    for (const cxxime::uni::Token& token : written.tokens) text.tokens.emplace_back(token.text, token.probability);
    const cxxime::Config::MixedConfig& numbers = config().mixed;
    const bool no_context = work.part.was.empty() ? before_caret_for_model().empty() : work.prompt.before.empty();
    std::optional<MixedSentence> sentence =
        aligned(work.part, work.rest, text, {no_context ? numbers.unsure_no_context : numbers.unsure, numbers.max_marks});
    // Nothing Chinese was typed: the letters stay as they are. (align_mixed finds the Chinese the keys alone did not show.)
    if (sentence && work.prompt.tag == cxxime::uni::kTagEnglish && !cxxime::has_chinese(sentence->reading) &&
        std::any_of(sentence->groups.begin(), sentence->groups.end(), [](const MixedGroup& group) { return has_han(group.text); })) {
        return std::nullopt;
    }
    if (sentence && !setup_.long_text &&
        cxxime::join_mixed(sentence->groups, 0, sentence->groups.size(), space_).size() >
            kShortTextBytes) {
        return std::nullopt;
    }
    return sentence;
}

// `written` for the keys of the part, cut into groups, and what stands around it.
std::optional<MixedSentence> MixedSession::aligned(const Part& part, const Rest& rest, const cxxime::MixedWritten& written,
                                                   const cxxime::MixedMarks& marks) const {
    const cxxime::PinyinResourceSet* resources = setup_.engine->active_pinyin_resources();
    if (!resources) return std::nullopt;
    cxxime::Dict& dict = setup_.resources.runtime->pinyin_dict();
    const std::shared_ptr<const cxxime::CharReadings> readings = cxxime::CharReadings::of(dict, *resources);
    std::optional<MixedSentence> sentence =
        cxxime::align_mixed(rest.reading, input_.line(), written, scheme_, dict, *readings, words(), marks);
    if (sentence) sentence = placed(part, std::move(*sentence));
    return sentence;
}

MixedSentence MixedSession::converted_words(const Part& part) const {
    const std::vector<MixedGroup>& front = part.front.groups;
    MixedSentence sentence = setup_.engine->convert_words(input_.line().substr(part.begin, part.end - part.begin),
                                                          before_caret() + cxxime::join_mixed(front, 0, front.size(), space_),
                                                          !part.was.empty() && part.was.front().english);
    const auto move = [&](auto& there) {
        there.begin += part.begin;
        there.end += part.begin;
    };
    for (MixedUnit& unit : sentence.reading.units) move(unit);
    for (MixedGroup& group : sentence.groups) {
        move(group);
        for (cxxime::MixedPiece& piece : group.pieces) move(piece);
    }
    return placed(part, std::move(sentence));
}

MixedSentence MixedSession::placed(const Part& part, MixedSentence sentence) const {
    if (part.front.groups.empty() && part.behind.groups.empty()) return sentence;
    MixedSentence all = part.front;
    std::vector<MixedGroup>& groups = all.groups;
    const std::string& line = input_.line();
    if (!part.was.empty() && !sentence.groups.empty()) {  // the model did not see what stands beside these words
        const std::string first = sentence.groups.front().text, last = sentence.groups.back().text;
        const std::size_t left = groups.size(), right = left + sentence.groups.size();
        sentence.groups.front().space_before = part.was.front().space_before;
        groups.insert(groups.end(), sentence.groups.begin(), sentence.groups.end());
        groups.insert(groups.end(), part.behind.groups.begin(), part.behind.groups.end());
        cxxime::fit_space(&groups, left, part.was.front().text, first, line);
        cxxime::fit_space(&groups, right, part.was.back().text, last, line);
    } else {
        groups.insert(groups.end(), sentence.groups.begin(), sentence.groups.end());
    }
    append_units(&all.reading.units, std::move(sentence.reading.units));
    append_units(&all.reading.units, part.behind.reading.units);
    if (part.last) cut(&all, line);  // the first and the last word may be one with those beside them
    return all;
}

void MixedSession::cut(MixedSentence* sentence, const std::string& line) const {
    if (setup_.ordinary) {
        setup_.engine->cut_words(sentence, line);
        return;
    }
    const cxxime::PinyinResourceSet* resources = setup_.engine->active_pinyin_resources();
    if (!resources) return;
    const cxxime::Dict& dict = setup_.resources.runtime->pinyin_dict();
    cxxime::cut_mixed(sentence, line, scheme_, dict, *cxxime::CharReadings::of(dict, *resources), words());
}

void MixedSession::use_engine_sentence(Task task, MixedInput::Notice notice) {
    bool as_typed = true;
    for (; !task.parts.empty(); task.parts.erase(task.parts.begin())) {
        const Part part = first_part(task);
        if (setup_.ordinary) {
            task.sentence = converted_words(part);
            continue;
        }
        std::string text;
        const Rest rest = read_rest(part, {});
        task.sentence = engine_sentence(part, rest, &text);
        const std::vector<MixedUnit>& units = rest.reading.units;
        as_typed = as_typed && without_spaces(text) == without_spaces(cxxime::typed_text(units, 0, units.size(), input_.line(), scheme_));
    }
    // Nothing was converted (3.5, a name): that the model is missing is no news.
    if ((as_typed || setup_.ordinary) && notice != MixedInput::Notice::kLoading) notice = MixedInput::Notice::kNone;
    use_sentence(std::move(task.sentence), notice);
}

void MixedSession::use_sentence(MixedSentence sentence, MixedInput::Notice notice) {
    if (sentence.groups.empty()) input_.clear(false);  // a ' is all that is left
    else input_.converted(input_.generation(), std::move(sentence), notice);
}

// Beside Chinese the rule of 中文, between English words always, else as typed.
bool MixedSession::space_between(const std::string& left, const std::string& text, const std::vector<MixedUnit>& units,
                                 std::size_t i) const {
    const cxxime::TextEdge end = cxxime::last_edge(left, true), start = cxxime::first_edge(text, true);
    if (cxxime::is_han(end.ch) || cxxime::is_han(start.ch)) return cxxime::word_gap(end, start);
    if (end.ch == 0) return false;
    const bool words = i > 0 && units[i].kind == Kind::kEnglish && units[i - 1].kind == Kind::kEnglish;
    return words || input_.line()[units[i].begin - 1] == ' ';
}

// The Chinese parts by the engine, the rest as typed; groups by the same rules as the model's sentence.
MixedSentence MixedSession::engine_sentence(const Part& part_of_line, const Rest& rest, std::string* text) const {
    const std::vector<MixedUnit>& units = rest.reading.units;
    const std::vector<MixedGroup>& kept = part_of_line.front.groups;
    const std::string before = before_caret() + cxxime::join_mixed(kept, 0, kept.size(), space_);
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
            part.text = cxxime::typed_text(units, i, i + 1, input_.line(), scheme_);
            part.symbol = units[i].kind == Kind::kSymbol;
        }
        const std::string& left = written.text.empty() && !kept.empty() ? kept.back().text : written.text;
        part.space_before = space_between(left, part.text, units, i);
        part.first = i;
        part.count = end - i;
        part.begin = units[i].begin;
        part.end = units[end - 1].end;
        if (part.space_before) written.text += ' ';
        written.text += part.text;
        parts.push_back(std::move(part));
        i = end;
    }
    *text = written.text;
    if (std::optional<MixedSentence> sentence = aligned(part_of_line, rest, written, {0.0, 0})) return std::move(*sentence);
    return placed(part_of_line, {std::move(parts), rest.reading});
}

// ---- The words of a group ----

void MixedSession::open_list() {
    const int focus = input_.focus();
    if (focus < 0 || static_cast<std::size_t>(focus) >= input_.groups().size()) return;
    const MixedGroup& group = input_.groups()[static_cast<std::size_t>(focus)];
    const std::string& line = input_.line();
    const std::size_t rest = input_.rest(), rest_in_text = input_.rest_in_text();
    const Typed typed = this->typed(input_.reading(), line, rest, group.end);
    const bool chinese = !typed.run.keys.empty();
    MixedInput::List list;
    list.begin = chinese ? typed.begin : rest;
    list.end = !chinese || typed.more ? group.end : typed.ends.back();
    // Letters or digits typed together with the Chinese (3dian) stay around it.
    const std::string before = line.substr(rest, list.begin - rest), behind = line.substr(list.end, group.end - list.end);
    const std::string letters = line.substr(list.begin, group.end - list.begin);
    if (scheme_ != cxxime::MixedScheme::kEnglish) list.original = input_.original(list.begin, group.end);
    std::string shown = group.text.substr(rest_in_text);
    if (shown.size() > before.size() + behind.size() && shown.compare(0, before.size(), before) == 0 &&
        shown.compare(shown.size() - behind.size(), behind.size(), behind) == 0) {
        shown = shown.substr(before.size(), shown.size() - before.size() - behind.size());
        shown.erase(shown.find_last_not_of(' ') + 1);  // 选词 2.0: the word is 选词
        if (shown + behind == letters) shown = letters;  // as typed: listed once, with all its keys
    }
    const std::size_t page = static_cast<std::size_t>((std::min)(config().page_size, 10));
    if (chinese) read_words(typed, page, &list);
    if (group.english && rest_in_text == 0) {
        const std::vector<std::string> texts = spellings(group);
        for (std::size_t i = 0; i < texts.size(); ++i) {
            if (const std::size_t at = place_of(list, texts[i]); at < list.words.size()) {
                list.words.erase(list.words.begin() + static_cast<std::ptrdiff_t>(at));
                list.ends.erase(list.ends.begin() + static_cast<std::ptrdiff_t>(at));
            }
            cxxime::Candidate word;
            word.text = texts[i];
            word.source = cxxime::CandidateSource::kEnglish;
            const auto place = static_cast<std::ptrdiff_t>(i);
            list.words.insert(list.words.begin() + place, cxxime::make_text_candidate_entry(std::move(word), letters.size(), letters));
            list.ends.insert(list.ends.begin() + place, group.end);
        }
        input_.list(std::move(list));
        return;
    }
    if (list.more && shown != letters && !has_word(list, shown)) read_words(typed, kListWords, &list);
    if ((!list.words.empty() || shown != letters || rest_in_text > 0) &&
        (scheme_ == cxxime::MixedScheme::kEnglish || (shown == letters && !has_word(list, letters)))) {
        // Pure English keeps its ordering. The current word stays selectable when it is itself the keys.
        const bool here = !list.more || shown == letters || has_word(list, letters);
        if (here) move_word(&list, letters, group.end, list.more ? page - 1 : list.words.size());
    }
    // So is what is shown now, and marked while the group is whole. It stands for all of the keys (你好 for nihaob).
    const bool listed = has_word(list, shown, page);
    const std::size_t at = listed ? place_of(list, shown) : 0;
    if (shown != letters && (!listed || list.ends[at] < list.end)) move_word(&list, shown, list.end, at);
    if (rest_in_text == 0) {
        while (list.marked < list.words.size() && list.words[list.marked].candidate.text != shown) ++list.marked;
    }
    input_.list(std::move(list));
}

// What stands there, the other words of the English list with these letters, and the letters in small and in capitals.
std::vector<std::string> MixedSession::spellings(const MixedGroup& group) const {
    const std::string typed = input_.line().substr(group.begin, group.end - group.begin);
    std::string small = typed, capitals = typed;
    std::transform(typed.begin(), typed.end(), small.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    std::transform(typed.begin(), typed.end(), capitals.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    std::vector<std::string> texts{group.text};
    if (english_) {
        constexpr int kExact = (std::numeric_limits<int>::max)();
        for (cxxime::EnglishWord& word : english_->lookup(typed, static_cast<int>(kListWords), kExact)) texts.push_back(std::move(word.text));
    }
    texts.insert(texts.end(), {typed, small, capitals.substr(0, 1) + small.substr(1), capitals});
    std::vector<std::string> once;
    for (std::string& text : texts) {
        if (std::find(once.begin(), once.end(), text) == once.end()) once.push_back(std::move(text));
    }
    return once;
}

void MixedSession::read_words(const Typed& typed, std::size_t limit, MixedInput::List* list) const {
    const std::size_t focus = static_cast<std::size_t>(input_.focus());
    const MixedGroup& group = input_.groups()[focus];
    const std::string& line = input_.line();
    const std::string before = before_caret() + joined(focus) + group.text.substr(0, input_.rest_in_text()) +
                               line.substr(input_.rest(), typed.begin - input_.rest());
    const bool english = scheme_ == cxxime::MixedScheme::kEnglish;
    std::vector<cxxime::CandidateEntry> words = english ? setup_.engine->mixed_english_words(typed.run.keys, before)
                                                        : setup_.engine->mixed_words(typed.run, before, limit);
    // What the group reads now (of one picked piece by piece, the rest), and whether that is the keys.
    const std::string now = without_spaces(group.text.substr(input_.rest_in_text()));
    const bool as_typed = now == without_spaces(line.substr(input_.rest(), group.end - input_.rest()));
    // Whether a word that ends at `end` leaves it so, with the keys behind the word: 选词 where 选词v stands, v where v2.0
    // does. What stands there is listed itself (open_list). Where Chinese can still be picked for those keys it is another.
    const auto same = [&](const std::string& text, std::size_t end) {
        if (end == group.end || (!as_typed && end == typed.ends.back())) return false;
        const std::string left = line.substr(input_.rest(), typed.begin - input_.rest()) + text + line.substr(end, group.end - end);
        if (without_spaces(left) != now) return false;
        const std::vector<MixedUnit> behind = units_of(input_.reading(), line, end, group.end);
        return std::none_of(behind.begin(), behind.end(), is_syllable);
    };
    list->more = english ? words.size() > limit : words.size() >= limit;
    if (words.size() > limit) words.resize(limit);
    list->words.clear();
    list->ends.clear();
    for (cxxime::CandidateEntry& word : words) {
        const std::size_t consumed = std::get<cxxime::TextSelectionAction>(word.selection).consumed_input_bytes;
        if (consumed == 0 || consumed > typed.ends.size()) continue;
        if (same(word.candidate.text, typed.ends[consumed - 1])) continue;
        list->words.push_back(std::move(word));
        list->ends.push_back(typed.ends[consumed - 1]);
    }
}

// All the words behind the first page. MixedInput already placed the original keys.
void MixedSession::add_words() {
    const MixedGroup& group = input_.groups()[static_cast<std::size_t>(input_.focus())];
    const Typed typed = this->typed(input_.reading(), input_.line(), input_.rest(), group.end);
    MixedInput::List all;
    read_words(typed, kListWords, &all);
    if (scheme_ == cxxime::MixedScheme::kEnglish) {
        move_word(&all, input_.line().substr(typed.begin, group.end - typed.begin), group.end, all.words.size());
    }
    MixedInput::List rest;
    const auto& current = input_.list();
    const auto listed = [&](const std::string& text, std::size_t end) {
        if (text != current.original) return has_word(current, text);
        for (std::size_t j = 0; j < current.words.size(); ++j) {
            if (current.ends[j] == end && current.words[j].candidate.text == text) return true;
        }
        return false;
    };
    for (std::size_t i = 0; i < all.words.size(); ++i) {
        if (listed(all.words[i].candidate.text, all.ends[i])) continue;
        rest.words.push_back(std::move(all.words[i]));
        rest.ends.push_back(all.ends[i]);
    }
    input_.add_words(std::move(rest.words), std::move(rest.ends));
}

std::vector<std::vector<cxxime::MixedPart>> MixedSession::learned(const Outcome& outcome) const {
    if (scheme_ == cxxime::MixedScheme::kEnglish) return {};
    std::vector<std::vector<cxxime::MixedPart>> runs(1);
    const std::string& line = outcome.line;
    std::vector<const cxxime::MixedPiece*> words;  // side by side, that nobody picked
    const auto add_words = [&] {
        if (words.empty()) return;
        cxxime::MixedPart part;
        for (const cxxime::MixedPiece* piece : words) {
            part.text += piece->text;
            for (const std::string& syllable : piece->syllables) part.syllables += syllable + ':';
        }
        part.syllables.pop_back();
        part.run = typed(outcome.sentence.reading, line, words.front()->begin, words.back()->end).run;
        words.clear();
        runs.back().push_back(std::move(part));
    };
    const auto end_run = [&] {
        add_words();
        if (!runs.back().empty()) runs.emplace_back();
    };
    for (const MixedGroup& group : outcome.sentence.groups) {
        if (group.pieces.empty()) end_run();
        for (const cxxime::MixedPiece& piece : group.pieces) {
            const bool space = scheme_ != cxxime::MixedScheme::kZhuyin && piece.begin > 0 && line[piece.begin - 1] == ' ';
            if (space || (piece.syllables.empty() && piece.picked.empty())) end_run();
            if (!piece.picked.empty()) {
                add_words();
                cxxime::MixedPart part;
                part.picked = piece.picked;
                runs.back().push_back(std::move(part));
            } else if (!piece.syllables.empty()) {
                words.push_back(&piece);
            }
        }
    }
    end_run();
    runs.pop_back();
    return runs;
}

std::vector<std::pair<std::string, std::string>> MixedSession::learned_english(const Outcome& outcome) const {
    std::vector<std::pair<std::string, std::string>> words;
    if (scheme_ != cxxime::MixedScheme::kEnglish) return words;
    const auto letter = [](char c) { return std::isalpha(static_cast<unsigned char>(c)) != 0; };
    const auto add = [&](const std::string& typed, const std::string& text) {
        const std::size_t inside = typed.find_first_of(".:/@\\");
        if (inside != std::string::npos && inside < typed.find_last_not_of(".:")) return;  // a link, a path or a file
        if (typed != text && std::all_of(typed.begin(), typed.end(), letter)) {
            words.emplace_back(typed, text);
            return;
        }
        for (std::size_t at = 0; at < text.size();) {  // each word of get_user, as English mode ends one at a mark
            std::size_t end = at;
            while (end < text.size() && letter(text[end])) ++end;
            if (end > at) words.emplace_back(text.substr(at, end - at), text.substr(at, end - at));
            at = end + 1;
        }
    };
    if (outcome.as_typed) {
        std::istringstream line(outcome.commit);
        for (std::string typed; line >> typed;) add(typed, typed);
    }
    for (const MixedGroup& group : outcome.sentence.groups) {
        const std::string typed = outcome.line.substr(group.begin, group.end - group.begin);
        if (!group.symbol) add(typed, group.fixed ? group.text : typed);  // capitals the model gave are not the user's
    }
    return words;
}

// ---- What is shown ----

cxxime::MixedView::Span MixedSession::span_of(std::size_t group) const {
    const std::size_t end = joined(group + 1).size();
    return {end - input_.groups()[group].text.size(), end};
}

std::string MixedSession::shown_keys(std::vector<std::size_t>* map) const {
    if (reader_) return reader_->shown(input_.line(), input_.number_pad(), map);
    map->resize(input_.line().size() + 1);
    std::iota(map->begin(), map->end(), std::size_t{0});
    return input_.line();
}

MixedSession::Shown MixedSession::shown() const {
    Shown shown;
    if (!composing()) return shown;
    const std::vector<MixedGroup>& groups = input_.groups();
    shown.text = joined(groups.size());
    if (input_.state() == MixedInput::State::kConverted || input_.state() == MixedInput::State::kList || input_.correcting()) {
        const int focus = input_.focus();
        if (focus >= 0 && static_cast<std::size_t>(focus) < groups.size()) {
            shown.focus = span_of(static_cast<std::size_t>(focus));
            shown.focus.begin += input_.rest_in_text();  // of a group picked piece by piece, what is left
            shown.caret = shown.focus.begin;
        } else {
            shown.caret = shown.text.size();
        }
        return shown;
    }
    std::vector<std::size_t> map;
    const std::string keys = shown_keys(&map);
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
    result.page_offset = static_cast<int>(input_.page_begin());
    result.highlighted = input_.highlighted();
    const int known = static_cast<int>(words.size());
    result.extent = cxxime::make_candidate_extent(known + (input_.list().more ? 1 : 0), known, input_.list().more);
    const std::size_t end = input_.page_begin() + input_.page_words();
    for (std::size_t i = input_.page_begin(); i < end; ++i) {
        result.entries.push_back(words[i]);
    }
    return result.presentation_page();
}

cxxime::MixedView MixedSession::view(std::uint64_t candidate_revision) const {
    using View = cxxime::MixedView;
    View view;
    view.candidate_revision = candidate_revision;
    if (!composing()) return view;
    const Shown shown = this->shown();
    const MixedInput::State state = input_.state();
    const bool converted =
        state == MixedInput::State::kConverted || state == MixedInput::State::kList || input_.correcting();
    view.open = true;
    view.text = shown.text;
    view.caret = converted && input_.focus() >= 0 ? std::string::npos : shown.caret;
    view.focus = shown.focus;
    view.notice = view_notice(input_.notice());
    view.hint = input_.correcting()                    ? View::Hint::kCorrecting
                : state == MixedInput::State::kList ? View::Hint::kNone
                : converted                         ? View::Hint::kConverted
                                                    : View::Hint::kConvert;

    const std::vector<MixedGroup>& groups = input_.groups();
    if (groups.empty()) return view;
    std::vector<std::size_t> map;
    const std::string keys = shown_keys(&map);
    if (converted) view.keys = keys;
    if (input_.correcting()) view.keys_caret = map[input_.caret()];
    if (converted && input_.focus() >= 0 && static_cast<std::size_t>(input_.focus()) < groups.size()) {
        const MixedInput::Letters letters = input_.letters_of(static_cast<std::size_t>(input_.focus()));
        view.focused_keys = {map[input_.correcting() ? letters.begin : input_.rest()], map[letters.end]};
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
