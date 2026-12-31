// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
//
// Issue #62 Z4: zhuyin (注音) input (dev/design/issue62/settings/ZHUYIN_JYUTPING_DESIGN.zh-CN.md §1-§6).
//
// Zhuyin is a front end of Traditional full pinyin. The processor (engine/src/zhuyin_processor.h) turns
// the keys into Zhuyin symbols by the layout (data/zhuyin_layouts.json) and writes each finished syllable
// into the composition as pinyin, one ' between syllables ("jin'tian"); the pinyin translator, the
// Traditional dictionary and the page frame read it as they read full pinyin. What the composition shows
// and the tones typed are kept here, beside the keys.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <cxxime/candidate_selection.h>

namespace cxxime {

class Context;
class CompositionState;
struct CandidateEntry;
struct CompositionPresentation;
struct TranslationResult;

// Issue #62 (owner 2026-12-18): the first tone a Space ended a syllable with, tones optional. It is
// preferred, not required: candidates that do not take it move down (zhuyin.space_tone_demote).
inline constexpr uint8_t kSpaceTone = 6;

// The zhuyin state of a composition (Context::zhuyin). Cleared with the composition (Context::reset; the
// processor also clears it when a key finds nothing composed).
struct ZhuyinComposition {
    struct Syllable {
        std::string shown;   // symbols and tone mark ("ㄏㄠˇ"; an initial typed alone: "ㄐ")
        std::string pinyin;  // the keys written for it: toneless pinyin, ü as v ("hao"; alone: "j")
        uint8_t tone = 0;    // 1-5, 0 = none typed (or an initial alone), kSpaceTone = 1 from Space
        std::string keys;    // as typed, the tone's too; the candidate search reads them. "" when not known
    };
    // Z5: a run of syllables and its text: a word the user picked (locks), a part of the sentence
    // (sentence), or a word the window offers (picks).
    struct Piece {
        std::size_t first = 0;  // index into `syllables`
        std::size_t count = 0;
        std::string text;
        TextSelectionAction selection;  // of a word the window offers: what picking it teaches
        bool raw_input = false;         // #145: keep the typed keys of each syllable together when editing
    };
    // Every syllable finished since the composition began, in order: a confirmed part's first, then the
    // active input's (its last zhuyin_active_count).
    std::vector<Syllable> syllables;
    std::string typing;          // the syllable being typed, as shown; "" when none (not in the keys)
    std::string typing_keys;     // its keys
    // The last key ended a syllable, or was a tone (`loose_tone`) that the symbols before it do not take: the candidate
    // search may read the keys as other syllables (Engine::recut_zhuyin).
    bool ended = false;
    std::string loose_tone;
    bool keys_are_typing = false;  // the keys only stand for `typing` (nothing finished to read yet)
    bool window_open = false;      // the candidate window: Down or the second Space opens it
    bool by_char = false;          // Z6 逐字式 (zhuyin.mode = char): one syllable, its window opens by itself

    // Z5 (ZHUYIN_JYUTPING_DESIGN §5): the caret between syllables (how many are before it; typing goes
    // in there), the words picked with Down (kept when the sentence is composed again; sorted, never
    // overlapping) and Tab's breaks (a syllable index the sentence is cut before).
    std::size_t caret = 0;
    std::vector<Piece> locks;
    std::vector<std::size_t> breaks;
    // The sentence the engine composed for `syllables` (Engine::refresh_zhuyin): pieces in order,
    // covering them all; empty until composed. `sentence_key` is what it was composed from.
    std::vector<Piece> sentence;
    std::string sentence_key;
    // The open window's words at the caret (zhuyin.select_from), all pages; the window shows them from
    // `pick_first` on. Empty: the engine lists them when the window opens.
    std::vector<Piece> picks;
    std::size_t pick_first = 0;
    std::vector<std::size_t> pick_history;  // starts of earlier pages, each as wide as the window allowed

    // Issue #103: Up marks a word and ← → go by word; the marked one ends at the caret. `words`: the sentence cut into
    // words (Engine::cut_zhuyin_words), empty without it. `word_ends`: the ends of words picked in part, where no word
    // goes over until what was left of them is picked.
    bool by_word = false;
    std::vector<Piece> words;
    std::vector<std::size_t> word_ends;

