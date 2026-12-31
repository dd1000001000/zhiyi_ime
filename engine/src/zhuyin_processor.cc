// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
#include "zhuyin_processor.h"

#include <windows.h>

#include <algorithm>
#include <string_view>
#include <utility>
#include <vector>

#include <cxxime/data_path.h>
#include <cxxime/problem_log.h>
#include <cxxime/table_keys.h>

namespace cxxime {
namespace {

// An initial typed alone (只打声母) is written as its letters, as full pinyin's 简拼 is.
std::string initial_letters(const std::string& initial) {
    static const std::pair<std::string_view, std::string_view> kLetters[] = {
        {"ㄅ", "b"}, {"ㄆ", "p"}, {"ㄇ", "m"}, {"ㄈ", "f"}, {"ㄉ", "d"}, {"ㄊ", "t"}, {"ㄋ", "n"},
        {"ㄌ", "l"}, {"ㄍ", "g"}, {"ㄎ", "k"}, {"ㄏ", "h"}, {"ㄐ", "j"}, {"ㄑ", "q"}, {"ㄒ", "x"},
        {"ㄓ", "zh"}, {"ㄔ", "ch"}, {"ㄕ", "sh"}, {"ㄖ", "r"}, {"ㄗ", "z"}, {"ㄘ", "c"}, {"ㄙ", "s"},
    };
    for (const auto& [symbol, letters] : kLetters) {
        if (symbol == initial) return std::string(letters);
    }
    return {};
}

// The slots a syllable fills, in order: initial 0, medial 1, rime 2.
int last_slot(const ZhuyinSyllable& s) {
    return !s.rime.empty() ? 2 : !s.medial.empty() ? 1 : !s.initial.empty() ? 0 : -1;
}

const std::string& symbol_in(const ZhuyinSyllable& s, int slot) {
    return slot == 2 ? s.rime : slot == 1 ? s.medial : s.initial;
}

// Whether `next` (the key fed into `now`) only added symbols after those `now` has (a 26-key layout may
// turn ㄐ into ㄓ on the way: that is no new slot). A key for a filled or an earlier slot does not fit.
bool fits(const ZhuyinSyllable& now, const ZhuyinSyllable& next) {
    const std::string* before[] = {&now.initial, &now.medial, &now.rime};
    const std::string* after[] = {&next.initial, &next.medial, &next.rime};
    bool added = false;
    for (int slot = 0; slot < 3; ++slot) {
        if (before[slot]->empty() && !after[slot]->empty()) {
            if (slot <= last_slot(now)) return false;
            added = true;
        }
    }
    return added;
}

// What the composition shows for the syllable being typed (the pinyin layout's letters in symbols when
// they spell one syllable).
std::string typing_text(const ZhuyinSyllable& s) {
    if (!s.letters.empty()) {
        const std::string symbols = pinyin_to_zhuyin(s.letters);
        return symbols.empty() ? s.letters : symbols;
    }
    return s.symbols();
}

// The keys standing for the syllable being typed while nothing is finished (Context::zhuyin
// keys_are_typing): ' first, so they never equal a finished syllable's keys.
std::string typing_keys(const ZhuyinSyllable& s) {
    if (!s.letters.empty()) return "'" + s.letters;
    if (const auto pinyin = zhuyin_to_pinyin(s.symbols())) return "'" + *pinyin;
    if (!s.initial.empty()) return "'" + initial_letters(s.initial);
    if (const auto pinyin = zhuyin_to_pinyin(s.medial.empty() ? s.rime : s.medial)) return "'" + *pinyin;
    return "'a";
}

// The pinyin layout: `letters` as one or more syllables, longest first ("nihao" -> ni hao).
bool split_letters(std::string_view letters, std::vector<std::string>* out) {
    if (letters.empty()) return true;
    for (std::size_t length = std::min<std::size_t>(letters.size(), 6); length > 0; --length) {
        if (pinyin_to_zhuyin(letters.substr(0, length)).empty()) continue;
        out->emplace_back(letters.substr(0, length));
        if (split_letters(letters.substr(length), out)) return true;
        out->pop_back();
    }
    return false;
}

std::size_t keyed_syllables(std::string_view keys) {
    std::size_t count = 0;
    bool in_piece = false;
    for (char ch : keys) {
        if (ch != '\'' && !in_piece) ++count;
        in_piece = ch != '\'';
    }
    return count;
}

bool is_digit(char key) { return key >= '0' && key <= '9'; }

// ← → Home End while a word is marked.
void move_by_word(uint32_t vk, ZhuyinComposition& zhuyin) {
    zhuyin.by_word = true;
    const ZhuyinComposition::Piece* word = zhuyin_marked_word(zhuyin);
    if (vk == VK_HOME) {
        zhuyin_mark_after(zhuyin, 0);
    } else if (vk == VK_END || word == nullptr) {
        zhuyin_mark_after(zhuyin, zhuyin.syllables.size());
    } else if (vk == VK_RIGHT) {
        zhuyin_mark_after(zhuyin, zhuyin.caret);
    } else if (word->first > 0) {
        zhuyin.caret = word->first;
    }
}

// The first tone Space ended a syllable with is only preferred while tones are optional (owner 2026-12-18):
// kSpaceTone.
void mark_space_tone(ZhuyinComposition::Syllable& syllable, char key, bool tone_required) {
    if (key == ' ' && !tone_required && syllable.tone == 1) syllable.tone = kSpaceTone;
}

}  // namespace

const ZhuyinLayout* shipped_zhuyin_layout(const std::string& id) {
    static const std::vector<ZhuyinLayout> layouts = [] {
        std::vector<ZhuyinLayout> loaded;
        std::string error;
        if (!load_zhuyin_layouts(data_path("zhuyin_layouts.json"), &loaded, &error)) {
            log_problem("zhuyin", "the zhuyin layouts cannot be read: " + error);
        }
        return loaded;
    }();
    const ZhuyinLayout* layout = find_zhuyin_layout(layouts, id);
    return layout ? layout : find_zhuyin_layout(layouts, "dachen");
}

ZhuyinProcessor::ZhuyinProcessor(ZhuyinLayout layout, const ZhuyinSettings& settings)
    : layout_(std::move(layout)),
      tone_required_(settings.tone == "required"),
      initials_only_(settings.initials_only),
      space_commits_(settings.space == "commit"),
      esc_closes_only_(settings.esc == "close"),
      tab_breaks_(settings.tab_break),
      by_char_(settings.mode == "char") {}

ZhuyinSyllable ZhuyinProcessor::symbols_of(const std::string& keys) const {
    ZhuyinSyllable symbols;
    bool finished = false;
    for (const char key : keys) zhuyin_feed(layout_, key, symbols, &finished);
    return symbols;
}

void ZhuyinProcessor::set_typing(ZhuyinComposition& zhuyin, std::string keys) {
    zhuyin.typing_keys = std::move(keys);
    now_ = symbols_of(zhuyin.typing_keys);
    zhuyin.typing = typing_text(now_);
}

bool ZhuyinProcessor::replace_syllables(Context& context, std::size_t first,
                                        std::vector<ZhuyinComposition::Syllable> syllables) {
    ZhuyinComposition& zhuyin = context.zhuyin;
    const ZhuyinComposition before = zhuyin;
    std::string typing;
    if (syllables.back().tone == 0) {
        typing = std::move(syllables.back().keys);
        syllables.pop_back();
    }
    const auto at = zhuyin.syllables.begin();
    zhuyin.syllables.erase(at + static_cast<std::ptrdiff_t>(first), at + static_cast<std::ptrdiff_t>(zhuyin.caret));
    zhuyin.syllables.insert(zhuyin.syllables.begin() + static_cast<std::ptrdiff_t>(first), syllables.begin(), syllables.end());
    const std::size_t caret = first + syllables.size();
    for (auto& lock : zhuyin.locks) {
        if (lock.first >= zhuyin.caret) lock.first = lock.first - zhuyin.caret + caret;
    }
    for (std::size_t& cut : zhuyin.breaks) {
        if (cut > zhuyin.caret) cut = cut - zhuyin.caret + caret;
    }
    zhuyin.caret = caret;
    set_typing(zhuyin, std::move(typing));
    if (write_keys(context)) return true;
    zhuyin = before;
    set_typing(zhuyin, before.typing_keys);
    return false;
}

bool ZhuyinProcessor::accepts_code_key(const KeyEvent& event, const Context& context) const {
    const char key = plain_key_char(event);
    if (key == 0) return false;
    if (is_digit(key) && (context.zhuyin.window_open || context.is_composing())) return true;
    ZhuyinSyllable probe = symbols_of(context.zhuyin.typing_keys);
    bool finished = false;
    return zhuyin_feed(layout_, key, probe, &finished) || zhuyin_feed(layout_, key, probe = {}, &finished);
}

std::optional<ZhuyinComposition::Syllable> ZhuyinProcessor::finish(const ZhuyinSyllable& s) const {
    const std::string symbols = s.symbols();
    if (const auto pinyin = zhuyin_to_pinyin(symbols)) {
        return ZhuyinComposition::Syllable{symbols + std::string(zhuyin_tone_mark(s.tone)), *pinyin,
                                           static_cast<uint8_t>(s.tone), {}};
    }
    // ㄐ ㄊ -> 今天: an initial alone, any tone (not with tones required).
    if (initials_only_ && !tone_required_ && !s.initial.empty() && s.medial.empty() && s.rime.empty()) {
        return ZhuyinComposition::Syllable{s.initial, initial_letters(s.initial), 0, {}};
    }
    return std::nullopt;
}

bool ZhuyinProcessor::finish_letters(const ZhuyinSyllable& s,
                                     std::vector<ZhuyinComposition::Syllable>* out) const {
    std::vector<std::string> parts;
    if (s.letters.empty() || !split_letters(s.letters, &parts)) return false;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const std::string symbols = pinyin_to_zhuyin(parts[i]);
        const int tone = i + 1 == parts.size() ? s.tone : 0;
        out->push_back({symbols + std::string(zhuyin_tone_mark(tone)), zhuyin_to_pinyin(symbols).value_or(parts[i]),
                        static_cast<uint8_t>(tone), parts[i]});
    }
    return true;
}

