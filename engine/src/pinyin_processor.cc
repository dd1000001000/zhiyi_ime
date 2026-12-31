// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/processor.h>

#include <windows.h>

#include <algorithm>
#include <memory>
#include <optional>

namespace cxxime {

uint32_t aux_lead_vk(const std::string& aux_code_key) {
    if (aux_code_key == "/") return VK_OEM_2;
    return aux_code_key == "," ? VK_OEM_COMMA : VK_OEM_3;
}

char aux_lead_char(uint32_t lead_vk) {
    if (lead_vk == VK_OEM_2) return '/';
    return lead_vk == VK_OEM_COMMA ? ',' : '`';
}

// Issue #93: the gather key takes two letters (a two-key code; one letter needs no key: vfj).
constexpr std::size_t kGatheredLetters = 2;

bool PinyinProcessor::aux_lead_starts(const KeyEvent& event, const Context& context) const {
    return !context.aux_active() && aux_key_usable(event, context, aux_lead_vk_);
}

bool PinyinProcessor::lead_corrects(const KeyEvent& event, const Context& context) const {
    return context.preedit_cursor() < context.active_input().size() && aux_key_usable(event, context, aux_lead_vk_);
}

bool PinyinProcessor::gather_starts(const KeyEvent& event, const Context& context) const {
    if (!gather_enabled_ || context.aux_active() || !aux_key_usable(event, context, gather_vk_)) return false;
    // After the last code inside the input (#96), or from its start: two keys of the code at least, a
    // whole number of syllables (an even count), then the two letters (never ';', a shuangpin final in
    // some schemes).
    const std::string& input = context.active_input();
    const std::size_t keys = input.size() - context.composition().active().last_mark();
    if (keys < kGatheredLetters + 2 || context.preedit_cursor() != input.size() ||
        !std::all_of(input.end() - kGatheredLetters, input.end(), [](char ch) { return ch >= 'a' && ch <= 'z'; })) {
        return false;
    }
    if (keys % 2 == 0) return true;
    // An earlier three-key syllable (uia + uibd/) makes this span odd.
    // Leave punctuation alone unless the preceding code really has such a reading.
    return keys >= 7 && gather_after_letter_ && gather_after_letter_(context.composition());
}

bool PinyinProcessor::aux_key_usable(const KeyEvent& event, const Context& context, uint32_t vk) const {
    if (!aux_enabled_ || vk == 0 || event.keycode != vk || event.is_key_up ||
        event.is_shift() || event.is_ctrl() || event.is_alt() || !context.is_composing() ||
        context.correcting() || context.composition_scheme() != CompositionScheme::kPinyin ||
        context.active_input().empty() ||
        context.commit_source() == CommitSource::kRawCodePreserveCase) {
        return false;
    }
    // CapsLock's append style: the key joins the raw letters. commit_source alone does not tell
    // (Engine::take_commit_text_with_source puts kRawCode back while composing); the letters it
    // typed keep their case, which pinyin letters never have (Shift+letter is lower case).
    if ((event.is_caps_lock() && context.caps_lock_style == AsciiModeSwitchStyle::APPEND) ||
        std::any_of(context.active_input().begin(), context.active_input().end(),
                    [](char ch) { return ch >= 'A' && ch <= 'Z'; })) {
        return false;
    }
    // Loaded by the server on its own thread; null until then (the key then does what it did).
    const std::shared_ptr<const AuxCodeTable> table = AuxCodeTable::shared(aux_scheme_ref_);
    return table && table->ready_for(aux_scheme_ref_);
}

bool PinyinProcessor::aux_state_eats(uint32_t vk) const {
    return vk == aux_lead_vk_ || vk == VK_OEM_1 || vk == VK_OEM_7 ||
           (gather_enabled_ && vk == gather_vk_ && vk != VK_OEM_COMMA);
}

// Symbol keys that belong to the code while composing, not punctuation: ; in Shuangpin (a zero
// initial in some schemes), the apostrophe separating syllables in full pinyin (xi'an).
bool PinyinProcessor::accepts_code_key(const KeyEvent& event, const Context& context) const {
    if (event.is_shift() || event.is_ctrl() || event.is_alt() || !context.is_composing()) {
        return false;
    }
    if (context.only_converted()) return false;  // no syllable begun: punctuation, as with nothing typed
    // F1: in the aux state the lead key, ; and ' are eaten here (#93: and the gather key); the lead
    // key starts it, the gather key gathers.
    if (context.aux_active() || context.correcting()) {
        return aux_state_eats(event.keycode);
    }
    if (aux_lead_starts(event, context) || gather_starts(event, context)) {
        return true;
    }
    return event.keycode == (shuangpin_enabled_ ? VK_OEM_1 : VK_OEM_7);
}

bool PinyinProcessor::joins_aux_code(char letter, const Context& context) const {
    const std::string& code = context.code_typed();
    if (!(context.aux_open() || context.correcting()) || code.size() >= aux_code_max_length(aux_scheme_ref_)) return false;
    const std::shared_ptr<const AuxCodeTable> table = AuxCodeTable::shared(aux_scheme_ref_);
    return code.empty() || !table || table->has_code_starting_with(code + letter, aux_scheme_);
}

std::optional<ProcessResult> PinyinProcessor::process_aux_key(const KeyEvent& event,
                                                              Context& context) const {
    const uint32_t vk = event.keycode;
    if (event.is_ctrl() || event.is_alt()) {
        return std::nullopt;
    }
    // The code and the first pinyin key after it still read as lowercase (another code may
    // follow). Keep their actual case for the raw candidate and Enter (#145).
    if (is_letter_key(vk)) {
        const char letter = static_cast<char>(vk - 'A' + 'a');
        const bool upper = event.is_shift() != event.is_caps_lock();
        if (joins_aux_code(letter, context)) {
            context.append_aux(letter, aux_code_max_length(aux_scheme_ref_), upper);
        } else {
            context.insert_preedit(letter, upper);
        }
        return ProcessResult::ACCEPTED;
    }
    if (!event.is_shift() && aux_state_eats(vk)) {  // not into the input
        const bool ends_code = vk == aux_lead_vk_ || vk == gather_vk_;
        if (ends_code && !context.code_typed().empty()) context.close_aux(true, aux_lead_char(vk));
        return ProcessResult::ACCEPTED;
    }
    if (context.aux_error() &&
        (vk == VK_SPACE || is_digit_key(vk) || is_cycle_key(event) || vk == VK_UP || vk == VK_DOWN)) {
        return ProcessResult::ACCEPTED;  // nothing to commit, choose or highlight
    }
    return std::nullopt;
}

ProcessResult PinyinProcessor::process_lock_key(Context& context) const {
    // Another candidate highlighted since the last release is a choice made: it is locked.
    const bool releasing = context.composition().released() && context.page_index() == 0 && context.highlighted() <= 0;
    if (context.only_converted() || releasing) {
        context.release_last_character();
        return ProcessResult::ACCEPTED;
    }
    const Candidate* candidate = context.candidate(context.highlighted());
    // A custom phrase (an address, a phone number) stays out: a locked part is the context the models read.
    const bool phrase = candidate && candidate->source == CandidateSource::kPhrase && !candidate->literal_letters;
    return candidate && !phrase && context.request_candidate_selection(context.highlighted(), /*lock=*/true)
               ? ProcessResult::CANDIDATE_SELECTED
               : ProcessResult::ACCEPTED;
}

ProcessResult PinyinProcessor::process_key(const KeyEvent& event, Context& context) {
    if (event.is_key_up)
        return ProcessResult::REJECTED;

    uint32_t vk = event.keycode;

    // Escape: clear input
    if (vk == VK_ESCAPE) {
        context.reset();
        return ProcessResult::ACCEPTED;
    }

    // F1 aux codes: the keys of the aux state, and the lead key starting it (the cursor goes to the
    // end; with no room for it the key is eaten). With the cursor in the pinyin: Engine::process_character_key.
    if (context.aux_active() || context.correcting()) {
        if (const std::optional<ProcessResult> aux = process_aux_key(event, context)) {
            return *aux;
        }
    } else if (aux_lead_starts(event, context)) {
        context.enter_aux(aux_lead_char(aux_lead_vk_));
        return ProcessResult::ACCEPTED;
    } else if (gather_starts(event, context)) {
        context.gather_aux(aux_lead_char(gather_vk_), kGatheredLetters);
        return ProcessResult::ACCEPTED;
    } else if (context.aux_error() && !event.is_ctrl() && !event.is_alt() &&
               (vk == VK_SPACE || is_digit_key(vk) || is_cycle_key(event) || vk == VK_UP || vk == VK_DOWN) &&
               !(is_digit_key(vk) && !event.is_shift() &&
                 (vk == '0' ? 9 : static_cast<int>(vk) - '1') == context.aux_error_literal_index())) {
        // User 2026-12-08: uppercase letters read as an aux code that no candidate matches
        // (Engine::translate_literal_letters): the same error state, nothing to choose but the literal
        // sentence at the end of page 1, by its number (Context::aux_error_literal_index).
        return ProcessResult::ACCEPTED;
    }

    if (context.edit_preedit(event)) {
        return ProcessResult::ACCEPTED;
    }

    if (context.tab_locks && context.is_composing() && context.composition_scheme() == CompositionScheme::kPinyin &&
        is_cycle_key(event) && !event.is_shift()) {
        return process_lock_key(context);
    }
    // The keys that move in a list have none to move in after a locked part, and the program must not get them with
    // the composition open.
    if (context.only_converted() && (is_cycle_key(event) || vk == VK_UP || vk == VK_DOWN || vk == VK_PRIOR ||
                                     vk == VK_NEXT)) {
        return ProcessResult::ACCEPTED;
    }

    // Space: the highlighted candidate; with none, what was typed stays, as in the error state of aux codes
    if (vk == VK_SPACE) {
        // Every key typed is locked or picked already, also with the letters after a picked part deleted.
        if (context.composition().has_converted_segments() && context.active_input().empty()) {
            return context.finalize_raw(CommitSource::kCandidate) ? ProcessResult::COMMITTED : ProcessResult::ACCEPTED;
        }
        if (context.is_composing() &&
            context.commit_source() == CommitSource::kRawCodePreserveCase) {
            return context.finalize_raw(CommitSource::kRawCodePreserveCase)
                       ? ProcessResult::COMMITTED
                       : ProcessResult::ACCEPTED;
        }
        if (context.is_composing() && context.candidate_count() > 0) {
            const int index = context.highlighted();
            if (index >= 0 && index < context.candidate_count()) {
                context.request_candidate_selection(index);
                return ProcessResult::CANDIDATE_SELECTED;
            }
        }
        if (context.is_composing()) {
            // Append mode: commit buffer text
            if (event.is_caps_lock() && context.caps_lock_style == AsciiModeSwitchStyle::APPEND) {
                return context.finalize_raw(CommitSource::kRawCodePreserveCase)
                           ? ProcessResult::COMMITTED
                           : ProcessResult::ACCEPTED;
            }
            return ProcessResult::ACCEPTED;
        }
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

    // Number keys 1-9: select candidate by index
    // 1-9 select the first nine candidates; 0 selects the tenth when the page has ten.
    if ((is_digit_key(vk) && vk >= '1' && vk <= '9') ||
        (vk == '0' && context.is_composing() && context.selectable_candidate_count() >= 10)) {
        if (context.is_composing() && context.candidate_count() > 0) {
            int index = vk == '0' ? 9 : vk - '1';
            if (index < context.selectable_candidate_count()) {
                context.request_candidate_selection(index);
                return ProcessResult::CANDIDATE_SELECTED;
            }
            return ProcessResult::ACCEPTED;
        }
        // If not composing, let the number pass through
        return ProcessResult::REJECTED;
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

    // Letter keys: append to pinyin buffer
    if (is_letter_key(vk)) {
        char ch;
        // Append mode with CapsLock: preserve original case
        if (event.is_caps_lock() && context.caps_lock_style == AsciiModeSwitchStyle::APPEND) {
            ch = static_cast<char>(vk);  // uppercase VK code
            if (event.is_shift())
                ch = static_cast<char>(vk - 'A' + 'a');  // Shift+CapsLock → lowercase
            context.set_commit_source(CommitSource::kRawCodePreserveCase);
            context.clear_translation();
            context.reset_pagination();
        } else if (event.is_shift() && !event.is_caps_lock() && context.is_composing()) {
            // User 2026-12-08: Shift+letter while composing types an uppercase letter, a literal
            // letter (or, aux codes on, an aux code right after the code): Engine::
            // translate_literal_letters.
            ch = static_cast<char>(vk);
        } else {
            ch = static_cast<char>(vk - 'A' + 'a');  // force lowercase
        }
        context.insert_preedit(ch);
        return ProcessResult::ACCEPTED;
    }

    // An apostrophe in full pinyin separates two syllables (xi'an: 西安, not 先), as in Rime and
    // Microsoft Pinyin; it was a Chinese quotation mark that committed the first candidate.
    // Only after a letter: not to start the input, nor twice in a row, nor after an aux code, which
    // separates them already (#96).
    if (accepts_code_key(event, context) && !shuangpin_enabled_) {
        const std::string& input = context.active_input();
        const std::size_t cursor = context.preedit_cursor();
        if (cursor > 0 && cursor <= input.size() && input[cursor - 1] != '\'' &&
            !context.composition().active().mark_at(cursor) &&
            (cursor == input.size() || input[cursor] != '\'')) {
            context.insert_preedit('\'');
        }
        return ProcessResult::ACCEPTED;
    }

    if (accepts_code_key(event, context)) {
        context.insert_preedit(';');
        return ProcessResult::ACCEPTED;
    }

    // Other keys: reject (pass to system)
    return ProcessResult::REJECTED;
}

} // namespace cxxime