    // 整句式: the sentence shown is not simply the first candidate.
    bool edited() const { return !by_char && (by_word || window_open || !locks.empty() || !breaks.empty()); }
    bool empty() const { return syllables.empty() && typing.empty(); }
};

// Z5 edits of the syllables; locks and breaks follow the syllables they belong to.
// Inserts finished syllables at the caret (a word picked around it is let go) and moves the caret past
// them.
void zhuyin_insert(ZhuyinComposition& zhuyin, const std::vector<ZhuyinComposition::Syllable>& added);
// Takes away the syllable at `index` (Backspace before the caret, Delete after it); a word picked over
// it is let go. False when there is none.
bool zhuyin_erase(ZhuyinComposition& zhuyin, std::size_t index);
// Fixes picks[index] as a word (a word picked over the same syllables is let go; a break inside goes) and
// closes the window; going by word, what is left of the marked word or the next one is marked. False (nothing
// changes) when there is no such pick.
bool zhuyin_pick(ZhuyinComposition& zhuyin, std::size_t index);
// Append the marked word's keys (or the first choice's) to page one, or start page two if it is full.
void zhuyin_add_raw_pick(ZhuyinComposition& zhuyin, std::vector<CandidateEntry>& entries, int page_size);
void zhuyin_close_window(ZhuyinComposition& zhuyin);
// The word marked; null when not going by word.
const ZhuyinComposition::Piece* zhuyin_marked_word(const ZhuyinComposition& zhuyin);
// Marks the word after the syllables [0, end); when there is none, ordinary typing goes on behind the sentence.
void zhuyin_mark_after(ZhuyinComposition& zhuyin, std::size_t end);
// Tab (zhuyin.tab_break): a break at the caret, or none when there is one already; a word picked over
// the caret is let go. False at either end of the syllables.
bool zhuyin_toggle_break(ZhuyinComposition& zhuyin);
// The runs the sentence is composed in: the words picked, and between them and the breaks the free
// runs (Piece::text empty).
std::vector<ZhuyinComposition::Piece> zhuyin_runs(const ZhuyinComposition& zhuyin);
// What each syllable shows: its characters of the sentence, or its symbols when it has none yet (逐字式
// always). A piece whose text is not one character a syllable shows on its first syllable.
std::vector<std::string> zhuyin_cells(const ZhuyinComposition& zhuyin);
// The keys of syllables [first, first + count): their pinyin, one ' between them ("jin'tian").
std::string zhuyin_keys(const ZhuyinComposition& zhuyin, std::size_t first, std::size_t count);

// The keys typed for them, by syllable; empty when they are not known of all.
std::vector<std::string> zhuyin_typed(const ZhuyinComposition& zhuyin, std::size_t first, std::size_t count);
// Joined exactly as typed, including tone keys (even Space), without the pinyin separators.
std::string zhuyin_raw_keys(const ZhuyinComposition& zhuyin, std::size_t first, std::size_t count);

// How many syllables of the composition's active input are zhuyin syllables (its pieces between ');
// 0 when the keys only stand for the syllable being typed, or do not match the state.
std::size_t zhuyin_active_count(const ZhuyinComposition& zhuyin, const CompositionState& state);

// The tones of the active input's syllables, in order (0 = no tone); empty when none was typed.
std::vector<uint8_t> zhuyin_active_tones(const ZhuyinComposition& zhuyin, const CompositionState& state);

// Issue #62 M: what the model's word choice reads of syllables [first, first + count): their symbols with the
// tone marks, joined by spaces ("ㄋㄧˇ ㄏㄠˇ", the model card's typed text); zhuyin_active_text for the active input's
// (zhuyin_active_count; "" when none).
std::string zhuyin_model_text(const ZhuyinComposition& zhuyin, std::size_t first, std::size_t count);
std::string zhuyin_active_text(const ZhuyinComposition& zhuyin, const CompositionState& state);

// The text the composition shows after its confirmed part: the sentence (zhuyin_cells), the syllable
// being typed at the caret ("今天ㄊㄧ"); while the window lists words, the highlighted one in the place it
// would take. *caret_bytes: where the caret is (after the syllable being typed); *focus_start /
// *focus_end: the bytes of the highlighted word, else of the marked one (equal when none). Any of them may be null.
std::string zhuyin_shown_text(const Context& context, std::size_t* caret_bytes = nullptr,
                              std::size_t* focus_start = nullptr, std::size_t* focus_end = nullptr);

// The candidate on the page that is all the composition shows: 逐字式's highlighted character, or the whole
// input's first one while nothing is picked or cut. -1 when there is none.
int zhuyin_shown_candidate(const Context& context);

// What a zhuyin composition shows: its confirmed part, then zhuyin_shown_text, with its caret and the
// highlighted or marked word the focus (as show_table_key_names does for a table's key
// names). Nothing changes when the context holds no zhuyin syllables.
void show_zhuyin(CompositionPresentation& presentation, const Context& context);

// The tones a character can take with a reading (Z2's zhuyin tone table, data/zhuyin-tones.bin from
// libchewing-data tsi.csv; the format is data/tools/build_zhuyin_tones.py's: toneless syllables with ü as
// v, tones 1-5, 5 = 輕聲). Without the file nothing is filtered.
class ZhuyinTones {
public:
    // nullptr when the file cannot be read or holds no entry.
    static std::shared_ptr<const ZhuyinTones> load(const std::string& path);
    static std::shared_ptr<const ZhuyinTones> parse(std::string_view data);  // the file's bytes
    // The table the server opened with the Traditional dictionary (manifest role zhuyin_tones); null
    // when there is none. Read once per translation.
    static std::shared_ptr<const ZhuyinTones> shared();
    static void set_shared(std::shared_ptr<const ZhuyinTones> tones);

    // Bit (tone - 1) for each tone `character` takes with `pinyin`; 0 when the table does not know it.
    uint8_t tones(std::string_view character, std::string_view pinyin) const;
    std::size_t size() const { return tones_.size(); }

private:
    std::unordered_map<std::string, uint8_t> tones_;  // "字\thao" -> bits
};

// Drops the candidates whose characters do not take the tones typed (`tones`, one per syllable of the
// active input `input`, 0 = any). A candidate is kept when its length is not one character a syllable or
// the table does not know its characters. When no candidate the table knows takes them and `relax`
// (zhuyin.tone_relax), nothing is dropped (ZHUYIN_JYUTPING_DESIGN §3). Space's first tone (kSpaceTone,
// owner 2026-12-18) drops nothing: a candidate that does not take it moves `space_tone_demote` places
// down (zhuyin.space_tone_demote; 0 = not at all).
void filter_zhuyin_tones(TranslationResult& result, const std::string& input, const std::vector<uint8_t>& tones,
                         const ZhuyinTones& table, bool relax, int space_tone_demote = 0);
// Issue #119: whether a word that goes on past the input takes every tone typed, Space's first tone too. A
// syllable with its tone is finished (ㄐㄧˋ is not jin), and a character the table does not know takes any.
bool takes_zhuyin_tones(std::string_view text, std::string_view syllables, const std::string& input,
                        const std::vector<uint8_t>& tones, const ZhuyinTones& table);

}  // namespace cxxime
