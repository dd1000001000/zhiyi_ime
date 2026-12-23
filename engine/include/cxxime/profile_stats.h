// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Issue #78: the counts behind the Profile page (个人主页), kept per local day in
// %USERPROFILE%\zhiyi\profile_stats.json. Only numbers: never what was typed, never which
// program, never the time of day. docs/privacy.md lists every field.
//
// zhiyi-server is the only writer. It reads the file once at start (load), counts in memory, and
// writes the whole file back (flush) at most every profile.flush_seconds while something changed,
// and once more at exit. Settings clears it through the server (clear); with no server running it
// deletes the file itself.
//
// File format (version 1):
//   {"version": 1, "first_day": "2026-12-18", "latency_bounds_ms": [2, 5, ...],
//    "names": {"plugin:<id>": "<the plugin's name when last seen>"},
//    "days": {"2026-12-18": {
//      "typing": {"<hans|hant|en>": {"<method>": {"han": N, "latin": N, "commits": N}}},
//      "models": {"<builtin:<model>|plugin:<id>>": {
//          "word" / "sentence": {"use", "top", "helped"},  "next": {"shown", "taken", "first"},
//          "translate": {"use"},  "voice": {"use", "han"},
//          each scene also "lat": [one count per latency bucket] and "timeout"}}}}}
// Counts that are 0 are left out. Methods: full, shuangpin, zhuyin, jyutping, wubi, table:<id>,
// english, voice, next, translate.
//
// Days older than profile.keep_days are dropped, counted back from the earlier of today and the
// newest day the file had when it was loaded: a clock set years ahead does not wipe the real days.
#ifndef CXXIME_PROFILE_STATS_H_
#define CXXIME_PROFILE_STATS_H_

#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <json.hpp>

#include <cxxime/input_methods.h>

namespace cxxime {

struct Config;

class ProfileStats {
public:
    // The model scenes of the page.
    enum class Scene { kWord, kSentence, kNext, kTranslate, kVoice };

    static ProfileStats& instance();

    // Reads `path` (a missing or broken file starts empty) and writes there from now on.
    void load(const std::string& path);
    // profile.enabled / keep_days / flush_seconds / latency_bounds_ms.
    void configure(const Config& config);
    bool enabled() const;

    // Typing volume of one commit: its Chinese characters, Latin words and the commit itself
    // (only when it has either). Punctuation, symbols, emoji, digits and spaces are not counted.
    void count_commit(Language language, std::string_view method, std::string_view text);

    // Models, by provider "builtin:<model name>" or "plugin:<id>" (provider_key).
    // kWord / kSentence: the page had this provider's ✦ and the user picked a candidate; top: the
    // ✦ one; helped: the ✦ one, which the model moved up to the first place.
    void count_pick(const std::string& provider, Scene scene, bool top, bool helped);
    void count_next_shown(const std::string& provider);
    void count_next_taken(const std::string& provider, bool first);
    void count_translation(const std::string& provider);
    void count_voice(const std::string& provider, std::string_view text);
    void count_latency(const std::string& provider, Scene scene, std::uint32_t ms);
    void count_timeout(const std::string& provider, Scene scene);
    // A plugin's name, kept so the page can show it after the plugin is gone.
    void note_name(const std::string& provider, const std::string& name);
    static std::string provider_key(bool plugin, const std::string& id_or_model);

    // Writes the file when something changed: at most every flush_seconds, or now when `force`.
    // False only when writing failed (it is tried again later).
    bool flush(bool force);
    // Forgets every count and deletes the file. False when the file stays.
    bool clear();

    // Adds the counts of a backup's file: day by day and count by count the larger of the two, so
    // the same backup twice changes nothing; also while counting is switched off. False: `file` is
    // not such a file. *changed: something is to be written.
    bool merge(const nlohmann::json& file, bool* changed);

    // The file's content as it would be written now.
    nlohmann::json to_json() const;

    // The counting rules (tests).
    static std::uint64_t han_count(std::string_view text);
    static std::uint64_t latin_words(std::string_view text);

    // Tests: the local date ("YYYY-MM-DD") taken as today; empty = the clock. reset_for_testing
    // forgets everything (no file is touched) and stops writing until the next load.
    void set_today_for_testing(const std::string& day);
    void reset_for_testing();

private:
    using Counts = std::map<std::string, std::uint64_t>;
    struct SceneStats {
        Counts counts;
        std::vector<std::uint64_t> lat;  // latency_bounds_ms.size() + 1 buckets, empty = none
    };
    struct Day {
        std::map<std::string, std::map<std::string, Counts>> typing;      // language -> method
        std::map<std::string, std::map<std::string, SceneStats>> models;  // provider -> scene
    };

    ProfileStats() = default;
    std::string today_locked() const;
    Day& day_locked();
    SceneStats& scene_locked(const std::string& provider, Scene scene);
    bool counting_locked() const;
    void prune_locked();
    void drop_latencies_locked();
    nlohmann::json to_json_locked() const;
    void from_json_locked(const nlohmann::json& file);

    mutable std::mutex mutex_;  // the counts; held only briefly
    std::mutex io_mutex_;       // flush and clear: a clear never races a write of the old counts
    std::string path_;
    bool enabled_ = true;
    int keep_days_ = 400;
    int flush_seconds_ = 60;
    std::vector<int> bounds_ = {2, 5, 10, 20, 50, 100, 200, 500};
    std::string first_day_;
    std::map<std::string, std::string> names_;
    std::map<std::string, Day> days_;
    std::string prune_anchor_;  // the newest day of the file when loaded
    bool dirty_ = false;
    std::chrono::steady_clock::time_point last_flush_{};
    std::string today_for_testing_;
};

}  // namespace cxxime

#endif  // CXXIME_PROFILE_STATS_H_
