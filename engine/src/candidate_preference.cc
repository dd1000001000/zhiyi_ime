// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/candidate_preference.h>

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <utility>

#include <windows.h>

#include <cxxime/input_limits.h>
#include <cxxime/ordinary_candidate.h>
#include <cxxime/pinyin_composer.h>
#include <cxxime/pinyin_spelling_match.h>
#include <cxxime/user_dict_validation.h>
#include <cxxime/user_data_merge.h>

#include "learning_trace.h"
#include "user_data_file.h"

namespace cxxime {
namespace {

constexpr int kPreferenceBaseScore = 210000000;
// The weight loses a factor e every kDecayTicks selections (librime algo::formula_d).
constexpr double kDecayTicks = 200.0;
// A word picked once is forgotten when its weight decays below this (about 210 ticks).
constexpr double kTentativeExpiry = 0.35;
// A confirmed word is pinned while its weight is above this; below, it is only boosted.
constexpr double kPinFloor = 0.05;
constexpr double kMaxDee = 20000.0;
// Before the letters typed in the code of a picked English word (candidate_preference.h).
constexpr char kEnglishPickCode[] = "english";

std::vector<std::string> split_tsv_line(const std::string& line) {
    std::vector<std::string> fields;
    std::size_t start = 0;
    for (;;) {
        const std::size_t separator = line.find('\t', start);
        fields.push_back(line.substr(start, separator - start));
        if (separator == std::string::npos) {
            return fields;
        }
        start = separator + 1;
    }
}

int parse_frequency(const std::string& value) {
    char* end = nullptr;
    const long parsed = std::strtol(value.c_str(), &end, 10);
    if (!end || *end != '\0' || parsed < 1) {
        return 1;
    }
    return parsed > INT_MAX ? INT_MAX : static_cast<int>(parsed);
}

std::uint64_t parse_sequence(const std::string& value) {
    char* end = nullptr;
    const unsigned long long parsed = std::strtoull(value.c_str(), &end, 10);
    return end && *end == '\0' ? static_cast<std::uint64_t>(parsed) : 0;
}

bool parse_dee(const std::string& value, double* dee) {
    if (value.empty() || value.front() == '-') {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const double parsed = std::strtod(value.c_str(), &end);
    if (errno != 0 || !end || *end != '\0' || !(parsed >= 0.0) || parsed > kMaxDee) {
        return false;
    }
    *dee = parsed;
    return true;
}

std::string format_dee(double dee) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.4f", dee);
    return buffer;
}

void trim_trailing_space(std::string& value) {
    while (!value.empty() &&
           (value.back() == ' ' || value.back() == '\r' || value.back() == '\n')) {
        value.pop_back();
    }
}

// The weight as of `now`: `dee` was recorded at `then` and decays since.
double decayed(double dee, std::uint64_t then, std::uint64_t now) {
    if (now <= then) {
        return dee;
    }
    return dee * std::exp(-static_cast<double>(now - then) / kDecayTicks);
}

bool expired(int frequency, double dee_now) {
    return frequency <= 1 && dee_now < kTentativeExpiry;
}

// Headroom under the weight for a spelling credibility (at most a few thousandths of ln), so
// a pinned word stays above the base however it was typed.
constexpr int kSpellingHeadroom = 10000;

int pinned_score(double dee_now) {
    return kPreferenceBaseScore + kSpellingHeadroom +
           static_cast<int>((std::min)(dee_now, kMaxDee) * 1000.0);
}

// The code a word picked for the letters `code` is kept under.
std::string stored_code(const Candidate& candidate, const std::string& code) {
    return candidate.source == CandidateSource::kEnglish ? kEnglishPickCode + code : code;
}

} // namespace

bool CandidatePreference::is_english_pick(const Entry& entry) {
    return entry.syllables.empty() && entry.code == kEnglishPickCode + entry.candidate_code;
}

std::string CandidatePreference::entry_key(const std::string& text, const std::string& code) {
    std::string key;
    key.reserve(text.size() + code.size() + 1);
    key.append(code);
    key.push_back('\x1f');
    key.append(text);
    return key;
}

std::string CandidatePreference::serialize_entries(const std::vector<Entry>& entries,
                                                   std::uint64_t current_sequence) {
    std::ostringstream output;
    for (const auto& entry : entries) {
        if (entry.deleted ||
            expired(entry.frequency, decayed(entry.dee, entry.sequence, current_sequence))) {
            continue;
        }
        output << entry.text << '\t' << entry.code << '\t' << entry.candidate_code << '\t'
               << entry.frequency << '\t' << entry.sequence << '\t' << entry.syllables << '\t'
               << format_dee(entry.dee) << '\t' << entry.score;
        if (entry.sentence) {
            output << "\ts";
        }
        output << '\n';
    }
    return output.str();
}

// Six columns (text, code, candidate code, commits, sequence, syllables), seven with the
// weight, eight with the ranking score, or nine with "s" for a sentence; a record without a
// weight is read as `commits` selections at its sequence.
bool CandidatePreference::parse_entry(const std::vector<std::string>& fields, Entry* entry) {
    if (fields.size() < 6 || fields.size() > 9 || !is_ordinary_candidate_text(fields[0]) ||
        fields[1].empty() || fields[2].empty() || (fields.size() == 9 && fields[8] != "s")) {
        return false;
    }
    entry->text = fields[0];
    entry->code = fields[1];
    entry->candidate_code = fields[2];
    entry->frequency = parse_frequency(fields[3]);
    entry->sequence = parse_sequence(fields[4]);
    entry->syllables = fields[5];
    trim_trailing_space(entry->syllables);
    entry->dee = (std::min)(static_cast<double>(entry->frequency), kMaxDee);
    if (fields.size() >= 7 && !parse_dee(fields[6], &entry->dee)) {
        return false;  // a seventh column that is not a weight: an unknown format
    }
    if (fields.size() >= 8) {
        char* end = nullptr;
        const long score = std::strtol(fields[7].c_str(), &end, 10);
        if (fields[7].empty() || !end || *end != '\0' || score < 0 || score > INT_MAX) {
            return false;
        }
        entry->score = static_cast<int>(score);
    }
    entry->sentence = fields.size() == 9 && !entry->syllables.empty();
    return true;
}

bool CandidatePreference::validate_contents(const std::string& contents) {
    std::istringstream input(contents);
    std::string line;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty()) {
            continue;
        }
        const std::vector<std::string> fields = split_tsv_line(line);
        const bool column_count_ok = fields.size() >= 6 && fields.size() <= 9;
        char* frequency_end = nullptr;
        char* sequence_end = nullptr;
        errno = 0;
        const long frequency =
            column_count_ok ? std::strtol(fields[3].c_str(), &frequency_end, 10) : 0;
        const int frequency_error = errno;
        errno = 0;
        const unsigned long long sequence =
            column_count_ok ? std::strtoull(fields[4].c_str(), &sequence_end, 10) : 0;
        double dee = 0.0;
        if (!column_count_ok || !is_valid_user_dict_text(fields[0]) ||
            !is_valid_user_dict_code(fields[1]) || !is_valid_user_dict_code(fields[2]) ||
            !is_valid_user_dict_syllables(fields[5]) || frequency_error != 0 || !frequency_end ||
            *frequency_end != '\0' || frequency < 1 || frequency > INT_MAX || errno != 0 ||
            !sequence_end || *sequence_end != '\0' || fields[4].empty() ||
            fields[4].front() == '-' || sequence == 0 ||
            (fields.size() >= 7 && !parse_dee(fields[6], &dee))) {
            return false;
        }
        if (fields.size() >= 8) {
            char* score_end = nullptr;
            const long score = std::strtol(fields[7].c_str(), &score_end, 10);
            if (fields[7].empty() || !score_end || *score_end != '\0' || score < 0) {
                return false;
            }
        }
        if (fields.size() == 9 && (fields[8] != "s" || fields[5].empty())) {
            return false;
        }
    }
    return true;
}

