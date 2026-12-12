// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
//
// Modified by Zhiyi IME Contributors: English learning data, privacy choices kept per
// computer, all-or-nothing import.

#include "phrase_service.h"
#include "user_backup_service.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include <windows.h>

#include <json.hpp>

#include <cxxime/config.h>
#include <cxxime/data_path.h>
#include <cxxime/ipc_protocol.h>
#include <cxxime/user_backup.h>
#include <cxxime/user_backup_control.h>

#include "config_write_coordinator.h"
#include "session_manager.h"
#include "word_list_service.h"

namespace {

struct UserDataMapping {
    const char* archive_path;
    const char* file_name;
    cxxime::UserBackupComponent component;
    // Not in older backups (shared/src/user_backup.cc): one without it imports the rest. Empty
    // (learning_fuzzy.txt without picks): left out of a backup, which then reads in older versions.
    bool optional = false;
};

constexpr UserDataMapping kUserDataMappings[] = {
    {"lexicon/user_pinyin.tsv", "user_pinyin.tsv", cxxime::UserBackupComponent::kUserLexicon},
    {"lexicon/user_wubi.tsv", "user_wubi.tsv", cxxime::UserBackupComponent::kUserLexicon},
    {"ranking/candidate_order_pinyin.tsv", "candidate_order_pinyin.tsv",
     cxxime::UserBackupComponent::kCandidateOrder},
    {"ranking/candidate_order_wubi.tsv", "candidate_order_wubi.tsv",
     cxxime::UserBackupComponent::kCandidateOrder},
    {"learning/learning_pinyin.tsv", "learning_pinyin.tsv", cxxime::UserBackupComponent::kLearning},
    {"learning/learning_wubi.tsv", "learning_wubi.tsv", cxxime::UserBackupComponent::kLearning},
    {"learning/learning_english.json", "learning_english.json",
     cxxime::UserBackupComponent::kLearning},
    {"learning/learning_fuzzy.txt", "learning_fuzzy.txt", cxxime::UserBackupComponent::kLearning,
     true},
    {"learning/learning_typo.txt", "learning_typo.txt", cxxime::UserBackupComponent::kLearning, true},
    {"disabled/disabled_pinyin.tsv", "disabled_pinyin.tsv",
     cxxime::UserBackupComponent::kDisabledSystemLexicon},
    {"disabled/disabled_wubi.tsv", "disabled_wubi.tsv",
     cxxime::UserBackupComponent::kDisabledSystemLexicon},
};

bool includes(std::uint32_t components, cxxime::UserBackupComponent component) {
    return (components & cxxime::user_backup_component_flag(component)) != 0;
}

std::wstring utf8_to_wide(const std::string& text) {
    if (text.empty()) {
        return {};
    }
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                          static_cast<int>(text.size()), nullptr, 0);
    if (count <= 0) {
        return {};
    }
    std::wstring result(static_cast<std::size_t>(count), L'\0');
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                               static_cast<int>(text.size()), &result[0], count) == count
               ? result
               : std::wstring();
}

std::wstring full_path(const std::wstring& path) {
    const DWORD required = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (required == 0) {
        return {};
    }
    std::wstring result(required, L'\0');
    const DWORD written = GetFullPathNameW(path.c_str(), required, &result[0], nullptr);
    if (written == 0 || written >= required) {
        return {};
    }
    result.resize(written);
    return result;
}

bool export_path_overwrites_user_data(const std::wstring& path) {
    const std::wstring destination = full_path(path);
    const std::wstring config = full_path(utf8_to_wide(cxxime::user_data_path("default.json")));
    if (destination.empty() ||
        (!config.empty() && _wcsicmp(destination.c_str(), config.c_str()) == 0)) {
        return true;
    }
    return std::any_of(std::begin(kUserDataMappings), std::end(kUserDataMappings),
                       [&](const UserDataMapping& mapping) {
                           const std::wstring managed =
                               full_path(utf8_to_wide(cxxime::user_data_path(mapping.file_name)));
                           return !managed.empty() &&
                                  _wcsicmp(destination.c_str(), managed.c_str()) == 0;
                       });
}

