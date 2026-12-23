// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/profile_stats.h>

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <ctime>

#include <cxxime/config.h>
#include <cxxime/utf8_path.h>

#include "user_data_file.h"

namespace cxxime {

namespace {

constexpr int kVersion = 1;
constexpr std::uint64_t kMaxFileBytes = 64ull * 1024 * 1024;
constexpr const char* kSceneNames[] = {"word", "sentence", "next", "translate", "voice"};

const char* language_key(Language language) {
    switch (language) {
    case Language::kHant: return "hant";
    case Language::kEnglish: return "en";
    default: return "hans";
    }
}

// Reads one UTF-8 code point at `i` and moves past it; a broken byte reads as U+FFFD.
char32_t next_code_point(std::string_view text, std::size_t& i) {
    const unsigned char c = static_cast<unsigned char>(text[i++]);
    int extra = c < 0x80 ? 0 : (c >> 5) == 0x6 ? 1 : (c >> 4) == 0xE ? 2 : (c >> 3) == 0x1E ? 3 : -1;
    if (extra < 0) return 0xFFFD;
    char32_t cp = extra == 0 ? c : extra == 1 ? (c & 0x1F) : extra == 2 ? (c & 0x0F) : (c & 0x07);
    for (; extra > 0; --extra) {
        if (i >= text.size() || (static_cast<unsigned char>(text[i]) >> 6) != 0x2) return 0xFFFD;
        cp = (cp << 6) | (static_cast<unsigned char>(text[i++]) & 0x3F);
    }
    return cp;
}

// CJK unified ideographs (and their extensions and compatibility forms).
bool is_han(char32_t cp) {
    return (cp >= 0x3400 && cp <= 0x4DBF) || (cp >= 0x4E00 && cp <= 0x9FFF) ||
           (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0x20000 && cp <= 0x323AF);
}

// Latin letters: ASCII, Latin-1 and Latin Extended-A/B, and the full-width ones.
bool is_latin_letter(char32_t cp) {
    return (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') ||
           (cp >= 0xC0 && cp <= 0x24F && cp != 0xD7 && cp != 0xF7) ||
           (cp >= 0xFF21 && cp <= 0xFF3A) || (cp >= 0xFF41 && cp <= 0xFF5A);
}

// "YYYY-MM-DD" -> days since 1970-01-01; -1 when it is not a date.
long long day_number(const std::string& day) {
    int y = 0, m = 0, d = 0;
    if (day.size() != 10 || std::sscanf(day.c_str(), "%4d-%2d-%2d", &y, &m, &d) != 3 || m < 1 ||
        m > 12 || d < 1 || d > 31) {
        return -1;
    }
    // Howard Hinnant's days_from_civil.
    y -= m <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<long long>(doe) - 719468;
}

void add_counts(nlohmann::json& out, const std::map<std::string, std::uint64_t>& counts) {
    for (const auto& [name, value] : counts) {
        if (value != 0) out[name] = value;
    }
}

void read_counts(const nlohmann::json& in, std::map<std::string, std::uint64_t>& counts) {
    if (!in.is_object()) return;
    for (const auto& [name, value] : in.items()) {
        if (value.is_number_unsigned()) counts[name] = value.get<std::uint64_t>();
    }
}

void take_larger(const std::map<std::string, std::uint64_t>& theirs, std::map<std::string, std::uint64_t>& mine) {
    for (const auto& [name, value] : theirs) mine[name] = (std::max)(mine[name], value);
}

}  // namespace

ProfileStats& ProfileStats::instance() {
    static ProfileStats stats;
    return stats;
}

std::uint64_t ProfileStats::han_count(std::string_view text) {
    std::uint64_t count = 0;
    for (std::size_t i = 0; i < text.size();) {
        if (is_han(next_code_point(text, i))) ++count;
    }
    return count;
}

std::uint64_t ProfileStats::latin_words(std::string_view text) {
    std::uint64_t words = 0;
    bool in_word = false;
    bool apostrophe = false;  // an apostrophe right after a letter: don't is one word
    for (std::size_t i = 0; i < text.size();) {
        const char32_t cp = next_code_point(text, i);
        if (is_latin_letter(cp)) {
            if (!in_word) ++words;
            in_word = true;
            apostrophe = false;
        } else if (in_word && !apostrophe && (cp == '\'' || cp == 0x2019)) {
            apostrophe = true;
        } else {
            in_word = false;
            apostrophe = false;
        }
    }
    return words;
}

std::string ProfileStats::provider_key(bool plugin, const std::string& id_or_model) {
    return (plugin ? "plugin:" : "builtin:") + id_or_model;
}

void ProfileStats::load(const std::string& path) {
    std::string text;
    const bool read = read_user_data_file(path, kMaxFileBytes, &text);
    std::lock_guard<std::mutex> lock(mutex_);
    path_ = path;
    first_day_.clear();
    names_.clear();
    days_.clear();
    dirty_ = false;
    if (read && !text.empty()) {
        const nlohmann::json file = nlohmann::json::parse(text, nullptr, false);
        if (file.is_object()) from_json_locked(file);
    }
    const std::string today = today_locked();
    prune_anchor_ = days_.empty() ? today : (std::min)(today, days_.rbegin()->first);
    prune_locked();
    last_flush_ = std::chrono::steady_clock::now();
}

void ProfileStats::configure(const Config& config) {
    std::lock_guard<std::mutex> lock(mutex_);
    enabled_ = config.profile.enabled;
    keep_days_ = config.profile.keep_days;
    flush_seconds_ = config.profile.flush_seconds;
    if (config.profile.latency_bounds_ms != bounds_) {
        bounds_ = config.profile.latency_bounds_ms;
        drop_latencies_locked();  // counted in other buckets
    }
}

bool ProfileStats::enabled() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return enabled_;
}

std::string ProfileStats::today_locked() const {
    if (!today_for_testing_.empty()) return today_for_testing_;
    const std::time_t now = std::time(nullptr);
    std::tm tm = {};
    localtime_s(&tm, &now);
    char text[16] = {};
    std::strftime(text, sizeof(text), "%Y-%m-%d", &tm);
    return text;
}

ProfileStats::Day& ProfileStats::day_locked() {
    const std::string today = today_locked();
    if (first_day_.empty()) first_day_ = today;
    dirty_ = true;
    return days_[today];
}

ProfileStats::SceneStats& ProfileStats::scene_locked(const std::string& provider, Scene scene) {
    return day_locked().models[provider][kSceneNames[static_cast<int>(scene)]];
}

bool ProfileStats::counting_locked() const { return enabled_; }

void ProfileStats::count_commit(Language language, std::string_view method, std::string_view text) {
    const std::uint64_t han = han_count(text);
    const std::uint64_t latin = latin_words(text);
    if (han == 0 && latin == 0) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (!counting_locked()) return;
    Counts& counts = day_locked().typing[language_key(language)][std::string(method)];
    if (han) counts["han"] += han;
    if (latin) counts["latin"] += latin;
    counts["commits"] += 1;
}

void ProfileStats::count_pick(const std::string& provider, Scene scene, bool top, bool helped) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!counting_locked()) return;
    Counts& counts = scene_locked(provider, scene).counts;
    counts["use"] += 1;
    if (top) counts["top"] += 1;
    if (top && helped) counts["helped"] += 1;
}

