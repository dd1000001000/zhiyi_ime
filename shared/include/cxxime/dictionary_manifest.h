// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_DICTIONARY_MANIFEST_H_
#define CXXIME_DICTIONARY_MANIFEST_H_

#include <cstdint>
#include <string>
#include <vector>

namespace cxxime {

struct DictionaryManifestFile {
    std::string role;
    std::string path;
    std::string absolute_path;
    std::string sha256;
    uint64_t size = 0;
    bool required = true;
};

// Bundled includes older single-directory installations and developer data.
enum class HantPackStatus { kBundled, kMissing, kReady, kDamaged, kIncompatible };

struct DictionaryManifest {
    std::string manifest_path;
    std::string directory;
    std::string generation;
    std::vector<DictionaryManifestFile> files;
    HantPackStatus hant_pack = HantPackStatus::kBundled;
    std::string hant_pack_root;
    std::string hant_pack_marker;
    std::string hant_content_id;

    const DictionaryManifestFile* find_role(const std::string& role) const;
};

std::string dictionary_manifest_path_for_dict(const std::string& dict_path);
std::string dictionary_manifest_default_path();
// Check the optional package without publishing a new resource location.
// Includes the marker and the expected data files even before installation.
// Can run on the monitor thread before acquiring session locks.
std::vector<std::string> check_hant_pack(const std::string& manifest_path);
// Resolve a built-in Hant-only file such as a word-count list or n-gram.
// Call only for factory defaults. Custom paths and disabled models stay untouched.
std::string hant_resource_path(const std::string& relative, const std::string& bundled);

bool compute_file_sha256(const std::string& path, std::string& out, std::string* error = nullptr);
bool load_dictionary_manifest(const std::string& manifest_path,
                              DictionaryManifest& out,
                              std::string* error = nullptr);
bool validate_dictionary_manifest_files(const DictionaryManifest& manifest,
                                        const std::vector<std::string>& roles,
                                        std::string* error = nullptr);

} // namespace cxxime

#endif // CXXIME_DICTIONARY_MANIFEST_H_
