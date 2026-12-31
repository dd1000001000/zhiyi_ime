// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/dict.h>

#include <algorithm>
#include <cstring>
#include <iterator>
#include <string_view>

#include <windows.h>
#include <shlobj.h>

#include <cxxime/candidate_preference.h>
#include <cxxime/disabled_system_lexicon.h>
#include <cxxime/extension_lexicon.h>
#include <cxxime/fuzzy_pinyin.h>
#include <cxxime/listed_words.h>
#include <cxxime/typo_suppressions.h>
#include <cxxime/manual_candidate_order.h>
#include <cxxime/pinyin_user_code.h>
#include <cxxime/query_budget.h>
#include <cxxime/steady_text.h>
#include <cxxime/told_words.h>
#include <cxxime/user_lexicon.h>

#include "binary_format.h"
#include "lattice_source.h"

namespace cxxime {
namespace {

constexpr int kFallbackCandidateScore = 1;
// A learned sentence of up to so many characters is a new word, as in 造词 by typing (tables.auto_word_max_chars).
constexpr std::size_t kLearnedWordCharacters = 4;

std::string default_user_dict_path(UserDictKind kind) {
    wchar_t profile[MAX_PATH] = {};
    if (SHGetFolderPathW(nullptr, CSIDL_PROFILE, nullptr, 0, profile) != S_OK) {
        return {};
    }
    const std::wstring user_dir = std::wstring(profile) + L"\\zhiyi";
    CreateDirectoryW(user_dir.c_str(), nullptr);
    const std::wstring path =
        user_dir + (kind == UserDictKind::WUBI ? L"\\user_wubi.tsv" : L"\\user_pinyin.tsv");
    char path_utf8[MAX_PATH * 3] = {};
    if (!WideCharToMultiByte(CP_UTF8, 0, path.c_str(), -1, path_utf8,
                             static_cast<int>(sizeof(path_utf8)), nullptr, nullptr)) {
        return {};
    }
    return path_utf8;
}

} // namespace

bool Dict::load_user_dict(const std::string& path) {
    return user_lexicon_->load(path.empty() ? default_user_dict_path(kind_) : path);
}

bool Dict::save_user_dict() { return user_lexicon_->save(); }

bool Dict::add_user_entry(const std::string& text, const std::string& code,
                          const std::string& syllables) {
    return user_lexicon_->add_entry(text, code, syllables);
}

std::vector<UserDictEntryInfo> Dict::query_user_entries(const std::string& query, size_t offset,
                                                        size_t limit, size_t* match_total,
                                                        bool exact_text) const {
    return user_lexicon_->query_entries(query, offset, limit, match_total, exact_text);
}

bool Dict::delete_user_entries(const std::vector<LexiconEntryKey>& entries) {
    return user_lexicon_->delete_entries(entries);
}

bool Dict::replace_user_entry(const std::string& old_text, const std::string& old_code,
                              const std::string& new_text, const std::string& new_code,
                              const std::string& syllables) {
    return user_lexicon_->replace_entry(old_text, old_code, new_text, new_code, syllables);
}

bool Dict::add_user_entry_and_save(const std::string& text, const std::string& code,
                                   const std::string& syllables) {
    return user_lexicon_->add_entry_and_save(text, code, syllables);
}

bool Dict::delete_user_entries_and_save(const std::vector<LexiconEntryKey>& entries) {
    return user_lexicon_->delete_entries_and_save(entries);
}

bool Dict::replace_user_entry_and_save(const std::string& old_text, const std::string& old_code,
                                       const std::string& new_text, const std::string& new_code,
                                       const std::string& syllables) {
    return user_lexicon_->replace_entry_and_save(old_text, old_code, new_text, new_code,
                                                 syllables);
}

bool Dict::import_user_dict(const std::string& source_path) {
    return user_lexicon_->import_file(source_path);
}

bool Dict::merge_user_dict_contents(const std::string& imported, UserDataMergeResult* result) {
    return user_lexicon_->merge_contents_and_save(imported, result);
}

std::string Dict::reverse_lookup(const std::string& text) {
    std::string code = user_lexicon_->reverse_lookup(text);
    if (!code.empty()) {
        return code;
    }
    if (!dict_entries_) {
        return {};
    }
    for (uint32_t i = 0; i < dict_entry_count_; ++i) {
        const auto& entry = dict_entries_[i];
        if (shown_text_is(std::string_view(dict_strings_ + entry.text_offset, entry.text_len), text)) {
            return std::string(dict_strings_ + entry.syllable_ids_offset, entry.syllable_ids_len);
        }
    }
    return {};
}

bool Dict::has_user_entry(const std::string& text) const {
    return user_lexicon_->contains_text(text);
}

bool Dict::added_by_user(const std::string& text) const {
    if (has_user_entry(text)) return true;
    if (kind_ == UserDictKind::PINYIN) return is_listed_word(text);
    return made_by_user(text) && !is_system_entry_disabled(text);
}

void Dict::set_listed_words(std::shared_ptr<const ListedWords> words) { std::atomic_store(&listed_words_, std::move(words)); }

std::shared_ptr<const ListedWords> Dict::listed_words() const { return std::atomic_load(&listed_words_); }

bool Dict::is_listed_word(const std::string& text) const {
    const auto listed = listed_words();
    return listed && listed->contains(text) && !is_system_entry_disabled(text);
}

bool Dict::made_by_user(const std::string& text) const {
    const auto own = std::atomic_load(&own_words_);
    return own && std::any_of(own->words().begin(), own->words().end(),
                              [&](const ExtensionLexicon::Word& word) { return word.text == text; });
}

bool Dict::is_own_word(const Candidate& word) const {
    if (word.source != CandidateSource::kPinyin && word.source != CandidateSource::kWubi) return false;
    const auto characters = static_cast<std::size_t>(std::count_if(
        word.text.begin(), word.text.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
    if (characters < 2) return false;
    if (is_listed_word(word.text)) return true;
    if (word.origin == CandidateOrigin::kComposed) {
        // Picked character by character: a name (倪浩), or a piece of a sentence (来我).
        if (!word.learned || characters > kLearnedWordCharacters || without_little_words(word.text) != word.text) return false;
    } else if (!word.learned && word.origin != CandidateOrigin::kUser && word.origin != CandidateOrigin::kLearned &&
               !made_by_user(word.text)) {
        return false;
    }
    // By the reading too: 繁體 shows words in other forms than the dictionary's texts.
    return !system_has_text(word.text) && !system_holds(word, word.source);
}

void Dict::index_texts() {
    if (std::atomic_load(&text_hashes_)) return;
    auto hashes = std::make_shared<std::vector<std::size_t>>();
    hashes->reserve(dict_entry_count_);
    for (std::uint32_t i = 0; i < dict_entry_count_; ++i) {
        const auto& entry = dict_entries_[i];
        hashes->push_back(std::hash<std::string_view>{}({dict_strings_ + entry.text_offset, entry.text_len}));
    }
    std::sort(hashes->begin(), hashes->end());
    std::atomic_store(&text_hashes_, std::shared_ptr<const std::vector<std::size_t>>(std::move(hashes)));
}

bool Dict::system_has_text(std::string_view text) const {
    const auto hashes = std::atomic_load(&text_hashes_);
    return hashes && std::binary_search(hashes->begin(), hashes->end(), std::hash<std::string_view>{}(text));
}

std::vector<Candidate> Dict::own_words_read_as(const std::vector<std::string>& syllables, bool learned) const {
    std::string reading, code;
    for (const std::string& syllable : syllables) {
        reading += (reading.empty() ? "" : ":") + syllable;
        code += syllable;
    }
    std::vector<Candidate> words;
    if (const auto listed = listed_words()) {
        const ListedWords::Range found = listed->read_as(listed->all(), reading);
        for (std::size_t i = found.first; i < found.last; ++i) {
            Candidate word;
            word.text = listed->at(i).text;
            word.code = code;
            word.syllables = reading;
            word.frequency = listed->at(i).frequency;
            words.push_back(std::move(word));
        }
        filter_disabled_system_candidates(words);
    }
    const QueryBudget budget;
    UserLookupStats stats;
    for (Candidate& word : lookup_user_exact(code, static_cast<int>(budget.max_user_scan), budget, nullptr, &stats)) {
        words.push_back(std::move(word));
    }
    if (learned) apply_candidate_preferences(code, CandidateSource::kPinyin, words, INT_MAX, false);
    words.erase(std::remove_if(words.begin(), words.end(), [&](const Candidate& word) { return !is_own_word(word); }),
                words.end());
    std::stable_sort(words.begin(), words.end(),
                     [](const Candidate& a, const Candidate& b) { return a.frequency > b.frequency; });
    return words;
}

void Dict::visit_user_words(bool learned, const VisitWord& visit) const {
    user_lexicon_->visit(visit);
    if (learned) candidate_preference_->visit(visit);
}

void Dict::visit_learned(const VisitLearned& visit) const {
    candidate_preference_->visit_all_uses([&](const CandidatePreference::Use& use) {
        visit(use.text, use.syllables, use.weight, use.sentence);
    });
}

std::optional<Candidate> Dict::begun_own_word(std::size_t min_characters, int min_uses, bool learned,
                                              std::string_view first_letters, const BegunWord& begun) const {
    struct Found {
        std::string text;
        std::string syllables;
        CandidateOrigin origin;
        std::uint64_t last_use;  // 0: added, not committed yet
    };
    std::vector<Found> found;
    const auto fits = [&](std::string_view text, std::string_view syllables) {
        return begun(text, syllables) && count_characters(std::string(text)) >= min_characters;
    };
    if (const auto listed = listed_words()) {
        for (const std::uint32_t place : listed->mine()) {
            const ExtensionWord& word = listed->at(place);
            if (fits(word.text, word.code)) found.push_back({word.text, word.code, CandidateOrigin::kUser, 0});
        }
    }
    user_lexicon_->visit([&](std::string_view text, std::string_view reading) {
        const auto add = [&](std::string_view syllables) {
            if (!fits(text, syllables)) return false;
            found.push_back({std::string(text), std::string(syllables), CandidateOrigin::kUser, 0});
            return true;
        };
        if (reading.find(':') != std::string_view::npos) {
            add(reading);
            return;
        }
        // An entry may have its code only: one syllable per character.
        const std::size_t characters = count_characters(std::string(text));
        if (reading.empty() || characters < min_characters || first_letters.find(reading.front()) == std::string_view::npos) return;
        for (const std::string& syllables : pinyin_readings_of(reading, characters)) {
            if (add(syllables)) break;
        }
    });
    if (learned) {
        candidate_preference_->visit_uses(first_letters, [&](const CandidatePreference::Use& use) {
            const auto added = std::find_if(found.begin(), found.end(), [&](const Found& word) {
                return word.text == use.text && word.syllables == use.syllables;
            });
            if (added != found.end()) {
                added->last_use = use.sequence;
            } else if (use.commits >= min_uses && fits(use.text, use.syllables)) {
                found.push_back({use.text, use.syllables,
                                 use.sentence ? CandidateOrigin::kComposed : CandidateOrigin::kLearned, use.sequence});
            }
        });
    }
    // The words the user hid, and those of a word list he turned off, stay away as in apply_candidate_preferences.
    found.erase(std::remove_if(found.begin(), found.end(),
                               [&](const Found& word) {
                                   return is_system_entry_disabled(word.text) || is_withheld(word.text);
                               }),
                found.end());
    const auto last = std::max_element(found.begin(), found.end(),
                                       [](const Found& a, const Found& b) { return a.last_use < b.last_use; });
    if (last == found.end()) return std::nullopt;
    Candidate word;
    word.text = last->text;
    word.syllables = last->syllables;
    word.code = last->syllables;
    word.code.erase(std::remove(word.code.begin(), word.code.end(), ':'), word.code.end());
    word.origin = last->origin;
    word.learned = last->last_use != 0;
    return word;
}

double Dict::highest_recent_use(std::string_view first_letters, const BegunWord& reads) const {
    double highest = 0.0;
    candidate_preference_->visit_uses(first_letters, [&](const CandidatePreference::Use& use) {
        if (use.weight <= highest || !reads(use.text, use.syllables)) return;
        // Hidden words, as in begun_own_word.
        if (is_system_entry_disabled(use.text) || is_withheld(use.text)) return;
        highest = use.weight;
    });
    return highest;
}

size_t Dict::user_entry_count() const { return user_lexicon_->entry_count(); }

uint64_t Dict::user_dict_version() const {
    // Every change of the word lists moves the version too (caches keyed on it are refreshed).
    return user_lexicon_->version() + (extension_generation_.load() << 40);
}

bool Dict::set_extension(std::vector<ExtensionWord> words, const std::atomic<bool>* give_up) {
    std::shared_ptr<const ExtensionLexicon> extension;
    if (!words.empty()) {
        if (kind_ == UserDictKind::PINYIN) {
            extension = ExtensionLexicon::build_pinyin(std::move(words), syllabary_, give_up);
            if (extension) index_listed_words(*this, *extension);
        } else {
            extension = ExtensionLexicon::build_wubi(std::move(words));
        }
        if (!extension || (give_up && *give_up)) return false;
    }
    std::atomic_store(&extension_, std::move(extension));
    ++extension_generation_;
    return true;
}

void Dict::set_withheld(std::unordered_set<std::string> words) {
    std::shared_ptr<const std::unordered_set<std::string>> withheld;
    if (!words.empty()) withheld = std::make_shared<const std::unordered_set<std::string>>(std::move(words));
    std::atomic_store(&withheld_, std::move(withheld));
    ++extension_generation_;
}

bool Dict::is_withheld(const std::string& text) const {
    const auto withheld = std::atomic_load(&withheld_);
    return withheld && withheld->count(text) != 0;
}

void Dict::set_own_words(std::vector<ExtensionWord> words) {
    if (kind_ == UserDictKind::PINYIN) return;
    std::shared_ptr<const ExtensionLexicon> own;
    if (!words.empty()) own = ExtensionLexicon::build_wubi(std::move(words));
    std::atomic_store(&own_words_, std::move(own));
    ++extension_generation_;
}

void Dict::set_table_words(std::shared_ptr<TableWords> words) { std::atomic_store(&table_words_, std::move(words)); }

std::shared_ptr<TableWords> Dict::table_words() const { return std::atomic_load(&table_words_); }

std::shared_ptr<const ExtensionLexicon> Dict::extension() const {
    return std::atomic_load(&extension_);
}

std::vector<Candidate> Dict::lookup_extension_key(const std::string& key, int limit,
                                                 int min_score) const {
    const auto extension = std::atomic_load(&extension_);
    if (!extension) return {};
    std::vector<Candidate> candidates = extension->lookup_key(key, limit, min_score);
    filter_disabled_system_candidates(candidates);
    return candidates;
}

bool Dict::contains_system_entry(const std::string& text, const std::string& code) const {
    if (!dict_entries_ || code.empty()) {
        return false;
    }
    auto entry_code = [&](std::uint32_t index) {
        const auto& entry = dict_entries_[index];
        return std::string_view(dict_strings_ + entry.syllable_ids_offset, entry.syllable_ids_len);
    };
    std::uint32_t lower = 0;
    std::uint32_t upper = dict_entry_count_;
    while (lower < upper) {
        const std::uint32_t middle = lower + (upper - lower) / 2;
        if (entry_code(middle) < code) {
            lower = middle + 1;
        } else {
            upper = middle;
        }
    }
    for (std::uint32_t index = lower; index < dict_entry_count_ && entry_code(index) == code;
         ++index) {
        const auto& entry = dict_entries_[index];
        if (shown_text_is(std::string_view(dict_strings_ + entry.text_offset, entry.text_len), text)) {
            return true;
        }
    }
    return false;
}

std::vector<Candidate> Dict::lookup_user_exact(const std::string& code, int limit,
                                               const QueryBudget& budget, QueryTrace* trace,
                                               UserLookupStats* stats) const {
    return user_lexicon_->lookup_exact(code, limit, budget, trace, stats);
}

std::vector<Candidate> Dict::lookup_user_prefix(const std::string& prefix, int limit,
                                                const QueryBudget& budget, QueryTrace* trace,
                                                UserLookupStats* stats) const {
    return user_lexicon_->lookup_prefix(prefix, limit, budget, trace, stats);
}

std::vector<Candidate> Dict::lookup_user_indexed(const std::string& key, int limit,
                                                 const QueryBudget& budget, QueryTrace* trace,
                                                 UserLookupStats* stats) const {
    return user_lexicon_->lookup_indexed(key, limit, budget, trace, stats);
}

bool Dict::load_candidate_preferences(const std::string& path) {
    return candidate_preference_->load(path);
}

// The fuzzy pinyin picks and the typo suppressions are saved with them: a commit adds to them in
// memory only (fuzzy_pinyin.h, typo_suppressions.h).
bool Dict::save_candidate_preferences() {
    const bool preferences_saved = candidate_preference_->save();
    const bool suppressions_saved = typo_suppressions_->save();
    return fuzzy_picks_->save() && suppressions_saved && preferences_saved;
}

bool Dict::merge_candidate_preference_contents(const std::string& imported,
                                                UserDataMergeResult* result) {
    return candidate_preference_->merge_contents_and_save(imported, result);
}

bool Dict::save_candidate_preferences_if_due(std::chrono::milliseconds delay) {
    const bool preferences_saved = candidate_preference_->save_if_due(delay);
    const bool suppressions_saved = typo_suppressions_->save();
    return fuzzy_picks_->save() && suppressions_saved && preferences_saved;
}

void Dict::freeze_candidate_preferences() { candidate_preference_->freeze(); }

bool Dict::record_candidate_preference(const Candidate& candidate, const std::string& code,
                                       CandidatePreferenceReceipt* receipt) {
    return candidate_preference_->record(candidate, code, receipt);
}

bool Dict::revoke_candidate_preference(const CandidatePreferenceReceipt& receipt) {
    return candidate_preference_->revoke(receipt);
}

RecentUse Dict::recent_use(const Candidate& candidate, const std::string& code) const {
    return candidate_preference_->recent_use(candidate, code);
}

namespace {

// A tentative (picked once) word rises within its ranking group, as x20 frequency.
int boosted_score(int frequency) {
    if (frequency >= kRankingGroupsBegin && frequency < kRankingGroupsEnd) {
        const int group_top =
            (frequency / kRankingGroupSpan) * kRankingGroupSpan + kRankingGroupSpan - 1;
        return (std::min)(frequency + kLearnedBoost, group_top);
    }
    return frequency + kLearnedBoost;
}

}  // namespace

void Dict::apply_candidate_preferences(const std::string& code, CandidateSource source,
                                       std::vector<Candidate>& candidates, int limit,
                                       bool add_unlisted) const {
    if (limit <= 0) {
        return;
    }
    auto preferences = candidate_preference_->preferred_candidates(code, source);
    const bool filter_disabled = disabled_system_entry_count() != 0;
    for (auto& preference : preferences) {
        if (filter_disabled && is_system_entry_disabled(preference.text) &&
            preference.origin != CandidateOrigin::kUser) {
            continue;
        }
        auto existing =
            std::find_if(candidates.begin(), candidates.end(), [&](const Candidate& candidate) {
                return candidate.text == preference.text;
            });
        const bool boost_only = preference.frequency == kLearnedBoostRequest;
        if (existing != candidates.end()) {
            existing->learned = true;
            if (existing->origin == CandidateOrigin::kLearned) {
                continue;
            }
            existing->frequency = boost_only
                                      ? boosted_score(existing->frequency)
                                      : (std::max)(existing->frequency, preference.frequency);
            continue;
        }
        if (preference.origin == CandidateOrigin::kComposed) {
            // A learned sentence: composed, never in the dictionary.
            candidates.push_back(std::move(preference));
            continue;
        }
        if (!preference_candidate_available(preference, source)) {
            // A word of a disabled word list is hidden with its list.
            if (!add_unlisted || is_withheld(preference.text)) {
                continue;
            }
            preference.frequency = kFallbackCandidateScore;
        } else if (boost_only) {
            // Outside the fetched window: boosted from the score it had when picked.
            preference.frequency = preference.source_frequency > 0
                                       ? boosted_score(preference.source_frequency)
                                       : kLearnedAbsentScore;
        }
        preference.source_frequency = 0;
        candidates.push_back(std::move(preference));
    }
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const Candidate& left, const Candidate& right) {
                         return left.frequency > right.frequency;
                     });
    if (static_cast<int>(candidates.size()) > limit) {
        candidates.resize(static_cast<std::size_t>(limit));
    }
}

bool Dict::preference_candidate_available(const Candidate& candidate,
                                          CandidateSource source) const {
    if (user_lexicon_->contains_candidate(candidate.text, candidate.code, candidate.syllables)) {
        return true;
    }
    const std::string& target_code = candidate.syllables.empty() ? candidate.code : candidate.syllables;
    for (const auto& words : {std::atomic_load(&extension_), std::atomic_load(&own_words_)}) {
        if (words && words->contains(candidate.text, target_code)) return true;
    }
    return system_holds(candidate, source);
}

bool Dict::system_holds(const Candidate& candidate, CandidateSource source) const {
    if (!dict_entries_) {
        return false;
    }
    // Learned or added without its syllables: only the letters typed are known.
    if (candidate.syllables.empty() && source == CandidateSource::kPinyin &&
        short_cache_.is_loaded()) {
        const auto cached = short_cache_.lookup(candidate.code, 128);
        if (std::any_of(cached.begin(), cached.end(),
                        [&](const Candidate& item) { return item.text == candidate.text; })) {
            return true;
        }
    }
    return contains_system_entry(candidate.text, candidate.syllables.empty() ? candidate.code : candidate.syllables);
}

std::vector<UserDictEntryInfo> Dict::query_candidate_preferences(const std::string& query,
                                                                 size_t offset, size_t limit,
                                                                 size_t* match_total) const {
    return candidate_preference_->query(query, offset, limit, match_total);
}

bool Dict::delete_candidate_preferences(const std::vector<LexiconEntryKey>& entries) {
    return candidate_preference_->erase(entries);
}

bool Dict::clear_candidate_preferences() { return candidate_preference_->clear(); }

bool Dict::delete_candidate_preferences_and_save(const std::vector<LexiconEntryKey>& entries) {
    return candidate_preference_->erase_and_save(entries);
}

bool Dict::clear_candidate_preferences_and_save() {
    return candidate_preference_->clear_and_save();
}

bool Dict::clear_candidate_preferences_for_code_and_save(const std::string& code) {
    return candidate_preference_->erase_code_and_save(code);
}

size_t Dict::candidate_preference_count() const { return candidate_preference_->entry_count(); }

uint64_t Dict::candidate_preference_version() const { return candidate_preference_->version(); }

bool Dict::load_manual_candidate_order(const std::string& path) {
    return manual_candidate_order_->load(path);
}

bool Dict::merge_manual_candidate_order_contents(const std::string& imported,
                                                  UserDataMergeResult* result) {
    return manual_candidate_order_->merge_contents_and_save(imported, result);
}

bool Dict::resolve_manual_candidate(const ManualCandidateOrderEntry& entry, CandidateSource source,
                                    Candidate* candidate) const {
    if (!candidate) {
        return false;
    }
    if (user_lexicon_->contains_candidate_identity(entry.text, entry.code, entry.syllables)) {
        candidate->text = entry.text;
        candidate->code = entry.code;
        candidate->syllables = entry.syllables;
        candidate->frequency = kFallbackCandidateScore;
        candidate->source = source;
        candidate->origin = CandidateOrigin::kUser;
        return true;
    }
    // Imported lists (including My Words) have their own snapshot. A pin must
    // resolve through an enabled source even when its word fell outside the
    // current translator window. Never match a different syllable partition.
    const auto extension = std::atomic_load(&extension_);
    if (extension) {
        if (source == CandidateSource::kWubi && entry.syllables.empty() &&
            extension->contains(entry.text, entry.code)) {
            candidate->text = entry.text;
            candidate->code = entry.code;
            candidate->source = source;
            return true;
        }
        if (source == CandidateSource::kPinyin && !entry.syllables.empty()) {
            for (const auto* word : extension->match_syllables(entry.syllables)) {
                if (word->text != entry.text || word->compact != entry.code) continue;
                candidate->text = word->text;
                candidate->code = word->compact;
                candidate->syllables = word->code;
                candidate->frequency = candidate->source_frequency = word->frequency;
                candidate->source = source;
                return true;
            }
        }
    }
    if (!dict_entries_) {
        return false;
    }

    const std::string_view target_code =
        entry.syllables.empty() ? std::string_view(entry.code) : std::string_view(entry.syllables);
    auto entry_code = [&](std::uint32_t index) {
        const auto& dictionary_entry = dict_entries_[index];
        return std::string_view(dict_strings_ + dictionary_entry.syllable_ids_offset,
                                dictionary_entry.syllable_ids_len);
    };
    std::uint32_t lower = 0;
    std::uint32_t upper = dict_entry_count_;
    while (lower < upper) {
        const std::uint32_t middle = lower + (upper - lower) / 2;
        if (entry_code(middle) < target_code) {
            lower = middle + 1;
        } else {
            upper = middle;
        }
    }
    for (std::uint32_t index = lower;
         index < dict_entry_count_ && entry_code(index) == target_code; ++index) {
        const auto& dictionary_entry = dict_entries_[index];
        if (!shown_text_is(std::string_view(dict_strings_ + dictionary_entry.text_offset,
                                            dictionary_entry.text_len),
                           entry.text)) {
            continue;
        }
        fill_system_candidate(index, *candidate, 0);
        if (candidate->code != entry.code || candidate->syllables != entry.syllables) {
            continue;
        }
        candidate->source = source;
        return true;
    }
    return false;
}

void Dict::apply_manual_candidate_order(const std::string& code, CandidateSource source,
                                        std::vector<Candidate>& candidates, int limit,
                                        std::string_view candidate_input_code) const {
    if (limit <= 0) {
        return;
    }
    const auto ordered = manual_candidate_order_->entries_for(code);
    if (ordered.empty()) {
        return;
    }

    std::vector<Candidate> fixed;
    fixed.reserve(ordered.size());
    for (const auto& entry : ordered) {
        auto existing = std::find_if(candidates.begin(), candidates.end(), [&](const auto& item) {
            return item.text == entry.text && item.code == entry.code &&
                   item.syllables == entry.syllables;
        });
        Candidate resolved;
        if (existing != candidates.end()) {
            resolved = std::move(*existing);
            candidates.erase(existing);
        } else if (!resolve_manual_candidate(entry, source, &resolved)) {
            continue;
        }
        if (!candidate_input_code.empty()) {
            resolved.input_code.assign(candidate_input_code.data(), candidate_input_code.size());
        }
        if (is_system_entry_disabled(resolved.text) && resolved.origin != CandidateOrigin::kUser) {
            continue;
        }
        const auto same_identity = [&](const auto& item) {
            return item.text == resolved.text && item.code == resolved.code &&
                   item.syllables == resolved.syllables;
        };
        if (std::none_of(fixed.begin(), fixed.end(), same_identity)) {
            candidates.erase(std::remove_if(candidates.begin(), candidates.end(), same_identity),
                             candidates.end());
            resolved.pinned = true;
            fixed.push_back(std::move(resolved));
        }
    }
    candidates.insert(candidates.begin(), std::make_move_iterator(fixed.begin()),
                      std::make_move_iterator(fixed.end()));
    if (static_cast<int>(candidates.size()) > limit) {
        candidates.resize(static_cast<std::size_t>(limit));
    }
}

std::vector<ManualCandidateOrderEntry> Dict::manual_candidate_order(const std::string& code) const {
    return manual_candidate_order_->entries_for(code);
}

bool Dict::replace_manual_candidate_order_and_save(
    const std::string& code, const std::vector<ManualCandidateOrderEntry>& entries) {
    return manual_candidate_order_->replace_and_save(code, entries);
}

bool Dict::replace_manual_candidate_order_if_version(
    const std::string& code, const std::vector<ManualCandidateOrderEntry>& entries,
    uint64_t expected_version, bool* version_conflict) {
    return manual_candidate_order_->replace_and_save_if_version(code, entries, expected_version,
                                                                version_conflict);
}

bool Dict::has_manual_candidate_order(const std::string& input_code, const std::string& text,
                                      const std::string& candidate_code,
                                      const std::string& syllables) const {
    return manual_candidate_order_->contains(input_code, text, candidate_code, syllables);
}

bool Dict::has_candidate_preference(const std::string& text, const std::string& code) const {
    return candidate_preference_->contains(text, code);
}

bool Dict::can_resolve_manual_candidate(const ManualCandidateOrderEntry& entry,
                                        CandidateSource source) const {
    Candidate candidate;
    return resolve_manual_candidate(entry, source, &candidate) &&
           (candidate.origin == CandidateOrigin::kUser ||
            !is_system_entry_disabled(candidate.text));
}

uint64_t Dict::manual_candidate_order_version() const {
    return manual_candidate_order_->version();
}

bool Dict::load_disabled_system_entries(const std::string& path) {
    return disabled_system_lexicon_->load(path);
}

bool Dict::merge_disabled_system_contents(const std::string& imported,
                                          UserDataMergeResult* result) {
    return disabled_system_lexicon_->merge_contents_and_save(imported, result);
}

bool Dict::save_disabled_system_entries() { return disabled_system_lexicon_->save(); }

bool Dict::disable_system_entry(const std::string& text) {
    return disabled_system_lexicon_->disable(text);
}

bool Dict::restore_system_entry(const std::string& text) {
    return disabled_system_lexicon_->restore(text);
}

bool Dict::disable_system_entry_and_save(const std::string& text) {
    return disabled_system_lexicon_->disable_and_save(text);
}

bool Dict::restore_system_entry_and_save(const std::string& text) {
    return disabled_system_lexicon_->restore_and_save(text);
}

bool Dict::is_system_entry_disabled(const std::string& text) const {
    return disabled_system_lexicon_->contains(text);
}

void Dict::filter_disabled_system_candidates(std::vector<Candidate>& candidates) const {
    disabled_system_lexicon_->filter(candidates);
}

std::vector<UserDictEntryInfo> Dict::query_disabled_system_entries(
    const std::string& query, size_t offset, size_t limit, size_t* match_total) const {
    return disabled_system_lexicon_->query(query, offset, limit, match_total);
}

size_t Dict::disabled_system_entry_count() const {
    return disabled_system_lexicon_->entry_count();
}

uint64_t Dict::disabled_system_entry_version() const {
    return disabled_system_lexicon_->version();
}

} // namespace cxxime
