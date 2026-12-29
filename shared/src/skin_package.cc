// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/skin_package.h>

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>

#include <json.hpp>

#include <cxxime/data_path.h>

namespace cxxime {
namespace {

using json = nlohmann::json;

constexpr std::size_t kMaxDiagnostics = 100;
constexpr int kMaxJsonDepth = 32;
constexpr std::size_t kMaxPathChars = 200;

std::wstring to_wide(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                         nullptr, 0);
    if (size <= 0) return {};
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &result[0], size);
    return result;
}

std::string to_utf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                         nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string result(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &result[0], size,
                        nullptr, nullptr);
    return result;
}

std::size_t code_points(const std::string& text) {
    std::size_t count = 0;
    for (const char c : text) count += (static_cast<unsigned char>(c) & 0xC0) != 0x80 ? 1 : 0;
    return count;
}

std::string escape_pointer(const std::string& key) {
    std::string result;
    for (const char c : key) {
        if (c == '~') {
            result += "~0";
        } else if (c == '/') {
            result += "~1";
        } else {
            result += c;
        }
    }
    return result;
}

// ---- diagnostics ----

class Diagnostics {
public:
    void error(const std::string& pointer, const std::string& zh, const std::string& en) {
        failed_ = true;
        add(true, pointer, zh, en);
    }
    void warning(const std::string& pointer, const std::string& zh, const std::string& en) {
        add(false, pointer, zh, en);
    }
    bool failed() const { return failed_; }
    std::vector<SkinDiagnostic> take() { return std::move(items_); }

private:
    // The same fragment is checked for each appearance and layout: one line per problem.
    void add(bool error, const std::string& pointer, const std::string& zh, const std::string& en) {
        if (!seen_.insert((error ? "E" : "W") + pointer + "\n" + en).second) return;
        if (items_.size() >= kMaxDiagnostics) return;
        items_.push_back({error, pointer, zh, en});
    }

    bool failed_ = false;
    std::set<std::string> seen_;
    std::vector<SkinDiagnostic> items_;
};

// ---- files ----

