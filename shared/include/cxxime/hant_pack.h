// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#pragma once

#include <map>
#include <string>
#include <vector>

#include <json.hpp>
#include <cxxime/dictionary_manifest.h>
#include <cxxime/release_file.h>

namespace cxxime::hant {

// The installer may write only to this layout. The manifest can also read
// earlier filenames under data/. Settings already has a checked manifest.
const std::map<std::string, std::string>& layout();
enum class Use { kInstaller, kManifest, kSettings };

struct Package {
    nlohmann::json lock;  // retained for comparison with the installation record
    std::string id;
    std::vector<DictionaryManifestFile> files;
    std::uint64_t bytes = 0;
    update::TranslatorFile archive;
};

bool parse_lock(nlohmann::json lock, Use use, Package* pack);

}  // namespace cxxime::hant