bool CandidatePreference::load(const std::string& path) {
    std::lock_guard<std::mutex> save_lock(save_mutex_);
    std::string contents;
    if (!read_user_data_file(path, &contents)) {
        return false;
    }

    std::vector<Entry> entries;
    std::uint64_t sequence = 0;
    std::istringstream input(contents);
    std::string line;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        Entry entry;
        if (!parse_entry(split_tsv_line(line), &entry)) {
            continue;
        }
        sequence = (std::max)(sequence, entry.sequence);
        entries.push_back(std::move(entry));
    }

    std::unique_lock<std::shared_mutex> lock(mutex_);
    entries_ = std::move(entries);
    path_ = path;
    sequence_ = sequence;
    rebuild_indexes_locked();
    dirty_.store(false, std::memory_order_release);
    accepting_updates_ = true;
    last_update_ms_.store(0, std::memory_order_release);
    version_.fetch_add(1, std::memory_order_acq_rel);
    return true;
}

bool CandidatePreference::merge_contents_and_save(const std::string& imported,
                                                  UserDataMergeResult* result) {
    if (!result) {
        return false;
    }
    std::lock_guard<std::mutex> save_lock(save_mutex_);
    std::unique_lock<std::shared_mutex> lock(mutex_);
    const std::string current = serialize_entries(entries_, sequence_);
    const std::string path = path_;
    UserDataMergeResult merged;
    if (path.empty() ||
        !merge_lexicon_resource_contents(LexiconResource::kCandidatePreference, kind_, current,
                                         imported, &merged)) {
        return false;
    }

    std::vector<Entry> entries;
    std::uint64_t sequence = 0;
    std::istringstream input(merged.contents);
    std::string line;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        Entry entry;
        if (!parse_entry(split_tsv_line(line), &entry)) {
            return false;
        }
        sequence = (std::max)(sequence, entry.sequence);
        entries.push_back(std::move(entry));
    }
    if (!write_user_data_file_atomically(path, merged.contents)) {
        return false;
    }
    entries_ = std::move(entries);
    sequence_ = sequence;
    rebuild_indexes_locked();
    dirty_.store(false, std::memory_order_release);
    last_update_ms_.store(0, std::memory_order_release);
    version_.fetch_add(1, std::memory_order_acq_rel);
    *result = std::move(merged);
    return true;
}

