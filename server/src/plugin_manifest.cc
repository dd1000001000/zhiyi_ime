// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "plugin_manifest.h"

#include <cxxime/model_provider.h>
#include <cxxime/plugin_package_digest.h>

#include <algorithm>
#include <ctime>
#include <filesystem>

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
// A name this host does not know is skipped (a newer Zhiyi may know it); one it knows is needed.
constexpr const char* kCapabilitiesError =
    "\"capabilities\" must list \"next\", \"rank\", \"compose\", \"translate\", \"voice\", \"convert\", \"correct\" "
    "and/or \"remember\" (a newer Zhiyi may be needed)";
constexpr std::size_t kMaxLanguages = 32;
constexpr std::size_t kMaxLanguageBytes = 16;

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

// Why plugin.json did not parse as a JSON object. A file saved as UTF-16 (Notepad's "Unicode",
// PowerShell's `>`) or in a legacy code page (GBK) is the common cause, and the reader of the
// message should be told the encoding rather than "not a JSON object".
std::string not_an_object_reason(const std::string& bytes) {
    const bool utf16_mark = bytes.size() >= 2 && ((bytes[0] == '\xFF' && bytes[1] == '\xFE') ||
                                                  (bytes[0] == '\xFE' && bytes[1] == '\xFF'));
    const bool nul_early = bytes.substr(0, 4).find('\0') != std::string::npos;
    if (utf16_mark || nul_early) {
        return "plugin.json is not UTF-8 text (it looks like UTF-16): save it as UTF-8";
    }
    if (!bytes.empty() &&
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), static_cast<int>(bytes.size()),
                            nullptr, 0) == 0) {
        return "plugin.json is not valid UTF-8 text (a legacy code page such as GBK?): save it as UTF-8";
    }
    return "plugin.json is not a JSON object (it must be JSON saved as UTF-8)";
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

// F3: the members of a capability's object ("voice", "translate"). Each leaves the default when the
// member is missing and fails with "<object>.<member>" in the message when it is wrong.
bool bool_option(const nlohmann::json& object, const char* scope, const char* name, bool* out,
                 std::string* error) {
    const auto it = object.find(name);
    if (it == object.end()) return true;
    if (!it->is_boolean()) {
        return fail(error, std::string("\"") + scope + "." + name + "\" must be true or false");
    }
    *out = it->get<bool>();
    return true;
}

bool whole_option(const nlohmann::json& object, const char* scope, const char* name, int least,
                  int most, int* out, std::string* error) {
    const auto it = object.find(name);
    if (it == object.end()) return true;
    if (!it->is_number_integer() || *it < least || *it > most) {
        return fail(error, std::string("\"") + scope + "." + name + "\" must be a whole number from " +
                               std::to_string(least) + " to " + std::to_string(most));
    }
    *out = it->get<int>();
    return true;
}

bool language_code(const nlohmann::json& item) {
    if (!item.is_string()) return false;
    const std::string& code = item.get_ref<const std::string&>();
    if (code.empty() || code.size() > kMaxLanguageBytes) return false;
    return std::all_of(code.begin(), code.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
               c == '_';
    });
}

// A list of codes, each one of `allowed` (any language_code when `allowed` is empty); `message` when not.
bool codes_option(const nlohmann::json& object, const char* name,
                  const std::vector<std::string>& allowed, const std::string& message,
                  std::vector<std::string>* out, std::string* error) {
    const auto it = object.find(name);
    if (it == object.end()) return true;
    if (!it->is_array() || it->empty() || it->size() > kMaxLanguages) return fail(error, message);
    std::vector<std::string> codes;
    for (const auto& item : *it) {
        if (!language_code(item)) return fail(error, message);
        const std::string& code = item.get_ref<const std::string&>();
        if (!allowed.empty() && std::find(allowed.begin(), allowed.end(), code) == allowed.end()) {
            return fail(error, message);
        }
        codes.push_back(code);
    }
    *out = std::move(codes);
    return true;
}

