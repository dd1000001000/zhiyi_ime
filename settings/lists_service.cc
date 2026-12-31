// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "lists_service.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include <windows.h>
#include <shellapi.h>

#include <json.hpp>

#include <cxxime/control_client.h>
#include <cxxime/data_path.h>
#include <cxxime/word_list.h>
#include <cxxime/word_followers.h>

#include "settings_service.h"

namespace cxxime {
namespace settings {
namespace {

constexpr int kWordListTimeoutMs = 5000;  // as the Win32 pages (the dictionaries are rebuilt)
constexpr int kPatchTimeoutMs = 10000;

std::mutex& slot_mutex() {
    static std::mutex mutex;
    return mutex;
}
std::shared_ptr<ListsServices>& slot() {
    static std::shared_ptr<ListsServices> services;
    return services;
}

std::wstring wide(const std::string& utf8) {
    if (utf8.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>((std::max)(0, length)), L'\0');
    if (length > 0) MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), length);
    return out;
}

bool is_folder(const std::wstring& folder) {
    const DWORD attributes = GetFileAttributesW(folder.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

// Windows' app mode is dark: system_look.h system_prefers_dark, read here so that the page tests
// building this file need not link the window's code.
bool apps_use_dark_mode() {
    DWORD light = 1;
    DWORD size = sizeof(light);
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                        L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size) == ERROR_SUCCESS &&
           light == 0;
}

// ---------------------------------------------------------------- the program's

class WindowsListsServices : public ListsServices {
public:
    void run_worker(std::function<void()> task) override { std::thread(std::move(task)).detach(); }

    bool ensure_server() override { return start_server_and_wait(); }

    bool patch_config(const std::string& merge_patch, unsigned long* error_code) override {
        return patch_user_config(merge_patch, nullptr, error_code, 1500, L"", kPatchTimeoutMs);
    }

    bool word_lists(const WordListControlRequest& request, WordListControlResult* result) override {
        const WordListControlClient client(kWordListTimeoutMs);
        return client.execute(request, result);
    }

    bool system_dark() override { return apps_use_dark_mode(); }

    bool open_folder(const std::wstring& folder) override {
        // Only a folder that is there: a wrong path would make Windows show "cannot find".
        if (folder.empty() || !is_folder(folder)) return false;
        return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr,
                                                       SW_SHOWNORMAL)) > 32;
    }
};

// ---------------------------------------------------------------- test mode

bool has_cjk(const std::string& text) {
    for (unsigned char c : text) {
        if (c >= 0xE0) return true;  // a three-byte character (CJK and others): good enough for a test
    }
    return false;
}

std::string trim(const std::string& text) {
    std::size_t a = 0, b = text.size();
    while (a < b && (text[a] == ' ' || text[a] == '\t' || text[a] == '\r')) ++a;
    while (b > a && (text[b - 1] == ' ' || text[b - 1] == '\t' || text[b - 1] == '\r')) --b;
    return text.substr(a, b - a);
}

// The word lists of a pretend server: what the Win32 pages showed of the real one, kept in memory.
class TestListsServices : public ListsServices {
public:
    bool system_dark() override { return apps_use_dark_mode(); }

    TestListsServices() {
        WordListInfo sample;
        sample.id = "wl-test-1";
        sample.name = "Sample list";
        sample.file_name = "sample.scel";
        sample.format = "scel";
        sample.language = "zh";
        sample.imported_at = "2026-12-01 10:00";
        sample.read = 1200;
        sample.added = 1000;
        sample.existing = 150;
        sample.invalid = 50;
        sample.pinyin = 1000;
        sample.wubi = 900;
        sample.guessed = 3;
        lists_.push_back(sample);
    }

    bool patch_config(const std::string& merge_patch, unsigned long* error_code) override {
        if (error_code) *error_code = 0;
        // The sandbox's default.json, as test mode's Apply writes it (web_host.cc).
        const std::wstring path = wide(user_data_path("default.json"));
        nlohmann::json file = nlohmann::json::object();
        {
            std::ifstream in(path, std::ios::binary);
            if (in) {
                const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                file = nlohmann::json::parse(bytes, nullptr, false);
                if (!file.is_object()) file = nlohmann::json::object();
            }
        }
        const nlohmann::json patch = nlohmann::json::parse(merge_patch, nullptr, false);
        if (!patch.is_object()) return false;
        file.merge_patch(patch);
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out << file.dump(2);
        return static_cast<bool>(out);
    }