bool CandidatePreference::save() {
    std::lock_guard<std::mutex> save_lock(save_mutex_);
    std::string path;
    std::string contents;
    std::uint64_t saved_version = 0;
    {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        if (!dirty_.load(std::memory_order_acquire) || path_.empty()) {
            return true;
        }
        path = path_;
        contents = serialize_entries(entries_, sequence_);
        saved_version = version_.load(std::memory_order_acquire);
    }
    if (!write_user_data_file_atomically(path, contents)) {
        return false;
    }
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (version_.load(std::memory_order_acquire) == saved_version) {
        dirty_.store(false, std::memory_order_release);
    }
    return true;
}

bool CandidatePreference::save_if_due(std::chrono::milliseconds delay) {
    if (!dirty_.load(std::memory_order_acquire)) {
        return true;
    }
    const std::uint64_t updated = last_update_ms_.load(std::memory_order_acquire);
    const std::uint64_t now = GetTickCount64();
    if (updated != 0 && now - updated < static_cast<std::uint64_t>(delay.count())) {
        return true;
    }
    return save();
}

void CandidatePreference::freeze() {
    std::lock_guard<std::mutex> save_lock(save_mutex_);
    std::unique_lock<std::shared_mutex> lock(mutex_);
    accepting_updates_ = false;
}

