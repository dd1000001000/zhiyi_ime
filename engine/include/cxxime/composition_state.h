// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_COMPOSITION_STATE_H_
#define CXXIME_COMPOSITION_STATE_H_

#include <bitset>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <cxxime/candidate_selection.h>
#include <cxxime/input_limits.h>
#include <cxxime/word_gap.h>

namespace cxxime {

// Issue #145. The lookup reads lowercase letters after an aux key. Keep their actual case
// alongside the code, one bit per ASCII byte. Ordinary uppercase input needs no bit.
using TypedCapitals = std::bitset<kMaxInputCodeLength>;

// Issue #96: an aux code typed inside the input, a mark. It belongs to the syllable that ends `at` bytes
// into the input and separates it from the next one, as an apostrophe does. Never part of the input.
struct AuxMark {
    std::size_t at = 0;
    std::string code;            // a-z, at least one letter
    char lead = '`';             // the lead key typed before the letters, or the gather key after them
    bool gathered = false;       // the letters came first, then the gather key ("js/")
    char closed_by_key = 0;      // the actual lead or gather key that ended the code, if any
    // Set when the code corrects a character typed before (enter_aux_at): empty while any character with the
    // code may stand there, then the character that was there when the pinyin changed. It stays that one.
    std::optional<std::string> corrected;
    TypedCapitals capitals;

    // The keys as typed.
    std::string text() const;
};

struct ConvertedSegment {
    std::string text;
    std::string raw_input;
    std::vector<AuxMark> aux_marks;  // of raw_input (`at` up to its size), for reopen_last_segment
    std::vector<CandidateCanonicalVariant> variants;
    std::size_t primary_variant = 0;
    bool english_start = false;  // the candidate's TextSelectionAction::english_start / _end
    bool english_end = false;
    // Issue #96, with Tab locking or word editing only (release_last_character): the byte of raw_input each character's
    // syllable ends at; empty when not known.
    std::vector<std::uint16_t> typed_ends;
    bool from_word_editing = false;  // CompositionState::set_converted
    TypedCapitals capitals;  // of raw_input
    std::vector<Candidate> wubi_picks;  // explicitly changed groups, learned only on final commit
};

// Issue #96: a character of the sentence shown.
struct KeptCharacter {
    std::size_t at = 0;  // where its syllable ends in the input, before an apostrophe
    std::string text;
};

// Issue #96, the lead key with the cursor in the pinyin: the code is of the character there, whose syllable
// ends `at` bytes into the input. Kept until anything but the code changes or the cursor moves, so that
// Backspace through the code brings back what was there.
struct AuxCorrection {
    std::size_t at = 0;
    std::size_t cursor = 0;          // before the lead key
    std::optional<AuxMark> replaced;  // the code the character had
    std::vector<KeptCharacter> kept;  // ActiveSegment::kept before
};

struct ActiveSegment {
    CompositionScheme scheme = CompositionScheme::kPinyin;
    std::string input;
    std::size_t cursor = 0;
    // F1 aux state (aux_code.h): the lead key was typed after the pinyin (`aux_lead`, ` or /) and
    // `aux` holds the letters after it (a-z). Never part of `input`: the syllables, the consumed
    // bytes and what is learned see the pinyin alone. The code always follows the whole input; while
    // letters join it (aux_open) the cursor is at the end. (A code typed inside the input: correcting().)
    bool aux_active = false;
    char aux_lead = 0;
    std::string aux;
    // Issue #93: the aux state came from the gather key (gather_aux): `aux_lead` is that key, typed
    // after the letters (the suffix is "jz/"), and leaving the state puts the letters back.
    bool aux_gathered = false;
    // Issue #97: the gather key was pressed with no aux code to gather, for the user's phrase with
    // these letters and the key ("jmzz/", custom_phrases.h): gathered, `aux` empty.
    bool phrase_gathered() const { return aux_active && aux_gathered && aux.empty(); }
    // Issue #96: the code has ended (the lead key again, or the cursor moved away): the next letter is
    // pinyin. Keep the closing key when one was typed (it may differ from the lead).
    bool aux_closed = false;
    char aux_closed_by_key = 0;
    std::optional<std::string> aux_corrected;  // AuxMark::corrected
    // Issue #96: the codes inside the input, by rising `at`, one a position, 0 < at < input.size(): a
    // code at the end is always the aux state above.
    std::vector<AuxMark> aux_marks;
    // The code being typed or just typed for the character at the cursor: the mark at correction->at, or the
    // aux state when that is the input's end. mark_open: letters join that mark, which may have none yet, and
    // the cursor is at it; once the code has ended the cursor is at the input's end.
    std::optional<AuxCorrection> correction;
    bool mark_open = false;
    // The other characters of the sentence last corrected, by rising `at`: they stay as they were until the
    // pinyin changes (user 2026-12-22: then only the corrected characters stay, AuxMark::corrected). Without
    // any code there are none.
    std::vector<KeptCharacter> kept;

