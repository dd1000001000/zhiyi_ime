// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_COMPOSITION_STATE_H_
#define CXXIME_COMPOSITION_STATE_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <cxxime/candidate_selection.h>
#include <cxxime/word_gap.h>

namespace cxxime {

// Issue #96: an aux code typed inside the input, a mark. It belongs to the syllable that ends `at` bytes
// into the input and separates it from the next one, as an apostrophe does. Never part of the input.
struct AuxMark {
    std::size_t at = 0;
    std::string code;            // a-z, at least one letter
    char lead = '`';             // the lead key typed before the letters, or the gather key after them
    bool gathered = false;       // the letters came first, then the gather key ("js/")
    bool closed_by_key = false;  // ended with the lead key typed again ("`j`")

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
};

struct ActiveSegment {
    CompositionScheme scheme = CompositionScheme::kPinyin;
    std::string input;
    std::size_t cursor = 0;
    // F1 aux state (aux_code.h): the lead key was typed after the pinyin (`aux_lead`, ` or /) and
    // `aux` holds the letters after it (a-z). Never part of `input`: the syllables, the consumed
    // bytes and what is learned see the pinyin alone. The code always follows the whole input; while
    // letters join it (aux_open) the cursor is at the end.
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
    // pinyin. aux_closed_by_key: by the lead key, which then shows and is committed as typed.
    bool aux_closed = false;
    bool aux_closed_by_key = false;
    // Issue #96: the codes inside the input, by rising `at`, one a position, 0 < at < input.size(): a
    // code at the end is always the aux state above.
    std::vector<AuxMark> aux_marks;

    // Letters typed join the code.
    bool aux_open() const { return aux_active && !aux_closed && !aux_gathered; }
    // Any aux code, at the end or inside.
    bool has_codes() const { return aux_active || !aux_marks.empty(); }
    const AuxMark* mark_at(std::size_t at) const;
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
};

class CompositionState {
public:
    const std::vector<ConvertedSegment>& converted_segments() const { return converted_segments_; }
    const ActiveSegment& active() const { return active_; }
    uint64_t revision() const { return revision_; }

    bool is_composing() const;
    // Part of the input is converted already (a candidate for its beginning was picked).
    bool has_converted_segments() const { return !converted_segments_.empty(); }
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
    bool insert(char ch);
    // Backspace: right after a code its last key goes (erase_aux; the same for a mark), else a letter.
    bool erase_before_cursor();
    // Delete: the letter at the cursor; at the end the aux state goes.
    bool erase_at_cursor();
    bool move_cursor_left();
    bool move_cursor_right();
    bool move_cursor_home();
    bool move_cursor_end();
    bool confirm_prefix(const TextSelectionAction& action);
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
    bool append_aux(char letter, std::size_t max_letters);
    // Issue #93, the gather key `key` (shuangpin): the last `letters` letters of the input (a-z, with
    // at least one key before them) become the aux code; false otherwise or when it is on already.
    // 0 letters: the key alone (ActiveSegment::phrase_gathered).
    bool gather_aux(char key, std::size_t letters);
    // Issue #96: the code ends; the next letter is pinyin. `by_key`: with the lead key typed again. A code
    // without letters just goes. False when there was none to end.
    bool close_aux(bool by_key);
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
    void touch();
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
    uint64_t revision_ = 0;
};

} // namespace cxxime

#endif // CXXIME_COMPOSITION_STATE_H_
