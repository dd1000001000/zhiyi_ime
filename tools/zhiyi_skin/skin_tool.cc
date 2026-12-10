// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "skin_tool.h"

#include <windows.h>

#include <algorithm>
#include <cwchar>
#include <vector>

#include <json.hpp>

#include <cxxime/control_client.h>
#include <cxxime/data_path.h>
#include <cxxime/skin_draw.h>
#include <cxxime/skin_manage.h>
#include <cxxime/skin_package.h>

#include "preview.h"

namespace cxxime {
namespace skin_tool {
namespace {

using json = nlohmann::ordered_json;

constexpr const char* kUsage =
    "zhiyi-skin：知意输入法皮肤工具 / Zhiyi IME skin tool (docs/skins.md)\n"
    "\n"
    "  zhiyi-skin new <path|id> [--template basic|figure]\n"
    "      从模板新建皮肤（只写 id 时建在用户皮肤文件夹）\n"
    "      new skin from a template (a bare id: in your skins folder)\n"
    "  zhiyi-skin validate <dir|id> [--json] [--strict]\n"
    "      检查 skin.json 和图片 / check skin.json and the pictures\n"
    "  zhiyi-skin preview <dir|id> [--out <dir>] [--dpi 100,150,200] [--strict]\n"
    "      画出预览图（默认到 <dir>\\.preview，先看 sheet.png）\n"
    "      draw preview pictures (default <dir>\\.preview, look at sheet.png)\n"
    "  zhiyi-skin apply <dir|id|@light|@dark> [--strict]\n"
    "      启用皮肤（皮肤文件夹以外的先复制进去；@light / @dark 是内置的浅色 / 深色）\n"
    "      use the skin (a folder from elsewhere is copied in first; @light / @dark are the\n"
    "      built-in looks)\n"
    "  zhiyi-skin import <zip|dir|skin.json> [--id <id>] [--replace|--rename]\n"
    "      把 zip 或文件夹装进用户皮肤文件夹（重名时默认失败；--replace 旧的进回收站，\n"
    "      --rename 换一个新 id）\n"
    "      install a zip or folder into your skins folder (a taken id fails by default;\n"
    "      --replace sends the old one to the Recycle Bin, --rename picks a new id)\n"
    "  zhiyi-skin remove <id> [--reset]\n"
    "      把自己的皮肤移到回收站（正在用的要加 --reset）\n"
    "      move one of your skins to the Recycle Bin (--reset first if it is in use)\n"
    "  zhiyi-skin rename <id> <name>\n"
    "      改皮肤在设置里显示的名称 / change the name shown in Settings\n"
    "  zhiyi-skin reset [--light|--dark]\n"
    "      恢复内置浅色 / 深色（不写则保持当前浅深色） / back to a built-in look (default: keep\n"
    "      the current light or dark)\n"
    "  zhiyi-skin list [--json]   已有的皮肤 / installed skins\n"
    "  zhiyi-skin where      用户皮肤文件夹 / your skins folder\n"
    "\n"
    "退出码 / exit codes: 0 ok, 1 --strict 且有警告 / warnings with --strict, 2 error";

// The server rebuilds its settings before it answers.
constexpr int kApplyTimeoutMs = 10000;
// What "apply" copies at most: far more than a skin needs, to stop at a wrong folder.
constexpr std::size_t kMaxCopyFiles = 200;
constexpr std::uint64_t kMaxCopyBytes = 64ull * 1024 * 1024;
constexpr int kMaxCopyDepth = 8;

std::wstring widen(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                         nullptr, 0);
    if (size <= 0) return {};
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &result[0], size);
    return result;
}

std::string narrow(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                         nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string result(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &result[0], size,
                        nullptr, nullptr);
    return result;
}

// Absolute, '\' separated, without a trailing '\' (except after a drive).
std::wstring full_path(const std::wstring& path) {
    if (path.empty()) return {};
    std::wstring result(32768, L'\0');
    const DWORD length = GetFullPathNameW(path.c_str(), static_cast<DWORD>(result.size()),
                                          &result[0], nullptr);
    result.resize(length < result.size() ? length : 0);
    while (result.size() > 3 && result.back() == L'\\') result.pop_back();
    return result;
}

std::wstring file_name(const std::wstring& path) {
    return path.substr(path.find_last_of(L"\\/") + 1);
}

std::wstring parent_of(const std::wstring& path) {
    const std::size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
}

bool same_path(const std::wstring& left, const std::wstring& right) {
    return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_EQUAL;
}

DWORD attributes_of(const std::wstring& path) { return GetFileAttributesW(path.c_str()); }

bool exists(const std::wstring& path) { return attributes_of(path) != INVALID_FILE_ATTRIBUTES; }

bool is_directory(const std::wstring& path) {
    const DWORD attributes = attributes_of(path);
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

// Creates `folder` and its missing parents.
bool make_folders(const std::wstring& folder) {
    if (folder.empty()) return false;
    if (is_directory(folder)) return true;
    const std::wstring parent = parent_of(folder);
    if (parent.size() > 2 && parent.size() < folder.size()) make_folders(parent);
    CreateDirectoryW(folder.c_str(), nullptr);
    return is_directory(folder);
}

bool empty_directory(const std::wstring& folder) {
    WIN32_FIND_DATAW found = {};
    HANDLE search = FindFirstFileW((folder + L"\\*").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) return false;
    bool empty = true;
    do {
        empty = std::wcscmp(found.cFileName, L".") == 0 || std::wcscmp(found.cFileName, L"..") == 0;
    } while (empty && FindNextFileW(search, &found));
    FindClose(search);
    return empty;
}

bool read_bytes(const std::wstring& path, std::string* bytes) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size = {};
    bool ok = GetFileSizeEx(file, &size) &&
              static_cast<std::uint64_t>(size.QuadPart) <= kMaxCopyBytes;
    if (ok) {
        bytes->assign(static_cast<std::size_t>(size.QuadPart), '\0');
        DWORD read = 0;
        ok = bytes->empty() || (ReadFile(file, &(*bytes)[0], static_cast<DWORD>(bytes->size()),
                                         &read, nullptr) &&
                                read == bytes->size());
    }
    CloseHandle(file);
    return ok;
}

// Written beside the target and renamed over it: whoever reads sees the old file or the new one.
bool write_bytes(const std::wstring& path, const std::string& bytes) {
    const std::wstring temporary = path + L".tmp";
    HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written,
                              nullptr) &&
                    written == bytes.size();
    CloseHandle(file);
    for (int attempt = 0; ok && attempt < 20; ++attempt) {
        if (MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
        Sleep(50);
    }
    DeleteFileW(temporary.c_str());
    return false;
}

// The files of a skin folder as relative paths. Names that begin with '.' (previews, version
// control) are left out; links are refused.
bool list_files(const std::wstring& folder, const std::wstring& relative, int depth,
                std::vector<std::wstring>* files, std::uint64_t* bytes, std::string* error) {
    WIN32_FIND_DATAW found = {};
    HANDLE search = FindFirstFileW((folder + L"\\" + relative + L"*").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) {
        *error = "无法读取文件夹 / cannot read the folder " + narrow(folder);
        return false;
    }
    bool ok = true;
    do {
        const std::wstring name = found.cFileName;
        if (name.empty() || name[0] == L'.') continue;
        if (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
            *error = "不允许链接 / links are not allowed: " + narrow(relative + name);
            ok = false;
        } else if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth >= kMaxCopyDepth) {
                *error = "文件夹层次太深 / folders are nested too deeply";
                ok = false;
            } else {
                ok = list_files(folder, relative + name + L"\\", depth + 1, files, bytes, error);
            }
        } else {
            *bytes += (static_cast<std::uint64_t>(found.nFileSizeHigh) << 32) | found.nFileSizeLow;
            files->push_back(relative + name);
            if (files->size() > kMaxCopyFiles || *bytes > kMaxCopyBytes) {
                *error = "文件太多或太大，这不像一个皮肤文件夹（最多 200 个文件、64 MB） / too many "
                         "or too large files for a skin folder (at most 200 files, 64 MB)";
                ok = false;
            }
        }
    } while (ok && FindNextFileW(search, &found));
    FindClose(search);
    return ok;
}

