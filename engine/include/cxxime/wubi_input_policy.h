// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_WUBI_INPUT_POLICY_H_
#define CXXIME_WUBI_INPUT_POLICY_H_

#include <cstddef>
#include <cstdint>
#include <string>

#include <cxxime/candidate_selection.h>
#include <cxxime/config.h>
#include <cxxime/translation_result.h>

namespace cxxime {

enum class WubiFifthKeyAction {
    kNone,
    kCommitFirstAndRestart,
    kRestartAfterMiss,
};

// The table method's code rules (issue #76: Wubi 86 and the other tables), from config.table and
// the full code length (full_code_length: Wubi 86's 4).
class WubiInputPolicy {
public:
    // One more code key after a full code. `code_key`: the table's code key typed (a plain key,
    // table_keys.h), 0 for any other key.
    static WubiFifthKeyAction fifth_key_action(CompositionScheme scheme,
                                               const std::string& active_input,
                                               std::size_t cursor,
                                               const TranslationResult& result,
                                               const Config& config,
                                               char code_key);

    static bool should_auto_commit(CompositionScheme scheme,
                                   const std::string& active_input,
                                   const TranslationResult& result,
                                   const Config& config);

    // empty_code "clear": a code without candidates goes at once.
    static bool should_clear_empty_code(CompositionScheme scheme,
                                        const TranslationResult& result,
                                        const Config& config);
};

} // namespace cxxime

#endif // CXXIME_WUBI_INPUT_POLICY_H_