    TypedCapitals capitals;      // of input
    TypedCapitals aux_capitals;  // of aux

    // Letters typed join the code at the end.
    bool aux_open() const { return aux_active && !aux_closed && !aux_gathered; }
    // Letters typed join a code inside the input.
    bool correcting() const { return mark_open; }
    // The code letters typed join: the one inside the input, else the aux state's.
    const std::string& code_typed() const { return mark_open ? mark_at(correction->at)->code : aux; }
    // Any aux code, at the end or inside.
    bool has_codes() const { return aux_active || !aux_marks.empty(); }
    const AuxMark* mark_at(std::size_t at) const;
    AuxMark* mark_at(std::size_t at);
    // Where the last mark is; 0 without one.
    std::size_t last_mark() const { return aux_marks.empty() ? 0 : aux_marks.back().at; }
    // The aux state as a mark at the input's end; only while it is on.
    AuxMark trailing_mark() const;
    // The input with every code where it was typed ("zhen`jsxian`mr").
    std::string typed_text() const;
    // Where the input's byte `at` is in typed_text(), after a mark there.
    std::size_t typed_offset(std::size_t at) const;
    // What follows the first `consumed` bytes, with its codes.
    ActiveSegment after(std::size_t consumed) const;
    // The code typed inside the input ends, if one is open; without letters it goes, and the one it replaced
    // is back. The cursor stays. False when none was open.
    bool end_correction();
    // `mark` at its place, for the one there if any; at the input's end it is the aux state, ended.
    void put_mark(AuxMark mark);
};

class CompositionState {
public:
    const std::vector<ConvertedSegment>& converted_segments() const { return converted_segments_; }
    const ActiveSegment& active() const { return active_; }
    uint64_t revision() const { return revision_; }

    bool is_composing() const;
    // Part of the input is converted already (a candidate for its beginning was picked).
    bool has_converted_segments() const { return !converted_segments_.empty(); }
    // Issue #103: the segments of a sentence changed by word editing, in place of everything typed. False (nothing
    // changes) without room.
    bool set_converted(std::vector<ConvertedSegment> segments);
    bool from_word_editing() const { return has_converted_segments() && converted_segments_.front().from_word_editing; }
    // The keys of the segments and of the input, with the marks' (not the aux state's: aux_suffix).
    std::size_t raw_input_size() const;
    // The three that replace the input or its meaning (set_scheme, set_active_input,
    // replace_active_input) drop every aux code.
    bool set_scheme(CompositionScheme scheme);
    bool set_active_input(std::string input, std::size_t cursor);
    // The active input as saved before (Context's composition origin), its codes with it.
    bool restore_active(ActiveSegment active);
    // Only the first `size` bytes of the input stay, with the marks in them; the aux state goes. A mark at
    // `size` becomes the aux state.
    void truncate_input(std::size_t size);
    // A mark goes with the letters before it: a letter typed right after one follows it. A letter at the
    // end after an aux code turns the code into a mark.
    bool insert(char ch, bool upper = false);
    // Backspace: right after a code its last key goes (erase_aux; the same for a mark), else a letter.
    bool erase_before_cursor();
    // Delete: the letter at the cursor; at the end the aux state goes.
    bool erase_at_cursor();
    bool move_cursor_left();
    bool move_cursor_right();
    bool move_cursor_home();
    bool move_cursor_end();
    // Ctrl+Left / Ctrl+Right: to the byte `at` of the input.
    void move_cursor_to(std::size_t at);
    // `typed_ends`: ConvertedSegment::typed_ends, dropped when they are not one a character.
    bool confirm_prefix(const TextSelectionAction& action, std::vector<std::uint16_t> typed_ends = {});
    // Issue #96, Tab with tab_key "lock": as confirm_prefix, also for the whole input, wherever the cursor is
    // in it; the active input is then empty.
    bool lock(const TextSelectionAction& action, std::vector<std::uint16_t> typed_ends);
    // Tab again: the last converted character is its keys (and codes) again, before the active input, the
    // cursor at the end. What is left of its segment teaches nothing: the word picked was another.
    // False without a segment or its typed_ends.
    bool release_last_character();
    // The active input is what release_last_character left, untouched, and it can release one more.
    bool released() const;
    bool replace_active_input(const ReplaceActiveInputAction& action);
    bool reopen_last_segment();
    // engine.auto_space (word_gap.h): the converted segments' text joined by `spacing` (from its `left`
    // on, as a commit joins them). The preedit passes no `left`: the caret's character is not shown.
    std::string converted_text(const WordSpacing& spacing) const;
    // The text committed: the segments, then the candidate or the input as typed, spaced by `spacing`
    // (its `left`, the character before the caret, may put a space first). Keys committed as typed take
    // no part in the rule, unless the input is inline ASCII (Shift+letters: an English word).
    // The text room (256 bytes) keeps one byte for a space before each segment and one before what
    // follows them, so what got in always fits on the way out.
    bool finalize_candidate(const TextSelectionAction& action, std::string& output,
                            const WordSpacing& spacing = {});
    bool finalize_raw(std::string& output, const WordSpacing& spacing = {});
    // The bytes the text takes when committed as typed: the segments with their room for spaces,
    // the input and its aux codes.
    std::size_t text_size() const;
    void cancel();