    bool open_folder(const std::wstring& folder) override { return !folder.empty(); }  // never a window

    // Test mode runs in a sandbox (dev/settings_web/cdp.py): what goes is the test's own data, and
    // only inside the user data folder; never the user's Recycle Bin.
    std::function<bool(const std::wstring&)> recycler() override {
        return [](const std::wstring& path) {
            std::error_code error;
            const std::filesystem::path root = std::filesystem::weakly_canonical(wide(user_data_dir()), error);
            const std::filesystem::path target = std::filesystem::weakly_canonical(path, error);
            const std::wstring r = root.wstring(), t = target.wstring();
            if (r.empty() || t.size() <= r.size() || t.compare(0, r.size(), r) != 0) return false;
            std::filesystem::remove_all(target, error);
            return !error;
        };
    }

    bool word_lists(const WordListControlRequest& request, WordListControlResult* result) override {
        std::lock_guard<std::mutex> lock(mutex_);
        *result = {};
        result->operation = request.operation;
        result->revision = std::to_string(version_);
        if (!request.revision.empty() && request.revision != result->revision) {
            result->error_code = ERROR_REVISION_MISMATCH;
            return false;
        }
        switch (request.operation) {
        case WordListOperation::kList:
            break;
        case WordListOperation::kPreview:
        case WordListOperation::kImport: {
            WordListInfo list;
            if (!request.path.empty() && !read_file(request.path, &list, &result->error_code)) return false;
            if (request.path.empty()) {
                list.language = "zh";
                list.format = "followers";
            }
            if (!request.name.empty()) {
                list.file_name = request.name;
                list.name = std::filesystem::path(wide(request.name)).stem().u8string();
            }
            WordFollowerTable groups;
            if (!request.followers_path.empty() && !load_word_followers(request.followers_path, &groups)) return false;
            auto existing = std::find_if(lists_.begin(), lists_.end(), [&](const auto& l) { return l.id == request.id; });
            if (!request.id.empty()) {
                if (existing == lists_.end()) return false;
                list.id = request.id;
                list.enabled = existing->enabled;
                list.name = existing->name;
                const auto& old = groups_[list.id];
                for (const auto& [key, values] : old.groups()) {
                    if (groups.lookup(key) && old.position(key) && !groups.position(key)) groups.set_position(key, old.position(key));
                }
            }
            counts(list, groups);
            if (request.operation == WordListOperation::kImport) {
                if (list.id.empty()) list.id = "wl-test-" + std::to_string(++next_id_);
                list.imported_at = "2026-12-09 12:00";
                groups_[list.id] = std::move(groups);
                if (existing == lists_.end()) lists_.push_back(list);
                else *existing = list;
            }
            result->list = list;
            break;
        }
        case WordListOperation::kSetEnabled:
        case WordListOperation::kRemove: {
            if (request.id == "my-all") {
                if (request.operation == WordListOperation::kSetEnabled) {
                    for (auto& list : lists_) if (is_my_word_list_id(list.id)) list.enabled = request.enabled;
                } else {
                    my_words_.clear();
                    groups_.erase(kMyChineseWordListId);
                    groups_.erase(kMyEnglishWordListId);
                    update_mine();
                }
                break;
            }
            const auto found = std::find_if(lists_.begin(), lists_.end(),
                                            [&](const WordListInfo& list) { return list.id == request.id; });
            if (found == lists_.end()) return false;
            if (request.operation == WordListOperation::kRemove) groups_.erase(request.id);
            if (request.operation == WordListOperation::kSetEnabled) {
                found->enabled = request.enabled;
            } else if (is_my_word_list_id(found->id)) {
                my_words_.erase(std::remove_if(my_words_.begin(), my_words_.end(),
                                               [&](const MyWordInfo& word) { return found->language == word.language; }),
                                my_words_.end());
                lists_.erase(found);
            } else {
                lists_.erase(found);
            }
            break;
        }
        case WordListOperation::kGuessed:
            result->words = {{"\xE7\x9F\xA5\xE6\x84\x8F", "zhi yi"}, {"\xE8\xBE\x93\xE5\x85\xA5", "shu ru"}};
            break;
        case WordListOperation::kPreviewWords:
        case WordListOperation::kAddWords: {
            result->lines = read_box(request.text);
            if (request.operation == WordListOperation::kAddWords) {
                std::size_t added = 0;
                for (const MyWordLineInfo& line : result->lines) {
                    if (line.status != "added") continue;
                    MyWordInfo word;
                    word.language = line.language;
                    word.text = line.text;
                    word.syllables = line.syllables;
                    my_words_.push_back(word);
                    ++added;
                }
                if (!request.anchor.empty()) {
                    auto& groups = groups_[kMyChineseWordListId];
                    std::vector<std::string> values;
                    if (const auto* old = groups.lookup(request.anchor)) values = *old;
                    values.insert(values.end(), request.values.begin(), request.values.end());
                    if (!groups.set_values(request.anchor, values) ||
                        (request.position && !groups.set_position(request.anchor, request.position))) return false;
                } else if (added == 0) {
                    result->error_code = kWordListErrorNothingNew;
                    return false;
                }
                update_mine();
            }
            break;
        }
        case WordListOperation::kSetFollowers: {
            auto& table = groups_[request.id];
            if (!table.set_position(request.anchor, request.position) ||
                (!request.position_only && !table.set_values(request.anchor, request.values))) return false;
            if (is_my_word_list_id(request.id)) update_mine();
            for (auto& list : lists_) if (list.id == request.id) counts(list, table);
            break;
        }
        case WordListOperation::kQueryFollowers: {
            const auto& table = groups_[request.id];
            for (const auto& [word, values] : table.groups()) {
                if (!request.anchor.empty() && word != request.anchor) continue;
                if (word.find(request.query) == std::string::npos &&
                    std::none_of(values.begin(), values.end(), [&](const auto& value) {
                        return value.find(request.query) != std::string::npos;
                    })) continue;
                const auto row = [&](const std::string& value) {
                    if (result->total++ >= request.offset && result->followers.size() < request.limit)
                        result->followers.push_back({word, value, table.position(word), values.size()});
                };
                if (request.position_only) {
                    if (table.position(word)) row({});
                    continue;
                }
                if (values.empty()) row({});
                for (const auto& value : values) row(value);
            }
            break;
        }
        case WordListOperation::kQueryWords: {
            std::vector<MyWordInfo> found;
            for (const MyWordInfo& word : my_words_) {
                if (request.query.empty() || word.text.find(request.query) != std::string::npos ||
                    word.syllables.find(request.query) != std::string::npos) {
                    found.push_back(word);
                }
            }
            result->total = found.size();
            for (std::size_t i = request.offset; i < found.size() && i < request.offset + request.limit; ++i) {
                result->my_words.push_back(found[i]);
            }
            break;
        }
        case WordListOperation::kSetReading: {
            const std::string pinyin = trim(request.pinyin);
            const bool letters = !pinyin.empty() && std::all_of(pinyin.begin(), pinyin.end(), [](char c) {
                return (c >= 'a' && c <= 'z') || c == ' ';
            });
            if (!letters) {
                result->error_code = kWordListErrorReading;
                result->problem = "not_pinyin";
                return false;
            }
            for (MyWordInfo& word : my_words_) {
                if (word.text == request.word.text && word.language == "zh") word.syllables = pinyin;
            }
            break;
        }
        case WordListOperation::kRemoveWords:
            for (const MyWordInfo& gone : request.words) {
                my_words_.erase(std::remove_if(my_words_.begin(), my_words_.end(),
                                               [&](const MyWordInfo& word) {
                                                   return word.text == gone.text && word.language == gone.language;
                                               }),
                                my_words_.end());
            }
            update_mine();
            break;
        default:
            return false;
        }
        if (request.operation != WordListOperation::kList && request.operation != WordListOperation::kPreview &&
            request.operation != WordListOperation::kPreviewWords && request.operation != WordListOperation::kQueryWords &&
            request.operation != WordListOperation::kGuessed && request.operation != WordListOperation::kQueryFollowers)
            result->revision = std::to_string(++version_);
        result->lists = lists_;
        result->succeeded = true;
        return true;
    }

private:
    bool read_file(const std::string& path, WordListInfo* list, std::uint32_t* error) {
        const std::filesystem::path file(wide(path));
        if (!word_list_extension_supported(path)) {
            *error = kWordListErrorExtension;
            return false;
        }
        std::ifstream in(file, std::ios::binary);
        if (!in) {
            *error = ERROR_OPEN_FAILED;
            return false;
        }
        std::uint64_t lines = 0;
        std::string line;
        while (std::getline(in, line)) lines += trim(line).empty() ? 0 : 1;
        if (lines == 0) {
            *error = kWordListErrorNoWords;
            return false;
        }
        list->name = file.stem().u8string();
        list->file_name = file.filename().u8string();
        const std::string extension = file.extension().u8string();
        list->format = extension == ".scel" ? "scel" : extension == ".yaml" ? "rime" : "pinyin_text";
        list->language = "zh";
        list->read = lines;
        list->added = lines;
        list->pinyin = lines;
        list->enabled = true;
        return true;
    }