void ProfileStats::count_next_shown(const std::string& provider) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (counting_locked()) scene_locked(provider, Scene::kNext).counts["shown"] += 1;
}

void ProfileStats::count_next_taken(const std::string& provider, bool first) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!counting_locked()) return;
    Counts& counts = scene_locked(provider, Scene::kNext).counts;
    counts["taken"] += 1;
    if (first) counts["first"] += 1;
}

void ProfileStats::count_translation(const std::string& provider) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (counting_locked()) scene_locked(provider, Scene::kTranslate).counts["use"] += 1;
}

void ProfileStats::count_voice(const std::string& provider, std::string_view text) {
    const std::uint64_t han = han_count(text);
    std::lock_guard<std::mutex> lock(mutex_);
    if (!counting_locked()) return;
    Counts& counts = scene_locked(provider, Scene::kVoice).counts;
    counts["use"] += 1;
    if (han) counts["han"] += han;
}

void ProfileStats::count_latency(const std::string& provider, Scene scene, std::uint32_t ms) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!counting_locked()) return;
    std::vector<std::uint64_t>& lat = scene_locked(provider, scene).lat;
    lat.resize(bounds_.size() + 1);
    std::size_t bucket = 0;
    while (bucket < bounds_.size() && ms >= static_cast<std::uint32_t>(bounds_[bucket])) ++bucket;
    ++lat[bucket];
}