bool is_reparse_point(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

bool is_directory(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

bool is_file(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

enum class OpenResult { kOk, kMissing, kLink, kUnreadable };

// A file on disk, or one whose bytes are in memory.
class File {
public:
    File() = default;
    ~File() {
        if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
    }
    File(const File&) = delete;
    File& operator=(const File&) = delete;

    // A plain file only: never follows a link.
    OpenResult open(const std::wstring& path) {
        handle_ = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
                              nullptr);
        if (handle_ == INVALID_HANDLE_VALUE) {
            const DWORD error = GetLastError();
            return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND
                       ? OpenResult::kMissing
                       : OpenResult::kUnreadable;
        }
        BY_HANDLE_FILE_INFORMATION information = {};
        if (GetFileType(handle_) != FILE_TYPE_DISK ||
            !GetFileInformationByHandle(handle_, &information)) {
            return OpenResult::kUnreadable;
        }
        if (information.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) return OpenResult::kLink;
        if (information.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return OpenResult::kUnreadable;
        size_ = (static_cast<std::uint64_t>(information.nFileSizeHigh) << 32) |
                information.nFileSizeLow;
        write_time_ =
            (static_cast<std::uint64_t>(information.ftLastWriteTime.dwHighDateTime) << 32) |
            information.ftLastWriteTime.dwLowDateTime;
        return OpenResult::kOk;
    }

    OpenResult open(const SkinFileReader& read, const std::string& path) {
        auto bytes = std::make_shared<std::string>();
        if (!read(path, bytes.get())) return OpenResult::kMissing;
        size_ = bytes->size();
        bytes_ = std::move(bytes);
        return OpenResult::kOk;
    }

    bool read_at(std::uint64_t offset, void* buffer, DWORD count) const {
        if (bytes_) {
            if (offset > size_ || count > size_ - offset) return false;
            std::copy_n(bytes_->data() + offset, count, static_cast<char*>(buffer));
            return true;
        }
        LARGE_INTEGER position = {};
        position.QuadPart = static_cast<LONGLONG>(offset);
        DWORD read = 0;
        return SetFilePointerEx(handle_, position, nullptr, FILE_BEGIN) &&
               ReadFile(handle_, buffer, count, &read, nullptr) && read == count;
    }

    std::uint64_t size() const { return size_; }
    std::uint64_t write_time() const { return write_time_; }
    const std::shared_ptr<const std::string>& bytes() const { return bytes_; }  // null: on disk

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    std::shared_ptr<const std::string> bytes_;
    std::uint64_t size_ = 0;
    std::uint64_t write_time_ = 0;
};

// ---- image headers (no decoding) ----

std::uint32_t big_endian32(const unsigned char* p) {
    return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) | p[3];
}

enum class ImageProblem { kNone, kNotImage, kBroken, kJpegKind, kJpegColor };

struct ImageHeader {
    std::uint32_t width = 0, height = 0;  // as stored
    bool jpeg = false;
    int orientation = 1;  // EXIF, 1..8
};

// The Orientation tag (0x0112) of IFD0 in TIFF-structured EXIF data; 1 when there is none or it
// cannot be read.
int exif_orientation(const unsigned char* tiff, std::size_t size) {
    if (size < 8) return 1;
    const bool little = tiff[0] == 'I' && tiff[1] == 'I';
    if (!little && !(tiff[0] == 'M' && tiff[1] == 'M')) return 1;
    const auto u16 = [&](std::size_t at) -> std::uint32_t {
        return little ? tiff[at] | (tiff[at + 1] << 8) : (tiff[at] << 8) | tiff[at + 1];
    };
    const auto u32 = [&](std::size_t at) -> std::uint32_t {
        return little ? u16(at) | (u16(at + 2) << 16) : (u16(at) << 16) | u16(at + 2);
    };
    if (u16(2) != 42) return 1;
    const std::uint32_t ifd = u32(4);
    if (ifd < 8 || ifd > size - 2) return 1;
    const std::uint32_t entries = u16(ifd);
    for (std::uint32_t i = 0; i < entries; ++i) {
        const std::size_t entry = ifd + 2 + static_cast<std::size_t>(i) * 12;
        if (entry + 12 > size) break;
        if (u16(entry) != 0x0112) continue;
        // SHORT, at least one value, in the entry itself.
        if (u16(entry + 2) != 3 || u32(entry + 4) < 1) return 1;
        const std::uint32_t value = u16(entry + 8);
        return value >= 1 && value <= 8 ? static_cast<int>(value) : 1;
    }
    return 1;
}

ImageProblem read_jpeg_header(const File& file, ImageHeader* header) {
    std::uint64_t position = 2;  // after SOI
    for (int segments = 0; segments < 4096; ++segments) {
        unsigned char byte = 0;
        if (!file.read_at(position, &byte, 1) || byte != 0xFF) return ImageProblem::kBroken;
        int fill = 0;
        do {  // 0xFF fill bytes
            if (++fill > 64 || !file.read_at(++position, &byte, 1)) return ImageProblem::kBroken;
        } while (byte == 0xFF);
        const unsigned char marker = byte;
        ++position;
        if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) continue;
        if (marker == 0xD8 || marker == 0xD9 || marker == 0xDA || marker == 0x00) {
            return ImageProblem::kBroken;  // image data before a frame header
        }
        unsigned char length_bytes[2] = {};
        if (!file.read_at(position, length_bytes, 2)) return ImageProblem::kBroken;
        const std::uint32_t length = (length_bytes[0] << 8) | length_bytes[1];
        if (length < 2) return ImageProblem::kBroken;
        if (marker == 0xE1 && header->orientation == 1 && length >= 2 + 6 + 8) {
            // APP1: "Exif\0\0", then TIFF data (only its first IFD is needed).
            std::vector<unsigned char> app1(length - 2);
            if (file.read_at(position + 2, app1.data(), static_cast<DWORD>(app1.size())) &&
                std::memcmp(app1.data(), "Exif\0\0", 6) == 0) {
                header->orientation = exif_orientation(app1.data() + 6, app1.size() - 6);
            }
        }
        const bool frame = marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 &&
                           marker != 0xCC;
        if (frame) {
            // Baseline, extended sequential and progressive Huffman only.
            if (marker != 0xC0 && marker != 0xC1 && marker != 0xC2) return ImageProblem::kJpegKind;
            unsigned char frame_header[6] = {};
            if (length < 8 || !file.read_at(position + 2, frame_header, 6)) {
                return ImageProblem::kBroken;
            }
            if (frame_header[0] != 8) return ImageProblem::kJpegKind;
            header->height = (frame_header[1] << 8) | frame_header[2];
            header->width = (frame_header[3] << 8) | frame_header[4];
            if (frame_header[5] != 3) return ImageProblem::kJpegColor;
            return header->width && header->height ? ImageProblem::kNone : ImageProblem::kBroken;
        }
        position += length;
    }
    return ImageProblem::kBroken;
}

ImageProblem read_image_header(const File& file, ImageHeader* header) {
    static const unsigned char kPng[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    unsigned char start[3] = {};
    if (!file.read_at(0, start, 3)) return ImageProblem::kNotImage;
    if (start[0] == 0xFF && start[1] == 0xD8 && start[2] == 0xFF) {
        header->jpeg = true;
        return read_jpeg_header(file, header);
    }
    unsigned char png[33] = {};  // signature, IHDR length, type, 13 bytes, CRC
    if (!file.read_at(0, png, sizeof(png)) || std::memcmp(png, kPng, 8) != 0) {
        return ImageProblem::kNotImage;
    }
    if (big_endian32(png + 8) != 13 || std::memcmp(png + 12, "IHDR", 4) != 0) {
        return ImageProblem::kBroken;
    }
    header->width = big_endian32(png + 16);
    header->height = big_endian32(png + 20);
    if (!header->width || !header->height) return ImageProblem::kBroken;
    // An eXIf chunk (before the pixel data) may turn the picture; the rest is not read here.
    std::uint64_t position = sizeof(png);
    for (int chunks = 0; chunks < 256 && position + 8 <= file.size(); ++chunks) {
        unsigned char chunk[8] = {};
        if (!file.read_at(position, chunk, 8)) break;
        const std::uint32_t length = big_endian32(chunk);
        if (std::memcmp(chunk + 4, "IDAT", 4) == 0 || std::memcmp(chunk + 4, "IEND", 4) == 0 ||
            length > file.size() - position) {
            break;
        }
        if (std::memcmp(chunk + 4, "eXIf", 4) == 0 && length >= 8 && length <= 65536) {
            std::vector<unsigned char> tiff(length);
            if (file.read_at(position + 8, tiff.data(), length)) {
                header->orientation = exif_orientation(tiff.data(), tiff.size());
            }
            break;
        }
        position += 12ull + length;
    }
    return ImageProblem::kNone;
}

// ---- paths inside the package ----

bool device_name(const std::string& component) {
    std::string stem = component.substr(0, component.find('.'));
    for (char& c : stem) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL") return true;
    return stem.size() == 4 && (stem.compare(0, 3, "COM") == 0 || stem.compare(0, 3, "LPT") == 0) &&
           stem[3] >= '0' && stem[3] <= '9';
}

std::string lower_case(std::string text) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

// Relative, '/' separated, [A-Za-z0-9._@/-], no "..", no drive, no ':', .png/.jpg/.jpeg.
bool safe_image_path(const std::string& path) {
    if (path.empty() || path.size() > kMaxPathChars || path.front() == '/' || path.back() == '/' ||
        path.find("..") != std::string::npos) {
        return false;
    }
    for (const char c : path) {
        const bool allowed = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                             (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '@' ||
                             c == '/' || c == '-';
        if (!allowed) return false;
    }
    std::size_t start = 0;
    while (start <= path.size()) {
        std::size_t end = path.find('/', start);
        if (end == std::string::npos) end = path.size();
        const std::string component = path.substr(start, end - start);
        if (component.empty() || component.back() == '.' || device_name(component)) return false;
        start = end + 1;
    }
    const std::string lower = lower_case(path);
    const std::size_t dot = lower.rfind('.');
    const std::string extension = dot == std::string::npos ? "" : lower.substr(dot);
    return extension == ".png" || extension == ".jpg" || extension == ".jpeg";
}

// ---- merging (objects deep-merge, scalars and arrays replace, null removes) ----

// Where each merged value came from: merged JSON pointer -> pointer into skin.json.
using Origins = std::map<std::string, std::string>;
using Resolve = std::function<std::string(const std::string&)>;

std::string origin_of(const Origins& origins, const std::string& path, const std::string& root) {
    std::string prefix = path;
    while (true) {
        const auto found = origins.find(prefix);
        if (found != origins.end()) return found->second + path.substr(prefix.size());
        const std::size_t slash = prefix.rfind('/');
        if (slash == std::string::npos) return root + path;
        prefix.resize(slash);
    }
}

void erase_origins(Origins& origins, const std::string& path) {
    origins.erase(path);
    const std::string below = path + "/";
    for (auto it = origins.lower_bound(below);
         it != origins.end() && it->first.compare(0, below.size(), below) == 0;) {
        it = origins.erase(it);
    }
}

void merge_into(json& target, const json& source, const std::string& path,
                const std::string& source_path, const Resolve& resolve, Origins& origins) {
    for (const auto& [key, value] : source.items()) {
        const std::string at = path + "/" + escape_pointer(key);
        const std::string from = source_path + "/" + escape_pointer(key);
        const bool for_later = at.compare(0, 9, "/layouts/") == 0;
        if (value.is_null() && !for_later) {
            target.erase(key);
            erase_origins(origins, at);
        } else if (value.is_object()) {
            if (!target.contains(key) || !target[key].is_object()) {
                target[key] = json::object();
                erase_origins(origins, at);
                origins[at] = resolve(from);
            }
            merge_into(target[key], value, at, from, resolve, origins);
        } else {
            target[key] = value;
            erase_origins(origins, at);
            origins[at] = resolve(from);
        }
    }
}

// ---- values ----

int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

struct ColorField {
    const char* key;
    std::optional<SkinColor> SkinColors::*member;
};

const ColorField kColorFields[] = {
    {"background", &SkinColors::background},
    {"border", &SkinColors::border},
    {"text", &SkinColors::text},
    {"label", &SkinColors::label},
    {"comment", &SkinColors::comment},
    {"preedit_text", &SkinColors::preedit_text},
    {"preedit_separator", &SkinColors::preedit_separator},
    {"preedit_caret", &SkinColors::preedit_caret},
    {"preedit_active_background", &SkinColors::preedit_active_background},
    {"preedit_active_border", &SkinColors::preedit_active_border},
    {"highlight_background", &SkinColors::highlight_background},
    {"highlight_text", &SkinColors::highlight_text},
    {"highlight_label", &SkinColors::highlight_label},
    {"highlight_comment", &SkinColors::highlight_comment},
    {"hover_background", &SkinColors::hover_background},
    {"divider", &SkinColors::divider},
    {"page_arrow", &SkinColors::page_arrow},
    {"placeholder_text", &SkinColors::placeholder_text},
    {"recommend_start", &SkinColors::recommend_start},
    {"recommend_end", &SkinColors::recommend_end},
};

struct GeometryField {
    const char* key;
    std::optional<int> SkinGeometry::*member;
    int maximum;
};

const GeometryField kGeometryFields[] = {
    {"corner_radius", &SkinGeometry::corner_radius, 32},
    {"border_width", &SkinGeometry::border_width, 4},
    {"preedit_gap", &SkinGeometry::preedit_gap, 40},
    {"candidate_gap", &SkinGeometry::candidate_gap, 60},
    {"row_gap", &SkinGeometry::row_gap, 60},
    {"label_gap", &SkinGeometry::label_gap, 60},
    {"highlight_corner_radius", &SkinGeometry::highlight_corner_radius, 16},
    {"min_width", &SkinGeometry::min_width, 2000},
    {"max_width", &SkinGeometry::max_width, 4000},
};

const std::pair<const char*, SkinPoint> kPoints[] = {
    {"top-left", SkinPoint::kTopLeft},       {"top", SkinPoint::kTop},
    {"top-right", SkinPoint::kTopRight},     {"left", SkinPoint::kLeft},
    {"center", SkinPoint::kCenter},          {"right", SkinPoint::kRight},
    {"bottom-left", SkinPoint::kBottomLeft}, {"bottom", SkinPoint::kBottom},
    {"bottom-right", SkinPoint::kBottomRight},
};

// The default pivot, on the outer side of the anchor: above a top anchor, below a bottom one,
// beside a left or right one.
SkinPoint outer_pivot(SkinPoint anchor) {
    switch (anchor) {
    case SkinPoint::kTopLeft: return SkinPoint::kBottomLeft;
    case SkinPoint::kTop: return SkinPoint::kBottom;
    case SkinPoint::kTopRight: return SkinPoint::kBottomRight;
    case SkinPoint::kLeft: return SkinPoint::kRight;
    case SkinPoint::kRight: return SkinPoint::kLeft;
    case SkinPoint::kBottomLeft: return SkinPoint::kTopLeft;
    case SkinPoint::kBottom: return SkinPoint::kTop;
    case SkinPoint::kBottomRight: return SkinPoint::kTopRight;
    case SkinPoint::kCenter: break;
    }
    return SkinPoint::kCenter;
}

// The colors that paint text or a background: a fully transparent one of these is never right.
bool visible_color_key(const std::string& key) {
    static const char* const kKeys[] = {
        "background", "text", "label", "comment", "preedit_text",
        "highlight_background", "highlight_text", "highlight_label", "highlight_comment",
        "hover_background", "placeholder_text"};
    return std::find(std::begin(kKeys), std::end(kKeys), key) != std::end(kKeys);
}

bool windows_font_installed(const std::string& family) {
    const std::wstring name = to_wide(family);
    if (name.empty() || name.size() >= LF_FACESIZE || name[0] == L'@') return false;
    LOGFONTW font = {};
    font.lfCharSet = DEFAULT_CHARSET;
    wcscpy_s(font.lfFaceName, name.c_str());
    bool found = false;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return false;
    EnumFontFamiliesExW(
        dc, &font,
        [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM result) -> int {
            *reinterpret_cast<bool*>(result) = true;
            return 0;
        },
        reinterpret_cast<LPARAM>(&found), 0);
    DeleteDC(dc);
    return found;
}

// ---- the parser ----

class Parser {
public:
    // `read` null: the files are in `folder`; else `folder` is only what their names begin with.
    Parser(std::wstring folder, const SkinLoadOptions& options, const SkinFileReader* read = nullptr)
        : folder_(std::move(folder)), options_(options), read_(read) {}

    Diagnostics diagnostics;

    bool read_document(json* document);
    void parse(const json& document, SkinPackage* result);
    std::vector<SkinFile> files() const;
    std::string image_signature(const std::string& id) const;

private:
    struct Image {
        bool ok = false;
        SkinImage image;
        std::string zh, en;  // why not
    };

    // One merged candidate (an appearance and a layout) with the origins of its values.
    struct Source {
        const Origins& origins;
        std::string at(const std::string& path) const {
            return origin_of(origins, path, "/candidate");
        }
    };

    void unknown_keys(const json& object, const char* table, const std::string& path,
                      const Source& source);
    bool object_at(const json& value, const std::string& pointer);
    bool number(const json& value, const std::string& pointer, double low, double high,
                double* result);
    void geometry_int(const json& object, const char* key, int high, const std::string& path,
                      const Source& source, std::optional<int>* result);
    void pair(const json& object, const char* key, int high, const std::string& path,
              const Source& source, std::optional<int>* x, std::optional<int>* y);
    OpenResult open_in_folder(const std::string& path, std::wstring* name, File* file) const;
    const Image& load_image(const std::string& path);
    bool image_ref(const json& object, const std::string& path, const Source& source,
                   SkinImage* image);
    bool slice(const json& object, const std::string& path, const Source& source,
               const SkinImage& image, SkinSlice* result);
    bool opacity(const json& object, const std::string& path, const Source& source,
                 double* result);
    // width/height in DIP from the optional "width" and "height": one keeps the ratio, both
    // contain; neither: the image's own size.
    bool size(const json& object, const std::string& path, const Source& source,
              const SkinImage& image, double high, double* width, double* height, bool* given);
    void candidate(const json& merged, const Origins& origins, bool vertical,
                   SkinCandidate* result);
    void font(const json& value, const Source& source, SkinCandidate* result);
    void shadow(const json& value, const Source& source, SkinCandidate* result);
    void decorations(const json& value, const Source& source, bool vertical,
                     SkinCandidate* result);
    void image_limits();

    std::wstring folder_;  // with a trailing '\'
    const SkinLoadOptions& options_;
    const SkinFileReader* read_ = nullptr;
    SkinFile document_;
    std::map<std::string, Image> images_;
    std::map<std::string, bool> fonts_;
};

void Parser::unknown_keys(const json& object, const char* table, const std::string& path,
                          const Source& source) {
    const std::vector<std::string>& known = skin_key_table().at(table);
    for (const auto& [key, value] : object.items()) {
        if (std::find(known.begin(), known.end(), key) != known.end()) continue;
        diagnostics.warning(source.at(path + "/" + escape_pointer(key)), "不认识的键，已忽略",
                            "unknown key, ignored");
    }
}

bool Parser::object_at(const json& value, const std::string& pointer) {
    if (value.is_object()) return true;
    diagnostics.error(pointer, "应为对象 {…}", "must be an object {...}");
    return false;
}

bool Parser::number(const json& value, const std::string& pointer, double low, double high,
                    double* result) {
    if (!value.is_number()) {
        diagnostics.error(pointer, "应为数字", "must be a number");
        return false;
    }
    const double number = value.get<double>();
    if (!(number >= low && number <= high)) {
        char range[64] = {};
        std::snprintf(range, sizeof(range), "%g..%g", low, high);
        diagnostics.error(pointer, std::string("超出范围 ") + range,
                          std::string("out of range ") + range);
        return false;
    }
    *result = number;
    return true;
}

void Parser::geometry_int(const json& object, const char* key, int high, const std::string& path,
                          const Source& source, std::optional<int>* result) {
    if (!object.contains(key)) return;
    const std::string pointer = source.at(path + "/" + key);
    double value = 0;
    if (!number(object[key], pointer, 0, high, &value)) return;
    const int rounded = static_cast<int>(std::lround(value));
    if (rounded != value) {
        diagnostics.warning(pointer, "应为整数，已四舍五入", "should be a whole number; rounded");
    }
    *result = rounded;
}

void Parser::pair(const json& object, const char* key, int high, const std::string& path,
                  const Source& source, std::optional<int>* x, std::optional<int>* y) {
    if (!object.contains(key)) return;
    const std::string at = path + "/" + key;
    const json& value = object[key];
    if (!object_at(value, source.at(at))) return;
    unknown_keys(value, "xy", at, source);
    geometry_int(value, "x", high, at, source, x);
    geometry_int(value, "y", high, at, source, y);
}

// Links are refused at every step of the path.
OpenResult Parser::open_in_folder(const std::string& path, std::wstring* name, File* file) const {
    *name = folder_;
    const std::wstring wide = to_wide(path);
    std::size_t start = 0;
    while (start < wide.size()) {
        std::size_t end = wide.find(L'/', start);
        if (end == std::wstring::npos) end = wide.size();
        *name += wide.substr(start, end - start);
        if (is_reparse_point(*name)) return OpenResult::kLink;
        if (end < wide.size()) *name += L'\\';
        start = end + 1;
    }
    return file->open(*name);
}

const Parser::Image& Parser::load_image(const std::string& path) {
    const auto found = images_.find(path);
    if (found != images_.end()) return found->second;
    Image& result = images_[path];
    const auto fail = [&result](const char* zh, const char* en) -> const Image& {
        result.zh = zh;
        result.en = en;
        return result;
    };
    if (!safe_image_path(path)) {
        return fail("图片路径只能是皮肤文件夹内的相对路径（字母、数字、._@-，用 / 分隔，.png/.jpg/.jpeg）",
                    "an image path must be relative inside the skin folder (letters, digits, "
                    "._@-, '/' separators, .png/.jpg/.jpeg)");
    }
    std::wstring file = folder_ + to_wide(path);
    File handle;
    switch (read_ ? handle.open(*read_, path) : open_in_folder(path, &file, &handle)) {
    case OpenResult::kMissing: return fail("找不到图片文件", "the image file does not exist");
    case OpenResult::kLink:
        return fail("不允许链接（符号链接或目录联接）", "links (symlinks, junctions) are not allowed");
    case OpenResult::kUnreadable: return fail("无法读取图片文件", "the image file cannot be read");
    case OpenResult::kOk: break;
    }
    if (handle.size() > kSkinMaxImageBytes) {
        return fail("图片超过 4 MB", "the image is larger than 4 MB");
    }
    ImageHeader header;
    switch (read_image_header(handle, &header)) {
    case ImageProblem::kNotImage:
        return fail("只支持 PNG 和 JPEG", "only PNG and JPEG images are supported");
    case ImageProblem::kBroken: return fail("图片文件损坏", "the image file is broken");
    case ImageProblem::kJpegKind:
        return fail("只支持 8 位的基线或渐进式 JPEG",
                    "only 8-bit baseline or progressive JPEG is supported");
    case ImageProblem::kJpegColor:
        return fail("JPEG 必须是 RGB（不支持 CMYK 和灰度）",
                    "a JPEG must be RGB (CMYK and grayscale are not supported)");
    case ImageProblem::kNone: break;
    }
    if (header.width > kSkinMaxImageSide || header.height > kSkinMaxImageSide) {
        return fail("图片超过 2048×2048", "the image is larger than 2048x2048");
    }
    if (options_.verify_images) {
        // The whole file: a cut-off or damaged picture is an error here, not a blank at draw time.
        std::vector<unsigned char> bytes(static_cast<std::size_t>(handle.size()));
        if (!bytes.empty() && !handle.read_at(0, bytes.data(), static_cast<DWORD>(bytes.size()))) {
            return fail("无法读取图片文件", "the image file cannot be read");
        }
        const SkinImageCheck check = check_skin_image(bytes.data(), bytes.size(), header.jpeg);
        if (!check.ok) {
            result.zh = "图片文件损坏或不完整（" + path + "）：" + check.zh;
            result.en = "the image file is damaged or incomplete (" + path + "): " + check.en;
            return result;
        }
    }
    result.ok = true;
    result.image.path = path;
    result.image.file = file;
    // The size as shown: orientations 5..8 turn the picture by a quarter.
    const bool turned = header.orientation >= 5;
    result.image.width = static_cast<int>(turned ? header.height : header.width);
    result.image.height = static_cast<int>(turned ? header.width : header.height);
    result.image.orientation = header.orientation;
    result.image.jpeg = header.jpeg;
    result.image.file_size = handle.size();
    result.image.write_time = handle.write_time();
    result.image.bytes = handle.bytes();
    return result;
}

bool Parser::image_ref(const json& object, const std::string& path, const Source& source,
                       SkinImage* image) {
    if (!object.contains("src") || !object["src"].is_string()) {
        diagnostics.error(source.at(object.contains("src") ? path + "/src" : path),
                          "需要图片路径 \"src\"", "an image path \"src\" is required");
        return false;
    }
    const std::string src = object["src"].get<std::string>();
    const std::string pointer = source.at(path + "/src");
    const Image& loaded = load_image(src);
    if (!loaded.ok) {
        diagnostics.error(pointer, loaded.zh, loaded.en);
        return false;
    }
    *image = loaded.image;
    const std::string lower = lower_case(src);
    const bool png_name = lower.size() > 4 && lower.compare(lower.size() - 4, 4, ".png") == 0;
    if (png_name == image->jpeg) {
        diagnostics.warning(pointer, "文件扩展名和实际图片格式不一致",
                            "the file extension does not match the image format");
    }
    if (object.contains("scale")) {
        double scale = 1;
        if (!number(object["scale"], source.at(path + "/scale"), 1, 4, &scale)) return false;
        image->scale = scale;
    }
    return true;
}

bool Parser::slice(const json& object, const std::string& path, const Source& source,
                   const SkinImage& image, SkinSlice* result) {
    if (!object.contains("slice")) return true;
    const json& value = object["slice"];
    const std::string pointer = source.at(path + "/slice");
    if (!value.is_array() || value.size() != 4) {
        diagnostics.error(pointer, "应为 [上, 右, 下, 左] 四个数",
                          "must be four numbers [top, right, bottom, left]");
        return false;
    }
    int sides[4] = {};
    for (std::size_t i = 0; i < 4; ++i) {
        double side = 0;
        if (!number(value[i], pointer + "/" + std::to_string(i), 0, kSkinMaxImageSide, &side)) {
            return false;
        }
        sides[i] = static_cast<int>(std::lround(side));
    }
    *result = {sides[0], sides[1], sides[2], sides[3]};
    if (result->top + result->bottom > image.height || result->left + result->right > image.width) {
        diagnostics.error(pointer, "切片超出图片大小（单位是图片的像素）",
                          "the slices are larger than the image (they are in image pixels)");
        return false;
    }
    return true;
}

bool Parser::opacity(const json& object, const std::string& path, const Source& source,
                     double* result) {
    return !object.contains("opacity") ||
           number(object["opacity"], source.at(path + "/opacity"), 0, 1, result);
}

bool Parser::size(const json& object, const std::string& path, const Source& source,
                  const SkinImage& image, double high, double* width, double* height,
                  bool* given) {
    double wanted_width = 0, wanted_height = 0;
    if (object.contains("width") &&
        !number(object["width"], source.at(path + "/width"), 1, high, &wanted_width)) {
        return false;
    }
    if (object.contains("height") &&
        !number(object["height"], source.at(path + "/height"), 1, high, &wanted_height)) {
        return false;
    }
    const double own_width = image.width / image.scale;
    const double own_height = image.height / image.scale;
    *given = wanted_width > 0 || wanted_height > 0;
    double factor = 1;
    if (wanted_width > 0 && wanted_height > 0) {
        factor = (std::min)(wanted_width / own_width, wanted_height / own_height);
    } else if (wanted_width > 0) {
        factor = wanted_width / own_width;
    } else if (wanted_height > 0) {
        factor = wanted_height / own_height;
    }
    *width = own_width * factor;
    *height = own_height * factor;
    return true;
}

void Parser::font(const json& value, const Source& source, SkinCandidate* result) {
    if (!object_at(value, source.at("/font"))) return;
    unknown_keys(value, "font", "/font", source);
    std::vector<std::string> names;
    if (value.contains("family")) {
        if (!value["family"].is_string() || value["family"].get<std::string>().empty()) {
            diagnostics.error(source.at("/font/family"), "应为字体名称", "must be a font name");
            return;
        }
        result->font_family = value["family"].get<std::string>();
        names.push_back(result->font_family);
    }
    if (value.contains("fallback")) {
        const json& list = value["fallback"];
        const bool strings = list.is_array() && list.size() <= 8 &&
                             std::all_of(list.begin(), list.end(), [](const json& item) {
                                 return item.is_string() && !item.get<std::string>().empty();
                             });
        if (!strings) {
            diagnostics.error(source.at("/font/fallback"), "应为字体名称数组（最多 8 个）",
                              "must be an array of font names (at most 8)");
            return;
        }
        for (const json& item : list) {
            result->font_fallback.push_back(item.get<std::string>());
            names.push_back(result->font_fallback.back());
        }
    }
    for (const std::string& name : names) {
        auto cached = fonts_.find(name);
        if (cached == fonts_.end()) {
            const bool installed = options_.font_installed ? options_.font_installed(name)
                                                           : windows_font_installed(name);
            cached = fonts_.emplace(name, installed).first;
        }
        if (cached->second) {
            result->font = name;
            return;
        }
    }
    if (!names.empty()) {
        diagnostics.warning(source.at("/font"), "这些字体都没有安装，使用设置里的字体",
                            "none of these fonts is installed; the font of the settings is used");
    }
}

void Parser::shadow(const json& value, const Source& source, SkinCandidate* result) {
    if (!object_at(value, source.at("/shadow"))) return;
    unknown_keys(value, "shadow", "/shadow", source);
    SkinShadow shadow;
    if (value.contains("color") &&
        !(value["color"].is_string() &&
          parse_skin_color(value["color"].get<std::string>(), &shadow.color))) {
        diagnostics.error(source.at("/shadow/color"), "应为 #RGB、#RRGGBB、#RRGGBBAA 或 transparent",
                          "must be #RGB, #RRGGBB, #RRGGBBAA or transparent");
    }
    if (value.contains("blur")) {
        number(value["blur"], source.at("/shadow/blur"), 0, 32, &shadow.blur);
    }
    if (value.contains("offset")) {
        const json& offset = value["offset"];
        const std::string pointer = source.at("/shadow/offset");
        if (!offset.is_array() || offset.size() != 2) {
            diagnostics.error(pointer, "应为 [x, y]", "must be [x, y]");
        } else {
            number(offset[0], pointer + "/0", -16, 16, &shadow.offset_x);
            number(offset[1], pointer + "/1", -16, 16, &shadow.offset_y);
        }
    }
    result->shadow = shadow;
}

void Parser::decorations(const json& value, const Source& source, bool vertical,
                         SkinCandidate* result) {
    const std::string list_pointer = source.at("/decorations");
    if (!value.is_array()) {
        diagnostics.error(list_pointer, "应为数组 […]", "must be an array [...]");
        return;
    }
    if (value.size() > kSkinMaxDecorations) {
        diagnostics.error(list_pointer, "装饰最多 8 个", "at most 8 decorations");
        return;
    }
    std::set<std::string> ids;
    double area = 0;  // DIP squared of this layout's decorations
    for (std::size_t i = 0; i < value.size(); ++i) {
        const std::string path = "/decorations/" + std::to_string(i);
        const json& item = value[i];
        if (!object_at(item, source.at(path))) continue;
        unknown_keys(item, "decoration", path, source);
        SkinDecoration decoration;
        if (!item.contains("id") || !item["id"].is_string() ||
            item["id"].get<std::string>().empty() ||
            code_points(item["id"].get<std::string>()) > 64) {
            diagnostics.error(source.at(path), "每个装饰需要 \"id\"（1 到 64 个字符）",
                              "each decoration needs an \"id\" (1 to 64 characters)");
            continue;
        }
        decoration.id = item["id"].get<std::string>();
        if (!ids.insert(decoration.id).second) {
            diagnostics.error(source.at(path + "/id"), "装饰的 id 重复", "duplicate decoration id");
        }
        if (!image_ref(item, path, source, &decoration.image)) continue;

        const auto point = [&](const char* key, SkinPoint* result_point) {
            if (!item.contains(key)) return false;
            for (const auto& [name, value_point] : kPoints) {
                if (item[key].is_string() && item[key].get<std::string>() == name) {
                    *result_point = value_point;
                    return true;
                }
            }
            diagnostics.error(source.at(path + "/" + key),
                              "应为 top-left、top、top-right、left、center、right、bottom-left、"
                              "bottom、bottom-right 之一",
                              "must be one of top-left, top, top-right, left, center, right, "
                              "bottom-left, bottom, bottom-right");
            return false;
        };
        point("anchor", &decoration.anchor);
        if (!point("pivot", &decoration.pivot)) decoration.pivot = outer_pivot(decoration.anchor);

        bool given = false;
        if (!size(item, path, source, decoration.image, 4000, &decoration.width,
                  &decoration.height, &given)) {
            continue;
        }
        if (item.contains("offset")) {
            const json& offset = item["offset"];
            const std::string pointer = source.at(path + "/offset");
            if (!offset.is_array() || offset.size() != 2) {
                diagnostics.error(pointer, "应为 [x, y]", "must be [x, y]");
            } else {
                number(offset[0], pointer + "/0", -1000, 1000, &decoration.offset_x);
                number(offset[1], pointer + "/1", -1000, 1000, &decoration.offset_y);
            }
        }
        if (item.contains("layer")) {
            if (item["layer"] == "back") {
                decoration.layer = SkinDecorationLayer::kBack;
            } else if (item["layer"] != "top") {
                diagnostics.error(source.at(path + "/layer"), "应为 \"back\" 或 \"top\"",
                                  "must be \"back\" or \"top\"");
            }
        }
        opacity(item, path, source, &decoration.opacity);

        // A subset of two names, such as "layouts": ["vertical"].
        const auto subset = [&](const char* key, const char* first, const char* second, bool* a,
                                bool* b) {
            if (!item.contains(key)) return;
            const json& list = item[key];
            bool has_first = false, has_second = false, valid = list.is_array();
            if (valid) {
                for (const json& entry : list) {
                    if (entry == first) {
                        has_first = true;
                    } else if (entry == second) {
                        has_second = true;
                    } else {
                        valid = false;
                    }
                }
            }
            if (!valid) {
                const std::string choices = std::string("\"") + first + "\", \"" + second + "\"";
                diagnostics.error(source.at(path + "/" + key), "应为数组，只能含 " + choices,
                                  "must be an array of " + choices);
                return;
            }
            if (!has_first && !has_second) {
                diagnostics.warning(source.at(path + "/" + key), "空数组：这个装饰永远不显示",
                                    "empty: this decoration is never shown");
            }
            *a = has_first;
            *b = has_second;
        };
        subset("layouts", "horizontal", "vertical", &decoration.horizontal, &decoration.vertical);
        subset("placements", "below_caret", "above_caret", &decoration.below_caret,
               &decoration.above_caret);
        if (item.contains("caret_overlap")) {
            if (item["caret_overlap"] == "keep") {
                decoration.hide_on_caret_overlap = false;
            } else if (item["caret_overlap"] != "hide") {
                diagnostics.error(source.at(path + "/caret_overlap"), "应为 \"hide\" 或 \"keep\"",
                                  "must be \"hide\" or \"keep\"");
            }
        }

        // The farthest it can reach beyond a box of any size.
        const double across = skin_point_x(decoration.pivot) * decoration.width;
        const double down = skin_point_y(decoration.pivot) * decoration.height;
        const double reach = (std::max)(
            (std::max)(across - decoration.offset_x,
                       decoration.width - across + decoration.offset_x),
            (std::max)(down - decoration.offset_y,
                       decoration.height - down + decoration.offset_y));
        if (reach > kSkinMaxDecorationOutset) {
            diagnostics.error(source.at(path), "装饰最多只能伸出框外 800 DIP（检查大小和 offset）",
                              "a decoration may reach at most 800 DIP beyond the box (check its "
                              "size and offset)");
        }
        if (vertical ? decoration.vertical : decoration.horizontal) {
            const double before = area;
            area += decoration.width * decoration.height;
            if (before <= kSkinMaxDecorationArea && area > kSkinMaxDecorationArea) {
                diagnostics.error(source.at(path),
                                  "装饰太大：同一布局里的装饰加起来最多 1000×1000 DIP",
                                  "the decorations are too large: those of one layout may take "
                                  "at most 1000x1000 DIP together");
            }
            result->decorations.push_back(std::move(decoration));
        }
    }
}

void Parser::candidate(const json& merged, const Origins& origins, bool vertical,
                       SkinCandidate* result) {
    const Source source{origins};
    unknown_keys(merged, "candidate", "", source);
    if (merged.contains("font")) font(merged["font"], source, result);

    if (merged.contains("colors") && object_at(merged["colors"], source.at("/colors"))) {
        const json& colors = merged["colors"];
        unknown_keys(colors, "colors", "/colors", source);
        for (const ColorField& field : kColorFields) {
            if (!colors.contains(field.key)) continue;
            SkinColor color;
            if (colors[field.key].is_string() &&
                parse_skin_color(colors[field.key].get<std::string>(), &color)) {
                result->colors.*field.member = color;
                // "#RRGGBB00" is fully transparent: usually #AARRGGBB written in Android's order
                // ("#80FF0000" is half-transparent red there, but invisible here). The word
                // "transparent" is the way to ask for it.
                if (color.a == 0 && colors[field.key].get<std::string>() != "transparent" &&
                    visible_color_key(field.key)) {
                    diagnostics.warning(
                        source.at(std::string("/colors/") + field.key),
                        "这个颜色完全透明（透明度 00），看不到；透明度写在最后（#RRGGBBAA，不是 Android 的 "
                        "#AARRGGBB）。想要透明请写 transparent",
                        "this color is fully transparent (alpha 00) and cannot be seen; the alpha comes "
                        "last (#RRGGBBAA, not Android's #AARRGGBB). Write transparent if that is meant");
                }
            } else {
                diagnostics.error(source.at(std::string("/colors/") + field.key),
                                  "应为 #RGB、#RRGGBB、#RRGGBBAA 或 transparent",
                                  "must be #RGB, #RRGGBB, #RRGGBBAA or transparent");
            }
        }
    }

    if (merged.contains("geometry") && object_at(merged["geometry"], source.at("/geometry"))) {
        const json& geometry = merged["geometry"];
        unknown_keys(geometry, "geometry", "/geometry", source);
        for (const GeometryField& field : kGeometryFields) {
            geometry_int(geometry, field.key, field.maximum, "/geometry", source,
                         &(result->geometry.*field.member));
        }
        pair(geometry, "padding", 300, "/geometry", source, &result->geometry.padding_x,
             &result->geometry.padding_y);
        pair(geometry, "highlight_padding", 24, "/geometry", source,
             &result->geometry.highlight_padding_x, &result->geometry.highlight_padding_y);
    }

    if (merged.contains("background_image") &&
        object_at(merged["background_image"], source.at("/background_image"))) {
        const json& value = merged["background_image"];
        const std::string path = "/background_image";
        unknown_keys(value, "background_image", path, source);
        SkinBackgroundImage background;
        if (image_ref(value, path, source, &background.image) &&
            slice(value, path, source, background.image, &background.slice) &&
            opacity(value, path, source, &background.opacity)) {
            result->background_image = background;
            if (!value.contains("slice")) {
                diagnostics.warning(
                    source.at(path),
                    "没有 slice：整张图会被拉伸铺满候选框（四个角也会变形）；九宫格要写 \"slice\": [上, 右, 下, 左]（图片像素）",
                    "no slice: the whole picture is stretched over the box (the corners are "
                    "distorted too); a nine-slice needs \"slice\": [top, right, bottom, left] in "
                    "image pixels");
            }
            if (!result->colors.background || result->colors.background->a < 128) {
                diagnostics.warning(
                    source.at(path),
                    "请同时给出接近图片的不透明 colors.background：不显示图片的地方（部分应用、GDI）用它",
                    "also give an opaque colors.background close to the picture: places that do "
                    "not draw images (some applications, GDI) use it");
            }
        }
    }

    if (merged.contains("highlight_image") &&
        object_at(merged["highlight_image"], source.at("/highlight_image"))) {
        const json& value = merged["highlight_image"];
        const std::string path = "/highlight_image";
        unknown_keys(value, "highlight_image", path, source);
        SkinHighlightImage highlight;
        if (image_ref(value, path, source, &highlight.image) &&
            slice(value, path, source, highlight.image, &highlight.slice)) {
            result->highlight_image = highlight;
        }
    }

    if (merged.contains("preedit_icon") &&
        object_at(merged["preedit_icon"], source.at("/preedit_icon"))) {
        const json& value = merged["preedit_icon"];
        const std::string path = "/preedit_icon";
        unknown_keys(value, "preedit_icon", path, source);
        SkinPreeditIcon icon;
        bool given = false;
        if (image_ref(value, path, source, &icon.image) &&
            size(value, path, source, icon.image, kSkinMaxPreeditIconSide, &icon.width,
                 &icon.height, &given) &&
            (!value.contains("gap") ||
             number(value["gap"], source.at(path + "/gap"), 0, 60, &icon.gap))) {
            const double largest = (std::max)(icon.width, icon.height);
            if (largest > kSkinMaxPreeditIconSide) {
                // A given side is within the limit; the other follows the image's ratio.
                diagnostics.warning(source.at(path),
                                    "图标大于 64 DIP，已缩小（用 width/height 指定大小）",
                                    "the icon is larger than 64 DIP and was made smaller "
                                    "(width/height set the size)");
                icon.width *= kSkinMaxPreeditIconSide / largest;
                icon.height *= kSkinMaxPreeditIconSide / largest;
            }
            result->preedit_icon = icon;
        }
    }

    if (merged.contains("expanded") && object_at(merged["expanded"], source.at("/expanded"))) {
        unknown_keys(merged["expanded"], "expanded", "/expanded", source);
        geometry_int(merged["expanded"], "cell_min_width", 400, "/expanded", source,
                     &result->expanded_cell_min_width);
    }
    if (merged.contains("shadow")) shadow(merged["shadow"], source, result);
    if (merged.contains("decorations")) {
        decorations(merged["decorations"], source, vertical, result);
    }
}

void Parser::parse(const json& document, SkinPackage* result) {
    const auto unknown = [this](const json& object, const char* table, const std::string& at) {
        const std::vector<std::string>& known = skin_key_table().at(table);
        for (const auto& [key, value] : object.items()) {
            if (at.empty() && key == "variants") {
                // Skins are one look; dark variants were dropped from the format.
                diagnostics.warning("/variants", "variants 已不再支持，已忽略",
                                    "variants is no longer supported and is ignored");
            } else if (std::find(known.begin(), known.end(), key) == known.end()) {
                diagnostics.warning(at + "/" + escape_pointer(key), "不认识的键，已忽略",
                                    "unknown key, ignored");
            }
        }
    };
    unknown(document, "root", "");

    if (!document.contains("schema_version") || !document["schema_version"].is_number_integer()) {
        diagnostics.error("/schema_version", "需要 \"schema_version\": 1",
                          "\"schema_version\": 1 is required");
        return;
    }
    if (document["schema_version"] != kSkinSchemaVersion) {
        const bool newer = document["schema_version"].get<double>() > kSkinSchemaVersion;
        diagnostics.error("/schema_version",
                          newer ? "这个皮肤需要更新版本的知意输入法" : "\"schema_version\" 应为 1",
                          newer ? "this skin needs a newer version of Zhiyi IME"
                                : "\"schema_version\" must be 1");
        return;
    }

    // A text field of at most `limit` characters: longer is an error for "name", cut elsewhere.
    const auto text = [&](const char* key, std::size_t limit, std::string* result) {
        if (!document.contains(key)) return;
        const std::string pointer = std::string("/") + key;
        if (!document[key].is_string()) {
            diagnostics.error(pointer, "应为字符串", "must be a string");
            return;
        }
        *result = document[key].get<std::string>();
        if (result->find('\0') != std::string::npos) {
            // A NUL ends the text for every C string the name passes through.
            if (std::strcmp(key, "name") == 0) {
                diagnostics.error(pointer, "不能含有空字符（U+0000）", "must not contain a NUL character (U+0000)");
                return;
            }
            diagnostics.warning(pointer, "含有空字符（U+0000），已去掉", "contains a NUL character (U+0000), removed");
            result->erase(std::remove(result->begin(), result->end(), '\0'), result->end());
        }
        if (code_points(*result) <= limit) return;
        const std::string zh = "最多 " + std::to_string(limit) + " 个字符";
        const std::string en = "at most " + std::to_string(limit) + " characters";
        if (std::strcmp(key, "name") == 0) {
            diagnostics.error(pointer, zh, en);
            return;
        }
        diagnostics.warning(pointer, zh, en);
        std::size_t end = 0, count = 0;
        for (; end < result->size(); ++end) {
            if ((static_cast<unsigned char>((*result)[end]) & 0xC0) != 0x80 && count++ == limit) {
                break;
            }
        }
        result->resize(end);
    };
    SkinPackage package;
    text("name", kSkinMaxNameChars, &package.name);
    if (package.name.empty()) {
        diagnostics.error("/name", "需要皮肤名称 \"name\"", "a skin \"name\" is required");
    }
    text("name_en", 80, &package.name_en);
    text("version", 32, &package.version);
    text("author", 80, &package.author);
    text("description", 400, &package.description);
    if (document.contains("license")) {
        if (document["license"].is_string()) {
            package.license = document["license"].get<std::string>();
        } else if (document["license"].is_object()) {
            package.license = document["license"].dump();
        } else {
            diagnostics.error("/license", "应为字符串或对象", "must be a string or an object");
        }
    }

    const auto base_theme = [this](const json& object, const std::string& at, std::string* base) {
        if (!object.contains("base") || object["base"].is_null()) return;
        if (object["base"] == "moon_light" || object["base"] == "moon_dark") {
            *base = object["base"].get<std::string>();
        } else {
            diagnostics.error(at + "/base", "应为 \"moon_light\" 或 \"moon_dark\"",
                              "must be \"moon_light\" or \"moon_dark\"");
        }
    };
    base_theme(document, "", &package.base);
    if (document.contains("glass") && !document["glass"].is_null()) {
        if (document["glass"].is_boolean()) {
            package.glass = document["glass"].get<bool>();
        } else {
            diagnostics.error("/glass", "应为 true 或 false", "must be true or false");
        }
    }

    // The object `key` of `object`, or null when absent.
    const auto fragment = [this](const json& object, const char* key,
                                 const std::string& at) -> const json* {
        if (!object.contains(key) || object[key].is_null()) return nullptr;
        if (!object_at(object[key], at + "/" + key)) return nullptr;
        return &object[key];
    };
    const json* root_candidate = fragment(document, "candidate", "");

    // Root candidate, then candidate.layouts.<orientation>.
    SkinPackage& out = *result;
    out = package;
    json merged = json::object();
    Origins origins;
    const Resolve same = [](const std::string& pointer) { return pointer; };
    if (root_candidate) {
        merge_into(merged, *root_candidate, "", "/candidate", same, origins);
    }
    json layouts = json::object();
    if (merged.contains("layouts") &&
        object_at(merged["layouts"], origin_of(origins, "/layouts", "/candidate"))) {
        layouts = merged["layouts"];
        const Source source{origins};
        unknown_keys(layouts, "layouts", "/layouts", source);
    }
    merged.erase("layouts");
    const Origins before_layout = origins;
    erase_origins(origins, "/layouts");
    const Resolve resolve = [&before_layout](const std::string& pointer) {
        return origin_of(before_layout, pointer, "/candidate");
    };

    for (const bool vertical : {false, true}) {
        const char* orientation = vertical ? "vertical" : "horizontal";
        json with_layout = merged;
        Origins layout_origins = origins;
        if (layouts.contains(orientation) && !layouts[orientation].is_null()) {
            const std::string at = std::string("/layouts/") + orientation;
            if (object_at(layouts[orientation], resolve(at))) {
                merge_into(with_layout, layouts[orientation], "", at, resolve, layout_origins);
            }
        }
        candidate(with_layout, layout_origins, vertical,
                  vertical ? &out.vertical : &out.horizontal);
    }
    image_limits();
}

void Parser::image_limits() {
    std::size_t count = 0;
    std::uint64_t decoded = 0;
    for (const auto& [path, entry] : images_) {
        if (!entry.ok) continue;
        ++count;
        decoded += 4ull * entry.image.width * entry.image.height;
    }
    if (count > kSkinMaxImages) {
        diagnostics.error("", "一个皮肤最多用 16 张图片", "a skin may use at most 16 images");
    }
    if (decoded > kSkinMaxDecodedBytes) {
        diagnostics.error("", "图片解码后总计超过 32 MB（缩小图片尺寸）",
                          "the images take more than 32 MB decoded (make them smaller)");
    }
}

std::vector<SkinFile> Parser::files() const {
    std::vector<SkinFile> files = {document_};
    for (const auto& [path, entry] : images_) {
        if (entry.ok) files.push_back({path, entry.image.file, entry.image.file_size, entry.image.write_time});
    }
    return files;
}

std::string Parser::image_signature(const std::string& id) const {
    std::string signature;
    for (const auto& [path, entry] : images_) {
        if (!entry.ok) continue;
        signature += "|" + path + ":" + std::to_string(entry.image.file_size) + ":" +
                     std::to_string(entry.image.write_time);
    }
    return signature.empty() ? signature : id + signature;
}

// False when objects and arrays nest deeper than kMaxJsonDepth.
bool shallow_enough(const std::string& text) {
    int depth = 0;
    bool in_string = false;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (in_string) {
            if (c == '\\') {
                ++i;
            } else if (c == '"') {
                in_string = false;
            }
        } else if (c == '"') {
            in_string = true;
        } else if (c == '{' || c == '[') {
            if (++depth > kMaxJsonDepth) return false;
        } else if (c == '}' || c == ']') {
            --depth;
        }
    }
    return true;
}

bool Parser::read_document(json* document) {
    Diagnostics* const diagnostics = &this->diagnostics;
    document_.path = kSkinDocumentName;
    document_.file = folder_ + to_wide(document_.path);
    File file;
    switch (read_ ? file.open(*read_, document_.path) : file.open(document_.file)) {
    case OpenResult::kMissing:
        diagnostics->error("", "找不到 skin.json", "skin.json does not exist");
        return false;
    case OpenResult::kLink:
        diagnostics->error("", "skin.json 不能是链接", "skin.json must not be a link");
        return false;
    case OpenResult::kUnreadable:
        diagnostics->error("", "无法读取 skin.json", "skin.json cannot be read");
        return false;
    case OpenResult::kOk: break;
    }
    document_.size = file.size();
    document_.write_time = file.write_time();
    if (file.size() > kSkinMaxJsonBytes) {
        diagnostics->error("", "skin.json 超过 64 KB", "skin.json is larger than 64 KB");
        return false;
    }
    std::string text(static_cast<std::size_t>(file.size()), '\0');
    if (!text.empty() && !file.read_at(0, &text[0], static_cast<DWORD>(text.size()))) {
        diagnostics->error("", "无法读取 skin.json", "skin.json cannot be read");
        return false;
    }
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);
    if (!shallow_enough(text)) {
        diagnostics->error("", "JSON 嵌套太深", "the JSON is nested too deeply");
        return false;
    }
    try {
        *document = json::parse(text);
    } catch (const json::parse_error& e) {
        const std::size_t end = (std::min)(text.size(), static_cast<std::size_t>(e.byte));
        const auto line = 1 + std::count(text.begin(), text.begin() + end, '\n');
        const std::size_t last = end == 0 ? std::string::npos : text.rfind('\n', end - 1);
        const std::size_t column = last == std::string::npos ? end : end - last - 1;
        const std::string at_line = std::to_string(line);
        const std::string at_column = std::to_string(column);
        diagnostics->error(
            "",
            "skin.json 不是有效的 UTF-8 JSON（第 " + at_line + " 行第 " + at_column + " 列附近）",
            "skin.json is not valid UTF-8 JSON (near line " + at_line + ", column " + at_column +
                ")");
        return false;
    } catch (const json::exception&) {
        diagnostics->error("", "skin.json 不是有效的 UTF-8 JSON", "skin.json is not valid UTF-8 JSON");
        return false;
    }
    if (!document->is_object()) {
        diagnostics->error("", "skin.json 应为一个对象 {…}", "skin.json must be an object {...}");
        return false;
    }
    return true;
}

std::string with_separator(std::string folder) {
    if (!folder.empty() && folder.back() != '\\' && folder.back() != '/') folder += '\\';
    return folder;
}

std::string read_small_file(const std::string& path) {
    File file;
    if (file.open(to_wide(path)) != OpenResult::kOk || file.size() > 256 * 1024) return {};
    std::string text(static_cast<std::size_t>(file.size()), '\0');
    if (!text.empty() && !file.read_at(0, &text[0], static_cast<DWORD>(text.size()))) return {};
    return text;
}

json diagnostic_list(const std::vector<SkinDiagnostic>& list) {
    json result = json::array();
    for (const SkinDiagnostic& item : list) {
        result.push_back({{"pointer", item.pointer}, {"zh", item.zh}, {"en", item.en}});
    }
    return result;
}

void read_diagnostic_list(const json& object, const char* key, bool error,
                          std::vector<SkinDiagnostic>* result) {
    if (!object.contains(key) || !object[key].is_array()) return;
    for (const json& item : object[key]) {
        if (!item.is_object()) continue;
        result->push_back(
            {error, item.value("pointer", ""), item.value("zh", ""), item.value("en", "")});
    }
}

}  // namespace