// skin.json last: while the pictures arrive the old description stays.
void skin_json_last(std::vector<std::wstring>* files) {
    std::stable_partition(files->begin(), files->end(), [](const std::wstring& name) {
        return CompareStringOrdinal(name.c_str(), -1, L"skin.json", -1, TRUE) != CSTR_EQUAL;
    });
}

bool copy_files(const std::wstring& from, const std::wstring& to,
                const std::vector<std::wstring>& files, std::string* error) {
    for (const std::wstring& name : files) {
        std::string bytes;
        const std::wstring target = to + L"\\" + name;
        if (!read_bytes(from + L"\\" + name, &bytes) || !make_folders(parent_of(target)) ||
            !write_bytes(target, bytes)) {
            *error = "无法复制 / cannot copy " + narrow(name);
            return false;
        }
    }
    return true;
}

// ---- output ----

class Output {
public:
    explicit Output(const Environment& environment) : environment_(environment) {}

    void line(const std::string& text) const {
        if (environment_.out) environment_.out(text + "\n");
    }
    void problem(const std::string& text) const {
        if (environment_.err) environment_.err(text + "\n");
    }
    int fail(const std::string& text) const {
        problem("错误 / error: " + text);
        return kExitError;
    }
    void diagnostics(const std::vector<SkinDiagnostic>& list) const {
        for (const SkinDiagnostic& item : list) {
            line(std::string(item.error ? "错误 error" : "警告 warning") +
                 (item.pointer.empty() ? "" : "  " + item.pointer));
            line("  " + item.zh);
            line("  " + item.en);
        }
    }

private:
    const Environment& environment_;
};

