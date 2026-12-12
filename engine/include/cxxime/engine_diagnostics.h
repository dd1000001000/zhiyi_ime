// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Diagnostics for the tests and laya_smoke: what an Engine's pages hold, read from outside. The IME
// does not use them.
#ifndef CXXIME_ENGINE_DIAGNOSTICS_H_
#define CXXIME_ENGINE_DIAGNOSTICS_H_

#include <string>
#include <vector>

#include <cxxime/translation_result.h>

namespace cxxime {

class Engine;
class PinyinTranslator;

struct EngineDiagnostics {
    // Each entry of the page shown: P a part of the input, W the whole of it (X an extension word), R a
    // rare character (either), e an emoji or symbol, o anything else.
    static std::string candidate_kinds(const Engine& engine);
    // The page offset from which long pinyin's later pages read the whole input only (the sentences past
    // the first few); -1 when not on such pages.
    static int paging_late_begin(const Engine& engine);
    // How many entries a complete paging pool holds that the pages shown so far did not show (`entries`,
    // if given: those entries, in the pool's order). Builds a pool; changes no page. Long pinyin's later
    // pages (C) count the entries they add that the pool lacks too (the first sentence without its last
    // word, a part a model or plugin wrote), after the pool's.
    static int unshown_paging_entries(Engine& engine, std::vector<CandidateEntry>* entries = nullptr);
    // The extension words (later_pages.h is_extension_word) the translator's ordinary lists of the input
    // hold, limit 8 to 421 by 7 and 800 to 12800, scan effort 0 to 5 (what the pages before issue #57
    // could show).
    static std::vector<std::string> listed_extension_words(Engine& engine);
    // The next `cut_builds` paging pool builds with a deadline count as cut by it; `deadline_passed`:
    // every key's deadline has passed before it is handled (the deadline must be on).
    static void set_paging_test_hooks(Engine& engine, int cut_builds, bool deadline_passed);
    // The pinyin translator (null in another mode): issue #64's sweep sets its typo gate
    // (set_typo_composer_weight) and reads its typo work. Valid until the engine's settings change.
    static PinyinTranslator* pinyin_translator(Engine& engine);
};

}  // namespace cxxime

#endif  // CXXIME_ENGINE_DIAGNOSTICS_H_