nlohmann::json take_device_settings(nlohmann::json* config) {
    nlohmann::json device = nlohmann::json::object();
    // The privacy choices are consent given on this computer (docs/privacy.md); they do not
    // move to another one with the portable settings.
    for (const char* section : {"diagnostics", "privacy"}) {
        if (config->contains(section)) {
            device[section] = (*config)[section];
            config->erase(section);
        }
    }
    return device;
}

bool split_config(const std::string& config_json, std::string* portable, std::string* device) {
    try {
        nlohmann::json config = nlohmann::json::parse(config_json);
        if (!config.is_object()) {
            return false;
        }
        const nlohmann::json device_config = take_device_settings(&config);
        *portable = config.dump(4) + "\n";
        *device = device_config.dump(4) + "\n";
        return true;
    } catch (const nlohmann::json::exception&) {
        return false;
    }
}

const cxxime::UserBackupEntry* find_entry(const cxxime::UserBackupArchive& archive,
                                          const char* path) {
    const auto found =
        std::find_if(archive.entries.begin(), archive.entries.end(),
                     [&](const cxxime::UserBackupEntry& entry) { return entry.path == path; });
    return found == archive.entries.end() ? nullptr : &*found;
}

bool make_config_patch(const cxxime::UserBackupArchive& archive, std::uint32_t components,
                       std::string* patch) {
    try {
        nlohmann::json imported = nlohmann::json::object();
        if (includes(components, cxxime::UserBackupComponent::kSettings)) {
            const auto* entry = find_entry(archive, "config/settings.json");
            if (!entry) {
                return false;
            }
            nlohmann::json portable = nlohmann::json::parse(entry->contents);
            if (!portable.is_object()) {
                return false;
            }
            take_device_settings(&portable);
            imported.merge_patch(portable);
        }
        if (includes(components, cxxime::UserBackupComponent::kDeviceSettings)) {
            const auto* entry = find_entry(archive, "config/device.json");
            if (!entry) {
                return false;
            }
            nlohmann::json imported_device = nlohmann::json::parse(entry->contents);
            if (!imported_device.is_object()) {
                return false;
            }
            imported.merge_patch(take_device_settings(&imported_device));
        }
        *patch = imported.dump();
        return true;
    } catch (const nlohmann::json::exception&) {
        return false;
    }
}

std::vector<cxxime::UserBackupEntry>
make_entries(const std::string& config_json, const std::map<std::string, std::string>& user_data,
             std::uint32_t components) {
    std::vector<cxxime::UserBackupEntry> entries;
    std::string portable;
    std::string device;
    if (includes(components, cxxime::UserBackupComponent::kSettings) ||
        includes(components, cxxime::UserBackupComponent::kDeviceSettings)) {
        if (!split_config(config_json, &portable, &device)) {
            return {};
        }
        if (includes(components, cxxime::UserBackupComponent::kSettings)) {
            entries.push_back({cxxime::UserBackupComponent::kSettings, "config/settings.json",
                               std::move(portable)});
        }
        if (includes(components, cxxime::UserBackupComponent::kDeviceSettings)) {
            entries.push_back({cxxime::UserBackupComponent::kDeviceSettings, "config/device.json",
                               std::move(device)});
        }
    }
    for (const UserDataMapping& mapping : kUserDataMappings) {
        if (!includes(components, mapping.component)) {
            continue;
        }
        const auto contents = user_data.find(mapping.file_name);
        if (contents == user_data.end()) {
            return {};
        }
        if (mapping.optional && contents->second.empty()) {
            continue;
        }
        entries.push_back({mapping.component, mapping.archive_path, contents->second});
    }
    return entries;
}

bool required_entries_present(const cxxime::UserBackupArchive& archive, std::uint32_t components) {
    if (includes(components, cxxime::UserBackupComponent::kSettings) &&
        !find_entry(archive, "config/settings.json")) {
        return false;
    }
    if (includes(components, cxxime::UserBackupComponent::kDeviceSettings) &&
        !find_entry(archive, "config/device.json")) {
        return false;
    }
    return std::all_of(std::begin(kUserDataMappings), std::end(kUserDataMappings),
                       [&](const UserDataMapping& mapping) {
                           return !includes(components, mapping.component) ||
                                  mapping.optional || find_entry(archive, mapping.archive_path);
                       });
}