bool CandidatePreference::record(const Candidate& candidate, const std::string& typed_code,
                                 CandidatePreferenceReceipt* receipt) {
    const bool sentence = candidate.origin == CandidateOrigin::kComposed;
    const std::string code = stored_code(candidate, typed_code);
    if (candidate.text.empty() || typed_code.empty() || candidate.source == CandidateSource::kSymbol ||
        candidate.source == CandidateSource::kPhrase ||
        (candidate.source == CandidateSource::kEnglish && kind_ != UserDictKind::PINYIN) ||
        (sentence && (kind_ != UserDictKind::PINYIN || candidate.syllables.empty())) ||
        code.size() > kMaxInputCodeLength ||
        std::any_of(code.begin(), code.end(), [](char ch) { return ch < 'a' || ch > 'z'; })) {
        return false;
    }
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (!accepting_updates_) {
        return false;
    }
    // The same word picked for other letters (现在 for "xz" after "xianzai"): one habit.
    const EntryId found = find_entry_locked(candidate.text, code, candidate.syllables);
    CandidatePreferenceReceipt change;
    change.text = candidate.text;
    change.code = code;
    ++sequence_;
    if (found != kNoEntry) {
        Entry& entry = entries_[found];
        change.code = entry.code;  // the receipt names the entry as stored
        change.previous_frequency = entry.frequency;
        change.previous_dee = entry.dee;
        change.previous_sequence = entry.sequence;
        change.previous_sentence = entry.sentence;
        // An expired tentative word starts over as a new one.
        const double dee_now = decayed(entry.dee, entry.sequence, sequence_);
        if (expired(entry.frequency, dee_now)) {
            entry.frequency = 1;
            entry.dee = 1.0;
        } else {
            if (entry.frequency < INT_MAX) {
                ++entry.frequency;
            }
            entry.dee = (std::min)(dee_now + 1.0, kMaxDee);
        }
        entry.sequence = sequence_;
        if (entry.syllables.empty()) {
            entry.syllables = candidate.syllables;
        }
        if (entry.candidate_code.empty()) {
            entry.candidate_code = candidate.code.empty() ? typed_code : candidate.code;
        }
        if (candidate.frequency >= kRankingGroupsBegin && candidate.frequency < kRankingGroupsEnd) {
            entry.score = candidate.frequency;
        }
        // Picked as a dictionary word: a word from now on (a sentence stays one only while it
        // is only ever composed).
        entry.sentence = entry.sentence && sentence;
    } else {
        Entry entry;
        entry.text = candidate.text;
        entry.code = code;
        entry.candidate_code = candidate.code.empty() ? typed_code : candidate.code;
        entry.syllables = candidate.syllables;
        entry.sequence = sequence_;
        entry.dee = 1.0;
        if (candidate.frequency >= kRankingGroupsBegin && candidate.frequency < kRankingGroupsEnd) {
            entry.score = candidate.frequency;
        }
        entry.sentence = sentence;
        const EntryId id = static_cast<EntryId>(entries_.size());
        if (!entry.syllables.empty()) {
            initial_index_[entry.syllables.front()].push_back(id);
        }
        entries_.push_back(std::move(entry));
        entry_index_[entry_key(candidate.text, code)] = id;
        code_index_[code].push_back(id);
        change.created = true;
    }
    change.sequence = sequence_;
    if (receipt) {
        *receipt = std::move(change);
    }
    last_update_ms_.store(GetTickCount64(), std::memory_order_release);
    dirty_.store(true, std::memory_order_release);
    version_.fetch_add(1, std::memory_order_acq_rel);
    return true;
}