std::size_t count(const std::vector<SkinDiagnostic>& list, bool errors) {
    return static_cast<std::size_t>(
        std::count_if(list.begin(), list.end(),
                      [errors](const SkinDiagnostic& item) { return item.error == errors; }));
}

std::string summary(std::size_t errors, std::size_t warnings) {
    return std::to_string(errors) + " 个错误、" + std::to_string(warnings) + " 个警告 / " +
           std::to_string(errors) + " error(s), " + std::to_string(warnings) + " warning(s)";
}

// ---- arguments ----

struct Arguments {
    std::string command;
    std::vector<std::string> values;  // not options
    std::string out, dpi, template_name = "basic", id;
    bool as_json = false, strict = false;
    bool replace = false, rename = false;  // import: what to do with a taken id
    bool reset_first = false;              // remove: leave the skin in use first
    bool light = false, dark = false;      // reset
};

bool parse(const std::vector<std::string>& args, Arguments* result, std::string* error) {
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        // "--name value" or "--name=value".
        const auto option = [&](const char* name, std::string* value) {
            if (arg == name) {
                if (i + 1 >= args.size()) {
                    *error = std::string(name) + " 需要一个值 / needs a value";
                } else {
                    *value = args[++i];
                }
                return true;
            }
            const std::string prefix = std::string(name) + "=";
            if (arg.compare(0, prefix.size(), prefix) != 0) return false;
            *value = arg.substr(prefix.size());
            return true;
        };
        const std::string& command = result->command;
        if (command.empty()) {
            result->command = arg;
        } else if (command == "preview" && option("--out", &result->out)) {
        } else if (command == "preview" && option("--dpi", &result->dpi)) {
        } else if (command == "new" && option("--template", &result->template_name)) {
        } else if (command == "import" && option("--id", &result->id)) {
        } else if (command == "import" && arg == "--replace") {
            result->replace = true;
        } else if (command == "import" && arg == "--rename") {
            result->rename = true;
        } else if (command == "remove" && arg == "--reset") {
            result->reset_first = true;
        } else if (command == "reset" && arg == "--light") {
            result->light = true;
        } else if (command == "reset" && arg == "--dark") {
            result->dark = true;
        } else if ((command == "validate" || command == "list") && arg == "--json") {
            result->as_json = true;
        } else if ((command == "validate" || command == "preview" || command == "apply") &&
                   arg == "--strict") {
            result->strict = true;
        } else if (arg.size() > 1 && arg[0] == '-') {
            *error = "不认识的选项 / unknown option " + arg;
        } else {
            result->values.push_back(arg);
        }
        if (!error->empty()) return false;
    }
    return true;
}

