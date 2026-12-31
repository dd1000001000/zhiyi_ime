// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include <cxxime/dictionary_manifest.h>
#include <cxxime/hant_pack.h>
#include <cxxime/data_path.h>
#include <cxxime/utf8_path.h>

#include <bcrypt.h>
#include <json.hpp>
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <memory>
#include <mutex>
#include <new>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace cxxime {
namespace {

std::string dirname_of(const std::string& path) {
    size_t pos = path.find_last_of("\\/");
    if (pos == std::string::npos)
        return ".";
    if (pos == 0)
        return path.substr(0, 1);
    if (pos == 2 && path.size() > 2 && path[1] == ':')
        return path.substr(0, 3);
    return path.substr(0, pos);
}

std::string join_path(const std::string& dir, const std::string& name) {
    if (name.empty())
        return dir;
    if (name.size() >= 2 && name[1] == ':')
        return name;
    if (!name.empty() && (name[0] == '\\' || name[0] == '/'))
        return name;
    if (dir.empty() || dir == ".")
        return name;
    char tail = dir.back();
    if (tail == '\\' || tail == '/')
        return dir + name;
    return dir + "\\" + name;
}

std::string to_hex(const unsigned char* data, size_t size) {
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    out.resize(size * 2);
    for (size_t i = 0; i < size; ++i) {
        out[i * 2] = kHex[(data[i] >> 4) & 0x0f];
        out[i * 2 + 1] = kHex[data[i] & 0x0f];
    }
    return out;
}

bool read_file_size(const std::string& path, uint64_t& size) {
    return file_size_utf8(path, &size);  // UTF-8 path (#55)
}

void set_error(std::string* error, const std::string& message) {
    if (error)
        *error = message;
}

bool equals_ignore_case(const std::string& a, const std::string& b) {
    return _stricmp(a.c_str(), b.c_str()) == 0;
}

std::string lowercase_ascii(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

bool is_safe_manifest_path(const std::string& path) {
    if (path.empty())
        return false;
    if (path.size() >= 2 && path[1] == ':')
        return false;
    if (path[0] == '\\' || path[0] == '/')
        return false;

    size_t start = 0;
    while (start <= path.size()) {
        size_t end = path.find_first_of("\\/", start);
        std::string component = end == std::string::npos
            ? path.substr(start)
            : path.substr(start, end - start);
        if (component.empty() || component == "." || component == "..")
            return false;
        if (component.find(':') != std::string::npos)
            return false;
        if (end == std::string::npos)
            break;
        start = end + 1;
    }
    return true;
}

bool is_sha256_hex(const std::string& text) {
    if (text.size() != 64)
        return false;
    for (unsigned char c : text) {
        if (!std::isxdigit(c))
            return false;
    }
    return true;
}

} // namespace

const DictionaryManifestFile* DictionaryManifest::find_role(const std::string& role) const {
    for (const auto& file : files) {
        if (file.role == role)
            return &file;
    }
    return nullptr;
}

std::string dictionary_manifest_path_for_dict(const std::string& dict_path) {
    return join_path(dirname_of(dict_path), "dictionary_manifest.json");
}

std::string dictionary_manifest_default_path() {
    return data_path("dictionary_manifest.json");
}

bool compute_file_sha256(const std::string& path, std::string& out, std::string* error) {
    out.clear();

    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD object_size = 0;
    DWORD result_size = 0;
    DWORD hash_size = 0;

    NTSTATUS status = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    if (status < 0) {
        set_error(error, "BCryptOpenAlgorithmProvider failed");
        return false;
    }

    status = BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH,
                               reinterpret_cast<PUCHAR>(&object_size),
                               sizeof(object_size), &result_size, 0);
    if (status >= 0) {
        status = BCryptGetProperty(alg, BCRYPT_HASH_LENGTH,
                                   reinterpret_cast<PUCHAR>(&hash_size),
                                   sizeof(hash_size), &result_size, 0);
    }
    if (status < 0 || object_size == 0 || hash_size == 0) {
        BCryptCloseAlgorithmProvider(alg, 0);
        set_error(error, "BCryptGetProperty failed");
        return false;
    }

    std::unique_ptr<unsigned char[]> object(new (std::nothrow) unsigned char[object_size]);
    std::unique_ptr<unsigned char[]> digest(new (std::nothrow) unsigned char[hash_size]);
    if (!object || !digest) {
        BCryptCloseAlgorithmProvider(alg, 0);
        set_error(error, "hash buffer allocation failed");
        return false;
    }