bool CandidatePreference::revoke(const CandidatePreferenceReceipt& receipt) {
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (!accepting_updates_) {
        return false;
    }
    const auto found = entry_index_.find(entry_key(receipt.text, receipt.code));
    if (found == entry_index_.end()) {
        return false;
    }
    Entry& entry = entries_[found->second];
    if (entry.sequence != receipt.sequence) {
        return false;  // touched again since
    }
    if (receipt.created) {
        entry.deleted = true;
        rebuild_indexes_locked();
    } else {
        entry.frequency = receipt.previous_frequency;
        entry.dee = receipt.previous_dee;
        entry.sequence = receipt.previous_sequence;
        entry.sentence = receipt.previous_sentence;
    }
    last_update_ms_.store(GetTickCount64(), std::memory_order_release);
    dirty_.store(true, std::memory_order_release);
    version_.fetch_add(1, std::memory_order_acq_rel);
    return true;
}

void CandidatePreference::visit(const std::function<void(std::string_view, std::string_view)>& visit) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    for (const Entry& entry : entries_) {
        if (entry.deleted || is_english_pick(entry)) continue;
        visit(entry.text, entry.syllables.empty() ? entry.code : entry.syllables);
    }
}

RecentUse CandidatePreference::recent_use(const Candidate& candidate, const std::string& code) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    const EntryId id = find_entry_locked(candidate.text, stored_code(candidate, code), candidate.syllables);
    if (id == kNoEntry) return {};
    const Entry& entry = entries_[id];
    const double dee_now = decayed(entry.dee, entry.sequence, sequence_);
    if (expired(entry.frequency, dee_now)) return {};
    return {dee_now, entry.frequency >= 2 && dee_now >= kPinFloor};
}

void CandidatePreference::visit_uses(std::string_view first_letters,
                                     const std::function<void(const Use&)>& visit) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    for (const char letter : first_letters) {
        const auto bucket = initial_index_.find(letter);
        if (bucket == initial_index_.end()) continue;
        for (const EntryId id : bucket->second) {
            if (!entries_[id].deleted) visit(use_of(entries_[id], entries_[id].syllables));
        }
    }
}

void CandidatePreference::visit_all_uses(const std::function<void(const Use&)>& visit) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    for (const Entry& entry : entries_) {
        if (entry.deleted || is_english_pick(entry)) continue;
        visit(use_of(entry, entry.syllables.empty() ? entry.code : entry.syllables));
    }
}

CandidatePreference::Use CandidatePreference::use_of(const Entry& entry, const std::string& syllables) const {
    const double dee_now = decayed(entry.dee, entry.sequence, sequence_);
    return {entry.text, syllables, entry.frequency, entry.sequence, entry.sentence,
            expired(entry.frequency, dee_now) ? 0.0 : dee_now};
}

