// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 记忆: which notes stand in the next prompt. They come before the text, and the model reads again all that follows the
// first difference (about 1 s for a whole text on a processor). While the text only grows, the notes of the last prompt
// therefore stay in their order, and new ones come behind them.
#ifndef CXXIME_SERVER_STEADY_NOTES_H_
#define CXXIME_SERVER_STEADY_NOTES_H_

#include <cstdint>
#include <string>

#include <cxxime/config.h>
#include <cxxime/memory_finder.h>

class SteadyNotes {  // one for each kind of prompt; the caller's lock
public:
    // `found`: for the question now, within `limits` (notes_per_prompt, found_per_prompt, prompt_chars). `text`: what follows the notes in
    // the prompt, without the typed keys. `tag`: the prompt's. `revision`: MemoryStore::revision(), asked before the notes.
    // Returns what goes into the prompt: every found one is in it.
    const cxxime::FoundMemories& next(cxxime::FoundMemories found, const std::string& tag, const std::string& text,
                                      std::uint64_t revision, const cxxime::Config::UniConfig::Memory& limits);
    void clear() { *this = {}; }

private:
    bool grows(const std::string& text) const;

    cxxime::FoundMemories notes_;
    std::string tag_, text_;
    std::uint64_t revision_ = 0;  // 0: no prompt yet
};

#endif  // CXXIME_SERVER_STEADY_NOTES_H_
