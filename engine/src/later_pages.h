// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_ENGINE_LATER_PAGES_H_
#define CXXIME_ENGINE_LATER_PAGES_H_

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include <cxxime/context.h>
#include <cxxime/translation_result.h>

#include "candidate_tiers.h"

namespace cxxime {

// Issue #57 part B (design: dev/skin_model_plugin_design/v4/F5_issue57_design.md §3.2b): the pages after
// the first of a pinyin or Wubi composition.
//
// The translator's ordinary lists are not stable as they grow (a larger limit or scan budget ranks new
// words above old ones, keeps other extension words, composes or not, moves sentences). So the later
// pages come from one paging pool (TranslationRequest::paging, PinyinTranslator::translate_paging):
// every candidate its fixed scans find, in a fixed order, cut to N whole-input entries; the whole-input
// entries of pool(N) start those of pool(4N) (T0), its parts do not depend on N (T1), its shape is
// W(<= 10) P* W* (T2; one syllable typed in full: W* P*, all of its common wholes first, leading_wholes).
// Engine::translate_later_page keeps Context::paging_state (PagingState):
//   - seq, built at the first PageDown from the first page: Lead (the first page's entries the window
//     had no room for, then what its model or plugin set aside) and the pool, each entry once (not
//     shown, by identity and by text), ordered E P L T R: the whole input
//     before its source's first part (Lead's whole-input entries: their group in the pool, E when it has
//     none), the parts, the rest, then (user, 2026-12-08) the extension words past the input's first
//     three (the first page's counted; by frequency) and the rare characters (order_later_pages); F1: the
//     matching block, then the tail (its T and R last). Long pinyin (C): arrange_later_pages over the pool
//     without T and R instead, for the caret where it is (seq is arranged again when the caret moved),
//     then T and R;
//   - pinyin's pool is the whole table at once (kPagingPoolAll; the translator computes all of it
//     whatever the size, and the initials style's prefix scan at the most effort): one build, complete
//     unless the deadline cut it. Wubi's grows (its snapshot's work grows with the size): kPagingPool0,
//     then four times while less than a page is left (next_paging_pool; its new entries go at the end
//     of seq), up to kPagingPoolMost;
//   - followers (issue #59: a word's symbols and emoji, below) are laid out in seq once it is built: the
//     pages' cap counted from seq_base (a page's start), what the pages shown so far left pending first;
//   - page k is seq[target_offset - seq_base, + page_size);
//   - a pool the deadline cut (or a PageDown whose deadline passed before it was handled) is not used;
//     after kPagingDeadlineTries cuts a pool is built without the deadline, so a build costs one dead
//     PageDown at most. A page seq holds is shown past the deadline.
// So no candidate is skipped or shown twice, every page but the last is full, the pages never go from
// the parts back to the whole input and on to parts again, and a page shown again is the same.

// Extension words (the word is longer than the input: 你的 for "n"), as the pinyin translator scores
// them (candidate_tiers.h scores_as_extension; not the user's order) and as its
// defer_extension_candidates counts them: the first kLeadingExtensionWords of an input keep their places,
// the others come after its common readings (user, 2026-12-08; none is dropped).
bool is_extension_word(const CandidateEntry& entry, std::size_t input_bytes);
inline constexpr int kLeadingExtensionWords = candidate_tiers::kLeadingExtensionWords;
// A rare single character of the dictionary (candidate_tiers.h is_rare_character), a pinyin text choice:
// after everything else, the extension words included.
bool is_rare_entry(const CandidateEntry& entry);

// A text choice for a part of the input (not the whole of it).
inline bool reads_part(const CandidateEntry& entry, std::size_t input_bytes) {
    const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    return action && action->consumed_input_bytes < input_bytes;
}

// The entries a first page's model and plugins do not rank (user, 2026-12-08): the extension words past the
// first kLeadingExtensionWords (`extensions_before` of them counted already; `shown`, if given: entries not
// counted, shown already), then the rare characters, taken out of `entries` in order. The translator lists
// them last (pinyin_translator.cc defer_extension_candidates), so they fill what the page has room for.
std::vector<CandidateEntry> take_trailing_entries(std::vector<CandidateEntry>& entries, std::size_t input_bytes,
                                                  int extensions_before = 0,
                                                  const std::function<bool(const CandidateEntry&)>& shown = {});

// Pinyin's pool (and F1's): all of it, built once.
inline constexpr int kPagingPoolAll = 1 << 20;
// Wubi's pool: its first size, its largest (reached: complete, and counted) and its scan effort's largest
// (the initials style's prefix scan takes it from the start).
inline constexpr int kPagingPool0 = 1024;
inline constexpr int kPagingPoolMost = 16384;
inline constexpr uint32_t kPagingMostEffort = 5;
// The Wubi pool a growth builds: four times the size, up to kPagingPoolMost, and when the scan stopped at
// its budget (it does not depend on the size) the most effort at once. So a growth is one build, and the
// pools of an input are three at most (kPagingPool0, 4x, 16x).
struct PagingPoolStep {
    int size = 0;
    uint32_t effort = 0;
};
inline PagingPoolStep next_paging_pool(int size, uint32_t effort, bool scan_cut) {
    return {size * 4 < kPagingPoolMost ? size * 4 : kPagingPoolMost, scan_cut ? kPagingMostEffort : effort};
}
// The pool builds the deadline may cut before one is built without it (0: never with it).
inline constexpr int kPagingDeadlineTries = 1;

// A key for an entry's identity (same_candidate_entry_identity): its selection and its text.
std::string paging_identity(const CandidateEntry& entry);

// Which entries may join seq, kept in `state` (PagingState::seen_*): none shown or in seq already (by
// identity; a text choice by its text too, on long pinyin's pages (C) as well: user, 2026-12-08, the same
// text never shows twice, whatever its reading; the first one stays); the extension words among them counted.
class PagingAdmission {
public:
    PagingAdmission(PagingState& state, std::size_t input_bytes) : state_(state), input_bytes_(input_bytes) {}
    // An entry shown or in seq already.
    void see(const CandidateEntry& entry);
    // Whether `entry` may join seq (then it is seen).
    bool admit(const CandidateEntry& entry);
    // Whether `entry` was seen (shown or in seq).
    bool seen(const CandidateEntry& entry) const;
    int extension_words() const { return state_.extension_words; }
    std::size_t input_bytes() const { return input_bytes_; }

private:
    PagingState& state_;
    std::size_t input_bytes_ = 0;
};

// A source of seq: its entries, the first aux_block of them the F1 matching block. wholes_by_pool (Lead,
// in the first page's model or plugin order): its whole-input entries take their group (E or L) in the
// last source (the pool), E when the pool does not hold them, wherever they stand among its parts.
struct PagingSource {
    std::vector<CandidateEntry> entries;
    int aux_block = 0;
    bool wholes_by_pool = false;
};

// The entries of `sources` that `admission` admits, in order: E, the whole input before its source's
// first part (wholes_by_pool: before it in the last source), an emoji or an entry at a fixed place with
// the entry before it, then the parts, then the rest of the whole input; each in the sources' order;
// then T, the extension words past the input's first kLeadingExtensionWords (by frequency), and R, the
// rare characters (the whole input's, then the parts'). `aux` (F1): the block entries, then the tail
// (in_block marks the block), the tail's T and R last.
void order_later_pages(std::vector<PagingSource> sources, PagingAdmission& admission, bool aux,
                       std::vector<CandidateEntry>& seq, std::vector<std::uint8_t>& in_block);

// Issue #59 (user, 2026-12-08): followers, a word's symbols and emoji (SymbolTable::emoji_for, switch
// engine.emoji_candidates; source kSymbol, consuming what their word does). No limit per word; a page holds
// at most max_followers_per_page of them (7: 3). They come right after their word, in the table's order;
// those a page has no room for open the next page (again at most the cap there, before its words), then
// the words go on. Each text once (not a shown or listed text either), none dropped. Once no word is left,
// the rest fill the pages (no short page in the middle). F1's matching block takes none: a block word's
// followers wait for the tail. They are not translator entries: the first page lays them out over its list
// (Engine::add_emoji_candidates), the later pages over seq once it is built (the pool has none).
int max_followers_per_page(int page_size);
bool is_follower(const CandidateEntry& entry);

// Where a layout stands: the page size, the entries and followers on the current page so far, the
// followers of the words laid out that are not yet (in order).
struct FollowerLayout {
    int page_size = 7;
    int at = 0;
    int followers = 0;
    std::deque<CandidateEntry> pending;
    // F1 with the lead key alone (an empty code: every text matches): followers go in the block too, as
    // block entries after their words.
    bool block_takes_followers = false;
};
// An entry's followers as entries, each text once (the source drops texts taken already); none for an
// entry that is no pinyin text choice.
using FollowersOf = std::function<std::vector<CandidateEntry>(const CandidateEntry&)>;

// `entries` (none a follower) with their followers, from where `layout` stands; before each entry the
// pending followers while the page's cap allows (not before an F1 block entry), the entry, its followers
// pending. After the last entry: `fill` (the entries are all there are) lays out the rest in whole pages,
// else as many as the cap allows (the rest stay pending). `in_block` (optional, F1): per entry, in the
// matching block; replaced by the result's (followers are not). `mark` (optional): an index of `entries`
// (or its size), replaced by that entry's index in the result (or the result's size).
std::vector<CandidateEntry> lay_out_followers(std::vector<CandidateEntry> entries, FollowerLayout& layout,
                                              const FollowersOf& followers_of, bool fill,
                                              std::vector<std::uint8_t>* in_block = nullptr,
                                              std::size_t* mark = nullptr);

// Long pinyin (TranslationResult::segment_pages on the first page, advanced.later_page_segments):
// from the second page on, the parts of the input to pick one by one, as Microsoft Pinyin and
// Sogou offer them. The first page stays as it is.

// The other whole-input sentences put at the start of the third page; the rest go last.
inline constexpr std::size_t kLaterPagesSentences = 3;

// The single characters of the first syllable the second page shows at least (after the first
// page's own candidates the window had no room for): max(2, (page_size - 1) / 2), 3 for 7.
int later_pages_min_first_chars(int page_size);

struct LaterPagesInput {
    std::size_t input_bytes = 0;  // the active input
    std::size_t caret = 0;        // the caret, in bytes of the active input
    int page_size = 7;
    // The first page as it was translated (its entries, all of them) and how many the window showed.
    const std::vector<CandidateEntry>* first_page = nullptr;
    int first_page_shown = 0;
    // What the first page's model or plugin set aside (TranslationResult::set_aside): its parts the list does
    // not hold (the model or a plugin wrote them) open the second page's block; null: none.
    const std::vector<CandidateEntry>* set_aside = nullptr;
    // Whether a part spells its letters exactly (no fuzzy reading); null: all do.
    std::function<bool(const CandidateEntry&)> spells_exactly;
    // The first sentence without its last word, as a part of the input; null or none: no such entry.
    std::function<std::optional<CandidateEntry>(const CandidateEntry& sentence)> sentence_prefix;
};

// The later pages' sequence for the paging pool `list` (Engine::translate_later_page): the first page's entries are not in it; page k >= 2 shows the first page_size of it
// that no page showed yet. In order:
//   L  the first page's entries the window had no room for (in the first page's order);
//   the second page's block: the parts the first page set aside that the list does not hold (in their
//      order), the sentence-prefix entry, then the longest parts first (W, two
//      characters or more, longer first) and at least later_pages_min_first_chars single characters
//      of the first syllable (C), C first when L is not empty (a narrow window still shows some);
//   up to kLaterPagesSentences other whole-input sentences (S, by text, in the list's order);
//   the rest of W, then the rest of C, then the other sentences.
// C: the reading of the first page's first sentence's first character first, then the others, longer
// first; within one, exact readings before fuzzy ones, then manual order, learned, frequency.
// Entries that are not pinyin (custom phrases, the date, an English word, emoji) keep their place
// (an emoji after its word), parts that end after the caret are left out, and an entry is listed once.
// `late_begin` (if given): where the other sentences past the first kLaterPagesSentences start (the end
// when there are none); everything after it reads the whole input.
std::vector<CandidateEntry> arrange_later_pages(std::vector<CandidateEntry> list, const LaterPagesInput& input,
                                                std::size_t* late_begin = nullptr);

}  // namespace cxxime

#endif  // CXXIME_ENGINE_LATER_PAGES_H_