    std::vector<MyWordLineInfo> read_box(const std::string& text) {
        std::vector<MyWordLineInfo> lines;
        std::vector<std::string> seen;
        std::size_t start = 0;
        std::uint32_t number = 0;
        while (start <= text.size()) {
            std::size_t end = text.find('\n', start);
            if (end == std::string::npos) end = text.size();
            ++number;
            const std::string word = trim(text.substr(start, end - start));
            start = end + 1;
            if (word.empty() || word[0] == '#') continue;
            MyWordLineInfo line;
            line.line = number;
            line.text = word;
            line.language = has_cjk(word) ? "zh" : "en";
            const bool letters = std::all_of(word.begin(), word.end(), [](char c) {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == ' ' || c == '\'' || c == '-';
            });
            if (line.language == "en" && !letters) {
                line.status = "invalid";
                line.problem = "not_text";
            } else if (std::find(seen.begin(), seen.end(), word) != seen.end()) {
                line.status = "repeated";
            } else if (std::any_of(my_words_.begin(), my_words_.end(),
                                   [&](const MyWordInfo& known) { return known.text == word; })) {
                line.status = "in_list";
            } else {
                line.status = "added";
            }
            if (line.language == "zh") {
                line.syllables = "ce shi";
                line.guessed = true;
            } else {
                for (char c : word) {
                    if (c != ' ') line.code += static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
                }
            }
            seen.push_back(word);
            lines.push_back(line);
        }
        return lines;
    }