std::map<std::string, std::string> selected_user_data(const cxxime::UserBackupArchive& archive,
                                                      std::uint32_t components) {
    std::map<std::string, std::string> files;
    for (const UserDataMapping& mapping : kUserDataMappings) {
        if (!includes(components, mapping.component)) {
            continue;
        }
        const auto* entry = find_entry(archive, mapping.archive_path);
        if (entry) {
            files[mapping.file_name] = entry->contents;
        }
    }
    return files;
}

std::vector<std::string> selected_user_data_names(std::uint32_t components) {
    std::vector<std::string> names;
    for (const UserDataMapping& mapping : kUserDataMappings) {
        if (includes(components, mapping.component)) {
            names.push_back(mapping.file_name);
        }
    }
    return names;
}

// Settings a user config may hold: they load on top of the package defaults.
bool valid_config_patch(const std::string& patch) {
    cxxime::Config config;
    return config.load(cxxime::data_path("default.json")) && config.load_user_json(patch);
}

} // namespace

UserBackupService::UserBackupService(SessionManager* session_manager,
                                     ConfigWriteCoordinator* config_writer)
    : session_manager_(session_manager)
    , config_writer_(config_writer) {}

bool UserBackupService::handle_request(const std::string& payload, std::string* response_payload) {
    cxxime::UserBackupControlRequest request;
    if (!response_payload || !cxxime::decode_user_backup_request(payload, &request)) {
        return false;
    }
    cxxime::UserBackupControlResult result;
    result.operation = request.operation;
    unsigned long error = ERROR_INVALID_DATA;
    const std::wstring path = utf8_to_wide(request.path);
    if (path.empty() || !session_manager_ || !config_writer_) {
        result.error_code = path.empty() ? ERROR_NO_UNICODE_TRANSLATION : ERROR_INVALID_HANDLE;
        return cxxime::encode_user_backup_result(result, response_payload);
    }

    if (request.operation == cxxime::UserBackupOperation::kInspect) {
        cxxime::UserBackupArchive archive;
        result.succeeded = cxxime::read_user_backup_archive(path, &archive, &error);
        result.error_code = result.succeeded
                                ? ERROR_SUCCESS
                                : (error == ERROR_SUCCESS ? ERROR_INVALID_DATA : error);
        if (result.succeeded) {
            result.summary = archive.summary;
        }
        return cxxime::encode_user_backup_result(result, response_payload);
    }

    if (request.operation == cxxime::UserBackupOperation::kExport) {
        if (export_path_overwrites_user_data(path)) {
            result.error_code = ERROR_ACCESS_DENIED;
            return cxxime::encode_user_backup_result(result, response_payload);
        }
        result.succeeded = export_backup(path, request.components, &result.summary, &error);
        result.error_code = result.succeeded
                                ? ERROR_SUCCESS
                                : (error == ERROR_SUCCESS ? ERROR_INVALID_DATA : error);
        return cxxime::encode_user_backup_result(result, response_payload);
    }
    if (request.operation != cxxime::UserBackupOperation::kImport) {
        result.error_code = ERROR_INVALID_DATA;
        return cxxime::encode_user_backup_result(result, response_payload);
    }

    // Import: everything requested must be in the backup and valid, or nothing is applied.
    cxxime::UserBackupArchive archive;
    if (!cxxime::read_user_backup_archive(path, &archive, &error)) {
        result.error_code = error == ERROR_SUCCESS ? ERROR_INVALID_DATA : error;
        return cxxime::encode_user_backup_result(result, response_payload);
    }
    result.summary = archive.summary;
    // A backup without word lists or custom phrases (none were kept, or an older version made
    // it) has none to add.
    request.components &= archive.summary.components |
                           ~(cxxime::user_backup_component_flag(cxxime::UserBackupComponent::kWordLists) |
                             cxxime::user_backup_component_flag(cxxime::UserBackupComponent::kPhrases));
    const cxxime::UserBackupEntry* word_lists =
        includes(request.components, cxxime::UserBackupComponent::kWordLists)
            ? find_entry(archive, "wordlists/wordlists.json")
            : nullptr;
    const cxxime::UserBackupEntry* phrases =
        includes(request.components, cxxime::UserBackupComponent::kPhrases)
            ? find_entry(archive, "phrases/phrases.ini")
            : nullptr;
    if ((request.components & ~archive.summary.components) != 0 ||
        !required_entries_present(archive, request.components)) {
        result.error_code = ERROR_FILE_NOT_FOUND;
        return cxxime::encode_user_backup_result(result, response_payload);
    }
    const bool import_config =
        includes(request.components, cxxime::UserBackupComponent::kSettings) ||
        includes(request.components, cxxime::UserBackupComponent::kDeviceSettings);
    std::string config_patch;
    const auto imported_data = selected_user_data(archive, request.components);
    if ((import_config &&
         (!make_config_patch(archive, request.components, &config_patch) ||
          !valid_config_patch(config_patch))) ||
        !session_manager_->validate_user_data(imported_data) ||
        (word_lists && !validate_word_lists_backup(word_lists->contents)) ||
        (phrases && !validate_custom_phrases_backup(phrases->contents))) {
        result.error_code = ERROR_INVALID_DATA;
        return cxxime::encode_user_backup_result(result, response_payload);
    }

    // The settings in one change (all taken or none), then the user data, which was checked.
    if (import_config) {
        const nlohmann::json patch = nlohmann::json::parse(config_patch);
        std::string applied_config;
        if (!patch.empty()) {
            if (!config_writer_->submit(cxxime::UserConfigMutationKind::kMergePatch, config_patch,
                                        &applied_config, &error)) {
                result.error_code = error == ERROR_SUCCESS ? ERROR_INVALID_DATA : error;
                return cxxime::encode_user_backup_result(result, response_payload);
            }
            result.imported_count += patch.size();
        }
    }
    std::size_t imported_data_count = 0;
    std::size_t skipped_data_count = 0;
    if (!imported_data.empty()) {
        session_manager_->merge_user_data(imported_data, &imported_data_count, &skipped_data_count);
    }
    if (word_lists) {
        merge_word_lists_backup(session_manager_, word_lists->contents, &imported_data_count,
                                &skipped_data_count);
    }
    if (phrases) {
        std::size_t added = 0;
        if (merge_custom_phrases_backup(phrases->contents, &added)) imported_data_count += added;
    }
    result.imported_count += imported_data_count;
    result.skipped_count += skipped_data_count;
    result.succeeded = true;
    result.error_code = ERROR_SUCCESS;
    return cxxime::encode_user_backup_result(result, response_payload);
}