bool ZhuyinProcessor::end_typing(ZhuyinComposition& zhuyin) {
    if (now_.empty()) return true;
    std::vector<ZhuyinComposition::Syllable> done;
    if (!now_.letters.empty()) {
        if (!finish_letters(now_, &done)) return false;
    } else if (const auto syllable = finish(now_)) {
        done.push_back(*syllable);
        done.back().keys = zhuyin.typing_keys;
    } else {
        return false;
    }
    zhuyin_insert(zhuyin, done);
    set_typing(zhuyin, {});
    return true;
}

bool ZhuyinProcessor::end_first_letters(ZhuyinComposition& zhuyin) {
    ZhuyinSyllable first = now_;
    std::vector<ZhuyinComposition::Syllable> done;
    do {
        if (first.letters.empty()) return false;
        first.letters.pop_back();
    } while (!finish_letters(first, &done));
    std::string rest = now_.letters.substr(first.letters.size());
    zhuyin_insert(zhuyin, done);
    set_typing(zhuyin, std::move(rest));
    return true;
}

bool ZhuyinProcessor::write_keys(Context& context) const {
    ZhuyinComposition& zhuyin = context.zhuyin;
    std::size_t confirmed = 0;  // syllables a confirmed part took
    for (const auto& segment : context.composition().converted_segments()) {
        confirmed += keyed_syllables(segment.raw_input);
    }
    std::string keys;
    for (std::size_t i = confirmed; i < zhuyin.syllables.size(); ++i) {
        if (!keys.empty()) keys += '\'';
        keys += zhuyin.syllables[i].pinyin;
    }
    zhuyin.keys_are_typing = keys.empty() && !now_.empty();
    if (zhuyin.keys_are_typing) keys = typing_keys(now_);
    if (keys.empty()) {
        if (context.composition().converted_segments().empty()) {
            context.reset();
            return true;
        }
        return context.set_preedit({});
    }
    if (!context.is_composing()) {
        const std::size_t size = keys.size();
        return context.start_composition(CompositionScheme::kPinyin, std::move(keys), size);
    }
    return context.set_preedit(std::move(keys));
}

