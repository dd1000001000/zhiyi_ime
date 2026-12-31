// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Word editing in ordinary pinyin (issue #103): the first candidate as word groups that MixedInput edits, and the
// composition again when that is over. Also the words 注音 goes by in its own sentence.

#include <cxxime/engine.h>

#include <algorithm>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include <cxxime/english_lexicon.h>
#include <cxxime/word_counts.h>
#include <cxxime/word_gap.h>

#include "chinese_candidate.h"
#include "slot_aux.h"

namespace cxxime {
namespace {

// The syllables of a word's `count` characters; "" where they are not known.
std::vector<std::string> syllables_of(const std::string& reading, std::size_t count) {
    std::vector<std::string> syllables(1);
    for (const char c : reading) {
        if (c == ':') syllables.emplace_back();
        else syllables.back() += c;
    }
    return syllables.size() == count ? syllables : std::vector<std::string>(count);
}

bool is_capital(char c) { return c >= 'A' && c <= 'Z'; }

bool has_capital(const std::string& letters) { return std::any_of(letters.begin(), letters.end(), is_capital); }

// The dictionary, alignment and group boundaries all use the lookup bytes. Keep
// their spelling alongside them, including an auxiliary code with its preceding key.
void append_letters(WordEditing& editing, const ActiveSegment& part) {
    const std::string keys = part.typed_text();
    if (keys != part.input && editing.typed_bytes.empty()) {
        for (char c : editing.line) editing.typed_bytes.emplace_back(1, c);
    }
    if (!editing.typed_bytes.empty() || keys != part.input) {
        std::size_t from = 0;
        for (std::size_t i = 1; i <= part.input.size(); ++i) {
            const std::size_t end = i == part.input.size() ? keys.size() : part.typed_offset(i);
            editing.typed_bytes.push_back(keys.substr(from, end - from));
            from = end;
        }
    }
    editing.line += part.input;
}

// A correction can move a mark to another byte. Recover its original metadata
// from the old composition, leaving the new byte positions and lookup case intact.
void restore_keys(const CompositionState& before, const std::string& letters,
                  const std::vector<std::string>& typed_bytes, std::size_t begin, const std::string& lookup,
                  TypedCapitals& capitals, std::vector<AuxMark>& marks) {
    for (std::size_t i = 0; i < lookup.size() && i < capitals.size(); ++i) {
        const std::size_t at = begin + i;
        if (at >= letters.size()) break;
        const std::string* keys = at < typed_bytes.size() ? &typed_bytes[at] : nullptr;
        const char typed = keys && !keys->empty() ? keys->front() : letters[at];
        if (is_capital(typed) && !is_capital(lookup[i])) capitals.set(i);
        if (!keys || keys->size() <= 1) continue;
        const auto restore = [&](const AuxMark& mark) {
            if (mark.text() != keys->substr(1)) return false;
            marks.push_back(mark);
            marks.back().at = i + 1;
            return true;
        };
        const auto& active = before.active();
        if (active.aux_active && restore(active.trailing_mark())) continue;
        if (std::any_of(active.aux_marks.begin(), active.aux_marks.end(), restore)) continue;
        for (const auto& segment : before.converted_segments()) {
            if (std::any_of(segment.aux_marks.begin(), segment.aux_marks.end(), restore)) break;
        }
    }
}

bool has_chinese(const std::string& text) {
    for (std::size_t at = 0; at < text.size();) {
        if (is_han(utf8_code_point_at(text, &at))) return true;
    }
    return false;
}

// The characters of Chinese text, which may have letters in it (U盘); 0 for any other.
std::size_t chinese_characters(const std::string& text) {
    std::size_t count = 0;
    for (std::size_t at = 0; at < text.size(); ++count) {
        const char32_t c = utf8_code_point_at(text, &at);
        if (!is_han(c) && !(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z')) return 0;
    }
    return has_chinese(text) ? count : 0;
}

std::size_t skip_separators(const std::string& line, std::size_t at) {
    while (at < line.size() && line[at] == '\'') ++at;
    return at;
}

void add_unit(MixedSentence* sentence, const std::string& line, std::size_t begin, std::size_t end,
              const std::string& syllable, MixedUnit::Kind kind = MixedUnit::Kind::kSyllable) {
    MixedUnit unit;
    unit.kind = kind;
    unit.begin = begin;
    unit.end = end;
    unit.engine = line.substr(begin, end - begin);
    unit.reading = unit.model = syllable.empty() ? unit.engine : syllable;
    sentence->reading.units.push_back(std::move(unit));
}

// `text`, typed from `begin` on, one piece for each syllable typed. `ends`: where the syllable of each character ends,
// from `begin`; a word may go on past the keys, then its last characters end together.
void add_syllables(MixedSentence* sentence, const std::string& line, std::size_t begin, const std::string& text,
                   const std::string& reading, const std::vector<std::uint16_t>& ends) {
    const std::vector<std::string> characters = utf8_characters(text);
    const std::vector<std::string> syllables = syllables_of(reading, characters.size());
    std::size_t at = begin;
    for (std::size_t i = 0; i < characters.size();) {
        const std::size_t first = i;
        MixedPiece piece;
        piece.begin = skip_separators(line, at);
        for (; i < characters.size() && ends[i] == ends[first]; ++i) {
            piece.text += characters[i];
            piece.syllables.push_back(syllables[i]);
        }
        at = begin + ends[first];
        piece.end = letters_end(line, at);
        add_unit(sentence, line, piece.begin, piece.end, piece.syllables.front());
        sentence->groups.push_back(group_of({std::move(piece)}));
    }
}

// Letters without pieces: an English word (kEnglish), or keys nothing reads (kSyllable).
void add_letters(MixedSentence* sentence, const std::string& line, std::size_t begin, std::size_t end,
                 const std::string& text, MixedUnit::Kind kind) {
    MixedGroup group;
    group.begin = begin;
    group.end = end;
    group.text = text;
    add_unit(sentence, line, begin, end, {}, kind);
    sentence->groups.push_back(std::move(group));
}

// The candidate a converted part was picked as.
CandidateEntry picked_entry(const ConvertedSegment& segment) {
    const CandidateCanonicalVariant& variant = segment.variants[segment.primary_variant];
    CandidateEntry entry;
    entry.candidate.text = segment.text;
    entry.candidate.syllables = variant.syllables;
    entry.candidate.input_code = variant.input_code;
    entry.candidate.source = variant.provenance.source;
    entry.candidate.origin = variant.provenance.origin;
    TextSelectionAction action;
    action.text = segment.text;
    action.consumed_input_bytes = segment.raw_input.size();
    action.variants = segment.variants;
    action.primary_variant = segment.primary_variant;
    action.english_start = segment.english_start;
    action.english_end = segment.english_end;
    entry.selection = std::move(action);
    return entry;
}

// A converted part as one piece.
void add_whole(MixedSentence* sentence, const std::string& line, std::size_t begin, const ConvertedSegment& segment,
               const std::vector<std::uint16_t>& ends) {
    MixedPiece piece;
    piece.begin = skip_separators(line, begin);
    piece.end = letters_end(line, begin + segment.raw_input.size());
    piece.text = segment.text;
    std::string reading;
    if (!segment.variants.empty()) {
        piece.picked.push_back(picked_entry(segment));
        piece.fixed = true;
        reading = piece.picked.front().candidate.syllables;
    }
    const std::size_t characters = chinese_characters(segment.text);
    if (characters > 0) piece.syllables = syllables_of(reading, characters);
    if (characters > 0 && ends.size() == characters) {
        std::size_t at = piece.begin;
        for (std::size_t i = 0; i < characters; ++i) {
            const std::size_t end = letters_end(line, begin + ends[i]);
            if (end <= at) continue;
            add_unit(sentence, line, skip_separators(line, at), end, piece.syllables[i]);
            at = end;
        }
    } else {
        add_unit(sentence, line, piece.begin, piece.end, {});
    }
    sentence->groups.push_back(group_of({std::move(piece)}));
}

std::string text_of(const MixedSentence& sentence) {
    return join_mixed(sentence.groups, 0, sentence.groups.size(), true);
}

// TextSelectionAction::english_start and english_end.
std::pair<bool, bool> english_ends(const MixedGroup& group) {
    if (group.english) return {true, true};
    if (group.pieces.empty()) return {false, false};
    const auto action = [](const CandidateEntry& entry) { return std::get_if<TextSelectionAction>(&entry.selection); };
    const std::vector<CandidateEntry>&first = group.pieces.front().picked, &last = group.pieces.back().picked;
    const TextSelectionAction* start = first.empty() ? nullptr : action(first.front());
    const TextSelectionAction* end = last.empty() ? nullptr : action(last.back());
    return {start && start->english_start, end && end->english_end};
}

// Where in the line the syllable of each character of the piece ends; empty when that is not known.
std::vector<std::size_t> character_ends(const MixedPiece& piece, const MixedReading& reading) {
    std::vector<std::size_t> ends;
    for (const MixedUnit& unit : reading.units) {
        if (unit.begin >= piece.begin && unit.end <= piece.end) ends.push_back(unit.end);
    }
    const std::size_t characters = utf8_characters(piece.text).size();
    if (ends.size() == 1) ends.resize(characters, ends.front());
    return ends.size() == characters ? ends : std::vector<std::size_t>();
}

std::size_t consumed(const CandidateEntry& entry) {
    const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    return action ? action->consumed_input_bytes : 0;
}

ConvertedSegment unread_segment(const std::string& text) {
    ConvertedSegment segment;
    segment.text = text;
    return segment;
}

}  // namespace

void Engine::cut_words(MixedSentence* sentence, const std::string& line) {
    const PinyinResourceSet* resources = active_pinyin_resources();
    if (!resources) return;
    word_counts_ = WordCounts::shared(runtime_->config().script == Language::kHant);
    const MixedScheme scheme = zhuyin_             ? MixedScheme::kZhuyin
                               : jyutping_         ? MixedScheme::kJyutping
                               : shuangpin_input() ? MixedScheme::kShuangpin
                                                   : MixedScheme::kPinyin;
    const Dict& dict = runtime_->pinyin_dict();
    cut_mixed(sentence, line, scheme, dict, *CharReadings::of(dict, *resources),
              {word_counts_, runtime_->config().candidate_learning, false});

    const bool spaced = context_.word_spacing().on;
    TextEdge left;
    for (MixedGroup& group : sentence->groups) {
        group.english = group.pieces.empty()
                            ? sentence->reading.units[group.first].kind == MixedUnit::Kind::kEnglish
                            : !has_chinese(group.text);
        const auto [start, end] = english_ends(group);
        group.space_before = spaced && word_gap(left, first_edge(group.text, start));
        if (!group.pieces.empty()) group.pieces.front().space_before = group.space_before;
        left = last_edge(group.text, end);
    }
}

void Engine::cut_zhuyin_words() {
    ZhuyinComposition& zhuyin = context_.zhuyin;
    zhuyin.words.clear();
    const std::vector<std::string> cells = zhuyin_cells(zhuyin);
    std::vector<MixedPiece> pieces;  // Chinese without a border in it, a character each
    std::size_t at = 0;
    const auto add_word = [&](std::size_t count, const std::string& text) {
        zhuyin.words.push_back({at, count, text});
        at += count;
    };
    const auto cut = [&] {
        if (pieces.empty()) return;
        MixedSentence sentence;
        sentence.groups.push_back(group_of(std::exchange(pieces, {})));
        cut_words(&sentence, {});
        for (const MixedGroup& group : sentence.groups) add_word(group.pieces.size(), group.text);
    };
    if (!zhuyin.sentence.empty()) {
        for (const ZhuyinComposition::Piece& run : zhuyin_runs(zhuyin)) {
            if (!run.text.empty()) {
                add_word(run.count, run.text);
                continue;
            }
            const std::size_t end = run.first + run.count;
            for (std::size_t i = run.first; i < end;) {
                std::size_t next = i + 1;
                while (next < end && cells[next].empty()) ++next;  // a text that is not a character a syllable
                if (next == i + 1 && has_chinese(cells[i]) && utf8_characters(cells[i]).size() == 1) {
                    MixedPiece piece;
                    piece.text = cells[i];
                    piece.syllables = {syllable_of(cells[i], zhuyin.syllables[i].pinyin)};
                    pieces.push_back(std::move(piece));
                } else {
                    cut();
                    add_word(next - i, cells[i]);
                }
                i = next;
                if (std::find(zhuyin.word_ends.begin(), zhuyin.word_ends.end(), i) != zhuyin.word_ends.end()) cut();
            }
            cut();
        }
    }
    const std::size_t before = std::max<std::size_t>(zhuyin.caret, 1);
    const auto word = std::find_if(zhuyin.words.begin(), zhuyin.words.end(),
                                   [&](const auto& piece) { return before <= piece.first + piece.count; });
    zhuyin.by_word = word != zhuyin.words.end();
    if (zhuyin.by_word) zhuyin.caret = word->first + word->count;
}

std::string Engine::syllable_of(const std::string& character, const std::string& letters) const {
    const PinyinResourceSet* resources = active_pinyin_resources();
    if (!resources) return {};
    const std::shared_ptr<const CharReadings> known = CharReadings::of(runtime_->pinyin_dict(), *resources);
    const std::vector<std::string>* readings = known->find(character);
    const SyllableGraph graph = resources->syllable_graph(letters, runtime_->pinyin_query_policy());
    const auto edges = graph.find(0);
    if (!readings || edges == graph.end()) return {};
    const auto whole = edges->second.find(letters.size());
    if (whole == edges->second.end()) return {};
    for (const SyllableEdge& edge : whole->second) {
        if (std::find(readings->begin(), readings->end(), edge.syllable) != readings->end()) return edge.syllable;
    }
    return {};
}

bool Engine::add_candidate(MixedSentence* sentence, const std::string& line, std::size_t begin, const CandidateEntry& entry,
                           const std::vector<std::uint16_t>& ends) {
    const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    if (!action) return false;
    const std::size_t end = begin + action->consumed_input_bytes;
    const std::size_t groups = sentence->groups.size(), units = sentence->reading.units.size();
    bool added = false;
    if (entry.candidate.literal_letters) {
        added = add_capitals(sentence, line, begin, end, action->text);
    } else if (has_capital(line.substr(begin, end - begin))) {
        return false;  // an aux code
    } else if (entry.candidate.source == CandidateSource::kEnglish) {
        added = add_english(sentence, line, begin, *action);
    } else if (entry.candidate.source == CandidateSource::kPinyin && !ends.empty() &&
               ends.size() == chinese_characters(action->text)) {
        add_syllables(sentence, line, begin, action->text, entry.candidate.syllables, ends);
        added = true;
    }
    if (!added) {
        sentence->groups.resize(groups);
        sentence->reading.units.resize(units);
    }
    return added;
}

// The boundaries are between all syllables and English words; a word has as many letters as were typed for it.
bool Engine::add_english(MixedSentence* sentence, const std::string& line, std::size_t begin,
                         const TextSelectionAction& action) const {
    const std::string& text = action.text;
    if (action.preedit_boundaries.empty() && !has_chinese(text)) {  // ppt may be PowerPoint
        add_letters(sentence, line, begin, letters_end(line, begin + action.consumed_input_bytes), text,
                    MixedUnit::Kind::kEnglish);
        return true;
    }
    std::vector<std::size_t> boundaries = action.preedit_boundaries;
    boundaries.push_back(action.consumed_input_bytes);
    std::size_t at = 0, from = begin;
    for (const std::size_t boundary : boundaries) {
        from = skip_separators(line, from);
        const std::size_t to = letters_end(line, begin + boundary);
        while (at < text.size() && text[at] == ' ') ++at;
        if (at == text.size() || from >= to) return false;
        std::size_t next = at;
        if (is_han(utf8_code_point_at(text, &next))) {
            const std::string character = text.substr(at, next - at);
            add_syllables(sentence, line, from, character, syllable_of(character, line.substr(from, to - from)),
                          {static_cast<std::uint16_t>(to - from)});
        } else {
            next = at;
            for (std::size_t letters = to - from; letters > 0; ++next) {
                if (next == text.size()) return false;
                if (text[next] != ' ') --letters;
            }
            add_letters(sentence, line, from, to, text.substr(at, next - at), MixedUnit::Kind::kEnglish);
        }
        at = next;
        from = to;
    }
    return at == text.size();
}

// Capitals stand in the text as typed. What was read for the letters between them is not kept: they are read again.
bool Engine::add_capitals(MixedSentence* sentence, const std::string& line, std::size_t begin, std::size_t end,
                          const std::string& text) {
    std::size_t at = 0;
    for (std::size_t from = skip_separators(line, begin); from < end;) {
        const auto run_end = [&](std::size_t i) {
            const bool capital = is_capital(line[i]);
            while (i < end && is_capital(line[i]) == capital) ++i;
            return i;
        };
        const std::size_t to = run_end(from);
        while (at < text.size() && text[at] == ' ') ++at;
        if (is_capital(line[from])) {
            const std::string capitals = line.substr(from, to - from);
            if (text.compare(at, capitals.size(), capitals) != 0) return false;
            add_letters(sentence, line, from, to, capitals, MixedUnit::Kind::kEnglish);
            at += capitals.size();
        } else {
            const std::size_t next = to < end ? text.find(line.substr(to, run_end(to) - to), at) : text.size();
            if (next == std::string::npos) return false;
            std::string part = text.substr(at, next - at);
            part.erase(part.find_last_not_of(' ') + 1);
            if (!add_read(sentence, line, from, to, part)) return false;
            at = next;
        }
        from = to;
    }
    return at == text.size();
}

bool Engine::add_read(MixedSentence* sentence, const std::string& line, std::size_t begin, std::size_t end,
                      const std::string& text) {
    MixedRun run;
    run.keys = line.substr(begin, end - begin);
    const std::vector<CandidateEntry> words =
        mixed_words(run, live_laya_history() + text_of(*sentence), static_cast<std::size_t>(runtime_->config().page_size));
    for (const CandidateEntry& entry : words) {
        const auto& action = std::get<TextSelectionAction>(entry.selection);
        if (action.text == text && action.consumed_input_bytes == run.keys.size() &&
            add_candidate(sentence, line, begin, entry, typed_ends_of(entry, run.keys))) {
            return true;
        }
    }
    if (text != run.keys) return false;
    add_letters(sentence, line, begin, end, text, MixedUnit::Kind::kSyllable);
    return true;
}

std::vector<std::uint16_t> Engine::typed_ends_of(const CandidateEntry& entry, const std::string& input) const {
    const auto* pinyin = dynamic_cast<const PinyinTranslator*>(translator_.get());
    const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    if (!pinyin || !action) return {};
    return pinyin->character_ends(input, *action, entry.candidate, {});
}

std::optional<WordEditing> Engine::begin_word_editing(int visible_candidate_count) {
    const std::string& input = context_.active_input();
    if (!runtime_ || kept_ || !context_.is_composing() || mode_ != InputMode::PINYIN || zhuyin_ ||
        voice_capture_ || context_.composition_scheme() != CompositionScheme::kPinyin || expanded_panel_current() ||
        context_.page_index() != 0 || context_.highlighted() > 0 || context_.aux_error() || context_.correcting() ||
        context_.commit_source() == CommitSource::kRawCodePreserveCase) {
        return std::nullopt;
    }
    std::optional<CandidateEntry> first;
    std::vector<std::uint16_t> ends;
    if (!context_.only_converted()) {
        const CandidateEntry* highlighted = context_.highlighted_entry();
        const auto* action = highlighted ? std::get_if<TextSelectionAction>(&highlighted->selection) : nullptr;
        if (!action || action->consumed_input_bytes != input.size() || highlighted->candidate.word_follower ||
            highlighted->aux_reading) {  // letters of aux codes among the keys are no syllables
            return std::nullopt;
        }
        first = *highlighted;
        ends = reading_of(*first).ends;
    }

    WordEditing editing;
    for (const ConvertedSegment& segment : context_.composition().converted_segments()) {
        ActiveSegment part;
        part.input = segment.raw_input;
        part.capitals = segment.capitals;
        part.aux_marks = segment.aux_marks;
        append_letters(editing, part);
    }
    append_letters(editing, context_.composition().active());
    kept_ = KeptComposition{context_, editing.line, {}};
    context_.reset();
    SpacedText shown(context_.word_spacing().on);
    std::size_t begin = 0;
    for (const ConvertedSegment& segment : kept_->context.composition().converted_segments()) {
        shown.append(segment.text, segment.english_start, segment.english_end);
        const bool picked = !segment.variants.empty();
        std::vector<std::uint16_t> typed = segment.typed_ends;
        if (typed.empty() && picked) typed = typed_ends_of(picked_entry(segment), segment.raw_input);
        // A sentence, or all that was typed locked at once, is no word picked: it is cut as if nobody had chosen it.
        const bool sentence =
            picked && (editing.line == segment.raw_input ||
                       segment.variants[segment.primary_variant].provenance.origin == CandidateOrigin::kComposed);
        const std::size_t characters = chinese_characters(segment.text), end = begin + segment.raw_input.size();
        if ((sentence || !picked) && characters > 0 && typed.size() == characters) {
            const std::string reading = sentence ? segment.variants[segment.primary_variant].syllables : std::string();
            add_syllables(&editing.sentence, editing.line, begin, segment.text, reading, typed);
        } else if (!picked && !has_chinese(segment.text)) {
            add_letters(&editing.sentence, editing.line, skip_separators(editing.line, begin), letters_end(editing.line, end),
                        segment.text, segment.english_start ? MixedUnit::Kind::kEnglish : MixedUnit::Kind::kSyllable);
        } else if (!sentence || !add_read(&editing.sentence, editing.line, begin, end, segment.text)) {
            add_whole(&editing.sentence, editing.line, begin, segment, typed);
        }
        begin = end;
    }
    bool read = true;
    if (first) {
        const auto& action = std::get<TextSelectionAction>(first->selection);
        shown.append(action.text, action.english_start, action.english_end);
        read = add_candidate(&editing.sentence, editing.line, begin, *first, ends);
    }
    if (read) cut_words(&editing.sentence, editing.line);
    kept_->text = text_of(editing.sentence);
    if (!read || kept_->text != shown.text()) {
        context_ = std::exchange(kept_, std::nullopt)->context;
        return std::nullopt;
    }
    kept_->context.visible_candidate_count = visible_candidate_count;
    return editing;
}

MixedSentence Engine::convert_words(const std::string& keys, const std::string& before, bool english) {
    MixedSentence sentence;
    if (!runtime_) return sentence;
    const std::shared_ptr<const EnglishLexicon> lexicon = EnglishLexicon::shared();
    if (english) {
        const std::size_t begin = skip_separators(keys, 0), end = letters_end(keys, keys.size());
        if (begin >= end) return sentence;
        std::string text = keys.substr(begin, end - begin);
        if (lexicon && !has_capital(text)) {
            const std::vector<EnglishWord> words = lexicon->lookup(text, 1, (std::numeric_limits<int>::max)());  // exact
            if (!words.empty()) text = words.front().text;
        }
        add_letters(&sentence, keys, begin, end, text, MixedUnit::Kind::kEnglish);
        cut_words(&sentence, keys);
        return sentence;
    }
    const std::size_t syllable_keys = pinyin_style_ == PinyinStyle::kShuangpin ? 2 : 1;
    for (std::size_t begin = skip_separators(keys, 0); begin < keys.size(); begin = skip_separators(keys, begin)) {
        std::size_t end = begin;
        const bool capital = is_capital(keys[begin]);
        while (end < keys.size() && is_capital(keys[end]) == capital) ++end;
        if (capital) {
            add_letters(&sentence, keys, begin, end, keys.substr(begin, end - begin), MixedUnit::Kind::kEnglish);
            begin = end;
            continue;
        }
        MixedRun run;
        run.keys = keys.substr(begin, end - begin);
        const std::vector<CandidateEntry> words =
            mixed_words(run, before + text_of(sentence), static_cast<std::size_t>(runtime_->config().page_size));
        // Letters offered as typed are no word: the part of them that is Chinese is read.
        const auto all = [&](const CandidateEntry& entry) {
            return std::get<TextSelectionAction>(entry.selection).consumed_input_bytes == run.keys.size() &&
                   (entry.candidate.text != run.keys || (lexicon && lexicon->contains(run.keys)));
        };
        const auto chinese = [](const CandidateEntry& entry) { return entry.candidate.source == CandidateSource::kPinyin; };
        const auto add = [&](const auto& wanted) {
            const auto word = std::find_if(words.begin(), words.end(), [&](const CandidateEntry& entry) {
                return wanted(entry) && add_candidate(&sentence, keys, begin, entry, typed_ends_of(entry, run.keys));
            });
            if (word == words.end()) return false;
            begin += std::get<TextSelectionAction>(word->selection).consumed_input_bytes;
            return true;
        };
        if (add(all) || add(chinese)) continue;
        // Nothing reads the keys here: they stay letters.
        end = (std::min)(begin + syllable_keys, end);
        add_letters(&sentence, keys, begin, end, keys.substr(begin, end - begin), MixedUnit::Kind::kSyllable);
        begin = end;
    }
    cut_words(&sentence, keys);
    return sentence;
}

// Neighbours nobody picked are one part, as typed in one go; the line's separators go with the part before them. With
// English in the sentence only the words picked are learned, as ordinary typing learns none of such a sentence.
std::vector<ConvertedSegment> Engine::edited_segments(const std::string& line, const MixedSentence& sentence) {
    std::vector<MixedPiece> pieces;
    std::vector<std::pair<bool, bool>> english;  // the ends of each piece
    bool has_english = false;
    for (const MixedGroup& group : sentence.groups) {
        const std::size_t first = pieces.size();
        pieces.insert(pieces.end(), group.pieces.begin(), group.pieces.end());
        if (group.pieces.empty()) {
            MixedPiece letters;
            letters.begin = group.begin;
            letters.end = group.end;
            letters.text = group.text;
            pieces.push_back(std::move(letters));
        }
        has_english = has_english || group.english;
        const auto [start, end] = english_ends(group);
        english.resize(pieces.size());
        english[first].first = start;
        english.back().second = end;
    }
    const auto unpicked = [](const MixedPiece& piece) { return piece.picked.empty() && !piece.syllables.empty(); };
    std::vector<ConvertedSegment> segments;
    std::vector<std::size_t> begins;
    for (std::size_t i = 0; i < pieces.size();) {
        MixedPart part;
        part.picked = pieces[i].picked;
        const std::size_t begin = pieces[i].begin;
        std::size_t end = begin;
        std::vector<std::size_t> ends;
        bool ends_known = true;
        const std::size_t first = i;
        do {
            const MixedPiece& piece = pieces[i];
            end = piece.end;
            part.text += piece.text;
            for (const std::string& syllable : piece.syllables) {
                part.syllables += (part.syllables.empty() ? "" : ":") + syllable;
            }
            const std::vector<std::size_t> own = character_ends(piece, sentence.reading);
            ends_known = ends_known && !own.empty();
            ends.insert(ends.end(), own.begin(), own.end());
            ++i;
        } while (i < pieces.size() && unpicked(pieces[first]) && unpicked(pieces[i]));
        if (!ends_known) ends.clear();
        part.run.keys = line.substr(begin, end - begin);
        part.run.syllables = i - first;

        std::vector<ConvertedSegment> made;
        if (!has_english || !part.picked.empty()) mixed_segments(part, &made);
        std::string made_text;
        for (const ConvertedSegment& segment : made) made_text += segment.text;
        if (made_text != part.text) made = {unread_segment(part.text)};
        std::vector<std::size_t> made_begins{begin};
        std::size_t character = 0;
        for (std::size_t at = 0; at + 1 < made.size(); ++at) {  // several words picked one after another for the piece
            character += utf8_characters(made[at].text).size();
            std::size_t next = character > 0 && character < ends.size() ? skip_separators(line, ends[character - 1]) : begin;
            if (next <= made_begins.back() || next >= end) {  // Chinese picked for the letters of an English word
                ends.clear();
                next = skip_separators(line, made_begins.back() + consumed(part.picked[at]));
            }
            if (next <= made_begins.back() || next >= end) {
                made = {unread_segment(part.text)};
                made_begins = {begin};
                break;
            }
            made_begins.push_back(next);
        }
        for (ConvertedSegment& segment : made) segment.english_start = segment.english_end = false;
        made.front().english_start = english[first].first;
        made.back().english_end = english[i - 1].second;
        character = 0;
        for (std::size_t at = 0; at < made.size(); ++at) {
            const std::size_t segment_begin = segments.empty() ? 0 : made_begins[at];
            const std::size_t characters = utf8_characters(made[at].text).size();
            for (std::size_t last = character + characters; character < last && !ends.empty(); ++character) {
                made[at].typed_ends.push_back(static_cast<std::uint16_t>(ends[character] - segment_begin));
            }
            begins.push_back(segment_begin);
            segments.push_back(std::move(made[at]));
        }
    }
    for (std::size_t i = 0; i < segments.size(); ++i) {
        const std::size_t end = i + 1 < segments.size() ? begins[i + 1] : line.size();
        segments[i].raw_input = line.substr(begins[i], end - begins[i]);
    }
    return segments;
}

// Capitals typed in a correction choose how an English word is written. Among small letters ordinary typing would read
// them by themselves (woyongiPhone).
std::string Engine::as_first_typed(std::string letters) const {
    if (has_capital(kept_->line)) return letters;
    for (char& c : letters) {
        if (is_capital(c)) c = static_cast<char>(c - 'A' + 'a');
    }
    return letters;
}

void Engine::end_word_editing(const std::string& line, const MixedSentence& sentence, bool caret_back,
                              const std::vector<std::string>& typed_bytes) {
    if (!kept_) return;
    const std::string text = text_of(sentence), typed = as_first_typed(line);
    std::vector<ConvertedSegment> segments;
    if (line != kept_->line || text != kept_->text) segments = edited_segments(typed, sentence);
    const KeptComposition kept = *std::exchange(kept_, std::nullopt);
    context_ = kept.context;
    if (!segments.empty()) {
        CompositionState state = kept.context.composition();
        std::size_t at = 0;
        for (auto& segment : segments) {
            restore_keys(kept.context.composition(), line, typed_bytes, at, segment.raw_input,
                         segment.capitals, segment.aux_marks);
            at += segment.raw_input.size();
        }
        ConvertedSegment whole = unread_segment(text);
        whole.raw_input = typed;
        restore_keys(kept.context.composition(), line, typed_bytes, 0, typed, whole.capitals, whole.aux_marks);
        if (state.set_converted(std::move(segments)) || state.set_converted({std::move(whole)})) {
            context_.replace_composition(std::move(state), {});
            return;
        }
    }
    if (!caret_back) context_.move_preedit_cursor_end();
}

void Engine::end_word_editing(const std::string& changed, const std::vector<std::string>& typed_bytes) {
    if (!kept_) return;
    const std::string letters = as_first_typed(changed);
    const KeptComposition kept = *std::exchange(kept_, std::nullopt);
    if (changed == kept.line) {
        context_ = kept.context;
    } else if (context_.start_composition(CompositionScheme::kPinyin, letters, letters.size())) {
        ActiveSegment part = context_.composition().active();
        restore_keys(kept.context.composition(), changed, typed_bytes, 0, letters, part.capitals, part.aux_marks);
        context_.restore_active(std::move(part));
        list_current_composition(QueryDeadline::from_now(query_deadline_ms_));
    }
}

}  // namespace cxxime
