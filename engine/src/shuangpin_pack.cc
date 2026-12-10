// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/shuangpin_pack.h>

#include <windows.h>

#include <utility>

#include <cxxime/data_path.h>
#include <cxxime/logging.h>
#include <cxxime/pinyin_resource.h>
#include <cxxime/pinyin_scheme.h>
#include <cxxime/scheme_chars.h>
#include <cxxime/utf8_path.h>

namespace cxxime {
namespace {

std::string join_path(std::string folder, std::string_view name) {
    if (!folder.empty() && folder.back() != '\\' && folder.back() != '/') folder += '\\';
    folder += name;
    return folder;
}

// Attributes of a path (no link followed); false when missing.
bool attributes_of(const std::string& path, WIN32_FILE_ATTRIBUTE_DATA* data) {
    const std::wstring wide = utf8_to_wide_path(path);
    return !wide.empty() && GetFileAttributesExW(wide.c_str(), GetFileExInfoStandard, data) != 0;
}

// The file and its folder exist and neither is a link, junction or other reparse point.
bool plain_file(const std::string& folder, const std::string& file, WIN32_FILE_ATTRIBUTE_DATA* data,
                std::string* error) {
    WIN32_FILE_ATTRIBUTE_DATA folder_data{};
    if (!attributes_of(folder, &folder_data) || !(folder_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        *error = "scheme.err_not_package: no folder " + folder;
        return false;
    }
    if (folder_data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
        *error = "scheme.err_not_package: the folder is a link";
        return false;
    }
    if (!attributes_of(file, data) || (data->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
        *error = "scheme.err_not_package: no scheme.json";
        return false;
    }
    if (data->dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
        *error = "scheme.err_not_package: scheme.json is a link";
        return false;
    }
    return true;
}

}  // namespace

SchemeRoots default_shuangpin_roots() {
    SchemeRoots roots;
    roots.builtin = data_path("schemes\\shuangpin");
    roots.custom = user_data_path("schemes\\shuangpin");
    return roots;
}

std::string shuangpin_pack_folder(const SchemeRef& ref, const SchemeRoots& roots) {
    if (!valid_scheme_id(ref.id)) return {};
    const std::string& root = ref.custom ? roots.custom : roots.builtin;
    if (root.empty()) return {};
    return join_path(root, ref.id);
}

bool read_scheme_json(const std::string& folder, std::string* text, std::string* error) {
    text->clear();
    const std::string file = join_path(folder, "scheme.json");
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!plain_file(folder, file, &data, error)) return false;
    const std::uint64_t size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    if (size > kSchemeJsonMaxBytes) {
        *error = "scheme.err_too_big: scheme.json " + std::to_string(size) + " bytes";
        return false;
    }
    if (!read_text_file_utf8(file, text, kSchemeJsonMaxBytes)) {
        *error = "scheme.err_not_package: cannot read scheme.json";
        return false;
    }
    return true;
}

std::string shuangpin_pack_key(const SchemeRef& ref, const SchemeRoots& roots) {
    const std::string folder = shuangpin_pack_folder(ref, roots);
    if (folder.empty()) return {};
    const std::string file = join_path(folder, "scheme.json");
    WIN32_FILE_ATTRIBUTE_DATA data{};
    std::string error, text;
    if (!plain_file(folder, file, &data, &error) || !read_scheme_json(folder, &text, &error)) return {};
    const std::uint64_t size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    const std::uint64_t time =
        (static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
    return scheme_ref_string(ref) + "|" + folder + "|" + std::to_string(size) + "|" + std::to_string(time) + "|" +
           sha256_hex(text) + "|c" + std::to_string(kShuangpinCompilerVersion);
}

bool read_syllabary_file(const std::string& spellings_path, std::vector<std::string>* out) {
    out->clear();
    std::string bytes;
    if (!read_text_file_utf8(spellings_path, &bytes, 16ull << 20)) return false;
    return read_spellings_syllables(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size(), out);
}

namespace {

// One pack: read, check, compile, load. Null with a reason in *error.
std::shared_ptr<const PinyinResourceSet> load_one(const SchemeRef& ref, const SchemeRoots& roots,
                                                  const std::vector<std::string>& syllabary, SpellingOrder order,
                                                  std::string* error, const std::string& failed_request = {}) {
    const std::string folder = shuangpin_pack_folder(ref, roots);
    if (folder.empty()) {
        *error = "scheme.err_field: not a scheme id";
        return nullptr;
    }
    const std::string key = shuangpin_pack_key(ref, roots);
    std::string text;
    if (!read_scheme_json(folder, &text, error)) return nullptr;
    const SchemeOrigin origin = ref.custom ? SchemeOrigin::kImported : SchemeOrigin::kBuiltin;
    SchemeParseOptions options;
    options.origin = origin;
    options.folder_id = ref.id;
    SchemeManifest manifest;
    SchemeReport report;
    if (!parse_scheme_manifest(text, options, &manifest, &report)) {
        *error = report.summary();
        return nullptr;
    }
    if (manifest.kind != SchemeKind::kShuangpin) {
        *error = "scheme.err_field: kind is not shuangpin";
        return nullptr;
    }
    ShuangpinCompileOptions compile_options;
    compile_options.origin = origin;
    compile_options.order = order;
    ShuangpinCompiled compiled;
    if (!compile_shuangpin(manifest.shuangpin, syllabary, compile_options, &compiled, &report)) {
        *error = report.summary();
        return nullptr;
    }
    auto info = std::make_shared<ShuangpinPackInfo>();
    info->ref = ref;
    info->name = manifest.display_name(true);
    info->name_en = manifest.display_name(false);
    info->menu_name = manifest.menu_name(true);
    info->menu_name_en = manifest.menu_name(false);
    info->key = key;
    info->uses_semicolon = compiled.uses_semicolon;
    info->single_key_codes = compiled.single_key_codes;
    info->erhua_key = compiled.erhua_key;
    info->failed_request = failed_request;
    auto resources = PinyinResourceSet::create_from_bytes(scheme_ref_string(ref), PinyinSchemeKind::kShuangpin,
                                                          std::move(compiled.bytes), std::move(info));
    if (!resources) *error = "scheme.err_load_failed: the compiled table does not load";
    return resources;
}

}  // namespace

std::string scheme_load_failed_notice(bool chinese, bool aux_code) {
    if (aux_code) return chinese ? "辅助码方案读取失败" : "Aux-code scheme failed to load";
    return chinese ? "双拼方案读取失败，暂用小鹤" : "Scheme failed to load; using Xiaohe";
}

ShuangpinLoadResult load_shuangpin_pack(std::string_view configured, const SchemeRoots& roots,
                                        const std::vector<std::string>& syllabary, SpellingOrder order) {
    ShuangpinLoadResult result;
    result.requested = std::string(configured);
    SchemeRef ref;
    std::string error;
    if (parse_scheme_ref(configured, &ref)) {
        result.resources = load_one(ref, roots, syllabary, order, &error);
    } else {
        error = "scheme.err_field: not a scheme id";
    }
    if (result.resources) return result;
    result.error = error;
    CXXIME_LOG(L"ShuangpinPack: %S failed: %S", result.requested.c_str(), error.c_str());
    const SchemeRef fallback{false, kDefaultShuangpinScheme};
    if (ref.custom || ref.id != fallback.id) {
        std::string fallback_error;
        result.resources = load_one(fallback, roots, syllabary, order, &fallback_error, result.requested);
        if (!result.resources) result.error += "; default: " + fallback_error;
    }
    result.fell_back = result.resources != nullptr;
    return result;
}

}  // namespace cxxime
