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
    bool learned = false;  // from the user's own selections (self-learning)
    // Put in its place by the user's manual order (Settings): nothing goes above it, not the
    // context model's pick, not a longer word, and no filter removes it.
    bool pinned = false;
    // Uppercase letters typed while composing (你好W, engine.cc literal_letters_entry): a kPhrase
    // candidate, so never learned, but unlike a custom phrase it IS the model's context
    // (next-word prediction goes on after it; designer's decision 2026-12-08).
    bool literal_letters = false;
    // F2 中英混输: an English-lane sentence with Chinese in it (你觉得我的English好吗). Its source is
    // kEnglish (never learned), but learning mode reads it as Chinese (candidate_reads_as_english).
    // Engine and server only: never sent over IPC.
    bool mixed_sentence = false;
    // Shuangpin: read by the full-pinyin bridge (keys typed alone as initials, PinyinTranslator::
    // set_shuangpin_bridge), not by the scheme. Its input_code is the full pinyin typed ("tigongbaow"),
    // what the model reads; its learning key (the variants') is its syllables. The shuangpin reading
    // gate (shuangpin_source.cc) does not check it. Engine and server only: never sent over IPC.
    bool shuangpin_bridge = false;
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

// Issue #69 (dev/design/issue69/contract.md): the expanded candidate panel of the horizontal
// layout as the window draws it. Candidates are numbered by their global index, the page offset:
// row 0 is the page shown (CandidatePage, page_offset + i), grid row r >= 1 holds `columns`
// candidates from grid_offset + (r - 1) * columns. The engine makes it, the server passes it to
// the window next to the page; it never goes to the client.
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
    int columns = 0;             // cells per grid row (the page size, 1 - kCandidateCapacity)
    int row0_offset = 0;         // global index of row 0's first candidate (the page's offset)
    int row0_count = 0;          // candidates row 0 shows (the window's visible count)
    int grid_offset = 0;         // global index of grid row 1's first cell
    int highlighted = -1;        // global index of the highlight (row 0 or a grid cell)
    int first_row = 1;           // grid row of cells[0] (cells start at a row)
    // The first row the engine wants on screen, row 0 counted (0: the bar shows on top); the
    // whole panel scrolls, kExpandedVisibleRows rows from it.
    int scroll_row = 0;
    int known_rows = 0;          // grid rows known so far (the scroll bar's length)
    bool has_more = false;       // the pool may hold rows after known_rows
    // At most kExpandedCandidateCapacity, from grid row first_row on: text, comment, recommended
    // and learned are filled.
    std::vector<Candidate> cells;
};

// Candidate page cache with user dictionary version for invalidation.
struct CachedCandidatePage {
    uint64_t user_dict_version = 0;
    CandidatePage page;
};

} // namespace cxxime

#endif // CXXIME_CANDIDATE_H_