// "100,150,200" (percent of 96 DPI).
bool parse_scales(const std::string& text, std::vector<int>* result) {
    if (text.empty()) {
        *result = {100, 150, 200};
        return true;
    }
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find(',', start);
        if (end == std::string::npos) end = text.size();
        const std::string part = text.substr(start, end - start);
        if (part.size() < 2 || part.size() > 3 ||
            part.find_first_not_of("0123456789") != std::string::npos) {
            return false;
        }
        const int value = std::stoi(part);
        if (value < 75 || value > 400) return false;
        if (std::find(result->begin(), result->end(), value) == result->end()) {
            result->push_back(value);
        }
        start = end + 1;
    }
    return !result->empty() && result->size() <= 6;
}

// A folder with a skin.json, else the id of an installed skin, else the path as given.
std::wstring skin_folder_of(const std::string& value) {
    const std::wstring as_path = full_path(widen(value));
    if (!as_path.empty() && exists(as_path + L"\\skin.json")) return as_path;
    const std::string installed = find_skin_folder(default_skin_roots(), value);
    return installed.empty() ? as_path : full_path(widen(installed));
}

// ---- commands ----

int run_new(const Arguments& args, const Output& output) {
    const std::string& value = args.values[0];
    if (args.template_name != "basic" && args.template_name != "figure") {
        return output.fail("模板只有 basic 和 figure / the templates are basic and figure");
    }
    // A bare id goes into the user's skins folder; anything that looks like a path stays one.
    const bool bare = value.find_first_of("\\/:") == std::string::npos && valid_skin_id(value);
    const std::wstring target =
        full_path(widen(bare ? default_skin_roots().user + value : value));
    const std::string id = narrow(file_name(target));
    if (target.empty() || !valid_skin_id(id)) {
        return output.fail(
            "皮肤文件夹名只能用小写字母、数字和 . _ -（以字母或数字开头） / a skin folder name "
            "may only use a-z, 0-9 and . _ - (starting with a letter or digit): " + id);
    }
    if (exists(target) && !(is_directory(target) && empty_directory(target))) {
        return output.fail("目标已经存在且不是空文件夹 / the target exists and is not an empty "
                           "folder: " + narrow(target));
    }
    const std::wstring source =
        full_path(widen(data_dir() + "skins\\templates\\" + args.template_name));
    if (!exists(source + L"\\skin.json")) {
        return output.fail("找不到模板 / the template is missing: " + narrow(source));
    }
    std::vector<std::wstring> files;
    std::uint64_t bytes = 0;
    std::string error;
    if (!list_files(source, L"", 0, &files, &bytes, &error)) return output.fail(error);
    skin_json_last(&files);
    if (!make_folders(target) || !copy_files(source, target, files, &error)) {
        return output.fail(error.empty() ? "无法创建 / cannot create " + narrow(target) : error);
    }
    // The skin is called after its folder until its author names it.
    std::string document;
    const std::string placeholder = "\"name\": \"My skin\"";
    if (read_bytes(target + L"\\skin.json", &document)) {
        const std::size_t at = document.find(placeholder);
        if (at != std::string::npos) {
            document.replace(at, placeholder.size(),
                             "\"name\": \"" + id.substr(0, kSkinMaxNameChars) + "\"");
            write_bytes(target + L"\\skin.json", document);
        }
    }
    output.line("已创建 / created " + narrow(target));
    output.line("接下来 / next: 改 skin.json -> zhiyi-skin validate -> preview -> apply "
                "(AGENTS.md)");
    return kExitOk;
}

// load_skin_folder, and every image decoded (a damaged file is refused by the decoder's own checks,
// see decode() in ui/skin): the parser reads only their headers.
SkinLoadResult load_checked(const std::string& folder) {
    SkinLoadOptions options;
    options.verify_images = true;  // damage is reported at the picture's own pointer
    SkinLoadResult result = load_skin_folder(folder, options);
    if (!result.ok()) return result;
    const std::vector<std::string> failed = undecodable_skin_images(*result.package);
    for (const std::string& path : failed) {
        result.diagnostics.push_back({true, "", "图片解不开（文件损坏？）：" + path,
                                      "an image cannot be decoded (a damaged file?): " + path});
    }
    if (!failed.empty()) result.package.reset();
    return result;
}