    // My words' two lists (my-zh, my-en) follow the words.
    void update_mine() {
        for (const char* language : {"zh", "en"}) {
            std::uint64_t count = 0;
            for (const MyWordInfo& word : my_words_) count += word.language == language ? 1 : 0;
            const std::string id = std::string(language)[0] == 'z' ? kMyChineseWordListId : kMyEnglishWordListId;
            auto found = std::find_if(lists_.begin(), lists_.end(), [&](const WordListInfo& list) { return list.id == id; });
            if (count == 0 && !groups_[id].word_count()) {
                if (found != lists_.end()) lists_.erase(found);
                continue;
            }
            if (found == lists_.end()) {
                WordListInfo list;
                list.id = id;
                list.language = language;
                list.name = "My words";
                list.format = "pinyin_text";
                lists_.push_back(list);
                found = lists_.end() - 1;
            }
            counts(*found, groups_[id]);
            found->added = count;
            found->imported_at = "2026-12-09 12:00";
        }
    }

    std::mutex mutex_;
    static void counts(WordListInfo& list, const WordFollowerTable& table) {
        list.groups = table.word_count();
        list.followers = table.size();
        list.positions = table.position_count();
    }

    std::map<std::string, WordFollowerTable> groups_;
    std::size_t version_ = 0;
    std::vector<WordListInfo> lists_;
    std::vector<MyWordInfo> my_words_;
    int next_id_ = 1;
};

}  // namespace

std::shared_ptr<ListsServices> make_windows_lists_services() { return std::make_shared<WindowsListsServices>(); }
std::shared_ptr<ListsServices> make_test_lists_services() { return std::make_shared<TestListsServices>(); }

std::shared_ptr<ListsServices> lists_services_override() {
    std::lock_guard<std::mutex> lock(slot_mutex());
    return slot();
}

void set_lists_services(std::shared_ptr<ListsServices> services) {
    std::lock_guard<std::mutex> lock(slot_mutex());
    slot() = std::move(services);
}

}  // namespace settings
}  // namespace cxxime
