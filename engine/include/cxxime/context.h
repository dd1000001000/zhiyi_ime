// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_CONTEXT_H_
#define CXXIME_CONTEXT_H_

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <unordered_map>
#include <utility>
#include <vector>

#include <cxxime/ascii_composer.h>
#include <cxxime/commit_learning.h>
#include <cxxime/composition_state.h>
#include <cxxime/expanded_panel.h>
#include <cxxime/output_options.h>
#include <cxxime/translation_result.h>
#include <cxxime/zhuyin_input.h>

namespace cxxime {

struct KeyEvent;

enum class CandidateNavigation {
    kPreviousPage,
    kNextPage,
};

struct CandidateNavigationRequest {
    CandidateNavigation direction = CandidateNavigation::kNextPage;
    bool highlight_last = false;
};

// Issue #57 §3.2b: the pages after the first of a pinyin or Wubi composition (engine/src/later_pages.h has
// the design). Engine::translate_later_page builds it at the first PageDown from the first page (Wubi's
// grows); a page is a slice of `seq`, which only grows, so a page shown again is the same. The Context
// drops it with the pages (reset_pagination, replace_composition, ...).
// What a paging seq's pool is for (Engine::paging_key): two equal keys, the same pool.
struct PagingKey {
    uint64_t revision = 0;     // the composition (CompositionState::revision), its input and first page
    std::string input;
    uint64_t lead = 0;         // the first page's entries and how many the window showed
    bool arranged = false;     // long pinyin's later pages (C): seq is arrange_later_pages' sequence
    bool aux = false;          // F1 aux state: seq is the matching block, then the tail
    bool operator==(const PagingKey& other) const {
        return revision == other.revision && input == other.input && lead == other.lead &&
               arranged == other.arranged && aux == other.aux;
    }
};

struct PagingState {
    bool built = false;        // seq holds a committed pool (before: only the cuts of this input count)
    PagingKey key;
    std::size_t caret = 0;     // C: seq is arranged for this caret (the caret moves without a new revision)
    int seq_base = 0;          // the page offset of seq[0]
    int follower_window = 0;   // nonzero if more user alternatives remain beyond this prefix
    std::vector<CandidateEntry> seq;
    std::vector<std::uint8_t> in_block;  // F1: per entry of seq, in the matching block
    std::size_t late_begin = 0;          // C: the sentences past the first few start here (in seq)
    bool pool_complete = false;  // the last committed pool: complete (pinyin's always), and Wubi's size,
    int pool_size = 0;           // scan effort and whether a scan stopped at its budget
    uint32_t pool_effort = 0;
    bool pool_scan_cut = false;
    int cuts = 0;              // pool builds the deadline cut
    bool aux_error = false;    // F1
    // Entries shown or in seq (later_pages.h PagingAdmission): their identities, their texts (a text
    // choice's: a text comes once, whatever its reading), the extension words among them.
    std::unordered_set<std::string> seen_ids;
    std::unordered_set<std::string> seen_texts;
    // Whole words the pool would have added but a shortcut already showed.
    // Their private alternatives are still available on subsequent pages.
    std::unordered_set<std::string> shortcut_anchors;
    int extension_words = 0;
};

class Context {
public:
    std::string committed_text;
    // A commit can go through a selection, punctuation or finishing the composition.
    // Preserve its privacy across all three until the engine takes committed_text.
    bool committed_phrase = false;
    bool committed_follower = false;
    int visible_candidate_count = 0;
    AsciiModeSwitchStyle caps_lock_style{};
    // Config::page_up_key / page_down_key, copied by the engine for the processors.
    char page_up_key = 0;
    char page_down_key = 0;
    // Issue #96: Tab locks the highlighted candidate (Config::tab_key "lock"). Set by the engine with the
    // input method.
    bool tab_locks = false;
    // Issue #69: Down may open the expanded panel: the horizontal layout, style.expand_on_down
    // and a window that draws it (Engine::set_expand_supported). Set by the engine every key.
    bool expand_allowed = false;

