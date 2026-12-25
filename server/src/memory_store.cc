// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "memory_store.h"

#include <algorithm>
#include <ctime>
#include <exception>
#include <optional>
#include <unordered_set>
#include <utility>

#include <windows.h>

#include <cxxime/memory_control.h>
#include <cxxime/problem_log.h>
#include <cxxime/skin_package.h>  // write_file_atomically
#include <cxxime/user_backup_control.h>
#include <cxxime/utf8_path.h>
#include <cxxime/word_gap.h>

#include "uni_queue.h"

namespace {

using Json = nlohmann::ordered_json;
using Kind = cxxime::MemoryEdit::Kind;

constexpr std::uint64_t kMaxFileBytes = 16 * 1024 * 1024;
constexpr std::size_t kLongestNote = 256;  // characters: what the model's prompt takes (uni_model.cc)
constexpr const char* kKindNames[] = {"add", "change", "delete"};

std::size_t characters(const std::string& text) {
    return static_cast<std::size_t>(
        std::count_if(text.begin(), text.end(), [](unsigned char c) { return (c & 0xC0) != 0x80; }));
}

// Text from outside on one line, without spaces around it. "" for broken UTF-8.
std::string clean(const std::string& text) {
    std::string line;
    for (std::size_t i = 0; i < text.size();) {
        const std::size_t from = i;
        const char32_t c = cxxime::utf8_code_point_at(text, &i);
        if (c == 0xFFFD) return {};
        const bool control = c < 0x20 || (c >= 0x7F && c <= 0x9F) || (c >= 0x2028 && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069);
        if (control) line += ' ';
        else line.append(text, from, i - from);
    }
    line.erase(0, line.find_first_not_of(' '));
    line.erase(line.find_last_not_of(' ') + 1);
    return line;
}

std::int64_t now() { return static_cast<std::int64_t>(std::time(nullptr)); }

Json note_json(const MemoryNote& note) {
    return {{"id", note.id}, {"text", note.text}, {"global", note.global}, {"auto", note.automatic}, {"changed", note.changed}};
}
Json change_json(const MemoryChange& change) {
    return {{"time", change.time}, {"kind", kKindNames[static_cast<int>(change.kind)]}, {"old", change.old_text}, {"new", change.new_text}};
}

// The user may have edited the file: anything unexpected leaves the entry out.
std::optional<MemoryNote> read_note(const Json& json) {
    try {
        MemoryNote note;
        note.id = json.value("id", 0u);
        note.text = clean(json.at("text").get<std::string>());
        note.global = json.value("global", false);
        note.automatic = json.value("auto", false);
        note.changed = json.value("changed", std::int64_t{0});
        if (note.text.empty() || characters(note.text) > kLongestNote) return std::nullopt;
        return note;
    } catch (const nlohmann::json::exception&) {
        return std::nullopt;
    }
}
std::optional<MemoryChange> read_change(const Json& json) {
    try {
        MemoryChange change;
        change.time = json.at("time").get<std::int64_t>();
        change.note = json.value("id", 0u);
        change.old_text = clean(json.at("old").get<std::string>());
        change.new_text = clean(json.at("new").get<std::string>());
        const std::string kind = json.at("kind").get<std::string>();
        const auto found = std::find(std::begin(kKindNames), std::end(kKindNames), kind);
        if (found == std::end(kKindNames) || characters(change.old_text) > kLongestNote ||
            characters(change.new_text) > kLongestNote) {
            return std::nullopt;
        }
        change.kind = static_cast<Kind>(found - std::begin(kKindNames));
        return change;
    } catch (const nlohmann::json::exception&) {
        return std::nullopt;
    }
}

// Global first, then newest change first; equal ones stay as they are.
void sort_notes(std::vector<MemoryNote>* notes) {
    std::stable_sort(notes->begin(), notes->end(), [](const MemoryNote& a, const MemoryNote& b) {
        return a.global != b.global ? a.global : a.changed > b.changed;
    });
}

template <typename Notes>
auto find_note(Notes& notes, std::uint32_t id) {
    return std::find_if(notes.begin(), notes.end(), [id](const MemoryNote& note) { return note.id == id; });
}
bool has_text(const std::vector<MemoryNote>& notes, const std::string& text) {
    return std::any_of(notes.begin(), notes.end(), [&](const MemoryNote& note) { return note.text == text; });
}

}  // namespace