bool write_file_atomically(const std::string& path, const std::string& contents) {
    const std::wstring target = to_wide(path);
    if (target.empty()) return false;
    const std::wstring temporary = target + L".tmp";
    HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool succeeded = WriteFile(file, contents.data(), static_cast<DWORD>(contents.size()),
                                     &written, nullptr) &&
                           written == contents.size() && FlushFileBuffers(file);
    CloseHandle(file);
    // A reader may hold the target open for a moment.
    for (int attempt = 0; succeeded && attempt < 5; ++attempt) {
        if (MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
        Sleep(10);
    }
    DeleteFileW(temporary.c_str());
    return false;
}

SkinColor skin_flatten(const SkinColor& over, const SkinColor& under) {
    const auto channel = [&over](std::uint8_t top, std::uint8_t bottom) {
        return static_cast<std::uint8_t>((top * over.a + bottom * (255 - over.a) + 127) / 255);
    };
    return {channel(over.r, under.r), channel(over.g, under.g), channel(over.b, under.b), 255};
}

bool parse_skin_color(const std::string& text, SkinColor* color) {
    if (!color) return false;
    if (text == "transparent") {
        *color = {0, 0, 0, 0};
        return true;
    }
    if ((text.size() != 4 && text.size() != 7 && text.size() != 9) || text[0] != '#') return false;
    int digits[8] = {};
    for (std::size_t i = 1; i < text.size(); ++i) {
        digits[i - 1] = hex_digit(text[i]);
        if (digits[i - 1] < 0) return false;
    }
    if (text.size() == 4) {
        *color = {static_cast<std::uint8_t>(digits[0] * 17),
                  static_cast<std::uint8_t>(digits[1] * 17),
                  static_cast<std::uint8_t>(digits[2] * 17), 255};
        return true;
    }
    const auto byte = [&digits](int i) {
        return static_cast<std::uint8_t>(digits[i] * 16 + digits[i + 1]);
    };
    *color = {byte(0), byte(2), byte(4), text.size() == 9 ? byte(6) : std::uint8_t{255}};
    return true;
}

double skin_point_x(SkinPoint point) { return static_cast<int>(point) % 3 * 0.5; }
double skin_point_y(SkinPoint point) { return static_cast<int>(point) / 3 * 0.5; }

const std::map<std::string, std::vector<std::string>>& skin_key_table() {
    static const std::map<std::string, std::vector<std::string>> table = [] {
        std::map<std::string, std::vector<std::string>> keys = {
            {"root",
             {"$schema", "schema_version", "name", "name_en", "version", "author", "description",
              "license", "base", "glass", "candidate"}},
            {"candidate",
             {"font", "colors", "geometry", "background_image", "highlight_image", "preedit_icon",
              "shadow", "decorations", "expanded", "layouts"}},
            {"layouts", {"horizontal", "vertical"}},
            {"expanded", {"cell_min_width"}},
            {"font", {"family", "fallback"}},
            {"xy", {"x", "y"}},
            {"background_image", {"src", "scale", "slice", "opacity"}},
            {"highlight_image", {"src", "scale", "slice"}},
            {"preedit_icon", {"src", "scale", "width", "height", "gap"}},
            {"shadow", {"color", "blur", "offset"}},
            {"decoration",
             {"id", "src", "scale", "width", "height", "anchor", "pivot", "offset", "layer",
              "opacity", "layouts", "placements", "caret_overlap"}},
        };
        for (const ColorField& field : kColorFields) keys["colors"].push_back(field.key);
        for (const GeometryField& field : kGeometryFields) keys["geometry"].push_back(field.key);
        keys["geometry"].push_back("padding");
        keys["geometry"].push_back("highlight_padding");
        return keys;
    }();
    return table;
}

SkinRoots default_skin_roots() {
    const std::string user = user_data_dir();
    const std::string data = data_dir();
    SkinRoots roots;
    if (!user.empty()) roots.user = with_separator(user) + "skins\\";
    if (!data.empty()) roots.builtin = with_separator(data) + "skins\\";
    return roots;
}

bool valid_skin_id(const std::string& id) {
    const auto letter_or_digit = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    };
    if (id.empty() || id.size() > 64 || !letter_or_digit(id[0]) || id.back() == '.' ||
        device_name(id)) {
        return false;
    }
    return std::all_of(id.begin(), id.end(), [&](char c) {
        return letter_or_digit(c) || c == '.' || c == '_' || c == '-';
    });
}

