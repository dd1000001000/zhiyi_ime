// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
//
// Issue #62 Z4: the zhuyin (注音) processor (dev/design/issue62/settings/ZHUYIN_JYUTPING_DESIGN.zh-CN.md
// §1-§5; cxxime/zhuyin_input.h says how it rides on Traditional full pinyin).
//
// Keys, in this order: the layout's keys (symbols and tones), then while the candidate window is open
// 1-9 (never 0), Space (next page), Enter, the arrows; Space ends a syllable as the first tone, and once
// the syllables are finished opens the window or commits (zhuyin.space); Enter commits the sentence.
// Z5 (整句式): ← → Home End move the caret between the syllables, typing goes in at the caret, Backspace
// and Delete take the syllable before / after it; the window (Down, the second Space) lists the words
// before or after the caret (zhuyin.select_from; the engine lists them, Engine::refresh_zhuyin) and the
// one picked stays fixed; Tab (zhuyin.tab_break) cuts the sentence at the caret.
// Issue #103 (整句式): Up marks a word: then ← → Home End go by word and the window lists the marked one's words;
// any other key ends that and does what it always does at the caret.
// Z6 (逐字式, zhuyin.mode = char): a syllable ends only with a tone key or Space, then its window opens
// with its characters; a pick commits it, and so does typing the next syllable (Engine::process_key_event
// commits the highlighted one first).
#pragma once

#include <optional>
#include <string>
#include <vector>

#include <cxxime/input_methods.h>
#include <cxxime/processor.h>
#include <cxxime/zhuyin_input.h>

#include "zhuyin_layout.h"

namespace cxxime {

// The layout `id` of data/zhuyin_layouts.json (read once; data_path), 大千 for an id it does not have;
// null when the file cannot be read.
const ZhuyinLayout* shipped_zhuyin_layout(const std::string& id);

class ZhuyinProcessor : public IProcessor {
public:
    ZhuyinProcessor(ZhuyinLayout layout, const ZhuyinSettings& settings);

    // The layout's symbol and digit keys (and 0-9 while the window is open) are the processor's, not
    // punctuation, idle or not.
    bool accepts_code_key(const KeyEvent& event, const Context& context) const override;
    ProcessResult process_key(const KeyEvent& event, Context& context) override;

    // The syllables [first, caret) and the one being typed are these instead; the last, when it has no tone, is still
    // being typed. False (nothing changes) when their pinyin does not fit.
    bool replace_syllables(Context& context, std::size_t first, std::vector<ZhuyinComposition::Syllable> syllables);

private:
    // The symbols of the keys of a syllable being typed.
    ZhuyinSyllable symbols_of(const std::string& keys) const;
    // The syllable being typed is made of these keys.
    void set_typing(ZhuyinComposition& zhuyin, std::string keys);
    // The finished syllable `syllable` (tone typed or not), or nothing when it reads as no syllable.
    std::optional<ZhuyinComposition::Syllable> finish(const ZhuyinSyllable& syllable) const;
    // The pinyin layout: letters spelling several syllables, split into them (the tone goes on the last).
    bool finish_letters(const ZhuyinSyllable& syllable, std::vector<ZhuyinComposition::Syllable>* out) const;
    // Ends the syllable being typed into `zhuyin` (a key that does not fit it); false when it cannot.
    bool end_typing(ZhuyinComposition& zhuyin);
    // The pinyin layout, letters that are no syllables to their end (zhejiangon): ends those before the rest.
    bool end_first_letters(ZhuyinComposition& zhuyin);
    ProcessResult type_key(char key, Context& context);
    ProcessResult erase(Context& context);
    // The syllables into the composition's keys; false (nothing changes) when they do not fit.
    bool write_keys(Context& context) const;
    // Enter, or the second Space set to commit: what the composition shows (Context::commit_zhuyin; a candidate that is
    // all of it as a pick), followed by `suffix`.
    ProcessResult commit_sentence(Context& context, const std::string& suffix) const;
    // Down or the second Space: the candidate window opens (the syllable being typed ends first).
    void open_window(Context& context);
    // Z5: the keys of the open window while it lists the words at the caret (ZhuyinComposition::picks);
    // nothing when the key is not one of them (the window closes and the key goes on).
    std::optional<ProcessResult> pick_key(const KeyEvent& event, Context& context);
    // Z5: ← → Home End Delete Tab, with nothing in the window; Up marks the word before the caret.
    ProcessResult edit_key(uint32_t vk, Context& context);

    ZhuyinLayout layout_;
    bool tone_required_ = false;
    bool initials_only_ = true;
    bool space_commits_ = false;
    bool esc_closes_only_ = false;
    bool tab_breaks_ = false;
    bool by_char_ = false;  // 逐字式
    ZhuyinSyllable now_;  // the syllable being typed (the symbols of Context::zhuyin.typing_keys)
};

}  // namespace cxxime
