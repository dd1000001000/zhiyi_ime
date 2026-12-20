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

struct ConvertedSegment {
    std::string text;
    std::string raw_input;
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
    // bytes and what is learned see the pinyin alone. The cursor is at the end of the input.
    bool aux_active = false;
    char aux_lead = 0;
    std::string aux;
    // Issue #93: the aux state came from the gather key (gather_aux): `aux_lead` is that key, typed
    // after the letters (the suffix is "jz/"), and leaving the state puts the letters back.
    bool aux_gathered = false;
};

class CompositionState {
public:
    const std::vector<ConvertedSegment>& converted_segments() const { return converted_segments_; }
    const ActiveSegment& active() const { return active_; }
    uint64_t revision() const { return revision_; }

    bool is_composing() const;
    // Part of the input is converted already (a candidate for its beginning was picked).
    bool has_converted_segments() const { return !converted_segments_.empty(); }
    std::size_t raw_input_size() const;
    bool set_scheme(CompositionScheme scheme);
    bool set_active_input(std::string input, std::size_t cursor);
    bool insert(char ch);
    bool erase_before_cursor();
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
    // the input and the aux suffix.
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
    bool gather_aux(char key, std::size_t letters);
    // Backspace: the last letter, else the lead key (the aux state ends); a gathered state ends at
    // once, its letters back in the input. False when it is off.
    bool erase_aux();
    // Ends the aux state, dropping the lead key and letters (gathered: the letters go back into the
    // input); false (nothing changes) when it is off.
    bool clear_aux();
    // The lead key and the letters ("`gc"; gathered: the letters, then the key, "gc/"), empty when off.
    std::string aux_suffix() const;
    // Off, or the lead key and the letters fit into the input as text.
    bool aux_fits_as_text() const;
    // Writes the lead key and the letters into the input as typed and ends the aux state (the way
    // to inline ASCII); false when off or (never with the checks above) there is no room.
    bool aux_to_text();

private:
    void touch();
    // The segments joined by `spacing`, from its left side on.
    SpacedText segments_text(const WordSpacing& spacing) const;
    // Any change to the pinyin ends the aux state first (design §3.4).
    void drop_aux();

    std::vector<ConvertedSegment> converted_segments_;
    ActiveSegment active_;
    uint64_t revision_ = 0;
};

} // namespace cxxime

#endif // CXXIME_COMPOSITION_STATE_H_