int run_validate(const Arguments& args, const Output& output) {
    const std::wstring folder = skin_folder_of(args.values[0]);
    const SkinLoadResult result = load_checked(narrow(folder));
    const std::size_t errors = count(result.diagnostics, true);
    const std::size_t warnings = count(result.diagnostics, false);
    const int code = !result.ok()                  ? kExitError
                     : args.strict && warnings > 0 ? kExitWarnings
                                                   : kExitOk;
    if (args.as_json) {
        json document;
        document["ok"] = result.ok();
        document["folder"] = narrow(folder);
        document["id"] = narrow(file_name(folder));
        document["errors"] = json::array();
        document["warnings"] = json::array();
        for (const SkinDiagnostic& item : result.diagnostics) {
            document[item.error ? "errors" : "warnings"].push_back(
                {{"pointer", item.pointer}, {"zh", item.zh}, {"en", item.en}});
        }
        output.line(document.dump(2, ' ', false, json::error_handler_t::replace));
        return code;
    }
    output.diagnostics(result.diagnostics);
    output.line(std::string(result.ok() ? "可用 / valid: " : "不可用 / not valid: ") +
                narrow(folder));
    output.line(summary(errors, warnings));
    return code;
}

int run_preview(const Arguments& args, const Output& output) {
    const std::wstring folder = skin_folder_of(args.values[0]);
    PreviewRequest request;
    if (!parse_scales(args.dpi, &request.percent)) {
        return output.fail("--dpi 是用逗号分开的缩放百分比（75-400） / --dpi takes scales in "
                           "percent (75-400), comma separated: 100,150,200");
    }
    request.skin = load_checked(narrow(folder));
    output.diagnostics(request.skin.diagnostics);
    if (!request.skin.ok()) {
        return output.fail("皮肤有错误，没有画预览 / the skin has errors, nothing was drawn");
    }
    request.folder = args.out.empty() ? folder + L"\\.preview" : full_path(widen(args.out));
    PreviewReport report;
    if (!write_preview(request, &report)) return output.fail(report.error);
    output.diagnostics(report.notes);
    output.line("预览已写到 / preview written to " + narrow(request.folder));
    output.line("  " + narrow(request.folder) + "\\sheet.png  (全部状态 / all states)");
    output.line("  " + narrow(request.folder) + "\\layout.json");
    const std::size_t warnings = count(request.skin.diagnostics, false) + report.notes.size();
    return args.strict && warnings > 0 ? kExitWarnings : kExitOk;
}

// Whether `folder` is a skin directly in the user's or the package's skins folder.
bool installed(const std::wstring& folder) {
    const SkinRoots roots = default_skin_roots();
    for (const std::string& root : {roots.user, roots.builtin}) {
        if (!root.empty() && same_path(parent_of(folder), full_path(widen(root)))) return true;
    }
    return false;
}