MemoryStore& MemoryStore::instance() {
    static MemoryStore store;
    return store;
}

cxxime::Config::UniConfig::Memory MemoryStore::settings() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return settings_;
}

void MemoryStore::configure(const cxxime::Config& config) {
    UniQueue::Options options;
    std::vector<std::shared_ptr<const cxxime::MemoryIndex>> old;
    std::lock_guard<std::mutex> lock(mutex_);
    enabled_ = uni_options(config, &options) && config.uni.memory.enable;
    settings_ = config.uni.memory;
    old = take_indexes_locked();
    ++revision_;  // on, off or other numbers: other notes
}

// ---------------------------------------------------------------- finding

MemoryStore::Index* MemoryStore::index_locked(const std::shared_ptr<const cxxime::CharSyllables>& syllables,
                                              cxxime::MemoryScheme scheme) {
    const auto kept = std::find_if(indexes_.begin(), indexes_.end(),
                                   [&](const Index& one) { return one.syllables == syllables && one.scheme == scheme; });
    return kept != indexes_.end() ? &*kept : nullptr;
}

void MemoryStore::make_index(const std::shared_ptr<const cxxime::CharSyllables>& syllables, cxxime::MemoryScheme scheme) {
    const std::lock_guard<std::mutex> making(making_mutex_);
    std::vector<std::string> notes;
    std::unordered_map<std::string, Units> known;
    cxxime::MemoryIndex::Options options;
    std::uint64_t revision = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        Index* kept = index_locked(syllables, scheme);
        if (kept && kept->index) return;
        if (!kept) {
            constexpr std::size_t kIndexes = 4;  // methods in use at the same time
            if (indexes_.size() >= kIndexes) indexes_.erase(indexes_.begin());
            kept = &indexes_.emplace_back(Index{syllables, scheme, {}, nullptr});
        }
        known.swap(kept->readings);
        for (const MemoryNote& note : contents_.notes) {
            if (!note.global) notes.push_back(note.text);
        }
        options = {settings_.k1, settings_.b, settings_.min_count};
        revision = revision_;
    }
    std::unordered_map<std::string, Units> readings;  // only of the notes there are now
    std::vector<const Units*> units;
    for (const std::string& note : notes) {
        const auto [read, first] = readings.try_emplace(note);
        const auto before = first ? known.find(note) : known.end();
        if (before != known.end()) read->second = std::move(before->second);
        else if (first) read->second = cxxime::note_units(note, scheme, *syllables);
        units.push_back(&read->second);
    }
    auto index = std::make_shared<const cxxime::MemoryIndex>(units, options);
    std::lock_guard<std::mutex> lock(mutex_);
    Index* kept = index_locked(syllables, scheme);
    kept->readings = std::move(readings);
    if (revision_ == revision) kept->index = std::move(index);
}

std::vector<std::shared_ptr<const cxxime::MemoryIndex>> MemoryStore::take_indexes_locked() {
    std::vector<std::shared_ptr<const cxxime::MemoryIndex>> old;
    for (Index& kept : indexes_) old.push_back(std::exchange(kept.index, nullptr));
    return old;
}

void MemoryStore::prepare(std::shared_ptr<const cxxime::Dict> dict, cxxime::MemoryScheme scheme) {
    const auto syllables = cxxime::CharSyllables::made(*dict);
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_ || !any_to_find_locked()) return;
    const Index* kept = syllables ? index_locked(syllables, scheme) : nullptr;
    if (kept && kept->index) return;
    to_prepare_ = {std::move(dict), scheme};
    if (!preparer_.joinable()) preparer_ = std::thread([this] { run_preparer(); });
    prepare_changed_.notify_all();
}

void MemoryStore::run_preparer() {
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
        prepare_changed_.wait(lock, [this] { return stopping_ || to_prepare_.dict; });
        if (stopping_) return;
        ToPrepare now = std::exchange(to_prepare_, {});
        preparing_ = true;
        lock.unlock();
        make_index(cxxime::CharSyllables::of(*now.dict), now.scheme);
        now = {};  // the dictionary may be closed by this
        lock.lock();
        preparing_ = false;
        prepare_changed_.notify_all();
    }
}