// "voice": {"mode": "final" | "stream", ...} (section 3 of the F3 design). The mode is required and
// sets the defaults of timeout_ms and rtf.
bool read_voice(const nlohmann::json& json, VoiceOptions* out, std::string* error) {
    const auto object = json.find("voice");
    if (object == json.end() || !object->is_object()) {
        return fail(error, "\"voice\" must be an object with \"mode\" (\"final\" or \"stream\")");
    }
    VoiceOptions options;
    const auto mode = object->find("mode");
    if (mode == object->end() || !mode->is_string() || (*mode != "final" && *mode != "stream")) {
        return fail(error, "\"voice.mode\" must be \"final\" or \"stream\"");
    }
    if (*mode == "stream") {
        options.mode = VoiceMode::kStream;
        options.timeout_ms = 10000;
        options.rtf = 0.5;
    }
    if (!codes_option(*object, "languages", {}, "\"voice.languages\" must be a list of language codes",
                      &options.languages, error) ||
        !bool_option(*object, "voice", "itn", &options.itn, error) ||
        !bool_option(*object, "voice", "hotwords", &options.hotwords, error) ||
        !bool_option(*object, "voice", "punctuated", &options.punctuated, error) ||
        !bool_option(*object, "voice", "cloud", &options.cloud, error) ||
        !whole_option(*object, "voice", "max_seconds", 5, 300, &options.max_seconds, error) ||
        !whole_option(*object, "voice", "timeout_ms", 2000, 60000, &options.timeout_ms, error) ||
        !whole_option(*object, "voice", "load_timeout_ms", 5000, 120000, &options.load_timeout_ms,
                      error)) {
        return false;
    }
    const auto rtf = object->find("rtf");
    if (rtf != object->end()) {
        if (!rtf->is_number() || !(rtf->get<double>() >= 0.0 && rtf->get<double>() <= 3.0)) {
            return fail(error, "\"voice.rtf\" must be a number from 0 to 3");
        }
        options.rtf = rtf->get<double>();
    }
    *out = std::move(options);
    return true;
}

// "translate": {...}, optional.
bool read_translate(const nlohmann::json& json, TranslateOptions* out, std::string* error) {
    TranslateOptions options;
    const auto object = json.find("translate");
    if (object == json.end()) {
        *out = std::move(options);
        return true;
    }
    if (!object->is_object()) return fail(error, "\"translate\" must be an object");
    if (!codes_option(*object, "sources", {"zh", "en"}, "\"translate.sources\" must list \"zh\" and/or \"en\"",
                      &options.sources, error) ||
        !codes_option(*object, "targets", {"en", "ja", "ko", "fr", "de", "es", "ru", "zh"},
                      "\"translate.targets\" must list codes of en, ja, ko, fr, de, es, ru, zh",
                      &options.targets, error) ||
        !bool_option(*object, "translate", "pos", &options.pos, error) ||
        !bool_option(*object, "translate", "alternatives", &options.alternatives, error) ||
        !bool_option(*object, "translate", "cloud", &options.cloud, error) ||
        !whole_option(*object, "translate", "timeout_ms", 1000, 30000, &options.timeout_ms, error)) {
        return false;
    }
    *out = std::move(options);
    return true;
}

}  // namespace

const char* capability_name(Capability capability) {
    switch (capability) {
        case Capability::kNext:
        case Capability::kAdvancedNext: return "next";
        case Capability::kRank:
        case Capability::kAdvancedRank: return "rank";
        case Capability::kCompose: return "compose";
        case Capability::kTranslate: return "translate";
        case Capability::kVoice: return "voice";
        case Capability::kConvert: return "convert";
        case Capability::kCorrect: return "correct";
        case Capability::kRemember: return "remember";
    }
    return "";
}

const char* voice_mode_name(VoiceMode mode) { return mode == VoiceMode::kStream ? "stream" : "final"; }

// Phase 1 runs translate plugins, phase 2 voice plugins of mode "final" (VoiceService's
// PluginFinalBackend), phase 3 those of mode "stream" (PluginStreamBackend). Design section 3: offers =
// declares && mode_supported && ...
bool voice_mode_supported(VoiceMode mode) { return mode == VoiceMode::kFinal || mode == VoiceMode::kStream; }
bool translate_supported() { return true; }

std::optional<std::string> voice_language_for(const VoiceOptions& options, const std::string& wanted) {
    const auto listed = [&](const std::string& code) {
        return !code.empty() && std::find(options.languages.begin(), options.languages.end(), code) !=
                                    options.languages.end();
    };
    if (listed(wanted)) return wanted;
    if (listed("auto")) return std::string("auto");
    return std::nullopt;
}