std::string find_skin_folder(const SkinRoots& roots, const std::string& id) {
    if (!valid_skin_id(id)) return {};
    for (const std::string& root : {roots.user, roots.builtin}) {
        if (!root.empty() && is_directory(to_wide(with_separator(root) + id))) {
            return with_separator(root) + id + "\\";
        }
    }
    return {};
}

namespace {
SkinLoadResult unreadable_skin() {
    SkinLoadResult result;
    result.diagnostics.push_back({true, "", "无法读取这个皮肤", "this skin cannot be read"});
    return result;
}
}  // namespace

SkinLoadResult load_skin_folder(const std::string& folder, const SkinLoadOptions& options) {
    SkinLoadResult result;
    try {
        std::wstring full(32768, L'\0');
        const std::wstring given = to_wide(folder);
        const DWORD length =
            given.empty() ? 0
                          : GetFullPathNameW(given.c_str(), static_cast<DWORD>(full.size()),
                                             &full[0], nullptr);
        full.resize(length < full.size() ? length : 0);
        while (full.size() > 3 && (full.back() == L'\\' || full.back() == L'/')) full.pop_back();
        Parser parser(full + L"\\", options);
        const std::string id = to_utf8(full.substr(full.find_last_of(L"\\/") + 1));
        json document;
        if (full.empty() || !is_directory(full)) {
            parser.diagnostics.error("", "找不到皮肤文件夹", "the skin folder does not exist");
        } else if (is_reparse_point(full)) {
            parser.diagnostics.error("", "皮肤文件夹不能是链接", "the skin folder must not be a link");
        } else if (!valid_skin_id(id)) {
            parser.diagnostics.error(
                "", "皮肤文件夹名只能用小写字母、数字和 . _ -（以字母或数字开头，最多 64 个字符）",
                "a skin folder name may only use a-z, 0-9 and . _ - (starting with a letter or "
                "digit, at most 64 characters)");
        } else if (parser.read_document(&document)) {
            auto package = std::make_shared<SkinPackage>();
            parser.parse(document, package.get());
            if (!parser.diagnostics.failed()) {
                package->id = id;
                package->folder = to_utf8(full) + "\\";
                package->image_signature = parser.image_signature(id);
                package->files = parser.files();
                result.package = std::move(package);
            }
        }
        result.diagnostics = parser.diagnostics.take();
    } catch (const std::exception&) {
        result = unreadable_skin();
    }
    return result;
}