void MemoryStore::wait_prepared_for_testing() {
    std::unique_lock<std::mutex> lock(mutex_);
    prepare_changed_.wait(lock, [this] { return !preparing_ && !to_prepare_.dict; });
}

void MemoryStore::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
        prepare_changed_.notify_all();
    }
    if (preparer_.joinable()) preparer_.join();
}

cxxime::FoundMemories MemoryStore::find(const cxxime::MemoryQuery& query) {
    bool search = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!enabled_ || contents_.notes.empty()) return {};
        search = query.dict && any_to_find_locked();
    }
    const bool by_reading = search && (!query.units.empty() || !query.text.empty());
    const auto syllables = !by_reading ? nullptr
                           : query.wait ? cxxime::CharSyllables::of(*query.dict)
                                        : cxxime::CharSyllables::made(*query.dict);
    const Units text = syllables && !query.text.empty() ? cxxime::note_units(query.text, query.scheme, *syllables) : Units();

    std::unique_lock<std::mutex> lock(mutex_);
    const auto index_now = [&]() -> const cxxime::MemoryIndex* {
        const Index* kept = syllables ? index_locked(syllables, query.scheme) : nullptr;
        return kept ? kept->index.get() : nullptr;
    };
    const cxxime::MemoryIndex* index = index_now();
    while (syllables && !index && query.wait && any_to_find_locked()) {  // again when an edit came between
        lock.unlock();
        make_index(syllables, query.scheme);
        lock.lock();
        index = index_now();
    }
    if (!enabled_) return {};
    cxxime::FoundMemories found;
    std::size_t left = static_cast<std::size_t>(settings_.notes_per_prompt);
    std::size_t room = static_cast<std::size_t>(settings_.prompt_chars);
    const std::size_t most_found = static_cast<std::size_t>(settings_.found_per_prompt);
    // The global ones, then the best: from the first one without room on, none is given.
    const auto give = [&](const std::string& text, std::vector<std::string>* list) {
        const std::size_t length = characters(text);
        if (length > room || (list == &found.recalled && list->size() >= most_found)) left = 0;
        if (left == 0) return false;
        list->push_back(text);
        --left;
        room -= length;
        return true;
    };
    std::vector<const std::string*> others;  // in the order of the index
    for (const MemoryNote& note : contents_.notes) {
        if (note.global) give(note.text, &found.pinned);
        else others.push_back(&note.text);
    }
    if (!search || others.empty()) return found;
    room = (std::min)(room, query.most_chars);

    std::vector<bool> given(others.size(), false);
    const double least = query.units.empty() ? query.text_min_score : settings_.min_score;
    if (index) {
        for (const auto& hit : query.units.empty() ? index->find_text(text, least) : index->find(query.units, query.scheme, least)) {
            give(*others[hit.note], &found.recalled);
            given[hit.note] = true;
        }
    }
    for (std::size_t i = 0; i < others.size() && left > 0 && !query.containing.empty(); ++i) {
        // A single character is in too many notes to say anything.
        const bool named = std::any_of(query.containing.begin(), query.containing.end(), [&](const std::string& word) {
            return characters(word) >= 2 && others[i]->find(word) != std::string::npos;
        });
        if (named && !given[i]) give(*others[i], &found.recalled);
    }
    return found;
}

std::vector<MemoryNote> MemoryStore::notes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return contents_.notes;
}

// ---------------------------------------------------------------- the file

void MemoryStore::load(const std::string& path) {
    std::lock_guard<std::mutex> io(io_mutex_);
    path_ = path;
    read_locked();
}