ProcessResult ZhuyinProcessor::type_key(char key, Context& context) {
    ZhuyinComposition before = context.zhuyin;
    const ZhuyinSyllable now_before = now_;
    ZhuyinComposition& zhuyin = context.zhuyin;
    ZhuyinSyllable next = now_;
    bool finished = false;
    bool taken = zhuyin_feed(layout_, key, next, &finished);
    // A syllable not finished by a tone ends where the next key does not fit it (tones optional; 逐字式
    // ends a syllable only with a tone key or Space).
    const bool letters = layout_.kind == ZhuyinLayoutKind::kPinyin;
    const bool ends_here = !tone_required_ && !by_char_ && !now_.empty() &&
                           (letters ? !taken && key >= 'a' && key <= 'z' : taken && !finished && !fits(now_, next));
    if (ends_here && (end_typing(zhuyin) || (letters && end_first_letters(zhuyin)))) {
        zhuyin.ended = true;
        next = now_;
        taken = zhuyin_feed(layout_, key, next, &finished);
    }
    bool letters_done = false;  // the tone ended letters spelling syllables
    if (!taken && letters && !now_.letters.empty()) {
        // A tone after letters spelling several syllables (nihao3).
        ZhuyinSyllable toned = now_;
        bool unused = false;
        ZhuyinSyllable probe;
        probe.letters = "a";
        if (zhuyin_feed(layout_, key, probe, &unused) && unused) {
            toned.tone = probe.tone;
            std::vector<ZhuyinComposition::Syllable> done;
            if (finish_letters(toned, &done)) {
                mark_space_tone(done.back(), key, tone_required_);
                done.back().keys += key;
                zhuyin_insert(zhuyin, done);
                set_typing(zhuyin, {});
                taken = true;
                next = {};
                letters_done = true;
            } else {
                zhuyin.ended = true;
                zhuyin.loose_tone = key;
                return ProcessResult::ACCEPTED;  // no syllables: they stay as typed
            }
        }
    }
    if (!taken) {
        // Digits of a layout without them, while typing: nothing (they never pick with the window shut).
        return context.is_composing() && is_digit(key) ? ProcessResult::ACCEPTED : ProcessResult::REJECTED;
    }
    std::string typing_keys = letters_done ? std::string() : zhuyin.typing_keys + key;
    if (finished) {
        zhuyin.ended = true;
        auto done = finish(next);
        if (!done) {
            zhuyin.loose_tone = key;
            return ProcessResult::ACCEPTED;  // no syllable (ㄅㄩ): it stays as typed, Backspace mends it
        }
        mark_space_tone(*done, key, tone_required_);
        done->keys = std::exchange(typing_keys, {});
        zhuyin_insert(zhuyin, {*done});
    }
    zhuyin.ended |= letters_done;
    set_typing(zhuyin, std::move(typing_keys));
    zhuyin_close_window(zhuyin);
    if (!write_keys(context)) {  // too long
        context.zhuyin = std::move(before);
        now_ = now_before;
        return ProcessResult::ACCEPTED;
    }
    // 逐字式: the syllable just finished opens its window.
    if (by_char_ && (finished || letters_done)) zhuyin.window_open = context.is_composing() && !zhuyin.keys_are_typing;
    return ProcessResult::ACCEPTED;
}