void ProfileStats::count_timeout(const std::string& provider, Scene scene) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (counting_locked()) scene_locked(provider, scene).counts["timeout"] += 1;
}

void ProfileStats::note_name(const std::string& provider, const std::string& name) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!counting_locked() || name.empty() || names_[provider] == name) return;
    names_[provider] = name;
    dirty_ = true;
}

void ProfileStats::prune_locked() {
    const long long anchor = day_number((std::min)(today_locked(), prune_anchor_));
    if (anchor < 0) return;
    for (auto it = days_.begin(); it != days_.end();) {
        const long long day = day_number(it->first);
        if (day >= 0 && day > anchor - keep_days_) break;  // sorted: the rest are newer
        it = days_.erase(it);
        dirty_ = true;
    }
}

void ProfileStats::drop_latencies_locked() {
    for (auto& [date, day] : days_) {
        for (auto& [provider, scenes] : day.models) {
            for (auto& [name, scene] : scenes) {
                if (!scene.lat.empty()) dirty_ = true;
                scene.lat.clear();
            }
        }
    }
}

bool ProfileStats::flush(bool force) {
    std::lock_guard<std::mutex> io(io_mutex_);
    std::string text;
    std::string path;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (path_.empty() || !dirty_) return true;
        const auto now = std::chrono::steady_clock::now();
        if (!force && now - last_flush_ < std::chrono::seconds(flush_seconds_)) return true;
        prune_locked();
        text = to_json_locked().dump(1);
        path = path_;
        dirty_ = false;
        last_flush_ = now;
    }
    if (write_user_data_file_atomically(path, text)) return true;
    std::lock_guard<std::mutex> lock(mutex_);
    dirty_ = true;
    return false;
}

bool ProfileStats::clear() {
    std::lock_guard<std::mutex> io(io_mutex_);
    std::string path;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        first_day_.clear();
        names_.clear();
        days_.clear();
        dirty_ = false;
        path = path_;
    }
    if (path.empty()) return true;
    const std::wstring wide = utf8_to_wide_path(path);
    return DeleteFileW(wide.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND;
}

bool ProfileStats::merge(const nlohmann::json& file, bool* changed) {
    *changed = false;
    if (!file.is_object() || !file.contains("days") || !file["days"].is_object()) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    ProfileStats theirs;
    theirs.bounds_ = bounds_;
    theirs.from_json_locked(file);
    if (theirs.days_.empty()) return true;
    const nlohmann::json before = to_json_locked();
    if (days_.empty()) prune_anchor_ = (std::min)(today_locked(), theirs.days_.rbegin()->first);  // as load()
    if (first_day_.empty() || theirs.first_day_ < first_day_) first_day_ = theirs.first_day_;
    names_.insert(theirs.names_.begin(), theirs.names_.end());
    for (const auto& [date, day] : theirs.days_) {
        Day& mine = days_[date];
        for (const auto& [language, methods] : day.typing) {
            for (const auto& [method, counts] : methods) take_larger(counts, mine.typing[language][method]);
        }
        for (const auto& [provider, scenes] : day.models) {
            for (const auto& [name, scene] : scenes) {
                SceneStats& stats = mine.models[provider][name];
                take_larger(scene.counts, stats.counts);
                if (stats.lat.size() < scene.lat.size()) stats.lat.resize(scene.lat.size());
                for (std::size_t i = 0; i < scene.lat.size(); ++i) {
                    stats.lat[i] = (std::max)(stats.lat[i], scene.lat[i]);
                }
            }
        }
    }
    prune_locked();
    *changed = to_json_locked() != before;
    dirty_ = dirty_ || *changed;
    return true;
}