std::vector<Candidate> CandidatePreference::preferred_candidates(const std::string& code,
                                                                 CandidateSource source) const {
    std::vector<Candidate> candidates;
    if (code.empty()) {
        return candidates;
    }
    std::shared_lock<std::shared_mutex> lock(mutex_);
    std::vector<std::pair<EntryId, float>> matches;  // entry, spelling credibility
    const auto found = code_index_.find(code);
    if (found != code_index_.end()) {
        for (EntryId id : found->second) {
            if (!is_english_pick(entries_[id])) matches.emplace_back(id, 0.0f);
        }
    }
    // Pinyin: the words whose syllables these letters spell, whatever letters were typed
    // when they were picked.
    const auto bucket = source == CandidateSource::kPinyin ? initial_index_.find(code.front())
                                                           : initial_index_.end();
    if (bucket != initial_index_.end()) {
        for (EntryId id : bucket->second) {
            const Entry& entry = entries_[id];
            if (entry.deleted || entry.code == code) {
                continue;
            }
            const auto match = match_typed_spelling(code, entry.syllables);
            if (!match) {
                continue;
            }
            const bool seen = std::any_of(matches.begin(), matches.end(), [&](const auto& m) {
                return entries_[m.first].text == entry.text;
            });
            if (!seen) {
                matches.emplace_back(id, match->credibility);
            }
        }
    }

    candidates.reserve(matches.size());
    for (const auto& [id, credibility] : matches) {
        const Entry& entry = entries_[id];
        if (entry.deleted) {
            continue;
        }
        const double dee_now = decayed(entry.dee, entry.sequence, sequence_);
        if (expired(entry.frequency, dee_now)) {
            continue;
        }
        // Wubi has no frequency scale to boost within: a single commit pins.
        const bool pinned = source == CandidateSource::kWubi
                                ? true
                                : entry.frequency >= 2 && dee_now >= kPinFloor;
        const int spelling = static_cast<int>(credibility * 1000.0f);  // thousandths of ln
        Candidate learned;
        learned.text = entry.text;
        learned.code = entry.candidate_code;
        learned.syllables = entry.syllables;
        if (entry.sentence) {
            // Picked once: ahead of the composed sentences only (the top of their band, under
            // the words typed in full).
            learned.frequency =
                (pinned ? pinned_score(dee_now)
                        : kSentenceBase + static_cast<int>(kSentenceScoreSpan)) +
                spelling;
            learned.source_frequency = learned.frequency;
            learned.source = source;
            learned.origin = CandidateOrigin::kComposed;
            learned.learned = true;
            candidates.push_back(std::move(learned));
            continue;
        }
        learned.frequency = pinned ? pinned_score(dee_now) + spelling : kLearnedBoostRequest;
        // A tentative word's remembered ranking score, read with this spelling's credibility.
        learned.source_frequency =
            pinned || entry.score <= 0
                ? 0
                : (std::max)(kRankingGroupsBegin,
                             entry.score + static_cast<int>(credibility * kRankingLogScale));
        learned.source = source;
        learned.origin = CandidateOrigin::kLearned;
        learned.learned = true;
        candidates.push_back(std::move(learned));
    }
    return candidates;
}

CandidatePreference::EntryId CandidatePreference::find_by_syllables_locked(
    const std::string& text, const std::string& syllables) const {
    if (syllables.empty()) {
        return kNoEntry;
    }
    const auto bucket = initial_index_.find(syllables.front());
    if (bucket == initial_index_.end()) {
        return kNoEntry;
    }
    for (EntryId id : bucket->second) {
        const Entry& entry = entries_[id];
        if (!entry.deleted && entry.text == text && entry.syllables == syllables) {
            return id;
        }
    }
    return kNoEntry;
}

CandidatePreference::EntryId CandidatePreference::find_entry_locked(
    const std::string& text, const std::string& code, const std::string& syllables) const {
    const auto found = entry_index_.find(entry_key(text, code));
    return found != entry_index_.end() ? found->second : find_by_syllables_locked(text, syllables);
}

std::vector<UserDictEntryInfo> CandidatePreference::query(const std::string& query,
                                                          std::size_t offset, std::size_t limit,
                                                          std::size_t* match_total) const {
    std::vector<UserDictEntryInfo> results;
    std::shared_lock<std::shared_mutex> lock(mutex_);
    for (const auto& entry : entries_) {
        if (entry.deleted || (!query.empty() && entry.text.find(query) == std::string::npos &&
                              entry.code.find(query) == std::string::npos)) {
            continue;
        }
        if (expired(entry.frequency, decayed(entry.dee, entry.sequence, sequence_))) {
            continue;
        }
        results.push_back(
            {entry.text, entry.code, entry.frequency, entry.sequence, entry.syllables});
    }
    std::sort(results.begin(), results.end(),
              [](const UserDictEntryInfo& left, const UserDictEntryInfo& right) {
                  if (left.sequence != right.sequence) {
                      return left.sequence > right.sequence;
                  }
                  if (left.frequency != right.frequency) {
                      return left.frequency > right.frequency;
                  }
                  if (left.code != right.code) {
                      return left.code < right.code;
                  }
                  return left.text < right.text;
              });
    if (match_total) {
        *match_total = results.size();
    }
    if (offset >= results.size() || limit == 0) {
        return {};
    }
    const std::size_t end = (std::min)(results.size(), offset + limit);
    return std::vector<UserDictEntryInfo>(results.begin() + offset, results.begin() + end);
}

