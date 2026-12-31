// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/context.h>

#include <algorithm>
#include <cassert>
#include <limits>
#include <tuple>
#include <variant>

#include <windows.h>

#include <cxxime/key_event.h>
#include <cxxime/logging.h>
#include <cxxime/pinyin_typo.h>
#include <cxxime/symbol_table.h>
#include <cxxime/uv_mode.h>

namespace cxxime {

namespace {

bool is_resumable_ime_code(const std::string& text) {
    return !text.empty() &&
           std::all_of(text.begin(), text.end(), [](char ch) { return ch >= 'a' && ch <= 'z'; });
}

} // namespace

const CandidateEntry* Context::candidate_entry(int index) const {
    if (index < 0 || index >= candidate_count()) {
        return nullptr;
    }
    return &translation_.entries[static_cast<std::size_t>(index)];
}

const Candidate* Context::candidate(int index) const {
    const CandidateEntry* entry = candidate_entry(index);
    return entry ? &entry->candidate : nullptr;
}

bool Context::set_ime_scheme(CompositionScheme scheme) {
    if (scheme == CompositionScheme::kSymbol || scheme == CompositionScheme::kInlineAscii ||
        scheme == CompositionScheme::kUvMode || scheme == CompositionScheme::kTablePinyin) {
        return false;
    }
    if (!composition_.set_scheme(scheme)) {
        return false;
    }
    ime_scheme_ = scheme;
    return true;
}

bool Context::set_preedit(std::string text) {
    const std::size_t cursor = text.size();
    return composition_.set_active_input(std::move(text), cursor);
}

bool Context::start_composition(CompositionScheme scheme, std::string text,
                                std::size_t cursor) {
    if (text.empty() || cursor > text.size() ||
        (scheme == CompositionScheme::kSymbol && (text.front() != kSymbolPrefix || cursor == 0)) ||
        (scheme == CompositionScheme::kUvMode &&
         ((uv_lookup_key(text.front()) != kUModePrefix && uv_lookup_key(text.front()) != kVModePrefix) ||
          cursor == 0)) ||
        (scheme == CompositionScheme::kTablePinyin && cursor == 0)) {
        return false;
    }
    CompositionState next = composition_;
    next.cancel();
    if (!next.set_scheme(scheme) || !next.set_active_input(std::move(text), cursor)) {
        return false;
    }
    composition_ = std::move(next);
    if (scheme != CompositionScheme::kSymbol && scheme != CompositionScheme::kInlineAscii &&
        scheme != CompositionScheme::kUvMode && scheme != CompositionScheme::kTablePinyin) {
        ime_scheme_ = scheme;
    }
    composition_origin_.reset();
    shift_english_ = false;
    commit_source_ = scheme == CompositionScheme::kInlineAscii
                         ? CommitSource::kRawCodePreserveCase
                         : CommitSource::kRawCode;
    return true;
}

bool Context::enter_inline_ascii(bool preserve_origin) {
    if (!is_composing() || composition_scheme() == CompositionScheme::kInlineAscii) {
        return false;
    }
    if (preserve_origin) {
        composition_origin_ = composition_.active();
    } else {
        composition_origin_.reset();
    }
    // F1: the aux codes' keys become text first. They always fit (checked on the way in, design
    // §3.1); if not, they are dropped and logged.
    if (composition_.active().has_codes() && !composition_.aux_to_text()) {
        assert(false && "aux code does not fit as text");
        CXXIME_LOG(L"Context::enter_inline_ascii: aux code does not fit, dropped");
        composition_.clear_codes();
    }
    if (!composition_.set_scheme(CompositionScheme::kInlineAscii)) {
        return false;
    }
    shift_english_ = false;
    commit_source_ = CommitSource::kRawCodePreserveCase;
    return true;
}

bool Context::restore_composition_origin() {
    if (composition_scheme() != CompositionScheme::kInlineAscii || !composition_origin_) {
        return false;
    }
    const ActiveSegment origin = *composition_origin_;
    const bool original_input_restored = active_input() == origin.typed_text();
    if (!original_input_restored &&
        (origin.scheme == CompositionScheme::kSymbol || origin.scheme == CompositionScheme::kUvMode ||
         origin.scheme == CompositionScheme::kTablePinyin ||
         !is_resumable_ime_code(active_input()))) {
        return false;
    }
    if (original_input_restored ? !composition_.restore_active(origin)
                                : !composition_.set_scheme(origin.scheme)) {
        return false;
    }
    composition_origin_.reset();
    commit_source_ = CommitSource::kRawCode;
    return true;
}

void Context::clear_preedit() {
    composition_.cancel();
    composition_.set_scheme(ime_scheme_);
    composition_origin_.reset();
}

bool Context::insert_preedit(char ch, bool upper) {
    return composition_.insert(ch, upper);
}

bool Context::erase_preedit_before_cursor() {
    return composition_.erase_before_cursor();
}

bool Context::erase_preedit_at_cursor() {
    return composition_.erase_at_cursor();
}

bool Context::move_preedit_cursor_left() {
    return composition_.move_cursor_left();
}

bool Context::move_preedit_cursor_right() {
    return composition_.move_cursor_right();
}

bool Context::move_preedit_cursor_home() {
    return composition_.move_cursor_home();
}

bool Context::move_preedit_cursor_end() {
    return composition_.move_cursor_end();
}

bool Context::edit_preedit(const KeyEvent& event) {
    if (event.is_key_up || event.is_ctrl() || event.is_alt() || !is_composing()) {
        return false;
    }

    bool handled = true;
    switch (event.keycode) {
    case VK_BACK:
        erase_preedit_before_cursor();
        break;
    case VK_DELETE:
        erase_preedit_at_cursor();
        break;
    case VK_LEFT:
        move_preedit_cursor_left();
        break;
    case VK_RIGHT:
        move_preedit_cursor_right();
        break;
    case VK_HOME:
        move_preedit_cursor_home();
        break;
    case VK_END:
        move_preedit_cursor_end();
        break;
    default:
        handled = false;
        break;
    }
    if (!handled) {
        return false;
    }
    if (!is_composing()) {
        clear_translation();
    }
    return true;
}

void Context::reset() {
    committed_phrase = false;
    committed_follower = false;
    clear_preedit();
    committed_text.clear();
    clear_translation();
    reset_pagination();
    paging_state_ = {};
    commit_source_ = CommitSource::kRawCode;
    commit_learning_plan_ = {};
    requested_candidate_index_.reset();
    requested_navigation_.reset();
    corrected_input_.clear();
    zhuyin = {};
}

bool Context::commit_candidate(int index) {
    const CandidateEntry* entry = candidate_entry(index);
    return entry && commit_entry(*entry);
}

bool Context::commit_entry(const CandidateEntry& entry) {
    const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    if (!action || action->consumed_input_bytes != active_input().size()) {
        return false;
    }
    const bool phrase = !entry.raw_input && entry.candidate.source == CandidateSource::kPhrase && !entry.candidate.literal_letters;
    const bool follower = entry.candidate.word_follower;
    CommitLearningPlan learning_plan = (entry.raw_input || phrase) ? CommitLearningPlan{} : entry_learning_plan(entry, *action);
    if (!commit_selection(*action)) {
        return false;
    }
    committed_phrase |= phrase;
    committed_follower |= follower;
    commit_learning_plan_ = std::move(learning_plan);
    return true;
}

bool Context::commit_selection(const TextSelectionAction& action) {
    if (!composition_.finalize_candidate(action, committed_text, word_spacing_)) {
        return false;
    }
    composition_.set_scheme(ime_scheme_);
    commit_source_ = CommitSource::kCandidate;
    clear_translation();
    composition_origin_.reset();
    return true;
}

bool Context::commit_zhuyin() {
    if (!composing_zhuyin()) return false;
    const std::string shown = zhuyin_shown_text(*this);
    if (zhuyin.window_open) {
        zhuyin_pick(zhuyin, zhuyin.pick_first + static_cast<std::size_t>((std::max)(highlighted(), 0)));
    }
    const CandidateEntry* entry = candidate_entry(zhuyin_shown_candidate(*this));
    if (entry && commit_entry(*entry)) {
        zhuyin = {};
        return true;
    }
    std::vector<ConvertedSegment> segments = composition_.converted_segments();
    for (const auto& lock : zhuyin.locks) {
        ConvertedSegment segment;
        segment.text = lock.text;
        segment.raw_input = zhuyin_keys(zhuyin, lock.first, lock.count);
        segment.variants = lock.selection.variants;
        segment.primary_variant = lock.selection.primary_variant;
        segments.push_back(std::move(segment));
    }
    std::string text = composition_.converted_text(WordSpacing{word_spacing_.on, {}}) + shown;
    reset();
    committed_text = std::move(text);
    commit_source_ = CommitSource::kRawCodePretransformed;
    commit_learning_plan_ = make_segments_learning_plan(segments, false);
    return true;
}

bool Context::finalize_raw(CommitSource source) {
    if (commit_zhuyin()) {
        commit_source_ = source;  // no candidate picked: no next words follow
        return true;
    }
    const bool converted = only_converted();
    CommitLearningPlan learning_plan = converted ? make_converted_learning_plan(composition_) : raw_learning_plan();
    if (!composition_.finalize_raw(committed_text, word_spacing_)) {
        return false;
    }
    composition_.set_scheme(ime_scheme_);
    commit_source_ = converted ? CommitSource::kCandidate : source;
    clear_translation();
    composition_origin_.reset();
    commit_learning_plan_ = std::move(learning_plan);
    return true;
}

bool Context::request_candidate_selection(int index, bool lock) {
    if (!candidate_entry(index) || index >= selectable_candidate_count()) {
        return false;
    }
    requested_candidate_index_ = index;
    lock_requested_ = lock;
    return true;
}

std::optional<int> Context::take_requested_candidate_selection() {
    const std::optional<int> requested = requested_candidate_index_;
    requested_candidate_index_.reset();
    return requested;
}

CommitLearningPlan Context::take_commit_learning_plan() {
    CommitLearningPlan plan = std::move(commit_learning_plan_);
    commit_learning_plan_ = {};
    return plan;
}

std::string Context::commit() {
    std::string text;
    CommitSource source;
    std::tie(text, source) = commit_with_source();
    return text;
}

std::pair<std::string, CommitSource> Context::commit_with_source(const CandidateEntry* chosen) {
    std::string text;
    if (committed_text.empty()) commit_zhuyin();
    CommitSource source = commit_source_;
    bool finalized = false;
    bool generated_learning_plan = false;
CommitLearningPlan learning_plan;
    if (!committed_text.empty()) {
        text = std::move(committed_text);
        finalized = true;
    } else if (translation_.aux_error) {  // also uppercase letters read as an aux code
        // F1 error state: no candidate matches, so none is committed; the text as typed (with
        // the lead key and the letters), its case kept as Enter keeps it.
        learning_plan = raw_learning_plan();
        if (composition_.finalize_raw(text, word_spacing_)) {
            source = CommitSource::kRawCodePreserveCase;
            finalized = true;
            generated_learning_plan = true;
        }
    } else if (only_converted()) {
        learning_plan = make_converted_learning_plan(composition_);
        if (composition_.finalize_raw(text, word_spacing_)) {
            source = CommitSource::kCandidate;
            finalized = true;
            generated_learning_plan = true;
        }
    } else {
        bool finalized_candidate = false;
        const CandidateEntry* entry = chosen ? chosen : highlighted_entry();
        const CompositionScheme scheme = composition_scheme();
        const auto* action =
            entry ? std::get_if<TextSelectionAction>(&entry->selection) : nullptr;
        if (action) {
            if (action->consumed_input_bytes == active_input().size()) {
                learning_plan = entry_learning_plan(*entry, *action);
            }
            if (action->consumed_input_bytes == active_input().size() &&
                composition_.finalize_candidate(*action, text, word_spacing_)) {
                committed_phrase |= !entry->raw_input && entry->candidate.source == CandidateSource::kPhrase &&
                                    !entry->candidate.literal_letters;
                committed_follower |= entry->candidate.word_follower;
                if (entry->raw_input || committed_phrase) learning_plan = {};
                source = CommitSource::kCandidate;
                finalized_candidate = true;
                finalized = true;
                generated_learning_plan = true;
            } else if (action->consumed_input_bytes < active_input().size()) {
                // Never in the aux state: its list has no partial candidates.
                assert(!aux_active());
                CompositionState next = composition_;
                learning_plan = make_partial_raw_learning_plan(composition_, *action);
                if (next.confirm_prefix(*action) && next.finalize_raw(text, word_spacing_)) {
                    composition_ = std::move(next);
                    source = CommitSource::kCandidate;
                    finalized_candidate = true;
                    finalized = true;
                    generated_learning_plan = true;
                }
            }
        }
        if (!finalized_candidate) {
            learning_plan = raw_learning_plan();
        }
        if (!finalized_candidate && composition_.finalize_raw(text, word_spacing_)) {
            source = scheme == CompositionScheme::kInlineAscii
                         ? CommitSource::kRawCodePreserveCase
                         : CommitSource::kRawCode;
            finalized = true;
            generated_learning_plan = true;
        }
    }
    if (!finalized) {
        return {{}, source};
    }
    if (!composition_.is_composing()) {
        composition_.set_scheme(ime_scheme_);
    }
    committed_text.clear();
    clear_translation();
    reset_pagination();
    close_expanded_panel();
    commit_source_ = CommitSource::kRawCode;
    composition_origin_.reset();
    if (generated_learning_plan) {
        commit_learning_plan_ = std::move(learning_plan);
    }
    return {std::move(text), source};
}

void Context::note_commit(std::string_view text) {
    if (text.empty()) return;
    // Now the character before the caret: a letter there counts as English, as a read one does.
    word_spacing_.left = caret_edge(last_edge(text, false).ch);
}

void Context::update_candidates(CandidatePage&& page) {
    update_translation(make_translation_result(std::move(page), active_input().size()));
}

CommitLearningPlan Context::entry_learning_plan(const CandidateEntry& entry, const TextSelectionAction& action) const {
    CommitLearningPlan plan = make_candidate_learning_plan(composition_, action);
    const std::vector<CandidateEntry>& first_page = first_page_translation().entries;
    // A gathered code is absent from active_input(). Saving the preference under
    // that shorter key would change the order for a different, unmarked input.
    if (!composition_.active().has_codes() && entry.candidate.source == CandidateSource::kPinyin &&
        !entry.aux_longer && !first_page.empty() &&
        entry.aux_reading != first_page.front().aux_reading) {
        plan.aux_choice = active_input();
        plan.aux_reading_picked = entry.aux_reading;
    }
    return plan;
}

CommitLearningPlan Context::raw_learning_plan() const {
    CommitLearningPlan plan = make_raw_learning_plan(composition_);
    if (!corrected_input_.empty() && corrected_input_ == active_input()) plan.typo_suppression = corrected_input_;
    return plan;
}

void Context::update_translation(TranslationResult&& result) {
    const int highlight_count = highlight_count_after_page_change_;
    highlight_count_after_page_change_ = 0;
    translation_ = std::move(result);
    if (std::any_of(translation_.entries.begin(), translation_.entries.end(),
                    [](const CandidateEntry& entry) { return reads_corrected(entry); })) {
        corrected_input_ = active_input();
    }
    const int selectable_count = selectable_candidate_count();
    const int count = candidate_count();
    if (count <= 0) {
        translation_.highlighted = -1;
    } else if (highlight_count > 0) {
        translation_.highlighted = (std::min)(highlight_count, count) - 1;
    } else if (selectable_count <= 0 || translation_.highlighted < 0 ||
               translation_.highlighted >= selectable_count) {
        translation_.highlighted = 0;
    }
    // F1 error state: nothing highlighted, whatever the page or the highlight asked for.
    if (translation_.aux_error) {
        translation_.highlighted = -1;
    }
}

void Context::clear_translation() {
    translation_ = {};
    requested_navigation_.reset();
}

void Context::replace_composition(CompositionState&& state, TranslationResult&& result) {
    composition_ = std::move(state);
    previous_pages_.clear();
    paging_state_ = {};
    highlight_count_after_page_change_ = 0;
    visible_candidate_count = 0;
    requested_navigation_.reset();
    update_translation(std::move(result));
}

void Context::close_expanded_panel() {
    expanded_close(expanded_panel_);
}

const CandidateEntry* Context::expanded_highlight_cell() const {
    const ExpandedPanelState& panel = expanded_panel_;
    if (!panel.open || panel.highlighted < panel.grid_offset || !is_composing() ||
        panel.composition_revision != preedit_revision() || panel.caret != preedit_cursor() ||
        panel.row0_offset != page_offset()) {
        return nullptr;
    }
    const int at = panel.highlighted - panel.cells_offset;  // the highlighted row is on screen
    if (at < 0 || at >= static_cast<int>(panel.cells.size())) return nullptr;
    return &panel.cells[static_cast<std::size_t>(at)];
}

const CandidateEntry* Context::highlighted_entry() const {
    const CandidateEntry* cell = expanded_highlight_cell();
    return cell ? cell : candidate_entry(highlighted());
}

void Context::set_highlighted(int index) {
    if (index < 0 || index >= selectable_candidate_count() || translation_.aux_error) return;
    translation_.highlighted = index;
}

void Context::reset_pagination() {
    translation_.page_index = 0;
    translation_.page_offset = 0;
    visible_candidate_count = 0;
    previous_pages_.clear();
    paging_state_ = {};
    highlight_count_after_page_change_ = 0;
    requested_navigation_.reset();
}

int Context::aux_error_literal_index() const {
    if (!translation_.aux_error) return -1;
    const int count = selectable_candidate_count();
    for (int i = 0; i < count; ++i) {
        if (translation_.entries[static_cast<std::size_t>(i)].candidate.literal_letters) return i;
    }
    return -1;
}

int Context::selectable_candidate_count() const {
    int count = candidate_count();
    if (visible_candidate_count > 0) {
        count = (std::min)(count, visible_candidate_count);
    }
    return count;
}

void Context::request_next_page() {
    if (selectable_candidate_count() <= 0) {
        return;
    }
    requested_navigation_ = {CandidateNavigation::kNextPage, false};
}

void Context::request_previous_page(bool highlight_last) {
    if (previous_pages_.empty()) {
        return;
    }
    requested_navigation_ = {CandidateNavigation::kPreviousPage, highlight_last};
}

std::optional<CandidateNavigationRequest> Context::take_candidate_navigation() {
    std::optional<CandidateNavigationRequest> request = requested_navigation_;
    requested_navigation_.reset();
    return request;
}

bool Context::apply_next_page(TranslationResult&& result, int visible_count) {
    if (visible_count <= 0 || result.entries.empty() ||
        result.page_index != translation_.page_index + 1 ||
        result.page_offset != translation_.page_offset + visible_count) {
        return false;
    }
    PageHistoryEntry history;
    history.translation = std::move(translation_);
    history.visible_candidate_count = visible_count;
    previous_pages_.push_back(std::move(history));
    update_translation(std::move(result));
    return true;
}

bool Context::apply_previous_page(bool highlight_last) {
    if (previous_pages_.empty()) {
        return false;
    }
    PageHistoryEntry history = std::move(previous_pages_.back());
    highlight_count_after_page_change_ = highlight_last ? history.visible_candidate_count : 0;
    previous_pages_.pop_back();
    update_translation(std::move(history.translation));
    return true;
}

void Context::update_current_extent(CandidateExtent extent) {
    const int current_end =
        translation_.page_offset + static_cast<int>(translation_.entries.size());
    translation_.extent.known_count =
        extent.state == CandidateExtentState::kExhausted
            ? (std::max)(current_end, extent.known_count)
            : (std::max)(translation_.extent.known_count, extent.known_count);
    translation_.extent.state = extent.state;
    translation_.extent.complete = extent.complete;
}

const TranslationResult& Context::first_page_translation() const {
    return previous_pages_.empty() ? translation_ : previous_pages_.front().translation;
}

int Context::first_page_shown(int current_visible_count) const {
    return previous_pages_.empty() ? current_visible_count
                                   : previous_pages_.front().visible_candidate_count;
}

std::vector<CandidateEntry> Context::published_candidates(int current_visible_count) const {
    std::vector<CandidateEntry> out;
    const auto add = [&](const TranslationResult& page, int visible_count) {
        const int count =
            (std::min)((std::max)(0, visible_count), static_cast<int>(page.entries.size()));
        out.insert(out.end(), page.entries.begin(), page.entries.begin() + count);
    };
    for (const PageHistoryEntry& history : previous_pages_) {
        add(history.translation, history.visible_candidate_count);
    }
    add(translation_, current_visible_count);
    return out;
}

void Context::replace_candidate_sequence(TranslationResult&& result) {
    previous_pages_.clear();
    paging_state_ = {};
    visible_candidate_count = 0;
    update_translation(std::move(result));
}

void Context::move_to_next_candidate() {
    const int count = selectable_candidate_count();
    if (count <= 0 || translation_.aux_error) {
        return;
    }
    if (translation_.highlighted < count - 1) {
        ++translation_.highlighted;
        return;
    }
    request_next_page();
}

void Context::move_to_previous_candidate() {
    if (selectable_candidate_count() <= 0 || translation_.aux_error) {
        return;
    }
    if (translation_.highlighted > 0) {
        --translation_.highlighted;
        return;
    }
    request_previous_page(true);
}

void Context::cycle_highlight(bool backward) {
    const int count = selectable_candidate_count();
    if (count <= 0 || translation_.aux_error) {
        return;
    }
    const int current = translation_.highlighted;
    if (current < 0 || current >= count) {
        translation_.highlighted = backward ? count - 1 : 0;
    } else {
        translation_.highlighted = (current + (backward ? count - 1 : 1)) % count;
    }
}

} // namespace cxxime