    status = BCryptCreateHash(alg, &hash, object.get(), object_size, nullptr, 0, 0);
    if (status < 0) {
        BCryptCloseAlgorithmProvider(alg, 0);
        set_error(error, "BCryptCreateHash failed");
        return false;
    }

    HANDLE file = static_cast<HANDLE>(open_read_handle_utf8(path));  // UTF-8 path (#55)
    if (file == INVALID_HANDLE_VALUE) {
        BCryptDestroyHash(hash);
        BCryptCloseAlgorithmProvider(alg, 0);
        set_error(error, "open file failed: " + path);
        return false;
    }

    constexpr DWORD kBufferSize = 1024 * 1024;
    std::unique_ptr<unsigned char[]> buffer(new (std::nothrow) unsigned char[kBufferSize]);
    if (!buffer) {
        CloseHandle(file);
        BCryptDestroyHash(hash);
        BCryptCloseAlgorithmProvider(alg, 0);
        set_error(error, "read buffer allocation failed");
        return false;
    }

    bool ok = true;
    while (true) {
        DWORD bytes_read = 0;
        if (!ReadFile(file, buffer.get(), kBufferSize, &bytes_read, nullptr)) {
            set_error(error, "read file failed: " + path);
            ok = false;
            break;
        }
        if (bytes_read == 0)
            break;
        status = BCryptHashData(hash, buffer.get(), bytes_read, 0);
        if (status < 0) {
            set_error(error, "BCryptHashData failed");
            ok = false;
            break;
        }
    }

    CloseHandle(file);