ProcessResult ZhuyinProcessor::erase(Context& context) {
    ZhuyinComposition& zhuyin = context.zhuyin;
    if (!now_.empty()) {
        // The last letter, or every key of the last symbol: also one that it took the place of.
        std::string keys = zhuyin.typing_keys;
        if (!now_.letters.empty()) {
            keys.pop_back();
        } else {
            keys.clear();
            std::string typed;
            for (const char key : zhuyin.typing_keys) {
                const std::string before = symbol_in(symbols_of(typed), last_slot(now_));
                typed += key;
                if (symbol_in(symbols_of(typed), last_slot(now_)) == before) keys += key;
            }
        }
        set_typing(zhuyin, std::move(keys));
    } else if (zhuyin_active_count(zhuyin, context.composition()) == 0) {
        // A confirmed part comes back as keys (CompositionState::reopen_last_segment).
        context.edit_preedit(KeyEvent{VK_BACK});
        return ProcessResult::ACCEPTED;
    } else if (zhuyin.caret == 0 || !zhuyin_erase(zhuyin, zhuyin.caret - 1)) {
        return ProcessResult::ACCEPTED;  // nothing before the caret
    }
    zhuyin_close_window(zhuyin);
    write_keys(context);
    return ProcessResult::ACCEPTED;
}

ProcessResult ZhuyinProcessor::commit_sentence(Context& context, const std::string& suffix) const {
    const int index = suffix.empty() ? zhuyin_shown_candidate(context) : -1;
    if (index >= 0) {
        context.request_candidate_selection(index);
        return ProcessResult::CANDIDATE_SELECTED;
    }
    context.commit_zhuyin();
    context.committed_text += suffix;
    context.set_commit_source(CommitSource::kRawCodePretransformed);
    return ProcessResult::COMMITTED;
}