SkinLoadResult load_skin_files(const std::string& id, const std::string& name, const SkinFileReader& read) {
    SkinLoadResult result;
    try {
        SkinLoadOptions options;
        options.verify_images = true;
        Parser parser(to_wide(name) + L"/", options, &read);
        json document;
        if (parser.read_document(&document)) {
            auto package = std::make_shared<SkinPackage>();
            parser.parse(document, package.get());
            if (!parser.diagnostics.failed()) {
                package->id = id;
                package->image_signature = parser.image_signature(name);
                package->files = parser.files();
                result.package = std::move(package);
            }
        }
        result.diagnostics = parser.diagnostics.take();
    } catch (const std::exception&) {
        result = unreadable_skin();
    }
    return result;
}

std::string skin_files_version(const SkinPackage& package) {
    std::string text = package.id;
    for (const SkinFile& file : package.files) {
        text += "|" + file.path + ":" + std::to_string(file.size) + ":" + std::to_string(file.write_time);
    }
    std::uint64_t hash = 14695981039346656037ull;  // FNV-1a
    for (const char c : text) hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ull;
    char digits[17] = {};
    std::snprintf(digits, sizeof(digits), "%016llx", static_cast<unsigned long long>(hash));
    return digits;
}

bool read_skin_file(const SkinFile& file, std::uint64_t offset, std::size_t count, std::string* bytes) {
    File handle;
    if (handle.open(file.file) != OpenResult::kOk || handle.size() != file.size ||
        handle.write_time() != file.write_time || offset > file.size || count > file.size - offset) {
        return false;
    }
    bytes->resize(count);
    return count == 0 || handle.read_at(offset, bytes->data(), static_cast<DWORD>(count));
}