    if (ok) {
        status = BCryptFinishHash(hash, digest.get(), hash_size, 0);
        if (status < 0) {
            set_error(error, "BCryptFinishHash failed");
            ok = false;
        } else {
            out = to_hex(digest.get(), hash_size);
        }
    }

    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

namespace {

// The installer verifies hashes before publishing the whole directory. A lock
// generated with the main program names the only data this version can consume.
// Keep a bad optional package isolated from the primary dictionary.
constexpr const char* kPackLock = "hant-pack.lock.json";

uint64_t file_time(FILETIME t) {
    return (uint64_t{t.dwHighDateTime} << 32) | t.dwLowDateTime;
}

// Normal startup reads only attributes. If a file changed after installation,
// check its digest against the program lock. Cache at most one result per role
// so that the monitor's check is reused during reload under the session locks.
bool check_changed_file(const DictionaryManifestFile& file, uint64_t created, uint64_t written) {
    struct Check {
        std::string path, expected;
        uint64_t created, written;
        bool valid;
    };
    static std::mutex mutex;
    static std::unordered_map<std::string, Check> checks;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto item = checks.find(file.role);
        if (item != checks.end()) {
            const auto& cached = item->second;
            if (cached.path == file.absolute_path && cached.expected == file.sha256 &&
                cached.created == created && cached.written == written) return cached.valid;
        }
    }
    std::string actual;
    if (!compute_file_sha256(file.absolute_path, actual)) return false;
    const bool valid = equals_ignore_case(actual, file.sha256);
    std::lock_guard<std::mutex> lock(mutex);
    checks[file.role] = {file.absolute_path, file.sha256, created, written, valid};
    return valid;
}

bool installed_file_ok(const DictionaryManifestFile& file, const nlohmann::json& installed,
                       uint64_t published) {
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(utf8_to_wide_path(file.absolute_path).c_str(), GetFileExInfoStandard, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        ((uint64_t{info.nFileSizeHigh} << 32) | info.nFileSizeLow) != file.size) return false;
    const uint64_t written = file_time(info.ftLastWriteTime);
    const uint64_t created = file_time(info.ftCreationTime);
    // Older helpers copied the marker last, after all data files were closed.
    const auto times = installed.find("verified_write_times");
    if (times == installed.end()) {
        if (created <= published && written <= published) return true;
    } else if (times->is_object() && times->contains(file.role) &&
               times->at(file.role) == written && created <= published) {
        return true;
    }
    return check_changed_file(file, created, written);
}

HantPackStatus merge_hant_pack(DictionaryManifest& manifest, std::vector<std::string>* watch = nullptr) {
    const std::string lock_path = join_path(manifest.directory, kPackLock);
    std::string bytes;
    if (!read_text_file_utf8(lock_path, &bytes, 1 << 20)) return HantPackStatus::kBundled;
    hant::Package package;
    if (!hant::parse_lock(nlohmann::json::parse(bytes, nullptr, false), hant::Use::kManifest, &package))
        return HantPackStatus::kIncompatible;
    const auto& id = package.id;
    const auto parent = dirname_of(dirname_of(manifest.directory));
    const std::string root = join_path(join_path(parent, "maintenance\\hant"), id);
    auto& pack = package.files;
    std::unordered_set<std::string> paths;
    for (const auto& base : manifest.files) paths.insert(lowercase_ascii(base.path));
    for (auto& file : pack) {
        if (manifest.find_role(file.role) || !is_safe_manifest_path(file.path)) return HantPackStatus::kIncompatible;
        file.absolute_path = join_path(root, file.path);
        if (file.role == "ngram_hant" || file.role == "ngram_yue" || file.role == "words_hant") {
            if (file.path != hant::layout().at(file.role)) return HantPackStatus::kIncompatible;
        }
        if (file.role != "ngram_hant" && file.role != "ngram_yue") {
            if (file.path.rfind("data/", 0) != 0) return HantPackStatus::kIncompatible;
            file.path.erase(0, 5);  // same logical paths as the original data directory
        }
        if (!paths.insert(lowercase_ascii(file.path)).second) return HantPackStatus::kIncompatible;
    }
    manifest.hant_pack_marker = join_path(root, kPackLock);
    manifest.hant_content_id = id;
    if (watch) {
        watch->push_back(manifest.hant_pack_marker);
        for (const auto& file : pack) watch->push_back(file.absolute_path);
    }
    if (GetFileAttributesW(utf8_to_wide_path(root).c_str()) == INVALID_FILE_ATTRIBUTES) return HantPackStatus::kMissing;
    WIN32_FILE_ATTRIBUTE_DATA marker{};
    if (!GetFileAttributesExW(utf8_to_wide_path(manifest.hant_pack_marker).c_str(), GetFileExInfoStandard, &marker) ||
        !read_text_file_utf8(manifest.hant_pack_marker, &bytes, 1 << 20)) return HantPackStatus::kDamaged;
    const auto installed = nlohmann::json::parse(bytes, nullptr, false);
    // The archive URL, compression and notices may change between releases.
    if (!installed.is_object() || installed.value("schema", 0) != 1 ||
        installed.value("format", "") != package.lock["format"] || installed.value("content_id", "") != id ||
        !installed.contains("files") || installed["files"] != package.lock["files"]) return HantPackStatus::kDamaged;
    for (const auto& file : pack) {
        if (!installed_file_ok(file, installed, file_time(marker.ftCreationTime))) return HantPackStatus::kDamaged;
    }
    manifest.hant_pack_root = root;
    manifest.generation += "+" + id;
    manifest.files.insert(manifest.files.end(), pack.begin(), pack.end());
    return HantPackStatus::kReady;
}

// The n-gram and segmentation readers do not take a manifest. Cache the root
// when the default manifest is read or refreshed, not once per keystroke.
struct HantLocation {
    std::mutex mutex;
    std::string directory;
    std::string root;
    HantPackStatus status = HantPackStatus::kBundled;
};
HantLocation& hant_location() {
    static HantLocation value;
    return value;
}

}  // namespace

std::vector<std::string> check_hant_pack(const std::string& manifest_path) {
    DictionaryManifest probe;
    probe.directory = dirname_of(manifest_path);
    std::vector<std::string> watch;
    try {
        merge_hant_pack(probe, &watch);
    } catch (const nlohmann::json::exception&) {
        // A bad optional lock must not prevent the main dictionary from loading.
    }
    return watch;
}

std::string hant_resource_path(const std::string& relative, const std::string& bundled) {
    auto& cached = hant_location();
    const auto path = dictionary_manifest_default_path();
    {
        std::lock_guard<std::mutex> lock(cached.mutex);
        if (cached.directory == path) {
            if (cached.status == HantPackStatus::kBundled) return bundled;
            return cached.root.empty() ? std::string{} : join_path(cached.root, relative);
        }
    }
    DictionaryManifest manifest;
    if (!load_dictionary_manifest(path, manifest) || manifest.hant_pack == HantPackStatus::kBundled) return bundled;
    return manifest.hant_pack_root.empty() ? std::string{} : join_path(manifest.hant_pack_root, relative);
}