void MemoryStore::read_locked() {
    unreadable_ = false;
    std::uint64_t size = 0;
    if (!cxxime::file_size_utf8(path_, &size)) return;  // none yet
    std::string text;
    const bool fits = size <= kMaxFileBytes;
    if (fits && !cxxime::read_text_file_utf8(path_, &text, kMaxFileBytes)) {
        unreadable_ = true;
        cxxime::log_problem("memory", "notes.json cannot be read: " + cxxime::windows_error_text(GetLastError()));
        return;
    }
    const Json file = fits ? Json::parse(text, nullptr, false) : Json();
    if (!file.is_object() || !file.contains("notes") || !file["notes"].is_array()) {
        const std::wstring from = cxxime::utf8_to_wide_path(path_);
        const std::string folder = path_.substr(0, path_.find_last_of("\\/") + 1);
        std::string kept = folder + "notes.broken.json";
        bool moved = MoveFileExW(from.c_str(), cxxime::utf8_to_wide_path(kept).c_str(), 0) != FALSE;
        if (!moved) {
            kept = folder + "notes.broken.2.json";
            moved = MoveFileExW(from.c_str(), cxxime::utf8_to_wide_path(kept).c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE;
        }
        unreadable_ = !moved;
        cxxime::log_problem("memory", moved ? "notes.json is damaged; kept as another file" : "notes.json is damaged and cannot be renamed");
        std::lock_guard<std::mutex> lock(mutex_);
        if (moved) broken_ = kept;
        return;
    }

    const cxxime::Config::UniConfig::Memory limits = settings();
    Contents contents;
    std::size_t bad = 0;
    std::uint32_t last_id = 0;
    for (const Json& entry : file["notes"]) {
        std::optional<MemoryNote> note = read_note(entry);
        if (!note) {
            ++bad;
            continue;
        }
        last_id = (std::max)(last_id, note->id);
        contents.notes.push_back(std::move(*note));
    }
    if (file.contains("changes") && file["changes"].is_array()) {
        for (const Json& entry : file["changes"]) {
            std::optional<MemoryChange> change = read_change(entry);
            if (!change) {
                ++bad;
                continue;
            }
            last_id = (std::max)(last_id, change->note);
            contents.changes.push_back(std::move(*change));
        }
    }
    const auto next_id = file.find("next_id");
    contents.next_id = next_id != file.end() && next_id->is_number_unsigned() ? next_id->get<std::uint32_t>() : 1;
    contents.next_id = (std::max)(contents.next_id, last_id + 1);
    // Ids that a hand put in twice or left out; globals over the limits become ordinary.
    std::unordered_set<std::uint32_t> ids;
    int globals = 0;
    std::size_t global_chars = 0;
    for (MemoryNote& note : contents.notes) {
        if (note.id == 0 || !ids.insert(note.id).second) note.id = contents.next_id++;
        if (!note.global) continue;
        global_chars += characters(note.text);
        note.global = ++globals <= limits.max_global && global_chars <= static_cast<std::size_t>(limits.global_chars);
    }
    sort_notes(&contents.notes);
    if (bad > 0) cxxime::log_problem("memory", "notes.json: " + std::to_string(bad) + " entries cannot be read");
    std::vector<std::shared_ptr<const cxxime::MemoryIndex>> old;
    std::lock_guard<std::mutex> lock(mutex_);
    contents_ = std::move(contents);
    old = take_indexes_locked();
    ++revision_;
}

const char* MemoryStore::edit(const std::function<const char*(Contents&)>& change) {
    std::lock_guard<std::mutex> io(io_mutex_);
    if (unreadable_) read_locked();  // a virus scanner may have held it
    if (unreadable_) return "unreadable";
    const auto file_text = [](const Contents& contents) {
        Json file = {{"version", 1}, {"next_id", contents.next_id}, {"notes", Json::array()}, {"changes", Json::array()}};
        for (const MemoryNote& note : contents.notes) file["notes"].push_back(note_json(note));
        for (const MemoryChange& one : contents.changes) {
            Json entry = change_json(one);
            entry["id"] = one.note;
            file["changes"].push_back(std::move(entry));
        }
        return file.dump(1) + "\n";
    };
    Contents next = contents_;  // only written with io_mutex_ held
    if (const char* error = change(next)) return error;
    sort_notes(&next.notes);
    const std::string text = file_text(next);
    if (text == file_text(contents_)) return nullptr;
    if (!cxxime::write_file_atomically(path_, text)) {
        cxxime::log_problem("memory", "notes.json cannot be written: " + cxxime::windows_error_text(GetLastError()));
        return "not_written";
    }
    std::vector<std::shared_ptr<const cxxime::MemoryIndex>> old;
    std::lock_guard<std::mutex> lock(mutex_);
    contents_ = std::move(next);
    old = take_indexes_locked();
    broken_.clear();
    ++revision_;
    return nullptr;
}

// ---------------------------------------------------------------- 自动记忆

void MemoryStore::apply(const std::vector<cxxime::MemoryEdit>& edits, const std::vector<MemoryNote>& shown) {
    if (edits.empty()) return;
    edit([&](Contents& contents) -> const char* {
        // What the user allows now, not when the model was asked.
        cxxime::Config::UniConfig::Memory limits;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!enabled_) return nullptr;
            limits = settings_;
        }
        std::vector<MemoryNote>& notes = contents.notes;
        for (const cxxime::MemoryEdit& one : edits) {
            if (!(one.kind == Kind::kAdd ? limits.model_may_add() : limits.model_may_edit())) continue;
            MemoryChange change{now(), 0, one.kind, "", clean(one.text)};
            if (one.kind != Kind::kDelete && (change.new_text.empty() || has_text(notes, change.new_text))) continue;
            if (one.kind == Kind::kAdd) {
                if (notes.size() >= static_cast<std::size_t>(limits.max_notes)) continue;
                change.note = contents.next_id++;
                notes.insert(notes.begin(), {change.note, change.new_text, false, true, change.time});
            } else {
                const MemoryNote& seen = shown[one.note];
                const auto note = find_note(notes, seen.id);
                if (note == notes.end() || note->global || seen.global || note->text != seen.text) continue;
                change.note = seen.id;
                change.old_text = seen.text;
                notes.erase(note);
                if (one.kind == Kind::kChange) notes.insert(notes.begin(), {seen.id, change.new_text, false, true, change.time});
            }
            contents.changes.insert(contents.changes.begin(), std::move(change));
        }
        const std::size_t most = static_cast<std::size_t>(limits.change_count);
        if (contents.changes.size() > most) contents.changes.resize(most);
        return nullptr;
    });
}

