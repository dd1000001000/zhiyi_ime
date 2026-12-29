// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Issue #64: the inputs the user committed as typed (Enter, Shift, the temporary English mode, any
// commit of the letters) while a typo correction was shown for them (pinyin_typo.h): the user meant
// those keys, so the same input is not corrected again (a longer or shorter one still is).
// Issue #126: likewise the shuangpin keys for which the user picked the reading that was not first, with direct aux
// codes or without: that one goes first the next time (Engine::aux_reading_leads).
// Kept in learning_typo.txt with the candidate preferences: a line "<kind> <keys>" each, oldest first, at most
// kTypoSuppressionLines (the oldest go). Lines of other kinds are skipped when read, so a later
// version may add some (a "p" line for the user's own typos) without a new format.
#ifndef CXXIME_TYPO_SUPPRESSIONS_H_
#define CXXIME_TYPO_SUPPRESSIONS_H_

#include <cstddef>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_set>

namespace cxxime {

inline constexpr std::size_t kTypoSuppressionLines = 2048;

class TypoSuppressions {
public:
    enum class Kind : char {
        kAsTyped = 's',     // issue #64: not corrected again
        kAuxFirst = 'a',    // issue #126: the reading with aux codes first
        kUsualFirst = 'u',  // the usual one
    };

    // Reads `path` (a missing file: none) and saves there from then on.
    bool load(const std::string& path);
    // Writes the lines when they changed since the last load or save; none, an empty file (a backup
    // then leaves it out). True without a path (tools, tests: nothing to save).
    bool save();
    // User data import and export: every line "<kind> <text>", the text of the kinds above 1 to 64 lowercase
    // letters, or ';' too in shuangpin's (empty contents too).
    static bool validate_contents(const std::string& contents);
    // Takes the inputs of `contents` (a learning_typo.txt of a backup) not yet listed, after the
    // others (importing twice changes nothing); saves. `imported_count`: its lines of the kinds above. False when
    // the contents are not valid.
    bool merge_contents_and_save(const std::string& contents, std::size_t* imported_count);
    // Clear learning data.
    bool clear_and_save();
    // In memory only, until the next save(). add: false when `input` was listed already (then it
    // stays where it is); remove: Backspace right after the commit takes an add back.
    bool add(const std::string& input) { return set(input, Kind::kAsTyped, true); }
    void remove(const std::string& input) { set(input, Kind::kAsTyped, false); }
    bool contains(const std::string& input, Kind kind = Kind::kAsTyped) const;
    // Lists `input` or takes it out; false when nothing changed.
    bool set(const std::string& input, Kind kind, bool listed);

private:
    void add_locked(const std::string& line);  // mu_ held; drops the oldest past the limit

    mutable std::mutex mu_;
    std::mutex save_mu_;  // one save at a time (the saver, a backup, clear, merge)
    std::string path_;
    std::deque<std::string> lines_;  // "<kind> <keys>", oldest first
    std::unordered_set<std::string> listed_;
    bool dirty_ = false;  // lines not yet written
};

}  // namespace cxxime

#endif  // CXXIME_TYPO_SUPPRESSIONS_H_