    // F1 aux state. The lead key and the letters count against both input limits (64 bytes of code,
    // 256 of text), so they always fit when they turn into text (aux_to_text, finalize_raw).
    // enter_aux: from a non-empty input (the cursor goes to the end); false when it is on already or
    // there is no room. append_aux: a letter a-z while there are fewer than `max_letters`.
    bool enter_aux(char lead);
    bool append_aux(char letter, std::size_t max_letters, bool upper = false);
    // Issue #96: the lead key with the cursor in the pinyin. The letters are the code of the character whose
    // syllable ends at the byte `at`, for the one it has (AuxMark::at, or the aux state's); at the input's end
    // they are the aux state's. append_aux, close_aux and Backspace then work on it: with `max_letters` it
    // ends. `kept`: the other characters of the sentence shown (ActiveSegment::kept). False without room.
    bool enter_aux_at(char lead, std::size_t at, std::vector<KeptCharacter> kept = {});
    // The characters on screen at the codes that correct one (KeptCharacter::at is AuxMark::at), told before a
    // key or a choice: if it changes the pinyin or converts a part, they are the ones that stay.
    void note_corrected(std::vector<KeptCharacter> shown) { shown_corrected_ = std::move(shown); }
    // Issue #93, the gather key `key` (shuangpin): the last `letters` letters of the input (a-z, with
    // at least one key before them) become the aux code; false otherwise or when it is on already.
    // 0 letters: the key alone (ActiveSegment::phrase_gathered).
    bool gather_aux(char key, std::size_t letters);
    // Issue #96: the code ends; the next letter is pinyin. `by_key`: with the lead or gather key. A code
    // without letters just goes. False when there was none to end.
    bool close_aux(bool by_key, char closing_key = 0);
    // Backspace: the lead key that ended the code, else the last letter (which opens it again), else the
    // lead key (the aux state ends); a gathered state ends at once, its letters back in the input. False
    // when it is off.
    bool erase_aux();
    // Ends the aux state, dropping the lead key and letters (gathered: the letters go back into the
    // input); false (nothing changes) when it is off.
    bool clear_aux();
    // Every code: the aux state (as clear_aux) and the marks. The pinyin stays.
    void clear_codes();
    // The lead key and the letters ("`gc"; gathered: the letters, then the key, "gc/"), empty when off.
    std::string aux_suffix() const;
    // No aux code, or the codes' keys fit into the input as text.
    bool aux_fits_as_text() const;
    // Writes the codes (the marks and the aux state) into the input as typed; they are codes no more (the
    // way to inline ASCII). False without one or (never with the checks above) when there is no room.
    bool aux_to_text();

private:
    void convert(const TextSelectionAction& action, std::vector<std::uint16_t> typed_ends, ActiveSegment rest);
    // Whether the segments, one more for `action` and `rest` fit into the text room.
    bool fits_converted(const TextSelectionAction& action, const ActiveSegment& rest) const;
    // The pinyin is about to change: the corrected characters are the ones on screen from now on.
    void fix_corrected();
    // The input changed: a correction is over, and of the kept characters those that end in the first
    // `unchanged` bytes stay. While the correction's own code changes only the revision does.
    void touch(std::size_t unchanged = 0);
    void touch_code() { ++revision_; }
    // Before the cursor moves: a code being typed ends. False when there was none.
    bool leave_code();
    // Backspace in a correction: the code's last key, or the lead key and with it the correction.
    void erase_correction();
    // The aux state goes with its lead key; what a correction replaced is back.
    bool drop_aux();
    // Room for `extra` bytes more as typed, in both input limits.
    bool has_room(std::size_t extra) const;
    // The keys of the converted segments, with their marks'.
    std::size_t segments_input_size() const;
    // The aux state off, its letters gone.
    void reset_aux();
    // The aux state becomes a mark: a letter is about to follow it.
    void aux_to_mark();
    // After letters are deleted: a code without a letter of its own before it goes, and a mark left at the
    // end becomes the aux state (ended).
    void settle_marks();
    // The segments joined by `spacing`, from its left side on.
    SpacedText segments_text(const WordSpacing& spacing) const;

    std::vector<ConvertedSegment> converted_segments_;
    ActiveSegment active_;
    std::vector<KeptCharacter> shown_corrected_;  // note_corrected
    uint64_t revision_ = 0;
    uint64_t released_revision_ = 0;  // released()
};

} // namespace cxxime

#endif // CXXIME_COMPOSITION_STATE_H_