    bool is_composing() const { return composition_.is_composing(); }
    const std::string& active_input() const { return composition_.active().input; }
    std::size_t preedit_cursor() const { return composition_.active().cursor; }
    uint64_t preedit_revision() const { return composition_.revision(); }
    CompositionScheme composition_scheme() const { return composition_.active().scheme; }
    // F1 aux state (composition_state.h): the lead key typed, the letters after it, and whether
    // no candidate matches them (the translation's aux_error: nothing highlighted, Space, digits
    // and punctuation commit nothing).
    bool aux_active() const { return composition_.active().aux_active; }
    const std::string& aux_input() const { return composition_.active().aux; }
    char aux_lead() const { return composition_.active().aux_lead; }
    // Issue #96: letters typed join the code.
    bool aux_open() const { return composition_.active().aux_open(); }
    // Letters typed join a code inside the input (the lead key with the cursor in the pinyin).
    bool correcting() const { return composition_.active().correcting(); }
    // The code they join, there or at the end.
    const std::string& code_typed() const { return composition_.active().code_typed(); }
    bool aux_error() const { return translation_.aux_error; }
    // User 2026-12-08: in the error state the literal sentence (Candidate::literal_letters, uppercase letters read
    // as an aux code: shiVQ -> 是VQ at the end of page 1) is still a choice, by its number and by click. Its index
    // on the page, or -1 (not the error state, or no such entry).
    int aux_error_literal_index() const;
    // Issue #96, with Tab locking, and issue #103, after word editing: every key typed is converted and nothing
    // follows. Such a composition commits as the candidates it was made of, not as letters.
    bool only_converted() const {
        return (tab_locks || composition_.from_word_editing()) && composition_.has_converted_segments() &&
               active_input().empty() && composition_scheme() == CompositionScheme::kPinyin;
    }
    bool release_last_character() { return composition_.release_last_character(); }
    const CompositionState& composition() const { return composition_; }
    const TranslationResult& translation() const { return translation_; }
    TranslationResult& translation() { return translation_; }
    CandidatePage candidate_page() const { return translation_.candidate_page(); }
    int page_index() const { return translation_.page_index; }
    int page_offset() const { return translation_.page_offset; }
    int highlighted() const { return translation_.highlighted; }
    int candidate_count() const { return static_cast<int>(translation_.entries.size()); }
    const CandidateEntry* candidate_entry(int index) const;
    const Candidate* candidate(int index) const;

    bool set_ime_scheme(CompositionScheme scheme);
    bool set_preedit(std::string text);
    bool start_composition(CompositionScheme scheme, std::string text, std::size_t cursor);
    bool enter_inline_ascii(bool preserve_origin);
    bool restore_composition_origin();
    bool restore_active(ActiveSegment active) { return composition_.restore_active(std::move(active)); }
    void clear_preedit();
    bool insert_preedit(char ch, bool upper = false);
    bool erase_preedit_before_cursor();
    bool erase_preedit_at_cursor();
    bool move_preedit_cursor_left();
    bool move_preedit_cursor_right();
    bool move_preedit_cursor_home();
    bool move_preedit_cursor_end();
    void move_preedit_cursor_to(std::size_t at) { composition_.move_cursor_to(at); }
    bool edit_preedit(const KeyEvent& event);
    // F1 (CompositionState's): the lead key, a letter, Backspace, leaving the aux state.
    bool enter_aux(char lead) { return composition_.enter_aux(lead); }
    bool enter_aux_at(char lead, std::size_t at, std::vector<KeptCharacter> kept) {
        return composition_.enter_aux_at(lead, at, std::move(kept));
    }
    void note_corrected(std::vector<KeptCharacter> shown) { composition_.note_corrected(std::move(shown)); }
    bool gather_aux(char key, std::size_t letters) { return composition_.gather_aux(key, letters); }
    bool aux_gathered() const { return composition_.active().aux_gathered; }
    bool append_aux(char letter, std::size_t max_letters, bool upper = false) {
        return composition_.append_aux(letter, max_letters, upper);
    }
    bool close_aux(bool by_key, char closing_key = 0) { return composition_.close_aux(by_key, closing_key); }
    bool erase_aux() { return composition_.erase_aux(); }
    // No aux code, or the codes' keys still fit as text (always, given the checks on the way
    // in; Shift's inline styles check it before turning the composition into inline ASCII).
    bool aux_fits_as_text() const { return composition_.aux_fits_as_text(); }
    void reset();
    bool commit_candidate(int index);
    bool commit_entry(const CandidateEntry& entry);
    bool finalize_raw(CommitSource source);
    // A zhuyin composition is open. Its keys are pinyin nobody typed: finalize_raw and commit_with_source
    // commit what it shows instead (commit_zhuyin).
    bool composing_zhuyin() const {
        return is_composing() && composition_scheme() == CompositionScheme::kPinyin && !zhuyin.empty();
    }
    // Commits what the zhuyin composition shows (zhuyin_shown_text), the word highlighted in the open window
    // with it; teaches the candidate when it is one, else the words picked. False when none is open.
    bool commit_zhuyin();
    // `lock` (issue #96): to stay in the composition, not to commit.
    bool request_candidate_selection(int index, bool lock = false);
    bool lock_requested() const { return lock_requested_; }  // of the request taken last
    std::optional<int> take_requested_candidate_selection();
    CommitLearningPlan take_commit_learning_plan();
    std::string commit();
    void update_candidates(CandidatePage&& page);
    void update_translation(TranslationResult&& result);
    void clear_translation();
    void replace_composition(CompositionState&& state, TranslationResult&& result);
    void reset_pagination();
    void request_next_page();
    void request_previous_page(bool highlight_last = false);
    std::optional<CandidateNavigationRequest> take_candidate_navigation();
    bool apply_next_page(TranslationResult&& result, int visible_candidate_count);
    bool apply_previous_page(bool highlight_last = false);
    void update_current_extent(CandidateExtent extent);
    // Issue #57: the first page of the composition's pages (the current one on the first page),
    // and how many of its candidates the window showed.
    const TranslationResult& first_page_translation() const;
    int first_page_shown(int current_visible_count) const;
    // Issue #57: every candidate a page showed so far, in the pages' order.
    std::vector<CandidateEntry> published_candidates(int current_visible_count) const;
    // Issue #57: the pages after the first (later_pages.h).
    PagingState& paging_state() { return paging_state_; }
    const PagingState& paging_state() const { return paging_state_; }
    void replace_candidate_sequence(TranslationResult&& result);
    void move_to_next_candidate();
    void move_to_previous_candidate();
    // Tab / Shift+Tab: the next / previous candidate on the page shown; after the last comes
    // the first and before the first the last (no page turn).
    void cycle_highlight(bool backward);
    int selectable_candidate_count() const;
    // Issue #69: the expanded candidate panel (expanded_panel.h). close_expanded_panel() closes
    // it (no-op when closed); the engine calls it on a commit, an input change or a caret move.
    const ExpandedPanelState& expanded_panel() const { return expanded_panel_; }
    ExpandedPanelState& expanded_panel() { return expanded_panel_; }
    void close_expanded_panel();
    // Issue #69: the panel's highlighted cell when the highlight is after the page shown (a later
    // candidate), the panel open for this composition, caret and page; else none (the page's
    // highlight is the highlighted candidate, set_highlighted).
    const CandidateEntry* expanded_highlight_cell() const;
    // The highlighted candidate a commit takes: the panel's cell above, else the page's.
    const CandidateEntry* highlighted_entry() const;
    // Issue #69: puts the highlight on candidate `index` of the page shown (the panel's row 0);
    // an index past the candidates the window shows changes nothing.
    void set_highlighted(int index);