bool CandidatePreference::erase(const std::vector<LexiconEntryKey>& entries) {
    std::lock_guard<std::mutex> save_lock(save_mutex_);
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (!accepting_updates_ || entries.empty()) {
        return false;
    }

    bool changed = false;
    for (const auto& entry : entries) {
        const auto found = entry_index_.find(entry_key(entry.text, entry.code));
        if (found != entry_index_.end()) {
            entries_[found->second].deleted = true;
            changed = true;
        }
    }
    if (!changed) {
        return false;
    }
    rebuild_indexes_locked();
    last_update_ms_.store(GetTickCount64(), std::memory_order_release);
    dirty_.store(true, std::memory_order_release);
    version_.fetch_add(1, std::memory_order_acq_rel);
    return true;
}

bool CandidatePreference::clear() {
    std::lock_guard<std::mutex> save_lock(save_mutex_);
    std::unique_lock<std::shared_mutex> lock(mutex_);
    if (!accepting_updates_) {
        return false;
    }
    if (entry_index_.empty()) {
        return true;
    }
    entries_.clear();
    entry_index_.clear();
    code_index_.clear();
    initial_index_.clear();
    sequence_ = 0;
    last_update_ms_.store(GetTickCount64(), std::memory_order_release);
    dirty_.store(true, std::memory_order_release);
    version_.fetch_add(1, std::memory_order_acq_rel);
    return true;
}

bool CandidatePreference::erase_and_save(const std::vector<LexiconEntryKey>& requested_entries) {
    std::lock_guard<std::mutex> save_lock(save_mutex_);
    std::vector<Entry> entries;
    std::string path;
    std::uint64_t captured_version = 0;
    std::uint64_t captured_sequence = 0;
    std::unordered_map<std::string, std::uint64_t> target_sequences;
    {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        if (!accepting_updates_ || requested_entries.empty()) {
            return false;
        }

        entries = entries_;
        target_sequences.reserve(requested_entries.size());
        for (const auto& requested : requested_entries) {
            const std::string key = entry_key(requested.text, requested.code);
            const auto found = entry_index_.find(key);
            if (found == entry_index_.end()) {
                continue;
            }
            entries[found->second].deleted = true;
            target_sequences.emplace(key, entries_[found->second].sequence);
        }
        if (target_sequences.empty()) {
            return false;
        }
        path = path_;
        captured_version = version_.load(std::memory_order_acquire);
        captured_sequence = sequence_;
    }
    if (path.empty() ||
        !write_user_data_file_atomically(path, serialize_entries(entries, captured_sequence))) {
        return false;
    }

    std::unique_lock<std::shared_mutex> lock(mutex_);
    const bool concurrent_update = version_.load(std::memory_order_acquire) != captured_version;
    bool changed = false;
    for (const auto& target : target_sequences) {
        const auto found = entry_index_.find(target.first);
        if (found != entry_index_.end() && entries_[found->second].sequence == target.second) {
            entries_[found->second].deleted = true;
            changed = true;
        }
    }
    if (changed) {
        rebuild_indexes_locked();
        version_.fetch_add(1, std::memory_order_acq_rel);
        trace_learning("deleted");
    }
    dirty_.store(concurrent_update, std::memory_order_release);
    if (!concurrent_update) {
        last_update_ms_.store(0, std::memory_order_release);
    }
    return true;
}

bool CandidatePreference::erase_code_and_save(const std::string& code) {
    std::vector<LexiconEntryKey> entries;
    {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        for (const std::string& stored : {code, kEnglishPickCode + code}) {
            const auto found = code_index_.find(stored);
            if (found == code_index_.end()) {
                continue;
            }
            for (EntryId id : found->second) {
                entries.push_back({entries_[id].text, entries_[id].code});
            }
        }
    }
    if (entries.empty()) {
        return true;
    }
    return erase_and_save(entries);
}

