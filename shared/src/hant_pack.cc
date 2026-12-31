// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include <cxxime/hant_pack.h>

#include <utility>

namespace cxxime::hant {

// Keep the elevated writer's destinations independent of any paths in a downloaded file.
const std::map<std::string, std::string>& layout() {
    static const auto paths = [] {
        std::map<std::string, std::string> result{
            {"pinyin_hant_dict", "data/pinyin-hant.dict.bin"},
            {"pinyin_hant_idx", "data/pinyin-hant.dict.idx"},
            {"pinyin_hant_topn", "data/pinyin-hant.topn.bin"},
            {"pinyin_hant_regions", "data/pinyin-hant.regions.tsv"},
            {"wubi_hant_dict", "data/wubi86-hant.dict.bin"},
            {"wubi_hant_prefix_index", "data/wubi86-hant.dict.idx"},
            {"zhuyin_tones", "data/zhuyin-tones.bin"},
            {"jyutping_dict", "data/jyutping.dict.bin"},
            {"jyutping_idx", "data/jyutping.dict.idx"},
            {"jyutping_topn", "data/jyutping.topn.bin"},
            {"jyutping_spellings", "data/jyutping.spellings.bin"},
            {"yue_colloquial", "data/yue_colloquial.txt"},
            {"ngram_hant", "ngram/zh-Hant.ngram"},
            {"ngram_yue", "ngram/zh-yue.ngram"},
            {"words_hant", "data/words.zh-Hant.tsv"},
        };
        for (const std::string name : {"cangjie5", "cangjie3", "quick3", "array30"}) {
            const std::string role = "table_" + name;
            const std::string path = "data/tables/" + name;
            result.emplace(role + "_dict", path + ".dict.bin");
            result.emplace(role + "_index", path + ".dict.idx");
            result.emplace(role + "_meta", path + ".json");
        }
        return result;
    }();
    return paths;
}

namespace {
constexpr std::uint64_t kMaxArchive = 256ull << 20;
constexpr std::uint64_t kMaxUnpacked = 512ull << 20;

bool digest(const std::string& value, Use use) {
    const char* hex = use == Use::kManifest ? "0123456789abcdefABCDEF" : "0123456789abcdef";
    return value.size() == 64 && value.find_first_not_of(hex) == std::string::npos;
}

bool read_archive(const nlohmann::json& entry, Use use, Package& pack) {
    auto& archive = pack.archive;
    if (use == Use::kSettings && !entry.at("size").is_number_unsigned()) return false;
    archive.file = entry.at("name").get<std::string>();
    archive.size = entry.at("size").get<std::uint64_t>();
    archive.url = entry.at("url").get<std::string>();
    archive.sha256 = entry.at("sha256").get<std::string>();
    if (archive.file != "zhiyi-hant-" + pack.id + ".zip" || !digest(archive.sha256, use) ||
        !archive.size || archive.size > kMaxArchive || archive.url.rfind(update::kDownloadPrefix, 0) != 0)
        return false;
    const auto relative = archive.url.substr(sizeof(update::kDownloadPrefix) - 1);
    const auto slash = relative.find('/');
    if (slash == std::string::npos || slash < 2 || relative.front() != 'v' ||
        relative.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ.-") != slash ||
        relative.substr(slash + 1) != archive.file) return false;
    // Settings offers only numbered releases. The helper also accepts older release tags.
    if (use == Use::kSettings && (relative[1] < '0' || relative[1] > '9')) return false;
    archive.mirror_url = std::string(update::kMirrorBase) + update::kMirrorReleasesPath + relative;
    return true;
}
}  // namespace

bool parse_lock(nlohmann::json lock, Use use, Package* pack) try {
    if (!lock.is_object() || lock.at("format") != "zip-deflate-v1" ||
        (use == Use::kManifest ? lock.value("schema", 0) != 1 : lock.at("schema") != 1)) return false;
    Package result;
    result.id = lock.at("content_id").get<std::string>();
    const auto& files = lock.at("files");
    if (!digest(result.id, use) || !files.is_array() || files.empty() ||
        (use != Use::kSettings && files.size() != layout().size())) return false;

    auto expected = layout();
    for (const auto& item : files) {
        DictionaryManifestFile file;
        const auto& size = item.at("size");
        if (use != Use::kManifest && !size.is_number_unsigned()) return false;
        file.size = size.get<std::uint64_t>();
        if (!file.size) return false;
        // A previously installed directory does not depend on current archive limits or URLs.
        if (use != Use::kManifest) {
            if (file.size >= kMaxArchive) return false;
            result.bytes += file.size;
            if (result.bytes > kMaxUnpacked) return false;
        }
        if (use == Use::kSettings) continue;
        file.role = item.at("role").get<std::string>();
        file.path = item.at("path").get<std::string>();
        file.sha256 = item.at("sha256").get<std::string>();
        const auto role = expected.find(file.role);
        if (role == expected.end() || item.at("required") != true || !digest(file.sha256, use)) return false;
        if (use == Use::kInstaller && file.path != role->second) return false;
        expected.erase(role);
        result.files.push_back(std::move(file));
    }
    if (use != Use::kManifest && !read_archive(lock.at("archive"), use, result)) return false;
    result.lock = std::move(lock);
    *pack = std::move(result);
    return true;
} catch (const nlohmann::json::exception&) {
    return false;
}

}  // namespace cxxime::hant