    // The input before it became inline ASCII, its aux codes with it (enter_inline_ascii).
    const std::optional<ActiveSegment>& composition_origin() const {
        return composition_origin_;
    }
    // PR #88: the composition is English begun by Shift+letter with nothing typed (Chinese mode,
    // "start English"). Cleared by every start_composition / enter_inline_ascii.
    void mark_shift_english() { shift_english_ = true; }
    bool shift_english() const { return shift_english_; }

    void set_commit_source(CommitSource source) { commit_source_ = source; }
    CommitSource commit_source() const { return commit_source_; }
    // Commits the highlighted candidate (highlighted_entry), or `chosen` in its place; one
    // reading only part of the input confirms that part and the rest as typed. The expanded panel
    // closes.
    std::pair<std::string, CommitSource> commit_with_source(const CandidateEntry* chosen = nullptr);

    // Issue #62 Z4: the zhuyin syllables of the composition (zhuyin_input.h); empty in other methods.
    ZhuyinComposition zhuyin;

    std::unordered_map<std::string, bool> pair_open;
    std::unordered_map<std::string, int> alt_index;
    // The last character typed (Engine::process_key): committed, or passed to the application.
    char last_committed_char = '\0';

    // engine.auto_space (word_gap.h): what every commit of the composition is spaced by. The engine
    // sets it when a key starts a composition (the character the client read before the caret,
    // nothing when unread; Engine::process_key); note_commit moves its left side after any commit
    // (Engine::remember_commit), so a composition that goes on after one (a learning-mode
    // translation, Wubi's fifth key) is spaced from the text committed.
    const WordSpacing& word_spacing() const { return word_spacing_; }
    void set_word_spacing(const WordSpacing& spacing) { word_spacing_ = spacing; }
    void note_commit(std::string_view text);

private:
    struct PageHistoryEntry {
        TranslationResult translation;
        int visible_candidate_count = 0;
    };

    bool commit_selection(const TextSelectionAction& action);
    // What committing the letters as typed teaches (every such commit comes here): the candidate
    // learning's, and the typo suppression when the last page shown for these letters had a
    // correction.
    CommitLearningPlan raw_learning_plan() const;
    // `entry` for the whole input.
    CommitLearningPlan entry_learning_plan(const CandidateEntry& entry, const TextSelectionAction& action) const;

    CompositionState composition_;
    CompositionScheme ime_scheme_ = CompositionScheme::kPinyin;
    TranslationResult translation_;
    std::vector<PageHistoryEntry> previous_pages_;
    int highlight_count_after_page_change_ = 0;
    CommitSource commit_source_ = CommitSource::kRawCode;
    CommitLearningPlan commit_learning_plan_;
    std::optional<int> requested_candidate_index_;
    bool lock_requested_ = false;
    std::optional<CandidateNavigationRequest> requested_navigation_;
    PagingState paging_state_;
    ExpandedPanelState expanded_panel_;
    std::optional<ActiveSegment> composition_origin_;
    bool shift_english_ = false;
    WordSpacing word_spacing_;
    // Issue #64: the input of the last page that showed a typo correction (pinyin_typo.h). Kept while
    // the page goes (the temporary English mode clears it before the letters are committed).
    std::string corrected_input_;
};

} // namespace cxxime

#endif // CXXIME_CONTEXT_H_
