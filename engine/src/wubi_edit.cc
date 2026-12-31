// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/engine.h>

#include <algorithm>
#include <windows.h>

#include <cxxime/input_limits.h>
#include <cxxime/wubi_translator.h>

namespace cxxime {

// The original page and the typed codes are unchanged while the user inspects a group.
// Only an explicit cancellation restores the previous sentence.
bool Engine::show_wubi_edit(CompositionPresentation& shown) const {
    if (!wubi_edit_ || wubi_edit_->revision != context_.preedit_revision()) return false;
    const auto& edit = *wubi_edit_;
    const auto& words = std::get<TextSelectionAction>(edit.sentence.selection).wubi_words;
    auto preview = shown;
    preview.display_preedit.resize(preview.display_converted_prefix_bytes);
    for (std::size_t i = 0; i < words.size(); ++i) {
        const auto start = preview.display_preedit.size();
        preview.display_preedit += words[i].word.text;
        if (i == edit.group) {
            preview.focused_preedit_start_bytes = start;
            preview.focused_preedit_end_bytes = preview.display_preedit.size();
            preview.display_cursor_bytes = preview.focused_preedit_end_bytes;
        }
    }
    if (!preview.fits_transport()) return false;
    shown = std::move(preview);
    return true;
}

void Engine::leave_wubi_edit(bool cancel) {
    auto& edit = *wubi_edit_;
    if (!cancel) {
        wubi_choices_ = std::get<TextSelectionAction>(edit.sentence.selection).wubi_words;
        edit.original.entries.front() = std::move(edit.sentence);
        edit.original.highlighted = 0;
    }
    context_.replace_candidate_sequence(std::move(edit.original));
    wubi_edit_.reset();
}

// Keep manual choices only for the unchanged leading groups of this composition.
// A short final code followed by another letter is a different group.
void Engine::restore_wubi_choices(const std::string& input, TranslationResult& result) {
    std::size_t count = 0, offset = 0;
    for (const auto& part : wubi_choices_) {
        const auto& code = part.word.code;
        if (input.compare(offset, kMaxWubiCodeLength, code) != 0) break;
        offset += code.size();
        ++count;
    }
    wubi_choices_.resize(count);
    for (auto& entry : result.entries) {
        auto* action = std::get_if<TextSelectionAction>(&entry.selection);
        if (!action || action->wubi_words.empty()) continue;
        auto& words = action->wubi_words;
        std::string text;
        for (std::size_t i = 0; i < words.size(); ++i) {
            text += i < count && wubi_choices_[i].picked ? wubi_choices_[i].word.text : words[i].word.text;
        }
        if (text.size() >= kCandidateTextCapacity) continue;
        for (std::size_t i = 0; i < (std::min)(count, words.size()); ++i)
            if (wubi_choices_[i].picked) words[i] = wubi_choices_[i];
        entry.candidate.text = action->text = std::move(text);
    }
}

void Engine::refresh_wubi_edit() {
    const auto& edit = *wubi_edit_;
    TranslationResult page;
    page.page_size = (std::max)(1, runtime_->config().page_size);
    page.highlighted = 0;
    if (edit.options.empty()) {
        page.entries.push_back(edit.sentence);
        page.extent = make_candidate_extent(1, 1, false);
    } else {
        page.page_index = static_cast<int>(edit.offsets.size()) - 1;
        page.page_offset = edit.offsets.back();
        const int count = static_cast<int>(edit.options.size());
        const int end = (std::min)(count, page.page_offset + page.page_size);
        for (int i = page.page_offset; i < end; ++i) {
            const Candidate& word = edit.options[i];
            // A local option must never be able to commit the whole composition.
            auto entry = make_text_candidate_entry(word, word.code.size(), word.code);
            entry.hint = word.code;
            page.entries.push_back(std::move(entry));
        }
        page.extent = make_candidate_extent(count, end, false);
    }
    context_.replace_candidate_sequence(std::move(page));
    context_.expand_allowed = false;
}

bool Engine::pick_wubi_edit(int index) {
    if (!wubi_edit_ || wubi_edit_->revision != context_.preedit_revision() ||
        wubi_edit_->options.empty() || index < 0 || index >= context_.candidate_count()) return false;
    auto& edit = *wubi_edit_;
    const auto& selected = edit.options[edit.offsets.back() + index];
    auto& action = std::get<TextSelectionAction>(edit.sentence.selection);
    auto& word = action.wubi_words[edit.group];
    const auto prefix = derive_composition_presentation(context_.composition()).display_converted_prefix_bytes;
    if (prefix + action.text.size() - word.word.text.size() + selected.text.size() >= kCandidateTextCapacity) return false;
    if (word.word.text != selected.text) word = {selected, true};
    action.text.clear();
    for (const auto& part : action.wubi_words) action.text += part.word.text;
    edit.sentence.candidate.text = action.text;
    edit.options.clear();
    edit.offsets.clear();
    refresh_wubi_edit();
    return true;
}

std::optional<ProcessResult> Engine::edit_wubi_sentence(const KeyEvent& event) {
    constexpr auto handled = ProcessResult::ACCEPTED;
    if (wubi_edit_ && wubi_edit_->revision != context_.preedit_revision()) wubi_edit_.reset();
    if (event.is_key_up) return std::nullopt;
    const auto key = event.keycode;
    if (!wubi_edit_) {
        if (key != VK_UP || !runtime_ || !runtime_->config().wubi_sentence_input() ||
            event.is_ctrl() || event.is_shift() || event.is_alt() || context_.page_index() != 0 ||
            context_.composition_scheme() != CompositionScheme::kWubi || context_.highlighted() > 0 ||
            expanded_panel_current()) return std::nullopt;
        const CandidateEntry* first = context_.candidate_entry(0);
        const auto* action = first ? std::get_if<TextSelectionAction>(&first->selection) : nullptr;
        if (!action || action->wubi_words.size() < 2 ||
            action->consumed_input_bytes != context_.active_input().size()) return std::nullopt;
        const auto prefix = derive_composition_presentation(context_.composition()).display_converted_prefix_bytes;
        if (prefix + action->text.size() >= kCandidateTextCapacity) return std::nullopt;
        auto& edit = wubi_edit_.emplace();
        edit.original = context_.translation();
        edit.sentence = *first;
        edit.revision = context_.preedit_revision();
        edit.group = action->wubi_words.size() - 1;
        refresh_wubi_edit();
        return handled;
    }
    // Translation shortcuts must never address the hidden sentence page.
    if (event.is_ctrl() && !event.is_alt() && !event.is_shift() && key >= '0' && key <= '9' &&
        learning_number_keys() && (!wubi_edit_->options.empty() || handled_shortcut_key_ == key)) {
        ascii_composer_.end_tap();
        if (handled_shortcut_key_ == key) return ProcessResult::INPUT_MODE_SHORTCUT_HANDLED;
        handled_shortcut_key_ = key;
        const int index = key == '0' ? 9 : static_cast<int>(key - '1');
        if (index < context_.selectable_candidate_count()) pick_wubi_edit(index);
        return handled;
    }
    if (event.is_ctrl() || event.is_alt() || event.is_shift()) {
        leave_wubi_edit(false);
        return std::nullopt;
    }
    auto& edit = *wubi_edit_;
    const auto& words = std::get<TextSelectionAction>(edit.sentence.selection).wubi_words;
    const bool listing = !edit.options.empty();
    context_.expand_allowed = false;
    if (listing) {
        if (key == VK_ESCAPE || key == VK_UP) {
            edit.options.clear();
            edit.offsets.clear();
            refresh_wubi_edit();
            return handled;
        }
        int index = table_keys_.select_index(plain_key_char(event));
        if (key == VK_RETURN || key == VK_SPACE) index = context_.highlighted();
        if (index >= 0) {
            if (index < context_.selectable_candidate_count()) pick_wubi_edit(index);
            return handled;
        }
        const PageKey turn = page_key(event, context_);
        const int visible = context_.selectable_candidate_count();
        const int current = context_.highlighted();
        const bool forward = key == VK_RIGHT || key == VK_DOWN || key == VK_TAB;
        if (turn != PageKey::kNone || forward || key == VK_LEFT) {
            const int next = edit.offsets.back() + visible;
            if (turn == PageKey::kNone && forward && current + 1 < visible)
                ++context_.translation().highlighted;
            else if (key == VK_LEFT && current > 0)
                --context_.translation().highlighted;
            else if ((forward || turn == PageKey::kNext) && visible && next < static_cast<int>(edit.options.size())) {
                edit.offsets.push_back(next);
                refresh_wubi_edit();
            } else if ((key == VK_LEFT || turn == PageKey::kPrevious) && edit.offsets.size() > 1) {
                edit.offsets.pop_back();
                refresh_wubi_edit();
            }
            return handled;
        }
    } else {
        if (key == VK_LEFT || key == VK_RIGHT || key == VK_HOME || key == VK_END) {
            if (key == VK_LEFT && edit.group) --edit.group;
            if (key == VK_RIGHT && edit.group + 1 < words.size()) ++edit.group;
            if (key == VK_HOME) edit.group = 0;
            if (key == VK_END) edit.group = words.size() - 1;
            return handled;
        }
        if (key == VK_UP) return handled;
        if (key == VK_DOWN) {
            auto* table = dynamic_cast<WubiTranslator*>(translator_.get());
            if (!table) return handled;
            const auto& code = words[edit.group].word.code;
            edit.options = table->exact_candidates(code, 1024);
            if (!edit.options.empty()) {
                edit.offsets.push_back(0);
                refresh_wubi_edit();
            }
            return handled;
        }
        if (key == VK_RETURN || key == VK_SPACE || table_keys_.select_index(plain_key_char(event)) == 0) {
            if (!finalize_selection(edit.sentence)) return handled;
            wubi_edit_.reset();
            apply_commit_learning_plan();
            return ProcessResult::COMMITTED;
        }
    }
    if (table_keys_.select_index(plain_key_char(event)) >= 0) return handled;
    leave_wubi_edit(key == VK_ESCAPE);
    if (key == VK_ESCAPE) return handled;
    return std::nullopt;
}

}  // namespace cxxime
