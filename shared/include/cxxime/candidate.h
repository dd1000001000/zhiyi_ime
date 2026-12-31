// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_CANDIDATE_H_
#define CXXIME_CANDIDATE_H_

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include <cxxime/input_limits.h>

namespace cxxime {

enum class CandidateSource {
    kPinyin,
    kWubi,
    kSymbol,
    kEnglish,  // Laya: English word candidates (EnglishLexicon)
    // The user's custom phrases and the built-in date and time (custom_phrases.h): never
    // learned, never the model's context, never collected.
    kPhrase,
};

enum class CandidateOrigin {
    kSystem,
    kUser,
    kLearned,
    kCache,
    kComposed,
};

// Who set a candidate's recommendation (✦), for the profile page's counts (issue #78): the built-in
// model's word choice or composition, a rank or compose plugin, or a rule (an English correction, a
// learned pick), which counts for no model.
enum class RecommendedBy : std::uint8_t { kNone, kLayaWord, kLayaSentence, kPluginRank, kPluginCompose, kRule };

struct Candidate {
    std::string text;
    std::string comment;
    int frequency = 0;
    CandidateSource source = CandidateSource::kPinyin;
    std::string code;
    std::string syllables;
    CandidateOrigin origin = CandidateOrigin::kSystem;
    int source_frequency = 0;  // Raw dictionary frequency when ranking uses a derived score.
    // A sentence the engine composed (kComposed): its aggregate score, the sum of its words'
    // composed_word_score (ln, in thousandths; pinyin_composer.h). Always below 0; 0 = none.
    int64_t composed_score = 0;
    // Canonical input used to query this candidate when it differs from the user's raw keys.
    std::string input_code;
    // Picked by the Laya model as the best continuation (shown with a sparkle mark).
    bool recommended = false;
    // The recommendation is a rank plugin's (plugin_rank.h), not the built-in model's.
    bool plugin_ranked = false;
    // Issue #78: who set `recommended`, and whether that moved the candidate into the first slot of
    // those compared (it was not first before). Engine and server only: never sent over IPC.
    RecommendedBy recommended_by = RecommendedBy::kNone;
    bool promoted = false;
    bool learned = false;  // from the user's own selections (self-learning)
    // Put in its place by the user's manual order (Settings): nothing goes above it, not the
    // context model's pick, not a longer word, and no filter removes it.
    bool pinned = false;
    // Uppercase letters typed while composing (你好W, engine.cc literal_letters_entry): a kPhrase
    // candidate, so never learned, but unlike a custom phrase it IS the model's context
    // (next-word prediction goes on after it; designer's decision 2026-12-08).
    bool literal_letters = false;
    // User dictionary result after a word (#135). A private kPhrase, laid out with the
    // word's other followers. Engine/server only, never sent over IPC.
    bool word_follower = false;
    // F2 中英混输: an English-lane sentence with Chinese in it (你觉得我的English好吗). Its source is
    // kEnglish (never learned), but learning mode reads it as Chinese (candidate_reads_as_english).
    // Engine and server only: never sent over IPC.
    bool mixed_sentence = false;
    // Shuangpin: read by the full-pinyin bridge (keys typed alone as initials, PinyinTranslator::
    // set_shuangpin_bridge), not by the scheme. Its input_code is the full pinyin typed ("tigongbaow"),
    // what the model reads; its learning key (the variants') is its syllables. The shuangpin reading
    // gate (shuangpin_source.cc) does not check it. Engine and server only: never sent over IPC.
    bool shuangpin_bridge = false;
    // Issue #62: a word of the Traditional dictionary (HantForms::apply): its rare characters are
    // the ones outside the Traditional common list (candidate_tiers.h). Engine and server only:
    // never sent over IPC.
    bool traditional = false;
    // Issue #62 zhuyin: its characters do not take the first tone a Space typed (filter_zhuyin_tones);
    // the model's word choice takes zhuyin.space_tone_penalty off it. Engine only: never sent over IPC.
    bool off_space_tone = false;
    // The byte of the input each character's syllable ends at: set by the candidate search (lattice_page.h), and by the
    // translators only while aux codes stand inside the input (issue #96). Engine only: never sent over IPC.
    std::vector<uint16_t> typed_ends;
    // Learning mode: the translation shown after the candidate (encoded senses,
    // candidate_presentation.h); set for the candidate window only.
    std::string gloss;
};

// Learning mode (释义): the candidate is English text (English gloss pack and target, translated
// from "en"); a mixed sentence is read as Chinese.
inline bool candidate_reads_as_english(const Candidate& candidate) {
    return candidate.source == CandidateSource::kEnglish && !candidate.mixed_sentence;
}

enum class CandidateExtentState : std::uint32_t {
    kExhausted = 0,
    kHasMore = 1,
    kIndeterminate = 2,
};

struct CandidateExtent {
    int known_count = 0;
    CandidateExtentState state = CandidateExtentState::kExhausted;
    bool complete = true;
};

inline CandidateExtent make_candidate_extent(int known_count, int returned_end, bool incomplete) {
    CandidateExtent extent;
    extent.known_count = (std::max)(0, (std::max)(known_count, returned_end));
    extent.complete = !incomplete;
    if (extent.known_count > returned_end) {
        extent.state = CandidateExtentState::kHasMore;
    } else if (incomplete) {
        extent.state = CandidateExtentState::kIndeterminate;
    }
    return extent;
}

inline bool candidate_extent_may_continue(const CandidateExtent& extent, int returned_end) {
    return extent.known_count > returned_end || extent.state != CandidateExtentState::kExhausted;
}

inline int legacy_candidate_total(const CandidateExtent& extent, int returned_end) {
    const int continuation_count =
        extent.state == CandidateExtentState::kExhausted ? returned_end : returned_end + 1;
    return (std::max)(extent.known_count, continuation_count);
}

inline bool candidate_text_fits(const std::string& text) {
    return text.size() < kCandidateTextCapacity;
}

inline const std::string& candidate_display_text(const Candidate& candidate,
                                                 std::string& formatted) {
    if (candidate.comment.empty()) {
        return candidate.text;
    }
    formatted.clear();
    formatted.reserve(candidate.text.size() + candidate.comment.size() + 2);
    formatted.append(candidate.text);
    formatted.push_back('(');
    formatted.append(candidate.comment);
    formatted.push_back(')');
    return formatted;
}

struct CandidatePage {
    int page_index = 0;
    int page_offset = 0;
    int page_size = 9;
    CandidateExtent extent;
    int highlighted = -1;
    std::vector<Candidate> candidates;
};

// Issue #69: where a cell of the expanded panel goes: its row (0: the page's row on top), its
// start column and the columns it takes (expanded_cells.h).
struct ExpandedCellPlace {
    int row = 0;
    int column = 0;
    int span = 1;
};

// Issue #69 (dev/design/issue69/contract.md): the expanded candidate panel of the horizontal
// layout as the window draws it. Candidates are numbered by their global index, the page offset:
// the page shown is row0_offset .. grid_offset - 1 (CandidatePage, page_offset + i), the
// candidates after it follow. The rows flow (user 12-17): from row0_offset on, each row takes the
// candidates that fit in `columns` cells, a long one taking several. The engine makes it, the
// server passes it to the window next to the page; a client that draws the window itself gets it with
// the answer (view_wire.h).
struct ExpandedCandidateView {
    std::uint64_t revision = 0;  // the engine's panel revision: equal revisions, equal views
    // The session's candidate revision when the view was made (the server sets it): the window
    // draws the view with the client's snapshot of that revision (0: with any snapshot).
    std::uint64_t candidate_revision = 0;
    // The panel is on for this session (style.expand_on_down, horizontal, the server's window and
    // a client that sends its mouse actions): the closed bar keeps the button's room, so its
    // width does not change when `expandable` does (#81).
    bool allowed = false;
    bool expandable = false;     // closed: Down (or the button) would open it; shows the button
    bool open = false;
    int columns = 0;             // cells per row (the page size, 1 - kCandidateCapacity)
    int row0_offset = 0;         // global index of row 0's first candidate (the page's offset)
    int row0_count = 0;          // the window's visible count (the page's candidates)
    int grid_offset = 0;         // global index of the first candidate after the page
    int highlighted = -1;        // global index of the highlight
    int first_index = 0;         // global index of cells[0] (a row's first candidate)
    // The first row the engine wants on screen (0: row 0 on top); the whole panel scrolls,
    // kExpandedVisibleRows rows from it.
    int scroll_row = 0;
    int known_rows = 0;          // rows known so far (the scroll bar's length)
    bool has_more = false;       // the pool may hold rows after known_rows
    // At most kExpandedCandidateCapacity, from first_index on: text, comment (as the bar shows
    // it, aux code letters too: Engine::shown_hints), recommended and learned are filled; in
    // learning mode the server adds the gloss of the highlighted row's cells (the others none).
    // places[i] is where cells[i] goes.
    std::vector<Candidate> cells;
    std::vector<ExpandedCellPlace> places;
};

// The row of the view's highlight; -1 when the panel is closed or the highlight is not among
// its cells. Learning mode shows the translations of this row's cells only (user 12-17).
inline int expanded_view_highlight_row(const ExpandedCandidateView& view) {
    if (!view.open) return -1;
    const int at = view.highlighted - view.first_index;
    if (at < 0 || at >= static_cast<int>(view.cells.size()) ||
        at >= static_cast<int>(view.places.size())) {
        return -1;
    }
    return view.places[static_cast<std::size_t>(at)].row;
}

// Candidate page cache with user dictionary version for invalidation.
struct CachedCandidatePage {
    uint64_t user_dict_version = 0;
    CandidatePage page;
};

} // namespace cxxime

#endif // CXXIME_CANDIDATE_H_