// ---------------------------------------------------------------- the page's requests

const char* MemoryStore::global_problem(const Contents& contents, std::uint32_t id, const std::string& text) const {
    const cxxime::Config::UniConfig::Memory limits = settings();
    int count = 1;
    std::size_t together = characters(text);
    for (const MemoryNote& note : contents.notes) {
        if (!note.global || note.id == id) continue;
        ++count;
        together += characters(note.text);
    }
    if (count > limits.max_global) return "global_full";
    return together > static_cast<std::size_t>(limits.global_chars) ? "global_long" : nullptr;
}

const char* MemoryStore::edit_by_request(const std::string& operation, const nlohmann::json& request) {
    const cxxime::Config::UniConfig::Memory limits = settings();
    if (operation == "clear") {
        return edit([](Contents& contents) -> const char* {
            contents.notes.clear();
            contents.changes.clear();
            return nullptr;
        });
    }
    const bool writes = operation == "add" || operation == "edit";
    const std::string text = writes ? clean(request.at("text").get<std::string>()) : std::string();
    if (writes && text.empty()) return "invalid";
    if (writes && characters(text) > static_cast<std::size_t>(limits.note_chars)) return "too_long";
    if (operation == "add") {
        const bool global = request.value("global", false);
        return edit([&](Contents& contents) -> const char* {
            if (has_text(contents.notes, text)) return nullptr;
            if (contents.notes.size() >= static_cast<std::size_t>(limits.max_notes)) return "full";
            if (const char* error = global ? global_problem(contents, 0, text) : nullptr) return error;
            contents.notes.insert(contents.notes.begin(), {contents.next_id++, text, global, false, now()});
            return nullptr;
        });
    }
    if (operation != "edit" && operation != "set_global" && operation != "delete") return "invalid";
    const std::uint32_t id = request.at("id").get<std::uint32_t>();
    const std::string old_text = request.at("old").get<std::string>();
    const bool global = operation == "set_global" && request.at("global").get<bool>();
    return edit([&](Contents& contents) -> const char* {
        std::vector<MemoryNote>& notes = contents.notes;
        const auto found = find_note(notes, id);
        if (found == notes.end() || found->text != old_text) return "changed";
        MemoryNote note = *found;
        if (operation == "delete") {
            notes.erase(found);
            auto& changes = contents.changes;
            changes.erase(std::remove_if(changes.begin(), changes.end(), [&](const MemoryChange& one) { return one.note == id; }),
                          changes.end());
            return nullptr;
        }
        if (operation == "edit") {
            if (note.text == text) return nullptr;
            note.text = text;
            note.automatic = false;
            note.changed = now();
        } else {
            note.global = global;
        }
        if (const char* error = note.global ? global_problem(contents, id, note.text) : nullptr) return error;
        notes.erase(found);
        notes.insert(notes.begin(), std::move(note));  // the newest among those of the same second
        return nullptr;
    });
}

