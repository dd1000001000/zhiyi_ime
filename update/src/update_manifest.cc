// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// latest.json, version order and the update state file.

#include <cxxime/update.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <type_traits>

#include <cxxime/data_path.h>
#include <cxxime/installer_version.h>
#include <json.hpp>

namespace cxxime {
namespace update {
namespace {

bool is_lower_hex(const std::string& text, size_t length) {
    if (text.size() != length) return false;
    for (const char ch : text) {
        if (!std::isdigit(static_cast<unsigned char>(ch)) && (ch < 'a' || ch > 'f')) return false;
    }
    return true;
}

// zhiyi-v<version>-setup.exe: no path separators or other surprises in a file name the
// installer is saved under.
bool is_installer_name(const std::string& file, const std::string& version) {
    return file == "zhiyi-v" + version + "-setup.exe";
}

bool is_release_version(const std::string& version) {
    installer::VersionOrder order;
    return installer::compare_semantic_versions(version, version, &order);
}

// A plain file name ending in `extension`: letters, digits, '.', '-', '_'.
bool safe_name(const std::string& name, const char* extension) {
    const std::string ext = extension;
    if (name.size() <= ext.size() || name.size() > 128 ||
        name.compare(name.size() - ext.size(), ext.size(), ext) != 0 || name[0] == '.') {
        return false;
    }
    return std::all_of(name.begin(), name.end(), [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '_';
    });
}

// One {"file", "size", "sha256"} of a manifest. `url` and `mirror` ("" = none) are the folders it is
// downloaded from.
bool read_file(const nlohmann::json& item, const char* extension, const std::string& url, const std::string& mirror,
               TranslatorFile* file) {
    if (!item.is_object() || !item.contains("file") || !item["file"].is_string() || !item.contains("sha256") ||
        !item["sha256"].is_string() || !item.contains("size") || !item["size"].is_number_unsigned()) {
        return false;
    }
    file->file = item["file"].get<std::string>();
    file->sha256 = item["sha256"].get<std::string>();
    file->size = item["size"].get<std::uint64_t>();
    file->url = url + file->file;
    if (!mirror.empty()) file->mirror_url = mirror + file->file;
    return safe_name(file->file, extension) && is_lower_hex(file->sha256, 64) && file->size > 0;
}

std::wstring utf8_to_wide(const std::string& text) {
    if (text.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                           static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(length, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(),
                        length);
    return wide;
}

std::wstring default_state_path() {
    return utf8_to_wide(cxxime::user_data_path("update-state.json"));
}

}  // namespace

std::string Manifest::notes_for(const std::string& language) const {
    // Release notes come in zh-CN and en-US: other Chinese (zh-TW) reads the Chinese ones.
    const std::string chinese = language.rfind("zh", 0) == 0 ? "zh-CN" : language;
    for (const std::string& key : {language, chinese, std::string("en-US")}) {
        const auto found = notes.find(key);
        if (found != notes.end() && !found->second.empty()) return found->second;
    }
    for (const auto& [key, text] : notes) {
        if (!text.empty()) return text;
    }
    return {};
}

bool parse_manifest(const std::string& text, const std::string& download_prefix,
                    Manifest* manifest, const std::string& mirror_base) {
    const nlohmann::json json = nlohmann::json::parse(text, nullptr, false);
    if (!manifest || !json.is_object()) return false;
    Manifest parsed;
    auto get_string = [&](const char* key, std::string* value) {
        const auto found = json.find(key);
        if (found == json.end() || !found->is_string()) return false;
        *value = found->get<std::string>();
        return !value->empty();
    };
    if (!get_string("version", &parsed.version) || !get_string("file", &parsed.file) ||
        !get_string("url", &parsed.url) || !get_string("sha256", &parsed.sha256)) {
        return false;
    }
    get_string("published", &parsed.published);
    const auto size = json.find("size");
    if (size == json.end() || !size->is_number_unsigned()) return false;
    parsed.size = size->get<std::uint64_t>();
    const auto notes = json.find("notes");
    if (notes != json.end() && notes->is_object()) {
        for (const auto& [language, value] : notes->items()) {
            if (value.is_string()) parsed.notes[language] = value.get<std::string>();
        }
    }
    if (!is_release_version(parsed.version) || !is_installer_name(parsed.file, parsed.version) ||
        !is_lower_hex(parsed.sha256, 64) || parsed.size == 0 ||
        parsed.url != download_prefix + "v" + parsed.version + "/" + parsed.file) {
        return false;
    }
    if (!mirror_base.empty()) parsed.mirror_url = mirror_base + kMirrorInstallerPath + parsed.file;
    *manifest = std::move(parsed);
    return true;
}

bool parse_glossary_manifest(const std::string& text, const std::string& download_prefix,
                             std::vector<GlossaryPack>* packs, const std::string& mirror_base) {
    const nlohmann::json json = nlohmann::json::parse(text, nullptr, false);
    if (!packs || !json.is_object() || !json.contains("packs") || !json["packs"].is_array()) {
        return false;
    }
    auto is_language = [](const std::string& code) {
        return code.size() == 2 && std::islower(static_cast<unsigned char>(code[0])) &&
               std::islower(static_cast<unsigned char>(code[1]));
    };
    std::vector<GlossaryPack> parsed;
    for (const nlohmann::json& item : json["packs"]) {
        if (!item.is_object()) return false;
        GlossaryPack pack;
        auto get_string = [&](const char* key, std::string* value) {
            const auto found = item.find(key);
            if (found == item.end() || !found->is_string()) return false;
            *value = found->get<std::string>();
            return true;
        };
        auto get_number = [&](const char* key, auto* value) {
            const auto found = item.find(key);
            if (found == item.end() || !found->is_number_unsigned()) return false;
            *value = found->get<std::remove_pointer_t<decltype(value)>>();
            return true;
        };
        if (!get_string("source", &pack.source) || !get_string("target", &pack.target) ||
            !get_string("id", &pack.id) || !get_string("file", &pack.file) ||
            !get_string("sha256", &pack.sha256) || !get_number("version", &pack.version) ||
            !get_number("format", &pack.format) || !get_number("size", &pack.size)) {
            return false;
        }
        get_string("min_app", &pack.min_app);
        // For the macOS app; Windows reads min_app only, and a bad value is dropped, never refused.
        get_string("min_app_mac", &pack.min_app_mac);
        if (!is_release_version(pack.min_app_mac)) pack.min_app_mac.clear();
        get_number("entries", &pack.entries);
        // <source>-<target>.v<version>.gloss: a safe file name made of known parts.
        if (!is_language(pack.source) || !is_language(pack.target) ||
            pack.id != pack.source + "-" + pack.target || pack.version == 0 ||
            pack.file != pack.id + ".v" + std::to_string(pack.version) + ".gloss" ||
            !is_lower_hex(pack.sha256, 64) || pack.size == 0 ||
            (!pack.min_app.empty() && !is_release_version(pack.min_app))) {
            return false;
        }
        pack.url = download_prefix + kGlossaryReleasePath + pack.file;
        if (!mirror_base.empty()) {
            pack.mirror_url = mirror_base + kMirrorReleasesPath + kGlossaryReleasePath + pack.file;
        }
        parsed.push_back(std::move(pack));
    }
    *packs = std::move(parsed);
    return true;
}

bool parse_translator_manifest(const std::string& text, const std::string& download_prefix,
                               TranslatorManifest* manifest, const std::string& mirror_base) {
    const nlohmann::json json = nlohmann::json::parse(text, nullptr, false);
    if (!manifest || !json.is_object()) return false;
    TranslatorManifest parsed;
    const auto version = json.find("version");
    if (version == json.end() || !version->is_number_unsigned()) return false;
    parsed.version = version->get<std::uint32_t>();
    if (json.contains("name") && json["name"].is_string() && json["name"].get<std::string>().size() <= 32) {
        parsed.name = json["name"].get<std::string>();
    }
    if (json.contains("min_app") && json["min_app"].is_string()) {
        parsed.min_app = json["min_app"].get<std::string>();
    }
    // For the macOS app, which shares these manifests; Windows reads min_app only, and a bad value
    // is dropped, so a Mac-only mistake never stops Windows from using the manifest.
    if (json.contains("min_app_mac") && json["min_app_mac"].is_string() &&
        is_release_version(json["min_app_mac"].get<std::string>())) {
        parsed.min_app_mac = json["min_app_mac"].get<std::string>();
    }
    if (json.contains("prompt") && json["prompt"].is_string()) {
        parsed.prompt = json["prompt"].get<std::string>();
    }
    const std::string url = download_prefix + kTranslatorReleasePath;
    // The mirror keeps each manifest version's files in their own folder (v<N>/).
    const std::string mirror =
        mirror_base.empty() ? "" : mirror_base + kMirrorTranslatorFiles + "v" + std::to_string(parsed.version) + "/";
    auto read = [&](const char* key, const char* extension, TranslatorFile* file) {
        const auto found = json.find(key);
        return found != json.end() && read_file(*found, extension, url, mirror, file);
    };
    if (parsed.version == 0 || !read("model", ".gguf", &parsed.model) ||
        !read("runtime", ".zip", &parsed.runtime) ||
        (!parsed.min_app.empty() && !is_release_version(parsed.min_app))) {
        return false;
    }
    *manifest = std::move(parsed);
    return true;
}

std::uint64_t VoiceManifest::total_size() const {
    std::uint64_t total = 0;
    for (const TranslatorFile& file : files) total += file.size;
    return total;
}

bool parse_voice_manifest(const std::string& text, const std::string& download_prefix,
                          VoiceManifest* manifest, VoicePart part, const std::string& mirror_base) {
    const nlohmann::json json = nlohmann::json::parse(text, nullptr, false);
    if (!manifest || !json.is_object()) return false;
    VoiceManifest parsed;
    const auto version = json.find("version");
    if (version == json.end() || !version->is_number_unsigned()) return false;
    parsed.version = version->get<std::uint32_t>();
    if (json.contains("min_app") && json["min_app"].is_string()) {
        parsed.min_app = json["min_app"].get<std::string>();
    }
    // For the macOS app, which shares these manifests; Windows reads min_app only, and a bad value
    // is dropped, so a Mac-only mistake never stops Windows from using the manifest.
    if (json.contains("min_app_mac") && json["min_app_mac"].is_string() &&
        is_release_version(json["min_app_mac"].get<std::string>())) {
        parsed.min_app_mac = json["min_app_mac"].get<std::string>();
    }
    const auto files = json.find("files");
    if (parsed.version == 0 || files == json.end() || !files->is_array() || files->size() > 16 ||
        (!parsed.min_app.empty() && !is_release_version(parsed.min_app))) {
        return false;
    }
    // The model's files by name, and licenses: plain names, nothing else.
    std::vector<std::string> required = {"model.int8.onnx", "tokens.txt", "silero_vad.onnx"};
    std::string mirror_folder = kMirrorVoiceFiles;
    if (part == VoicePart::kQwen) {
        required = {"qwen3-asr-encoder.onnx", "qwen3-asr-decoder.onnx", "qwen3-asr-tokens.txt",
                    "qwen3-asr-mel.bin",      "qwen3-asr.json",         "silero_vad.onnx"};
        mirror_folder = kMirrorQwenVoiceFiles;
    } else if (part == VoicePart::kOwnVoice) {
        required = {"model_quantized.onnx", "model_quantized.onnx_data"};
        mirror_folder = kMirrorOwnVoiceFiles;
    }
    auto allowed = [&](const std::string& name) {
        if (std::find(required.begin(), required.end(), name) != required.end()) return true;
        if (name.size() > 64 || name.rfind("LICENSE-", 0) != 0 ||
            name.compare(name.size() - 4, 4, ".txt") != 0) {
            return false;
        }
        return std::all_of(name.begin(), name.end(), [](char c) {
            return std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '_';
        });
    };
    int count = 0;
    for (const nlohmann::json& item : *files) {
        if (!item.is_object() || !item.contains("file") || !item["file"].is_string() ||
            !item.contains("sha256") || !item["sha256"].is_string() || !item.contains("size") ||
            !item["size"].is_number_unsigned()) {
            return false;
        }
        TranslatorFile file;
        file.file = item["file"].get<std::string>();
        file.sha256 = item["sha256"].get<std::string>();
        file.size = item["size"].get<std::uint64_t>();
        file.url = download_prefix + kVoiceReleasePath + file.file;
        // The file names carry no version: the mirror keeps each version in its own folder.
        if (!mirror_base.empty()) {
            file.mirror_url = mirror_base + mirror_folder + "v" + std::to_string(parsed.version) + "/" + file.file;
        }
        if (!allowed(file.file) || !is_lower_hex(file.sha256, 64) || file.size == 0) return false;
        for (const TranslatorFile& seen : parsed.files) {
            if (seen.file == file.file) return false;
        }
        if (file.file.rfind("LICENSE-", 0) != 0) ++count;
        parsed.files.push_back(std::move(file));
    }
    if (count != static_cast<int>(required.size())) return false;
    *manifest = std::move(parsed);
    return true;
}

bool parse_uni_manifest(const std::string& text, const std::string& download_prefix, UniManifest* manifest,
                        const std::string& mirror_base, bool large) {
    const nlohmann::json json = nlohmann::json::parse(text, nullptr, false);
    if (!manifest || !json.is_object()) return false;
    auto get_string = [](const nlohmann::json& item, const char* key) {
        const auto found = item.find(key);
        return found != item.end() && found->is_string() ? found->get<std::string>() : std::string();
    };
    auto is_list = [&](const char* key) {
        return json.contains(key) && json[key].is_array() && json[key].size() <= 16;
    };
    UniManifest parsed;
    parsed.large = large;
    const auto version = json.find("version");
    if (version == json.end() || !version->is_number_unsigned()) return false;
    parsed.version = version->get<std::uint32_t>();
    parsed.min_app = get_string(json, "min_app");
    parsed.min_app_mac = get_string(json, "min_app_mac");
    if (!is_release_version(parsed.min_app_mac)) parsed.min_app_mac.clear();  // as in the other manifests
    if (parsed.version == 0 || (!parsed.min_app.empty() && !is_release_version(parsed.min_app)) ||
        !json.contains("runtime") || !json.contains("base") || !is_list("loras") || !is_list("licenses")) {
        return false;
    }

    const std::string url = download_prefix + kUniReleasePath;
    const std::string mirror_files = large ? kMirrorUniLargeFiles : std::string(kMirrorReleasesPath) + kUniReleasePath;
    const std::string mirror =
        mirror_base.empty() ? "" : mirror_base + mirror_files + "v" + std::to_string(parsed.version) + "/";
    std::vector<std::string> names;  // of the files read so far
    auto read = [&](const nlohmann::json& item, const char* extension, TranslatorFile* file) {
        if (!read_file(item, extension, url, mirror, file)) return false;
        for (const std::string& name : names) {
            if (_stricmp(name.c_str(), file->file.c_str()) == 0) return false;  // one file on Windows
        }
        names.push_back(file->file);
        return true;
    };
    if (!read(json["runtime"], ".zip", &parsed.runtime) || !read(json["base"], ".gguf", &parsed.base)) return false;
    parsed.base_version = get_string(json["base"], "version");
    if (parsed.base_version.empty()) return false;

    // The functions this program knows (uni_model.h, lora_id()); uni_install_test compares the two.
    static const char* const kKnown[] = {"choice", "predict", "compose", "correct", "memory"};
    std::vector<std::string> ids;
    for (const nlohmann::json& item : json["loras"]) {
        UniLora lora;
        if (!read(item, ".gguf", &lora.file)) return false;
        lora.id = get_string(item, "id");
        if (lora.id.empty() || std::find(ids.begin(), ids.end(), lora.id) != ids.end() ||
            get_string(item, "base") != parsed.base_version) {
            return false;
        }
        if (item.contains("can") && item["can"].is_array()) {
            for (const nlohmann::json& name : item["can"]) {
                if (name.is_string()) lora.can.push_back(name.get<std::string>());
            }
        }
        ids.push_back(lora.id);
        if (std::find(std::begin(kKnown), std::end(kKnown), lora.id) != std::end(kKnown)) {
            parsed.loras.push_back(std::move(lora));
        }
    }
    for (const nlohmann::json& item : json["licenses"]) {
        TranslatorFile file;
        if (!read(item, ".txt", &file) || file.file.rfind("LICENSE-", 0) != 0) return false;
        parsed.licenses.push_back(std::move(file));
    }
    *manifest = std::move(parsed);
    return true;
}

bool is_newer_release(const std::string& candidate, const std::string& current) {
    if (candidate.find('-') != std::string::npos) return false;  // pre-releases are not offered
    installer::VersionOrder order;
    return installer::compare_semantic_versions(candidate, current, &order) &&
           order == installer::VersionOrder::kNewer;
}

State read_state(const std::wstring& path) {
    State state;
    std::ifstream stream(std::filesystem::path(path.empty() ? default_state_path() : path),
                         std::ios::binary);
    if (!stream) return state;
    std::stringstream buffer;
    buffer << stream.rdbuf();
    const nlohmann::json json = nlohmann::json::parse(buffer.str(), nullptr, false);
    if (!json.is_object()) return state;
    if (json.contains("skipped_version") && json["skipped_version"].is_string()) {
        state.skipped_version = json["skipped_version"].get<std::string>();
    }
    if (json.contains("pending_version") && json["pending_version"].is_string()) {
        state.pending_version = json["pending_version"].get<std::string>();
    }
    return state;
}

bool write_state(const State& state, const std::wstring& path) {
    const std::filesystem::path target(path.empty() ? default_state_path() : path);
    nlohmann::json json = nlohmann::json::object();
    if (!state.skipped_version.empty()) json["skipped_version"] = state.skipped_version;
    if (!state.pending_version.empty()) json["pending_version"] = state.pending_version;
    std::filesystem::path temp = target;
    temp += L".tmp";
    {
        std::ofstream stream(temp, std::ios::binary | std::ios::trunc);
        if (!stream) return false;
        stream << json.dump(2);
        if (!stream) return false;
    }
    return MoveFileExW(temp.c_str(), target.c_str(),
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
}

std::wstring download_directory() {
    const std::wstring directory = utf8_to_wide(cxxime::user_data_path("updates"));
    CreateDirectoryW(directory.c_str(), nullptr);
    return directory;
}

void clean_downloads(const std::wstring& directory, const std::wstring& keep) {
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(directory, error)) {
        const std::wstring name = entry.path().filename().wstring();
        if (!entry.is_regular_file(error) || name.rfind(L"zhiyi-v", 0) != 0) continue;
        if (!keep.empty() && (name == keep || name == keep + L".part")) continue;
        std::filesystem::remove(entry.path(), error);
    }
}

void clean_installed_downloads(const std::wstring& directory, const std::string& current_version) {
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(directory, error)) {
        std::wstring name = entry.path().filename().wstring();
        if (!entry.is_regular_file(error)) continue;
        if (name.size() > 5 && name.compare(name.size() - 5, 5, L".part") == 0)
            name.resize(name.size() - 5);
        const std::wstring prefix = L"zhiyi-v", suffix = L"-setup.exe";
        if (name.size() <= prefix.size() + suffix.size() || name.rfind(prefix, 0) != 0 ||
            name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0)
            continue;
        const std::wstring wide = name.substr(prefix.size(), name.size() - prefix.size() - suffix.size());
        std::string version;
        for (const wchar_t ch : wide) {
            if (ch > 0x7f) {
                version.clear();
                break;
            }
            version.push_back(static_cast<char>(ch));
        }
        installer::VersionOrder order;
        if (version.empty() || !installer::compare_semantic_versions(version, current_version, &order) ||
            order == installer::VersionOrder::kNewer)
            continue;
        std::filesystem::remove(entry.path(), error);
    }
}

}  // namespace update
}  // namespace cxxime