SkinLoadResult load_skin(const SkinRoots& roots, const std::string& id,
                         const SkinLoadOptions& options) {
    const std::string folder = find_skin_folder(roots, id);
    if (!folder.empty()) return load_skin_folder(folder, options);
    SkinLoadResult result;
    if (!valid_skin_id(id)) {
        result.diagnostics.push_back({true, "", "皮肤 id 无效", "the skin id is not valid"});
    } else {
        result.diagnostics.push_back(
            {true, "", "找不到皮肤 " + id, "skin " + id + " was not found"});
    }
    return result;
}

std::vector<std::string> list_skin_ids(const SkinRoots& roots) {
    std::set<std::string> ids;
    for (const std::string& root : {roots.user, roots.builtin}) {
        if (root.empty()) continue;
        WIN32_FIND_DATAW found = {};
        HANDLE search = FindFirstFileW(to_wide(with_separator(root) + "*").c_str(), &found);
        if (search == INVALID_HANDLE_VALUE) continue;
        do {
            if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            const std::string id = to_utf8(found.cFileName);
            if (valid_skin_id(id) && is_file(to_wide(with_separator(root) + id + "\\skin.json"))) {
                ids.insert(id);
            }
        } while (FindNextFileW(search, &found));
        FindClose(search);
    }
    return {ids.begin(), ids.end()};
}

