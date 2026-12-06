// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "plugin_manifest.h"

#include <algorithm>
#include <ctime>

#include <json.hpp>

#include <windows.h>
#include <bcrypt.h>

#include "plugin_util.h"

namespace cxxime::plugin {

namespace {

constexpr std::size_t kMaxCommandParts = 64;
constexpr std::size_t kMaxPartBytes = 4096;
constexpr std::size_t kMaxEnvEntries = 64;
constexpr std::size_t kMaxConsentBytes = 1024 * 1024;

std::string without_trailing_slash(std::string dir) {
    while (dir.size() > 3 && (dir.back() == '\\' || dir.back() == '/')) dir.pop_back();
    return dir;
}

bool is_file(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

// The whole file, at most `limit` bytes.
bool read_file(const std::wstring& path, std::size_t limit, std::string* out) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    out->clear();
    char buffer[4096];
    DWORD read = 0;
    BOOL ok = TRUE;
    while ((ok = ReadFile(file, buffer, sizeof(buffer), &read, nullptr)) && read > 0) {
        out->append(buffer, read);
        if (out->size() > limit) break;
    }
    CloseHandle(file);
    return ok && out->size() <= limit;
}

bool fail(std::string* error, const std::string& reason) {
    if (error) *error = reason;
    return false;
}

// A string member of at most `limit` bytes without a NUL.
bool text_member(const nlohmann::json& object, const char* name, std::size_t limit, bool required,
                 std::string* out, std::string* error) {
    const auto it = object.find(name);
    if (it == object.end()) {
        return required ? fail(error, std::string("\"") + name + "\" is missing") : true;
    }
    if (!it->is_string()) return fail(error, std::string("\"") + name + "\" must be a string");
    const std::string& value = it->get_ref<const std::string&>();
    if ((required && value.empty()) || value.size() > limit || value.find('\0') != std::string::npos) {
        return fail(error, std::string("\"") + name + "\" is empty or too long");
    }
    *out = value;
    return true;
}

std::wstring lower(std::wstring text) {
    if (!text.empty()) CharLowerBuffW(&text[0], static_cast<DWORD>(text.size()));
    return text;
}

std::wstring extension_of(const std::wstring& path) {
    const std::size_t slash = path.find_last_of(L"\\/");
    const std::size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) return {};
    return lower(path.substr(dot));
}

std::wstring full_path(const std::wstring& path) {
    wchar_t buffer[32768];
    const DWORD length = GetFullPathNameW(path.c_str(), 32768, buffer, nullptr);
    return length > 0 && length < 32768 ? std::wstring(buffer, length) : std::wstring();
}

bool is_absolute(const std::wstring& path) {
    const bool drive = path.size() >= 3 && path[1] == L':' && (path[2] == L'\\' || path[2] == L'/');
    const bool share = path.size() >= 2 && path[0] == L'\\' && path[1] == L'\\';
    return drive || share;
}

std::wstring comparable_dir(const std::wstring& dir) {
    std::wstring out = lower(full_path(dir));
    while (!out.empty() && out.back() == L'\\') out.pop_back();
    return out;
}

// The absolute folders of `path` (a %PATH% value) other than `excluded`.
std::wstring search_folders(const std::wstring& path, const std::wstring& excluded) {
    const std::wstring skip = excluded.empty() ? std::wstring() : comparable_dir(excluded);
    std::wstring out;
    std::size_t start = 0;
    while (start <= path.size()) {
        std::size_t end = path.find(L';', start);
        if (end == std::wstring::npos) end = path.size();
        std::wstring entry = path.substr(start, end - start);
        start = end + 1;
        entry.erase(std::remove(entry.begin(), entry.end(), L'"'), entry.end());
        if (!is_absolute(entry) || (!skip.empty() && comparable_dir(entry) == skip)) continue;
        if (!out.empty()) out += L';';
        out += entry;
    }
    return out;
}

std::wstring path_variable() {
    std::wstring value;
    const DWORD size = GetEnvironmentVariableW(L"PATH", nullptr, 0);
    if (size == 0) return value;
    value.resize(size);
    const DWORD length = GetEnvironmentVariableW(L"PATH", &value[0], size);
    value.resize(length < size ? length : 0);
    return value;
}

void append_quoted(std::string& out, const std::string& argument) {
    if (!argument.empty() && argument.find_first_of(" \t\n\v\"") == std::string::npos) {
        out += argument;
        return;
    }
    out += '"';
    std::size_t backslashes = 0;
    for (const char c : argument) {
        if (c == '\\') {
            ++backslashes;
            continue;
        }
        // Backslashes count double only before a quote (CommandLineToArgvW).
        out.append(c == '"' ? backslashes * 2 + 1 : backslashes, '\\');
        backslashes = 0;
        out += c;
    }
    out.append(backslashes * 2, '\\');
    out += '"';
}

}  // namespace

const char* capability_name(Capability capability) {
    return capability == Capability::kNext ? "next" : "rank";
}

