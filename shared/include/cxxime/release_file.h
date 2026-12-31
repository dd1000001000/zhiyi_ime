// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#pragma once

#include <cstdint>
#include <string>

// Data shared with package readers. Network access stays in cxxime-update.
namespace cxxime::update {

inline constexpr char kDownloadPrefix[] =
    "https://github.com/dd1000001000/zhiyi_ime/releases/download/";
inline constexpr char kMirrorBase[] =
    "https://www.modelscope.cn/models/dd1000001000/zhiyi_packages/resolve/master/";
inline constexpr char kMirrorReleasesPath[] = "releases/";

struct TranslatorFile {
    std::string file;
    std::string url;
    std::uint64_t size = 0;
    std::string sha256;
    std::string mirror_url;  // the file on the mirror, in its manifest version's folder ("" = none)
    int checked_from = -1;   // the Source of the manifest (-1 = not checked online)
};

}  // namespace cxxime::update