bool load_dictionary_manifest(const std::string& manifest_path,
                              DictionaryManifest& out,
                              std::string* error) {
    out = {};
    std::string text;
    if (!read_text_file_utf8(manifest_path, &text)) {  // UTF-8 path (#55)
        set_error(error, "manifest not found: " + manifest_path);
        return false;
    }

    nlohmann::json json;
    try {
        json = nlohmann::json::parse(text);
    } catch (const nlohmann::json::exception& e) {
        set_error(error, std::string("manifest parse failed: ") + e.what());
        return false;
    }

    int schema = json.value("schema", 0);
    if (schema != 1) {
        set_error(error, "unsupported dictionary manifest schema");
        return false;
    }
    if (!json.contains("files") || !json["files"].is_array()) {
        set_error(error, "manifest files must be an array");
        return false;
    }

    out.manifest_path = manifest_path;
    out.directory = dirname_of(manifest_path);
    out.generation = json.value("generation", "");

    for (const auto& item : json["files"]) {
        if (!item.is_object()) {
            set_error(error, "manifest file entry must be an object");
            return false;
        }
        DictionaryManifestFile manifest_file;
        manifest_file.role = item.value("role", "");
        manifest_file.path = item.value("path", "");
        manifest_file.sha256 = item.value("sha256", "");
        manifest_file.size = item.value("size", static_cast<uint64_t>(0));
        manifest_file.required = item.value("required", true);
        if (manifest_file.role.empty() || manifest_file.path.empty()) {
            set_error(error, "manifest file entry missing role or path");
            return false;
        }
        if (manifest_file.size == 0 || manifest_file.sha256.empty()) {
            set_error(error, "manifest file entry missing size or sha256");
            return false;
        }
        if (!is_safe_manifest_path(manifest_file.path)) {
            set_error(error, "manifest file path is not relative: " + manifest_file.path);
            return false;
        }
        manifest_file.absolute_path = join_path(out.directory, manifest_file.path);
        out.files.push_back(std::move(manifest_file));
    }

    try {
        out.hant_pack = merge_hant_pack(out);
    } catch (const nlohmann::json::exception&) {
        out.hant_pack = HantPackStatus::kIncompatible;
    }
    if (manifest_path == dictionary_manifest_default_path()) {
        auto& cached = hant_location();
        std::lock_guard<std::mutex> lock(cached.mutex);
        cached.directory = manifest_path;
        cached.root = out.hant_pack_root;
        cached.status = out.hant_pack;
    }
    return true;
}

bool validate_dictionary_manifest_files(const DictionaryManifest& manifest,
                                        const std::vector<std::string>& requested_roles,
                                        std::string* error) {
    const std::unordered_set<std::string> roles_to_validate(requested_roles.begin(),
                                                            requested_roles.end());
    std::unordered_set<std::string> roles;
    std::unordered_set<std::string> paths;
    for (const auto& file : manifest.files) {
        if (!roles.insert(file.role).second) {
            set_error(error, "manifest duplicate role: " + file.role);
            return false;
        }
        std::string path_key = lowercase_ascii(file.path);
        if (!paths.insert(path_key).second) {
            set_error(error, "manifest duplicate path: " + file.path);
            return false;
        }
        if (!is_safe_manifest_path(file.path)) {
            set_error(error, "manifest file path is not relative: " + file.path);
            return false;
        }
        if (!is_sha256_hex(file.sha256)) {
            set_error(error, "manifest sha256 is invalid: " + file.path);
            return false;
        }
        if (roles_to_validate.find(file.role) == roles_to_validate.end()) {
            continue;
        }

        uint64_t actual_size = 0;
        if (!read_file_size(file.absolute_path, actual_size)) {
            if (file.required) {
                set_error(error, "manifest file not found: " + file.path);
                return false;
            }
            continue;
        }
        if (actual_size != file.size) {
            std::ostringstream oss;
            oss << "manifest size mismatch: " << file.path
                << " expected=" << file.size << " actual=" << actual_size;
            set_error(error, oss.str());
            return false;
        }

        std::string actual_hash;
        std::string hash_error;
        if (!compute_file_sha256(file.absolute_path, actual_hash, &hash_error)) {
            set_error(error, hash_error);
            return false;
        }
        if (!equals_ignore_case(actual_hash, file.sha256)) {
            set_error(error, "manifest hash mismatch: " + file.path);
            return false;
        }
    }
    for (const auto& role : requested_roles) {
        const auto* file = manifest.find_role(role);
        if (!file) {
            set_error(error, "manifest missing " + role);
            return false;
        }
        if (!file->required) {
            set_error(error, "manifest required role marked optional: " + role);
            return false;
        }
    }
    return true;
}

} // namespace cxxime