// The rule lives in the engine (cxxime::valid_plugin_id_syntax) so that plugin_chosen and the host agree.
bool valid_plugin_id(const std::string& id) { return valid_plugin_id_syntax(id); }

std::string plugin_folder(const std::string& plugins_dir, const std::string& id) {
    if (!valid_plugin_id(id)) return {};
    return without_trailing_slash(plugins_dir) + "\\" + id;
}

bool load_manifest(const std::string& plugins_dir, const std::string& id, Manifest* manifest,
                   std::string* error) {
    if (!valid_plugin_id(id)) return fail(error, "invalid plugin id");
    Manifest out;
    out.id = id;
    out.folder = plugin_folder(plugins_dir, id);
    if (!read_file(wide(out.folder + "\\plugin.json"), kMaxManifestBytes, &out.bytes)) {
        return fail(error, "plugin.json is missing, unreadable or over 64 KB");
    }
    const nlohmann::json json = nlohmann::json::parse(out.bytes, nullptr, false);
    if (!json.is_object()) return fail(error, not_an_object_reason(out.bytes));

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
        return fail(error, kCapabilitiesError);
    }
    const std::pair<const char*, bool*> known[] = {
        {"next", &out.next},           {"rank", &out.rank},       {"compose", &out.compose},
        {"translate", &out.translate}, {"voice", &out.voice},     {"convert", &out.convert},
        {"correct", &out.correct},     {"remember", &out.remember}};
    bool any = false;
    for (const auto& capability : *capabilities) {
        if (!capability.is_string()) return fail(error, kCapabilitiesError);
        for (const auto& [name, offered] : known) {
            if (capability == name) any = *offered = true;
        }
    }
    if (!any) return fail(error, kCapabilitiesError);
    // The objects of the F3 capabilities, read only when the capability is listed (an object that does
    // nothing must not make a manifest invalid).
    if ((out.voice && !read_voice(json, &out.voice_options, error)) ||
        (out.translate && !read_translate(json, &out.translate_options, error))) {
        return false;
    }

    std::string combine = "replace";
    if (!text_member(json, "combine", 16, false, &combine, error)) return false;
    if (combine != "replace" && combine != "add") {
        return fail(error, "\"combine\" must be \"replace\" or \"add\"");
    }
    out.combine_add = combine == "add";

    const auto cloud = json.find("cloud");
    if (cloud != json.end()) {
        if (!cloud->is_boolean()) return fail(error, "\"cloud\" must be true or false");
        out.cloud = cloud->get<bool>();
    }

    const auto generate = json.find("generate");
    if (generate != json.end()) {
        if (!generate->is_boolean()) return fail(error, "\"generate\" must be true or false");
        out.generate = generate->get<bool>();
    }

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
    // The consent dialog shows the command and the environment whole; what it cannot show cannot be
    // confirmed, so such a manifest is refused here rather than listed as a plugin nobody can enable.
    const std::size_t shown = shown_units(out.command, out.env);
    if (shown > kMostShownUnits) {
        return fail(error, "the command and environment are too long to show whole (" +
                               std::to_string(shown) + " characters, " +
                               std::to_string(kMostShownUnits) + " at most)");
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

std::size_t shown_units(const std::vector<std::string>& command,
                        const std::vector<std::pair<std::string, std::string>>& env) {
    std::size_t units = command.empty() ? 0 : wide(command_line(command.front(), command)).size();
    // Settings writes each entry as a line break, four spaces and NAME=value: 6 units besides the texts.
    for (const auto& [name, value] : env) units += 6 + wide(name).size() + wide(value).size();
    return units;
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

std::string consent_hash(const std::string& package_digest, const std::string& program) {
    if (package_digest.empty()) return {};
    std::string data = package_digest;
    data += '\0';  // hex digits and paths hold none: the parts cannot be confused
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
        const auto voice_ack = value.find("voice_ack");
        if (voice_ack != value.end() && voice_ack->is_string()) consent.voice_ack = voice_ack->get<std::string>();
        const auto after = value.find("after");
        consent.after = after != value.end() && after->is_boolean() && after->get<bool>();
        consents[item.key()] = std::move(consent);
    }
    return consents;
}

namespace {

bool write_consents(const std::string& consent_path, const std::map<std::string, Consent>& consents) {
    nlohmann::json json = nlohmann::json::object();
    for (const auto& [id, consent] : consents) {
        json[id] = {{"hash", consent.hash}, {"command", consent.command}, {"time", consent.time}};
        if (!consent.voice_ack.empty()) json[id]["voice_ack"] = consent.voice_ack;
        if (consent.after) json[id]["after"] = true;
    }
    return replace_file(wide(consent_path),
                        json.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) + "\n");
}

}  // namespace

