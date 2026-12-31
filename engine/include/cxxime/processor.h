// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_PROCESSOR_H_
#define CXXIME_PROCESSOR_H_

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>

#include <cxxime/aux_code.h>
#include <cxxime/context.h>
#include <cxxime/key_event.h>

namespace cxxime {

enum class ProcessResult {
    ACCEPTED,
    REJECTED,
    COMMITTED,
    CANDIDATE_SELECTED,
    TOGGLE_SHAPE,   // full/half shape toggle (shortcuts.shape_toggle)
    TOGGLE_PUNCT,   // Chinese/English punctuation toggle (shortcuts.punct_toggle)
    // The first KeyDown switches; repeats and the matching KeyUp are only consumed.
    SWITCH_INPUT_MODE,
    INPUT_MODE_SHORTCUT_HANDLED,
    // English mode style shortcut (word completion <-> letter by letter); same KeyDown/KeyUp
    // handling as SWITCH_INPUT_MODE.
    TOGGLE_ENGLISH_STYLE,
    // The same shortcut in Chinese mode: the next input style, full pinyin
    // -> Wubi -> shuangpin -> full pinyin (the server picks it, skipping what is missing).
    CYCLE_INPUT_STYLE,
    // Learning mode: Ctrl+1..9 asks for that candidate's translation (docs/learning-mode.md).
    // The server looks it up and calls Engine::commit_translation; never sent to the client.
    COMMIT_TRANSLATION,
};

enum class PageKey {
    kNone,
    kPrevious,
    kNext,
};

// The page a key turns to while candidates are shown: PageUp/PageDown, or the page keys of
// the context (shortcuts.page_up / page_down) pressed without Shift, Ctrl or Alt.
PageKey page_key(const KeyEvent& event, const Context& context);

// Tab / Shift+Tab (without Ctrl or Alt): the next / previous candidate on the page, going round
// (Context::cycle_highlight).
bool is_cycle_key(const KeyEvent& event);

// F1 aux codes: the lead key of advanced.aux_code_key ("`" or "/") or the gather key of
// aux_gather_key (also ","): its virtual key (VK_OEM_3, VK_OEM_2 or VK_OEM_COMMA, the physical key on
// any layout) and the character it puts into the text.
uint32_t aux_lead_vk(const std::string& aux_code_key);
char aux_lead_char(uint32_t lead_vk);

// Abstract processor interface
class IProcessor {
public:
    virtual ~IProcessor() = default;
    virtual bool accepts_code_key(const KeyEvent&, const Context&) const { return false; }
    virtual ProcessResult process_key(const KeyEvent& event, Context& context) = 0;
};

// Pinyin processor implementation
class PinyinProcessor : public IProcessor {
public:
    void set_shuangpin_enabled(bool enabled) { shuangpin_enabled_ = enabled; }
    // F1 aux codes (advanced.aux_code, aux_code_key, aux_code_scheme): whether the lead key starts
    // the aux state. Whether the scheme's data is there is asked at the key
    // (AuxCodeTable::shared(scheme_ref)).
    void set_aux_key_policy(bool enabled, uint32_t lead_vk, AuxScheme scheme, std::string scheme_ref) {
        aux_enabled_ = enabled;
        aux_lead_vk_ = lead_vk;
        aux_scheme_ = scheme;
        aux_scheme_ref_ = std::move(scheme_ref);
    }
    // Issue #93 (shuangpin, advanced.aux_direct): the gather key (aux_gather_key, never
    // the lead key) reads the two letters before it as the aux code (CompositionState::gather_aux).
    void set_gather_key(bool enabled, uint32_t gather_vk,
                        std::function<bool(const CompositionState&)> with_direct_letter = {}) {
        gather_enabled_ = enabled;
        gather_vk_ = gather_vk;
        gather_after_letter_ = std::move(with_direct_letter);
    }
    bool accepts_code_key(const KeyEvent& event, const Context& context) const override;
    ProcessResult process_key(const KeyEvent& event, Context& context) override;

    // Whether the lead key `event` starts the aux state now: on, the scheme's data loaded, a pinyin
    // composition typed as codes (not CapsLock's letters kept as typed).
    bool aux_lead_starts(const KeyEvent& event, const Context& context) const;
    // Issue #96: whether it starts the code of the character at the cursor, which is in the pinyin: as
    // aux_lead_starts, also with an aux code at the end.
    bool lead_corrects(const KeyEvent& event, const Context& context) const;
    // Whether the gather key `event` gathers now: as aux_lead_starts, and at least two keys (of one
    // syllable at least, after the last code inside the input) before the two letters it takes.
    bool gather_starts(const KeyEvent& event, const Context& context) const;

private:
    // Issue #96, tab_key "lock": Tab locks the highlighted candidate; with no letter typed since, it lets the
    // last locked character go again, one more each time.
    ProcessResult process_lock_key(Context& context) const;
    // The keys of the aux state (design §3.3), and of a code typed inside the input (#96); nothing when the key goes on as usual.
    std::optional<ProcessResult> process_aux_key(const KeyEvent& event, Context& context) const;
    // Whether `letter` goes on with the code being typed; else the code ends and the letter is pinyin
    // (#96): the code was ended, has the scheme's length, or no code of the scheme goes on so.
    bool joins_aux_code(char letter, const Context& context) const;
    // The common part of the three above: `vk` typed alone in a pinyin composition that can take an aux
    // code now, no code being typed inside the input.
    bool aux_key_usable(const KeyEvent& event, const Context& context, uint32_t vk) const;
    // Whether the aux state keeps the key out of the input: the lead key (it ends the code, #96), ; and
    // ', and the gather key (as the lead key) unless it is the
    // comma, which there commits and types a comma as always (#97).
    bool aux_state_eats(uint32_t vk) const;

    bool shuangpin_enabled_ = false;
    bool aux_enabled_ = false;
    uint32_t aux_lead_vk_ = 0;
    AuxScheme aux_scheme_ = AuxScheme::kComponents;
    std::string aux_scheme_ref_;  // advanced.aux_code_scheme as configured
    bool gather_enabled_ = false;
    uint32_t gather_vk_ = 0;
    std::function<bool(const CompositionState&)> gather_after_letter_;
};

} // namespace cxxime

#endif // CXXIME_PROCESSOR_H_