void ZhuyinProcessor::open_window(Context& context) {
    end_typing(context.zhuyin);
    write_keys(context);
    zhuyin_close_window(context.zhuyin);  // the engine lists the words at the caret afresh
    context.zhuyin.window_open = context.is_composing() && !context.zhuyin.keys_are_typing;
}

std::optional<ProcessResult> ZhuyinProcessor::pick_key(const KeyEvent& event, Context& context) {
    ZhuyinComposition& zhuyin = context.zhuyin;
    const int count = context.selectable_candidate_count();
    const auto pick = [&](int index) {
        if (index >= 0 && index < count) zhuyin_pick(zhuyin, zhuyin.pick_first + static_cast<std::size_t>(index));
        return ProcessResult::ACCEPTED;
    };
    const auto next_page = [&] {
        const auto next = zhuyin.pick_first + static_cast<std::size_t>(count);
        if (count <= 0 || next >= zhuyin.picks.size()) return;
        zhuyin.pick_history.push_back(zhuyin.pick_first);
        zhuyin.pick_first = next;
    };
    const auto previous_page = [&] {
        if (zhuyin.pick_history.empty()) return;
        zhuyin.pick_first = zhuyin.pick_history.back();
        zhuyin.pick_history.pop_back();
    };
    const char key = plain_key_char(event);
    if (is_digit(key)) return key == '0' ? ProcessResult::ACCEPTED : pick(key - '1');  // 1-9; 0 never
    switch (event.keycode) {
    case VK_RETURN:
        return pick(std::max(context.highlighted(), 0));
    case VK_SPACE:
    case VK_NEXT:
        next_page();
        return ProcessResult::ACCEPTED;
    case VK_PRIOR:
        previous_page();
        return ProcessResult::ACCEPTED;
    case VK_DOWN:
        if (context.highlighted() + 1 < count) {
            context.move_to_next_candidate();
        } else {
            next_page();
        }
        return ProcessResult::ACCEPTED;
    case VK_UP:
        if (context.highlighted() > 0) {
            context.move_to_previous_candidate();
        } else {
            previous_page();
        }
        return ProcessResult::ACCEPTED;
    default:
        break;
    }
    if (is_cycle_key(event)) {
        context.cycle_highlight(event.is_shift());
        return ProcessResult::ACCEPTED;
    }
    return std::nullopt;
}

ProcessResult ZhuyinProcessor::edit_key(uint32_t vk, Context& context) {
    ZhuyinComposition& zhuyin = context.zhuyin;
    if (by_char_) return ProcessResult::ACCEPTED;  // 逐字式 has one syllable: nothing to move to
    if (!end_typing(zhuyin)) return ProcessResult::ACCEPTED;  // a syllable that reads as none: mend it first
    const std::size_t size = zhuyin.syllables.size();
    switch (vk) {
    case VK_LEFT:
        if (zhuyin.caret > 0) --zhuyin.caret;
        break;
    case VK_RIGHT:
        if (zhuyin.caret < size) ++zhuyin.caret;
        break;
    case VK_HOME:
        zhuyin.caret = 0;
        break;
    case VK_END:
        zhuyin.caret = size;
        break;
    case VK_DELETE:
        zhuyin_erase(zhuyin, zhuyin.caret);
        break;
    case VK_TAB:
        zhuyin_toggle_break(zhuyin);
        break;
    case VK_UP:
        zhuyin.by_word = true;
        break;
    default:
        break;
    }
    zhuyin_close_window(zhuyin);
    write_keys(context);
    return ProcessResult::ACCEPTED;
}