bool valid_plugin_id(const std::string& id) {
    if (id.empty() || id.size() > 64) return false;
    auto letter_or_digit = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
    if (!letter_or_digit(id.front())) return false;
    return std::all_of(id.begin(), id.end(), [&](char c) {
        return letter_or_digit(c) || c == '.' || c == '_' || c == '-';
    });
}

bool load_manifest(const std::string& plugins_dir, const std::string& id, Manifest* manifest,
                   std::string* error) {
    if (!valid_plugin_id(id)) return fail(error, "invalid plugin id");
    Manifest out;
    out.id = id;
    out.folder = without_trailing_slash(plugins_dir) + "\\" + id;
    if (!read_file(wide(out.folder + "\\plugin.json"), kMaxManifestBytes, &out.bytes)) {
        return fail(error, "plugin.json is missing, unreadable or over 64 KB");
    }
    const nlohmann::json json = nlohmann::json::parse(out.bytes, nullptr, false);
    if (!json.is_object()) return fail(error, "plugin.json is not a JSON object");

    const auto protocol = json.find("protocol");
    if (protocol == json.end() || !protocol->is_number_integer() || *protocol != kProtocolVersion) {
        return fail(error, "\"protocol\" must be 0");
    }
    if (!text_member(json, "name", 256, true, &out.name, error) ||
        !text_member(json, "version", 64, true, &out.version, error) ||
        !text_member(json, "description", 2048, false, &out.description, error)) {
        return false;
    }

    const auto command = json.find("command");
    if (command == json.end() || !command->is_array() || command->empty() ||
        command->size() > kMaxCommandParts) {
        return fail(error, "\"command\" must be a list of strings");
    }
    for (const auto& part : *command) {
        if (!part.is_string()) return fail(error, "\"command\" must be a list of strings");
        const std::string& value = part.get_ref<const std::string&>();
        if (value.size() > kMaxPartBytes || value.find('\0') != std::string::npos) {
            return fail(error, "a part of \"command\" is too long");
        }
        out.command.push_back(value);
    }
    if (out.command.front().empty()) return fail(error, "\"command\" names no program");

    const auto capabilities = json.find("capabilities");
    if (capabilities == json.end() || !capabilities->is_array() || capabilities->empty()) {
        return fail(error, "\"capabilities\" must list \"next\" and/or \"rank\"");
    }
    for (const auto& capability : *capabilities) {
        if (capability == "next") {
            out.next = true;
        } else if (capability == "rank") {
            out.rank = true;
        } else {
            return fail(error, "\"capabilities\" must list \"next\" and/or \"rank\"");
        }
    }

    std::string combine = "replace";
    if (!text_member(json, "combine", 16, false, &combine, error)) return false;
    if (combine != "replace" && combine != "add") {
        return fail(error, "\"combine\" must be \"replace\" or \"add\"");
    }
    out.combine_add = combine == "add";

    const auto env = json.find("env");
    if (env != json.end()) {
        if (!env->is_object() || env->size() > kMaxEnvEntries) {
            return fail(error, "\"env\" must be an object of strings");
        }
        for (const auto& item : env->items()) {
            if (!item.value().is_string() || item.key().empty() ||
                item.key().find('=') != std::string::npos ||
                item.key().find('\0') != std::string::npos) {
                return fail(error, "\"env\" must be an object of strings");
            }
            const std::string& value = item.value().get_ref<const std::string&>();
            if (value.size() > kMaxPartBytes || value.find('\0') != std::string::npos) {
                return fail(error, "a value in \"env\" is too long");
            }
            out.env.emplace_back(item.key(), value);
        }
    }
    *manifest = std::move(out);
    return true;
}

std::vector<std::string> list_plugin_ids(const std::string& plugins_dir) {
    std::vector<std::string> ids;
    const std::string root = without_trailing_slash(plugins_dir);
    WIN32_FIND_DATAW found = {};
    HANDLE search = FindFirstFileW(wide(root + "\\*").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) return ids;
    do {
        if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        const std::string id = utf8(found.cFileName);
        if (valid_plugin_id(id) && is_file(wide(root + "\\" + id + "\\plugin.json"))) {
            ids.push_back(id);
        }
    } while (FindNextFileW(search, &found));
    FindClose(search);
    std::sort(ids.begin(), ids.end());
    return ids;
}