nlohmann::json ProfileStats::to_json() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return to_json_locked();
}

nlohmann::json ProfileStats::to_json_locked() const {
    nlohmann::json file;
    file["version"] = kVersion;
    file["first_day"] = first_day_;
    file["latency_bounds_ms"] = bounds_;
    file["names"] = nlohmann::json::object();
    for (const auto& [provider, name] : names_) file["names"][provider] = name;
    nlohmann::json days = nlohmann::json::object();
    for (const auto& [date, day] : days_) {
        nlohmann::json out = nlohmann::json::object();
        for (const auto& [language, methods] : day.typing) {
            for (const auto& [method, counts] : methods) {
                nlohmann::json c = nlohmann::json::object();
                add_counts(c, counts);
                if (!c.empty()) out["typing"][language][method] = std::move(c);
            }
        }
        for (const auto& [provider, scenes] : day.models) {
            for (const auto& [name, scene] : scenes) {
                nlohmann::json s = nlohmann::json::object();
                add_counts(s, scene.counts);
                if (std::any_of(scene.lat.begin(), scene.lat.end(), [](std::uint64_t n) { return n != 0; })) {
                    s["lat"] = scene.lat;
                }
                if (!s.empty()) out["models"][provider][name] = std::move(s);
            }
        }
        if (!out.empty()) days[date] = std::move(out);
    }
    file["days"] = std::move(days);
    return file;
}

void ProfileStats::from_json_locked(const nlohmann::json& file) {
    if (file.contains("first_day") && file["first_day"].is_string() &&
        day_number(file["first_day"].get<std::string>()) >= 0) {
        first_day_ = file["first_day"].get<std::string>();
    }
    if (file.contains("names") && file["names"].is_object()) {
        for (const auto& [provider, name] : file["names"].items()) {
            if (name.is_string()) names_[provider] = name.get<std::string>();
        }
    }
    // Latency buckets of other bounds than the ones in use now mean nothing: dropped.
    bool same_bounds = false;
    if (file.contains("latency_bounds_ms") && file["latency_bounds_ms"].is_array()) {
        std::vector<int> bounds;
        for (const auto& value : file["latency_bounds_ms"]) {
            if (value.is_number_integer()) bounds.push_back(value.get<int>());
        }
        same_bounds = bounds == bounds_;
    }
    if (!file.contains("days") || !file["days"].is_object()) return;
    for (const auto& [date, in] : file["days"].items()) {
        if (day_number(date) < 0 || !in.is_object()) continue;
        Day& day = days_[date];
        if (in.contains("typing") && in["typing"].is_object()) {
            for (const auto& [language, methods] : in["typing"].items()) {
                if (!methods.is_object()) continue;
                for (const auto& [method, counts] : methods.items()) {
                    read_counts(counts, day.typing[language][method]);
                }
            }
        }
        if (in.contains("models") && in["models"].is_object()) {
            for (const auto& [provider, scenes] : in["models"].items()) {
                if (!scenes.is_object()) continue;
                for (const auto& [name, s] : scenes.items()) {
                    if (!s.is_object()) continue;
                    SceneStats& scene = day.models[provider][name];
                    read_counts(s, scene.counts);
                    if (same_bounds && s.contains("lat") && s["lat"].is_array() &&
                        s["lat"].size() == bounds_.size() + 1) {
                        for (const auto& n : s["lat"]) {
                            scene.lat.push_back(n.is_number_unsigned() ? n.get<std::uint64_t>() : 0);
                        }
                    }
                }
            }
        }
    }
    if (first_day_.empty() && !days_.empty()) first_day_ = days_.begin()->first;
}

void ProfileStats::set_today_for_testing(const std::string& day) {
    std::lock_guard<std::mutex> lock(mutex_);
    today_for_testing_ = day;
}

void ProfileStats::reset_for_testing() {
    std::lock_guard<std::mutex> io(io_mutex_);
    std::lock_guard<std::mutex> lock(mutex_);
    path_.clear();
    enabled_ = true;
    first_day_.clear();
    names_.clear();
    days_.clear();
    prune_anchor_.clear();
    dirty_ = false;
    today_for_testing_.clear();
}

}  // namespace cxxime