bool CandidatePreference::clear_and_save() {
    std::lock_guard<std::mutex> save_lock(save_mutex_);
    std::string path;
    std::uint64_t captured_sequence = 0;
    std::uint64_t captured_version = 0;
    {
        std::shared_lock<std::shared_mutex> lock(mutex_);
        if (!accepting_updates_) {
            return false;
        }
        if (entry_index_.empty() && !dirty_.load(std::memory_order_acquire)) {
            return true;
        }
        path = path_;
        captured_sequence = sequence_;
        captured_version = version_.load(std::memory_order_acquire);
    }
    if (path.empty() || !write_user_data_file_atomically(path, {})) {
        return false;
    }

    std::unique_lock<std::shared_mutex> lock(mutex_);
    const bool concurrent_update = version_.load(std::memory_order_acquire) != captured_version;
    bool changed = false;
    for (auto& entry : entries_) {
        if (!entry.deleted && entry.sequence <= captured_sequence) {
            entry.deleted = true;
            changed = true;
        }
    }
    if (changed) {
        rebuild_indexes_locked();
        version_.fetch_add(1, std::memory_order_acq_rel);
        trace_learning("deleted");
    }
    dirty_.store(concurrent_update, std::memory_order_release);
    if (!concurrent_update) {
        last_update_ms_.store(0, std::memory_order_release);
    }
    return true;
}

bool CandidatePreference::contains(const std::string& text, const std::string& code) const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return entry_index_.find(entry_key(text, code)) != entry_index_.end();
}

std::size_t CandidatePreference::entry_count() const {
    std::shared_lock<std::shared_mutex> lock(mutex_);
    return entry_index_.size();
}

std::uint64_t CandidatePreference::version() const {
    return version_.load(std::memory_order_acquire);
}

bool CandidatePreference::dirty() const { return dirty_.load(std::memory_order_acquire); }

void CandidatePreference::rebuild_indexes_locked() {
    entry_index_.clear();
    code_index_.clear();
    initial_index_.clear();
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        Entry& entry = entries_[i];
        if (entry.deleted) {
            continue;
        }
        const EntryId id = static_cast<EntryId>(i);
        const std::string key = entry_key(entry.text, entry.code);
        auto duplicate = entry_index_.find(key);
        if (duplicate == entry_index_.end() && !entry.syllables.empty()) {
            // The same word under other letters (an older file): one habit.
            const EntryId same_word = find_by_syllables_locked(entry.text, entry.syllables);
            if (same_word != kNoEntry) {
                duplicate = entry_index_.find(
                    entry_key(entries_[same_word].text, entries_[same_word].code));
            }
        }
        if (duplicate != entry_index_.end()) {
            Entry& existing = entries_[duplicate->second];
            const std::uint64_t latest = (std::max)(existing.sequence, entry.sequence);
            existing.dee = (std::min)(decayed(existing.dee, existing.sequence, latest) +
                                          decayed(entry.dee, entry.sequence, latest),
                                      kMaxDee);
            existing.frequency = existing.frequency > INT_MAX - entry.frequency
                                     ? INT_MAX
                                     : existing.frequency + entry.frequency;
            existing.sequence = latest;
            existing.score = (std::max)(existing.score, entry.score);
            existing.sentence = existing.sentence && entry.sentence;
            if (existing.syllables.empty()) {
                existing.syllables = entry.syllables;
            }
            entry.deleted = true;
            continue;
        }
        entry_index_[key] = id;
        code_index_[entry.code].push_back(id);
        if (!entry.syllables.empty()) {
            initial_index_[entry.syllables.front()].push_back(id);
        }
    }
    for (auto& item : code_index_) {
        std::sort(item.second.begin(), item.second.end(), [this](EntryId left, EntryId right) {
            return entries_[left].sequence > entries_[right].sequence;
        });
    }
}

} // namespace cxxime