bool resolve_command(const Manifest& manifest, const std::string& excluded_dir, std::string* program,
                     std::string* error, const std::string& search_path) {
    if (manifest.command.empty()) return fail(error, "\"command\" names no program");
    std::wstring name = wide(manifest.command.front());
    if (name.empty()) return fail(error, "\"command\" names no program");
    const std::wstring extension = extension_of(name);
    if (extension == L".bat" || extension == L".cmd" || extension == L".ps1") {
        return fail(error, "scripts cannot be started directly: name the interpreter's .exe");
    }
    if (name.find_first_of(L"*?<>|\"") != std::wstring::npos ||
        (!is_absolute(name) && name.find(L':') != std::wstring::npos)) {
        return fail(error, "\"command\" is not a program name or path");
    }
    const bool has_folder = name.find_first_of(L"\\/") != std::wstring::npos;
    const bool named_exe = extension == L".exe";
    if (!named_exe) name += L".exe";
    const std::wstring folder = wide(manifest.folder);

    std::wstring found;
    if (is_absolute(name)) {
        found = full_path(name);
    } else if (has_folder) {
        found = full_path(folder + L"\\" + name);
    } else if (named_exe && is_file(folder + L"\\" + name)) {
        found = full_path(folder + L"\\" + name);
    } else {
        const std::wstring folders = search_folders(
            search_path.empty() ? path_variable() : wide(search_path), wide(excluded_dir));
        wchar_t buffer[32768];
        if (!folders.empty()) {
            const DWORD length =
                SearchPathW(folders.c_str(), name.c_str(), nullptr, 32768, buffer, nullptr);
            if (length > 0 && length < 32768) found.assign(buffer, length);
        }
    }
    if (found.empty() || !is_file(found) || extension_of(found) != L".exe") {
        return fail(error, "program not found: " + manifest.command.front());
    }
    *program = utf8(found);
    return true;
}

std::string command_line(const std::string& program, const std::vector<std::string>& command) {
    // argv[0] has its own rule: quoted as it is (a path holds no quote).
    std::string out = "\"" + program + "\"";
    for (std::size_t i = 1; i < command.size(); ++i) {
        out += ' ';
        append_quoted(out, command[i]);
    }
    return out;
}

namespace {

// Windows' identifier of this installation; empty when it cannot be read.
std::string machine_id() {
    wchar_t value[64] = {};
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Cryptography", L"MachineGuid",
                     RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, value, &size) != ERROR_SUCCESS) {
        return {};
    }
    return utf8(value);
}

}  // namespace

std::string consent_hash(const std::string& manifest_bytes, const std::string& program) {
    std::string data = manifest_bytes;
    data += '\0';  // JSON text holds none: the parts cannot be confused
    data += program;
    data += '\0';  // a data folder carried to another computer asks again
    data += machine_id();
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) {
        return {};
    }
    unsigned char digest[32] = {};
    const NTSTATUS status = BCryptHash(algorithm, nullptr, 0, reinterpret_cast<PUCHAR>(&data[0]),
                                       static_cast<ULONG>(data.size()), digest, sizeof(digest));
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (!BCRYPT_SUCCESS(status)) return {};
    static const char* hex = "0123456789abcdef";
    std::string out;
    for (const unsigned char byte : digest) {
        out += hex[byte >> 4];
        out += hex[byte & 15];
    }
    return out;
}

std::map<std::string, Consent> read_consents(const std::string& consent_path) {
    std::map<std::string, Consent> consents;
    std::string bytes;
    if (!read_file(wide(consent_path), kMaxConsentBytes, &bytes)) return consents;
    const nlohmann::json json = nlohmann::json::parse(bytes, nullptr, false);
    if (!json.is_object()) return consents;
    for (const auto& item : json.items()) {
        const nlohmann::json& value = item.value();
        if (!value.is_object()) continue;
        const auto hash = value.find("hash");
        const auto command = value.find("command");
        const auto time = value.find("time");
        if (hash == value.end() || !hash->is_string() || command == value.end() ||
            !command->is_string()) {
            continue;
        }
        Consent consent;
        consent.hash = hash->get<std::string>();
        consent.command = command->get<std::string>();
        if (time != value.end() && time->is_number_integer()) consent.time = time->get<std::int64_t>();
        consents[item.key()] = std::move(consent);
    }
    return consents;
}

bool grant_consent(const std::string& consent_path, const Manifest& manifest,
                   const std::string& program) {
    const std::string hash = consent_hash(manifest.bytes, program);
    if (hash.empty() || program.empty() || !valid_plugin_id(manifest.id)) return false;
    std::map<std::string, Consent> consents = read_consents(consent_path);
    consents[manifest.id] = Consent{hash, program, static_cast<std::int64_t>(std::time(nullptr))};
    nlohmann::json json = nlohmann::json::object();
    for (const auto& [id, consent] : consents) {
        json[id] = {{"hash", consent.hash}, {"command", consent.command}, {"time", consent.time}};
    }
    return replace_file(wide(consent_path),
                        json.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) + "\n");
}

bool consent_granted(const std::string& consent_path, const Manifest& manifest,
                     std::string* program) {
    const std::map<std::string, Consent> consents = read_consents(consent_path);
    const auto it = consents.find(manifest.id);
    if (it == consents.end()) return false;
    const std::wstring path = wide(it->second.command);
    if (!is_absolute(path) || extension_of(path) != L".exe" || !is_file(path)) return false;
    const std::string hash = consent_hash(manifest.bytes, it->second.command);
    if (hash.empty() || hash != it->second.hash) return false;
    if (program) *program = it->second.command;
    return true;
}

}  // namespace cxxime::plugin