nlohmann::json MemoryStore::page(const std::string& operation, std::size_t from) {
    {
        std::lock_guard<std::mutex> io(io_mutex_);
        if (unreadable_) read_locked();
        if (unreadable_) return {{"ok", false}, {"error", "unreadable"}};
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const bool list = operation == "list";
    const std::size_t total = list ? contents_.notes.size() : contents_.changes.size();
    nlohmann::json entries = nlohmann::json::array();
    std::size_t bytes = 0, at = from;
    for (; at < total; ++at) {
        nlohmann::json entry = list ? note_json(contents_.notes[at]) : change_json(contents_.changes[at]);
        bytes += entry.dump().size() + 1;
        if (bytes > cxxime::kMemoryPageBytes) break;
        entries.push_back(std::move(entry));
    }
    nlohmann::json answer = {{"ok", true}, {"revision", revision()}, {list ? "notes" : "changes", std::move(entries)}};
    answer["next"] = at < total ? nlohmann::json(at) : nlohmann::json();
    if (list) {
        answer["total"] = total;
        answer["limits"] = {{"notes", settings_.max_notes}, {"chars", settings_.note_chars}, {"global", settings_.max_global}};
        answer["broken"] = broken_;
    }
    return answer;
}

bool MemoryStore::handle_request(const std::string& payload, std::string* response) {
    nlohmann::json answer;
    try {
        const nlohmann::json request = nlohmann::json::parse(payload);
        const std::string operation = request.at("operation").get<std::string>();
        if (operation == "list" || operation == "changes") {
            answer = page(operation, request.value("from", std::size_t{0}));
        } else if (const char* error = edit_by_request(operation, request)) {
            answer = {{"ok", false}, {"error", error}};
        } else {
            answer = {{"ok", true}, {"revision", revision()}};
        }
    } catch (const nlohmann::json::exception&) {
        answer = {{"ok", false}, {"error", "invalid"}};
    }
    *response = answer.dump();
    return true;
}

// ---------------------------------------------------------------- backup

bool MemoryStore::backup(std::string* contents) {
    contents->clear();
    {
        std::lock_guard<std::mutex> io(io_mutex_);
        if (unreadable_) read_locked();
        if (unreadable_) return false;
    }
    const std::vector<MemoryNote> list = notes();
    if (list.empty()) return true;
    Json file = {{"version", 1}, {"notes", Json::array()}};
    for (const MemoryNote& note : list) file["notes"].push_back(note_json(note));
    *contents = file.dump(1) + "\n";
    return true;
}

const char* MemoryStore::merge(const std::string& contents, bool* changed) {
    *changed = false;
    const Json file = Json::parse(contents, nullptr, false);
    if (!file.is_object() || !file.contains("notes") || !file["notes"].is_array()) return cxxime::kBackupBroken;
    const std::size_t most = static_cast<std::size_t>(settings().max_notes);
    bool added = false, no_room = false;
    const char* error = edit([&](Contents& here) -> const char* {
        std::unordered_set<std::string> texts;
        for (const MemoryNote& note : here.notes) texts.insert(note.text);
        for (const Json& entry : file["notes"]) {
            std::optional<MemoryNote> note = read_note(entry);
            if (!note || !texts.insert(note->text).second) continue;
            if (here.notes.size() >= most) {
                no_room = true;
                break;
            }
            note->id = here.next_id++;
            note->global = note->global && !global_problem(here, note->id, note->text);
            here.notes.push_back(std::move(*note));
            added = true;
        }
        return nullptr;
    });
    *changed = added && !error;
    return error ? cxxime::kBackupNotWritten : no_room ? cxxime::kBackupNoRoom : nullptr;
}