ProcessResult ZhuyinProcessor::process_key(const KeyEvent& event, Context& context) {
    if (event.is_key_up || event.is_ctrl() || event.is_alt()) return ProcessResult::REJECTED;
    ZhuyinComposition& zhuyin = context.zhuyin;
    // A composition ended (or another kind began) elsewhere: nothing typed is left.
    if (!context.is_composing() || context.composition_scheme() != CompositionScheme::kPinyin) zhuyin = {};
    now_ = symbols_of(zhuyin.typing_keys);
    zhuyin.ended = false;
    zhuyin.loose_tone.clear();
    zhuyin.by_char = by_char_;
    zhuyin.caret = std::min(zhuyin.caret, zhuyin.syllables.size());
    const bool by_word = std::exchange(zhuyin.by_word, false);  // its own keys put it back
    const bool composing = context.is_composing();
    const uint32_t vk = event.keycode;
    const char key = plain_key_char(event);

    if (vk == VK_ESCAPE) {
        if (!composing) return ProcessResult::REJECTED;
        if (zhuyin.window_open) {
            zhuyin_close_window(zhuyin);  // the first Esc closes the window
            zhuyin.by_word = by_word;
        } else if (by_word) {
            // Back to ordinary typing: nothing is lost.
        } else if (!esc_closes_only_) {
            context.reset();
        } else if (!now_.empty()) {
            set_typing(zhuyin, {});
            write_keys(context);
        }
        return ProcessResult::ACCEPTED;
    }

    // Shift+letter while typing: the sentence, then the capital letter (as Microsoft's).
    if (composing && event.is_shift() && vk >= 'A' && vk <= 'Z') {
        return commit_sentence(context, std::string(1, static_cast<char>(vk)));
    }

    if (zhuyin.window_open && !zhuyin.picks.empty()) {
        zhuyin.by_word = by_word;
        if (const auto picked = pick_key(event, context)) return *picked;
        zhuyin.by_word = false;
        zhuyin_close_window(zhuyin);  // any other key: typing goes on
    }
    if (zhuyin.window_open) {
        const int selectable = context.selectable_candidate_count();
        if (is_digit(key)) {  // 1-9 pick; 0 never does
            const int index = key - '1';
            if (key != '0' && index < selectable) {
                zhuyin.window_open = false;
                context.request_candidate_selection(index);
                return ProcessResult::CANDIDATE_SELECTED;
            }
            return ProcessResult::ACCEPTED;
        }
        switch (vk) {
        case VK_SPACE:
        case VK_NEXT:
            context.request_next_page();
            return ProcessResult::ACCEPTED;
        case VK_PRIOR:
            context.request_previous_page();
            return ProcessResult::ACCEPTED;
        case VK_DOWN:
            context.move_to_next_candidate();
            return ProcessResult::ACCEPTED;
        case VK_UP:
            context.move_to_previous_candidate();
            return ProcessResult::ACCEPTED;
        case VK_RETURN:
            if (selectable > 0) {
                zhuyin.window_open = false;
                context.request_candidate_selection(std::clamp(context.highlighted(), 0, selectable - 1));
                return ProcessResult::CANDIDATE_SELECTED;
            }
            break;
        default:
            if (is_cycle_key(event)) {
                context.cycle_highlight(event.is_shift());
                return ProcessResult::ACCEPTED;
            }
            break;
        }
        zhuyin_close_window(zhuyin);  // any other key: typing goes on
    }

    if (key != 0) {
        const ProcessResult typed = type_key(key, context);
        if (typed != ProcessResult::REJECTED) return typed;
    }
    if (!composing) return ProcessResult::REJECTED;

    switch (vk) {
    case VK_SPACE:
        if (!now_.empty()) return type_key(' ', context);  // the first tone: never commits or picks
        if (space_commits_) return commit_sentence(context, {});
        zhuyin.by_word = by_word;
        open_window(context);
        return ProcessResult::ACCEPTED;
    case VK_RETURN:
        return commit_sentence(context, {});
    case VK_BACK:
        return erase(context);
    case VK_DOWN:
    case VK_NEXT:
        zhuyin.by_word = by_word;
        open_window(context);
        return ProcessResult::ACCEPTED;
    case VK_PRIOR:
        return ProcessResult::ACCEPTED;
    case VK_LEFT:
    case VK_RIGHT:
    case VK_HOME:
    case VK_END:
        if (by_word) {
            move_by_word(vk, zhuyin);
            return ProcessResult::ACCEPTED;
        }
        return edit_key(vk, context);
    case VK_UP:
    case VK_DELETE:
        return edit_key(vk, context);
    case VK_TAB:
        if (tab_breaks_ && !event.is_shift()) return edit_key(vk, context);
        break;
    default:
        break;
    }
    if (is_cycle_key(event)) {
        if (context.candidate_count() > 0) context.cycle_highlight(event.is_shift());
        return ProcessResult::ACCEPTED;
    }
    return ProcessResult::REJECTED;
}

}  // namespace cxxime