// Copies a skin from elsewhere to <user skins>\<id>. Files of an earlier copy that differ are
// saved to <user skins>\.<id>.previous (then .previous-2, -3 ...) first; nothing is deleted or
// written over twice.
bool copy_into_skins(const std::wstring& source, const std::string& id, const Output& output,
                     std::string* error) {
    const std::wstring root = full_path(widen(default_skin_roots().user));
    if (root.empty()) {
        *error = "找不到用户皮肤文件夹 / there is no user skins folder";
        return false;
    }
    const std::wstring target = root + L"\\" + widen(id);
    const std::wstring inside = source + L"\\";
    if (target.size() > inside.size() && same_path(target.substr(0, inside.size()), inside)) {
        *error = "这个文件夹包含了用户皮肤文件夹 / the folder contains your skins folder";
        return false;
    }
    std::vector<std::wstring> files;
    std::uint64_t bytes = 0;
    if (!list_files(source, L"", 0, &files, &bytes, error)) return false;
    skin_json_last(&files);
    if (exists(target) && (!is_directory(target) ||
                           (attributes_of(target) & FILE_ATTRIBUTE_REPARSE_POINT))) {
        *error = "目标不是普通文件夹 / the target is not a plain folder: " + narrow(target);
        return false;
    }

    std::vector<std::wstring> changed, replaced;
    for (const std::wstring& name : files) {
        std::string from, to;
        const bool had = exists(target + L"\\" + name);
        if (had && read_bytes(source + L"\\" + name, &from) &&
            read_bytes(target + L"\\" + name, &to) && from == to) {
            continue;
        }
        changed.push_back(name);
        if (had) replaced.push_back(name);
    }
    if (changed.empty()) return true;
    if (!replaced.empty()) {
        const std::wstring first = root + L"\\." + widen(id) + L".previous";
        std::wstring backup = first;
        for (int number = 2; exists(backup); ++number) {
            backup = first + L"-" + std::to_wstring(number);
        }
        if (!make_folders(backup) || !copy_files(target, backup, replaced, error)) {
            if (error->empty()) *error = "无法备份 / cannot back up to " + narrow(backup);
            return false;
        }
        output.line("原来的文件保存在 / the files replaced are kept in " + narrow(backup));
    }
    if (!make_folders(target) || !copy_files(source, target, changed, error)) {
        if (error->empty()) *error = "无法创建 / cannot create " + narrow(target);
        return false;
    }
    output.line("已复制到 / copied to " + narrow(target));
    return true;
}

// The "skin" and "theme" of the user's settings, only read.
SkinSelection current_selection() {
    SkinSelection selection;
    selection.theme = "moon_light";
    std::string text;
    if (!read_bytes(widen(user_data_path("default.json")), &text)) return selection;
    const json document = json::parse(text, nullptr, false);
    if (!document.is_object()) return selection;
    if (document.contains("skin") && document["skin"].is_string()) {
        selection.skin = document["skin"].get<std::string>();
    }
    if (document.contains("theme") && document["theme"].is_string()) {
        selection.theme = document["theme"].get<std::string>();
    }
    return selection;
}

// The patch of a choice, as this file's JSON type (ordered, like everything it prints).
json patch_of(const SkinSelection& selection) {
    return json::parse(skin_selection_patch(selection).dump());
}

// Patches the running server's settings; false with a message when it cannot.
bool patch_settings(const json& patch, const Environment& environment, const Output& output) {
    unsigned long error_code = 0;
    if (patch_user_config(patch.dump(), nullptr, &error_code, 1500, environment.pipe_name,
                          kApplyTimeoutMs)) {
        return true;
    }
    output.fail("知意输入法没有接受设置（错误 " + std::to_string(error_code) +
                "）：它没在运行时，先切换到知意输入法再试 / Zhiyi IME did not take the setting "
                "(error " + std::to_string(error_code) +
                "): if it is not running, switch to it and try again");
    return false;
}

int run_apply(const Arguments& args, const Environment& environment, const Output& output) {
    const std::string& value = args.values[0];
    if (value == kSkinLightId || value == kSkinDarkId) {
        const SkinEntry entry = builtin_skin_entry(value == kSkinDarkId);
        if (!patch_settings(patch_of(select_skin_entry(entry, current_selection())),
                            environment, output)) {
            return kExitError;
        }
        output.line("已启用内置外观 / the built-in look is in use: " + value);
        return kExitOk;
    }
    const std::wstring folder = skin_folder_of(value);
    const SkinLoadResult result = load_checked(narrow(folder));
    output.diagnostics(result.diagnostics);
    if (!result.ok()) {
        return output.fail("皮肤有错误，没有启用 / the skin has errors and was not applied: " +
                           narrow(folder));
    }
    const std::string id = result.package->id;
    if (!installed(folder)) {
        std::string error;
        if (!copy_into_skins(folder, id, output, &error)) return output.fail(error);
    } else if (!same_path(full_path(widen(find_skin_folder(default_skin_roots(), id))), folder)) {
        return output.fail("同名的用户皮肤会盖过它 / a skin of yours with the same id hides it: " +
                           id);
    }
    // The skin's own base theme goes with it, so that what follows the input box's mode (the voice
    // overlay) matches.
    const SkinEntry entry = skin_entry(default_skin_roots(), id);
    if (!patch_settings(patch_of(select_skin_entry(entry, current_selection())),
                        environment, output)) {
        return kExitError;
    }

    // What the server made of it.
    SkinStatus status;
    if (!read_skin_status(local_data_path(kSkinStatusName), &status) || status.id != id) {
        return output.fail("设置已保存，但没有读到它的 skin_status.json（运行中的版本支持皮肤吗？） / "
                           "saved, but there is no skin_status.json for it (does the running "
                           "version have skins?)");
    }
    output.diagnostics(status.errors);
    output.diagnostics(status.warnings);
    if (status.images_disabled) {
        output.line("图片已停用：上次启动没能画出来 / images are off: the last start did not "
                    "finish drawing them");
    }
    if (!status.ok) {
        return output.fail(std::string("输入法没能读取这个皮肤 / the input method could not load "
                                       "the skin") +
                           (status.using_last_good ? "（仍用之前读到的版本 / the version loaded "
                                                     "before stays in use）"
                                                   : ""));
    }
    output.line("已启用皮肤 / the skin is in use: " + id);
    output.line(summary(status.errors.size(), status.warnings.size()));
    return args.strict && !status.warnings.empty() ? kExitWarnings : kExitOk;
}