bool UserBackupService::export_backup(const std::wstring& path, std::uint32_t components,
                                      cxxime::UserBackupSummary* summary, unsigned long* error) {
    std::string snapshot_config;
    std::map<std::string, std::string> current_user_data;
    const auto user_data_names = selected_user_data_names(components);
    const bool needs_config = includes(components, cxxime::UserBackupComponent::kSettings) ||
                              includes(components, cxxime::UserBackupComponent::kDeviceSettings);
    if ((needs_config && !config_writer_->snapshot_user_config(&snapshot_config, error)) ||
        (!user_data_names.empty() &&
         !session_manager_->snapshot_user_data(user_data_names, &current_user_data))) {
        return false;
    }
    auto entries = make_entries(snapshot_config, current_user_data, components);
    if (!entries.empty() && includes(components, cxxime::UserBackupComponent::kWordLists)) {
        std::string word_lists = snapshot_word_lists();
        if (!word_lists.empty()) {  // none: left out, the backup reads in older versions
            entries.push_back({cxxime::UserBackupComponent::kWordLists, "wordlists/wordlists.json",
                               std::move(word_lists)});
        }
    }
    if (!entries.empty() && includes(components, cxxime::UserBackupComponent::kPhrases)) {
        std::string phrases = snapshot_custom_phrases();
        if (!phrases.empty()) {  // as the word lists
            entries.push_back({cxxime::UserBackupComponent::kPhrases, "phrases/phrases.ini",
                               std::move(phrases)});
        }
    }
    return !entries.empty() && cxxime::write_user_backup_archive(path, entries, summary, error);
}