bool grant_consent(const std::string& consent_path, const Manifest& manifest,
                   const std::string& program, const std::string& package_digest) {
    const std::string hash = consent_hash(package_digest, program);
    if (hash.empty() || program.empty() || !valid_plugin_id(manifest.id)) return false;
    std::map<std::string, Consent> consents = read_consents(consent_path);
    // The same package confirmed again keeps its voice confirmation; any other lapses with the old hash.
    const auto old = consents.find(manifest.id);
    std::string voice_ack = old != consents.end() && old->second.voice_ack == hash ? hash : std::string();
    consents[manifest.id] =
        Consent{hash, program, static_cast<std::int64_t>(std::time(nullptr)), std::move(voice_ack), true};
    return write_consents(consent_path, consents);
}

bool grant_voice_ack(const std::string& consent_path, const std::string& id, const std::string& hash) {
    if (hash.empty()) return false;
    std::map<std::string, Consent> consents = read_consents(consent_path);
    const auto it = consents.find(id);
    if (it == consents.end() || it->second.hash != hash) return false;
    if (it->second.voice_ack == hash) return true;
    it->second.voice_ack = hash;
    return write_consents(consent_path, consents);
}

bool voice_acknowledged(const std::string& consent_path, const std::string& id, const std::string& hash) {
    if (hash.empty()) return false;
    const std::map<std::string, Consent> consents = read_consents(consent_path);
    const auto it = consents.find(id);
    return it != consents.end() && it->second.voice_ack == hash;
}

bool grant_consent(const std::string& consent_path, const Manifest& manifest,
                   const std::string& program) {
    const PackageDigest digest = plugin_package_digest(std::filesystem::path(wide(manifest.folder)));
    return digest.ok && grant_consent(consent_path, manifest, program, digest.hex);
}

bool revoke_consent(const std::string& consent_path, const std::string& id) {
    std::map<std::string, Consent> consents = read_consents(consent_path);
    if (consents.erase(id) == 0) return true;  // nothing on record (or nothing readable)
    return write_consents(consent_path, consents);
}

namespace {

// The consent on record for `manifest` whose program is an absolute .exe that is still there, or null;
// `why` as for consent_granted.
const Consent* usable_record(const std::map<std::string, Consent>& consents, const Manifest& manifest,
                             std::string* why) {
    if (why) why->clear();
    const auto it = consents.find(manifest.id);
    if (it == consents.end()) return nullptr;
    const std::wstring path = wide(it->second.command);
    if (!is_absolute(path) || extension_of(path) != L".exe") return nullptr;
    if (!is_file(path)) {
        // Python was upgraded or uninstalled: the user must confirm again, and is told why.
        if (why) {
            *why = "program not found: " + it->second.command +
                   " (confirmed earlier; confirm the plugin again in Settings)";
        }
        return nullptr;
    }
    return &it->second;
}

}  // namespace

bool consent_may_match(const std::string& consent_path, const Manifest& manifest, std::string* why) {
    return usable_record(read_consents(consent_path), manifest, why) != nullptr;
}

bool consent_granted(const std::string& consent_path, const Manifest& manifest,
                     const std::string& package_digest, std::string* program, std::string* why) {
    const std::map<std::string, Consent> consents = read_consents(consent_path);
    const Consent* record = usable_record(consents, manifest, why);
    if (!record) return false;
    const std::string hash = consent_hash(package_digest, record->command);
    if (hash.empty() || hash != record->hash) return false;
    if (program) *program = record->command;
    return true;
}

bool consent_granted(const std::string& consent_path, const Manifest& manifest,
                     std::string* program, std::string* why) {
    // No record that could match: not granted, without reading the folder (round-3 review).
    if (!consent_may_match(consent_path, manifest, why)) return false;
    const PackageDigest digest = plugin_package_digest(std::filesystem::path(wide(manifest.folder)));
    if (!digest.ok) {
        if (why) *why = "the plugin folder cannot be read: " + digest.error;
        return false;
    }
    return consent_granted(consent_path, manifest, digest.hex, program, why);
}

}  // namespace cxxime::plugin