int run_reset(const Arguments& args, const Environment& environment, const Output& output) {
    if (args.light && args.dark) {
        return output.fail("--light 和 --dark 只能用一个 / use only one of --light and --dark");
    }
    json patch;
    if (args.light || args.dark) {
        patch = patch_of(select_skin_entry(builtin_skin_entry(args.dark), current_selection()));
    } else {
        patch["skin"] = "";  // the theme stays as it is
    }
    if (!patch_settings(patch, environment, output)) return kExitError;
    output.line("已恢复内置外观 / back to the built-in look");
    return kExitOk;
}

SkinImportOptions import_options(const Environment& environment) {
    SkinImportOptions options;
    options.recycle = environment.recycle;
    options.load.verify_images = true;  // (the default of the import) a cut-off picture is not installed
    return options;
}

int run_import(const Arguments& args, const Environment& environment, const Output& output) {
    if (args.replace && args.rename) {
        return output.fail("--replace 和 --rename 只能用一个 / use only one of --replace and --rename");
    }
    SkinImportOptions options = import_options(environment);
    options.id = args.id;
    options.collision = args.replace  ? SkinCollision::kReplace
                        : args.rename ? SkinCollision::kRename
                                      : SkinCollision::kFail;
    const SkinImportResult result =
        import_skin(default_skin_roots(), args.values[0], options);
    output.diagnostics(result.diagnostics);
    if (!result.ok) {
        if (result.id_taken) {
            output.problem("可以换一个 id：--id " + result.suggested_id +
                           "，或用 --replace / --rename / use another id: --id " +
                           result.suggested_id + ", or --replace / --rename");
        }
        return output.fail(result.error_zh + " / " + result.error_en);
    }
    output.line((result.replaced ? "已替换 / replaced: " : "已导入 / imported: ") + result.id +
                "  " + result.folder);
    if (result.ignored_files > 0) {
        output.line("有 " + std::to_string(result.ignored_files) +
                    " 个文件不属于皮肤，没有复制 / " + std::to_string(result.ignored_files) +
                    " file(s) that are not part of a skin were not copied");
    }
    output.line("下一步 / next: zhiyi-skin apply " + result.id);
    return kExitOk;
}

int run_remove(const Arguments& args, const Environment& environment, const Output& output) {
    const std::string& id = args.values[0];
    const SkinSelection current = current_selection();
    if (current.skin == id && !id.empty()) {
        if (!args.reset_first) {
            return output.fail("这个皮肤正在使用；加 --reset 先恢复内置外观 / the skin is in use; "
                               "add --reset to go back to the built-in look first");
        }
        json patch;
        patch["skin"] = "";
        if (!patch_settings(patch, environment, output)) return kExitError;
    }
    const SkinRemoveResult result =
        remove_user_skin(default_skin_roots(), id, environment.recycle);
    if (!result.ok) return output.fail(result.error_zh + " / " + result.error_en);
    output.line("已移到回收站 / moved to the Recycle Bin: " + id);
    return kExitOk;
}