std::string skin_status_json(const SkinStatus& status) {
    json j;
    j["id"] = status.id;
    j["ok"] = status.ok;
    j["using_last_good"] = status.using_last_good;
    j["images_disabled"] = status.images_disabled;
    j["time"] = status.time;
    j["errors"] = diagnostic_list(status.errors);
    j["warnings"] = diagnostic_list(status.warnings);
    // A configured id may not be valid UTF-8.
    return j.dump(2, ' ', false, json::error_handler_t::replace);
}

bool parse_skin_status_json(const std::string& json_text, SkinStatus* status) {
    if (!status || !shallow_enough(json_text)) return false;
    try {
        const json j = json::parse(json_text);
        if (!j.is_object()) return false;
        SkinStatus result;
        result.id = j.value("id", "");
        result.ok = j.value("ok", false);
        result.using_last_good = j.value("using_last_good", false);
        result.images_disabled = j.value("images_disabled", false);
        result.time = j.value("time", "");
        read_diagnostic_list(j, "errors", true, &result.errors);
        read_diagnostic_list(j, "warnings", false, &result.warnings);
        *status = std::move(result);
        return true;
    } catch (const json::exception&) {
        return false;
    }
}

bool write_skin_status(const std::string& path, const SkinStatus& status) {
    return write_file_atomically(path, skin_status_json(status) + "\n");
}

bool read_skin_status(const std::string& path, SkinStatus* status) {
    return parse_skin_status_json(read_small_file(path), status);
}

std::string read_skin_loading_marker(const std::string& path) { return read_small_file(path); }

bool write_skin_loading_marker(const std::string& path, const std::string& signature) {
    return write_file_atomically(path, signature);
}

void remove_skin_loading_marker(const std::string& path) {
    const std::wstring wide = to_wide(path);
    if (!wide.empty()) DeleteFileW(wide.c_str());
}

}  // namespace cxxime
