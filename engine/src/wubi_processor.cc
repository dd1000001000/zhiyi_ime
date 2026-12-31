// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/wubi_processor.h>

#include <windows.h>

namespace cxxime {

bool WubiProcessor::accepts_code_key(const KeyEvent& event, const Context& context) const {
    return keys_.types_code(plain_key_char(event), context.is_composing() && context.candidate_count() > 0);
}

ProcessResult WubiProcessor::process_key(const KeyEvent& event, Context& context) {
    if (event.is_key_up)
        return ProcessResult::REJECTED;

    uint32_t vk = event.keycode;

    // Escape: clear input
    if (vk == VK_ESCAPE) {
        context.reset();
        return ProcessResult::ACCEPTED;
    }

    if (context.edit_preedit(event)) {
        return ProcessResult::ACCEPTED;
    }

    // Space: select first candidate and commit
    if (vk == VK_SPACE) {
        if (context.is_composing() && context.candidate_count() > 0) {
            // 五笔模式：Space 选中第一候选（不高亮状态下）
            int index = context.highlighted() >= 0 ? context.highlighted() : 0;
            if (index < context.candidate_count()) {
                context.request_candidate_selection(index);
                return ProcessResult::CANDIDATE_SELECTED;
            }
        }
        if (context.is_composing()) {
            if (!sentence_input_) context.reset();
            return ProcessResult::ACCEPTED;
        }
        // 空输入时按 Space，透传给应用
        return ProcessResult::REJECTED;
    }

    // Tab / Shift+Tab: round the candidates on the page
    if (is_cycle_key(event)) {
        if (context.is_composing() && context.candidate_count() > 0) {
            context.cycle_highlight(event.is_shift());
            return ProcessResult::ACCEPTED;
        }
        return ProcessResult::REJECTED;
    }

    // Up/Down arrows: navigate candidates
    if (vk == VK_UP || vk == VK_DOWN) {
        if (context.is_composing() && context.candidate_count() > 0) {
            if (vk == VK_DOWN) {
                context.move_to_next_candidate();
            } else {
                context.move_to_previous_candidate();
            }
            return ProcessResult::ACCEPTED;
        }
        return ProcessResult::REJECTED;
    }

    // A code key that is not a letter (; , . / of some tables): before select and page keys (but a
    // key_binder select key picks while candidates show, TableKeys::types_code).
    const char key = plain_key_char(event);
    const bool letter = event.keycode >= 'A' && event.keycode <= 'Z';
    if (!letter && accepts_code_key(event, context)) {
        context.insert_preedit(key);
        return ProcessResult::ACCEPTED;
    }

    // Select keys (1-9 and 0 by default): key i picks candidate i of the page. 0 as the tenth key
    // picks only when the page has ten (a custom 0 elsewhere is an ordinary select key).
    int index = keys_.select_index(key);
    if (key == '0' && index == 9 &&
        !(context.is_composing() && context.selectable_candidate_count() >= 10)) {
        index = -1;
    }
    if (index >= 0) {
        if (context.is_composing() && context.candidate_count() > 0) {
            if (index < context.selectable_candidate_count()) {
                context.request_candidate_selection(index);
                return ProcessResult::CANDIDATE_SELECTED;
            }
            return ProcessResult::ACCEPTED;
        }
        if (!letter) return ProcessResult::REJECTED;
    }

    // PageUp / PageDown and the configured page keys: pagination
    if (const PageKey page = page_key(event, context); page != PageKey::kNone) {
        if (context.is_composing() && context.candidate_count() > 0) {
            if (page == PageKey::kNext) {
                context.request_next_page();
            } else {
                context.request_previous_page();
            }
            return ProcessResult::ACCEPTED;
        }
        return ProcessResult::REJECTED;
    }

    // Letter keys: append to buffer (a letter that is not a code key too, as Wubi 86 always did)
    if (vk >= 'A' && vk <= 'Z') {
        // User 2026-12-08: Shift+letter while composing types an uppercase letter, a literal letter
        // (Engine::translate_literal_letters).
        const bool upper = event.is_shift() && !event.is_caps_lock() && context.is_composing();
        char ch = upper ? static_cast<char>(vk) : static_cast<char>(vk - 'A' + 'a');
        context.insert_preedit(ch);
        return ProcessResult::ACCEPTED;
    }

    // Other keys: reject
    return ProcessResult::REJECTED;
}

} // namespace cxxime