int run_rename(const Arguments& args, const Output& output) {
    const SkinRenameResult result =
        rename_user_skin(default_skin_roots(), args.values[0], args.values[1]);
    if (!result.ok) return output.fail(result.error_zh + " / " + result.error_en);
    output.line("已改名 / renamed: " + args.values[0]);
    return kExitOk;
}

const char* origin_name(SkinOrigin origin) {
    return origin == SkinOrigin::kUser       ? "user"
           : origin == SkinOrigin::kPackaged ? "built-in"
                                             : "look";
}

int run_list(const Arguments& args, const Output& output) {
    const SkinRoots roots = default_skin_roots();
    const SkinSelection current = current_selection();
    const std::string in_use = skin_entry_id(current);
    const std::vector<SkinEntry> entries = list_skins(roots);
    if (args.as_json) {
        json document = json::array();
        for (const SkinEntry& entry : entries) {
            document.push_back({{"id", entry.id},
                                {"name", entry.name},
                                {"name_en", entry.name_en},
                                {"origin", origin_name(entry.origin)},
                                {"ok", entry.ok},
                                {"base", entry.base},
                                {"warnings", entry.warnings},
                                {"in_use", entry.id == in_use}});
        }
        output.line(document.dump(2, ' ', false, json::error_handler_t::replace));
        return kExitOk;
    }
    bool found = false;
    for (const SkinEntry& entry : entries) {
        std::string line = (entry.id == in_use ? "* " : "  ") + entry.id + "  ";
        line += entry.origin == SkinOrigin::kUser       ? "[用户 user]  "
                : entry.origin == SkinOrigin::kPackaged ? "[自带 built-in]  "
                                                        : "[内置外观 look]  ";
        if (entry.ok) {
            line += entry.name;
        } else {
            line += "(" + entry.problem_zh + " / " + entry.problem_en + ")";
        }
        output.line(line);
        found = found || entry.id == in_use;
    }
    if (!found) output.line("* " + in_use + "  (找不到 / missing)");
    return kExitOk;
}

}  // namespace

int run(const std::vector<std::string>& args, const Environment& environment) {
    const Output output(environment);
    try {
        Arguments parsed;
        std::string error;
        if (!parse(args, &parsed, &error)) return output.fail(error);
        const std::string& command = parsed.command;
        if (command.empty() || command == "help" || command == "--help" || command == "-h" ||
            command == "/?") {
            output.line(kUsage);
            return command.empty() ? kExitError : kExitOk;
        }
        const bool takes_value = command == "new" || command == "validate" ||
                                 command == "preview" || command == "apply" ||
                                 command == "import" || command == "remove";
        const bool takes_two = command == "rename";
        if (!takes_value && !takes_two && command != "reset" && command != "list" &&
            command != "where") {
            output.problem(kUsage);
            return output.fail("不认识的命令 / unknown command " + command);
        }
        const std::size_t wanted = takes_two ? 2u : takes_value ? 1u : 0u;
        if (parsed.values.size() != wanted ||
            std::any_of(parsed.values.begin(), parsed.values.end(),
                        [](const std::string& value) { return value.empty(); })) {
            output.problem(kUsage);
            return output.fail(takes_two ? "需要皮肤 id 和新名称 / a skin id and the new name are needed"
                               : takes_value
                                   ? "需要一个文件夹、zip 或皮肤 id / a folder, a zip or a skin id is needed"
                                   : "这个命令没有参数 / this command takes no argument");
        }
        if (command == "new") return run_new(parsed, output);
        if (command == "validate") return run_validate(parsed, output);
        if (command == "preview") return run_preview(parsed, output);
        if (command == "apply") return run_apply(parsed, environment, output);
        if (command == "import") return run_import(parsed, environment, output);
        if (command == "remove") return run_remove(parsed, environment, output);
        if (command == "rename") return run_rename(parsed, output);
        if (command == "reset") return run_reset(parsed, environment, output);
        if (command == "list") return run_list(parsed, output);
        output.line(default_skin_roots().user);
        return kExitOk;
    } catch (const std::exception& e) {
        return output.fail(e.what());
    }
}

}  // namespace skin_tool
}  // namespace cxxime
