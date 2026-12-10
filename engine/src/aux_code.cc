// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Auxiliary codes (cxxime/aux_code.h, F1): the table of shape codes and matching a candidate's
// text against the letters typed after the lead key.

#include <cxxime/aux_code.h>

#include <atomic>
#include <fstream>
#include <iterator>
#include <mutex>
#include <unordered_map>

#include <windows.h>

#include <cxxime/data_path.h>
#include <cxxime/input_limits.h>
#include <cxxime/scheme_chars.h>
#include <cxxime/scheme_package.h>
#include <json.hpp>

namespace cxxime {
namespace {

constexpr std::size_t kMaxFileBytes = 64ULL * 1024ULL * 1024ULL;
constexpr std::size_t kMaxStateBytes = 64ULL * 1024ULL;
constexpr std::size_t kMaxDataCodeLength = 8;  // the data file's longest codes (strokes)
constexpr std::size_t kMaxUserCodeLength = 6;  // the user's files (§5.7)

std::atomic<std::uint64_t> g_next_version{1};
std::mutex g_shared_mutex;
std::shared_ptr<const AuxCodeTable> g_shared;

std::wstring widen(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>((std::max)(0, size)), L'\0');
    if (size > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

std::string narrow(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
                                         nullptr, nullptr);
    std::string out(static_cast<std::size_t>((std::max)(0, size)), '\0');
    if (size > 0) {
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr,
                            nullptr);
    }
    return out;
}

std::string join_path(const std::string& directory, const std::string& name) {
    if (directory.empty()) return name;
    const char last = directory.back();
    return (last == '\\' || last == '/') ? directory + name : directory + "\\" + name;
}

bool file_exists(const std::string& path) {
    const DWORD attributes = GetFileAttributesW(widen(path).c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool read_file(const std::string& path, std::size_t limit, std::string* contents) {
    std::ifstream in(widen(path), std::ios::binary);
    if (!in) return false;
    in.seekg(0, std::ios::end);
    const std::streamoff size = in.tellg();
    if (size < 0 || static_cast<std::uint64_t>(size) > limit) return false;
    in.seekg(0);
    contents->assign(std::istreambuf_iterator<char>(in), {});
    return static_cast<bool>(in) || in.eof();
}

// One code point at `i` (advanced past it); U+FFFD and one byte for broken UTF-8.
char32_t next_code_point(std::string_view text, std::size_t* i) {
    const auto byte = [&](std::size_t k) { return static_cast<unsigned char>(text[k]); };
    const unsigned char lead = byte(*i);
    std::size_t length = 0;
    char32_t value = 0;
    if (lead < 0x80) {
        ++*i;
        return lead;
    } else if ((lead & 0xE0) == 0xC0) {
        length = 2;
        value = lead & 0x1F;
    } else if ((lead & 0xF0) == 0xE0) {
        length = 3;
        value = lead & 0x0F;
    } else if ((lead & 0xF8) == 0xF0) {
        length = 4;
        value = lead & 0x07;
    } else {
        ++*i;
        return 0xFFFD;
    }
    if (*i + length > text.size()) {
        ++*i;
        return 0xFFFD;
    }
    for (std::size_t k = 1; k < length; ++k) {
        const unsigned char c = byte(*i + k);
        if ((c & 0xC0) != 0x80) {
            ++*i;
            return 0xFFFD;
        }
        value = (value << 6) | (c & 0x3F);
    }
    static constexpr char32_t kMinimum[] = {0, 0, 0x80, 0x800, 0x10000};
    if (value < kMinimum[length] || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) {
        ++*i;
        return 0xFFFD;
    }
    *i += length;
    return value;
}

// Chinese characters (CJK unified ideographs, the extensions, the compatibility ones, and 〇).
bool is_han(char32_t c) {
    return c == 0x3007 || (c >= 0x3400 && c <= 0x4DBF) || (c >= 0x4E00 && c <= 0x9FFF) ||
           (c >= 0xF900 && c <= 0xFAFF) || (c >= 0x20000 && c <= 0x2FA1F) || (c >= 0x30000 && c <= 0x323AF);
}

// Letters and digits of other scripts: a text ending in one does not end in a Chinese character.
// Everything else (punctuation, spaces, symbols, emoji) is passed over.
bool is_word_character(char32_t c) {
    if (c < 0x80) return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    return (c >= 0xFF10 && c <= 0xFF19) || (c >= 0xFF21 && c <= 0xFF3A) || (c >= 0xFF41 && c <= 0xFF5A) ||
           (c >= 0x00C0 && c <= 0x024F && c != 0x00D7 && c != 0x00F7) || (c >= 0x0370 && c <= 0x052F) ||
           (c >= 0x3040 && c <= 0x30FA) || (c >= 0x1100 && c <= 0x11FF) || (c >= 0xAC00 && c <= 0xD7AF);
}

bool is_code_letters(std::string_view code) {
    if (code.empty()) return false;
    for (const char c : code) {
        if (c < 'a' || c > 'z') return false;
    }
    return true;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

std::vector<std::string_view> split(std::string_view s, char separator) {
    std::vector<std::string_view> parts;
    std::size_t start = 0;
    while (true) {
        const std::size_t end = s.find(separator, start);
        if (end == std::string_view::npos) {
            parts.push_back(s.substr(start));
            return parts;
        }
        parts.push_back(s.substr(start, end - start));
        start = end + 1;
    }
}

// Calls `line(text)` for each line that is not blank or a comment; a BOM at the start is dropped.
template <class Line>
void for_each_line(std::string_view text, Line&& line) {
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    for (std::string_view l : split(text, '\n')) {
        if (!l.empty() && l.back() == '\r') l.remove_suffix(1);
        const std::string_view t = trim(l);
        if (t.empty() || t.front() == '#') continue;
        line(l);
    }
}

// The one character of a field; false when it is not exactly one (non-ASCII) code point.
bool single_character(std::string_view field, char32_t* out) {
    field = trim(field);
    if (field.empty()) return false;
    std::size_t i = 0;
    const char32_t c = next_code_point(field, &i);
    if (i != field.size() || c < 0x80 || c == 0xFFFD) return false;
    *out = c;
    return true;
}

struct CodeItem {
    std::string code;
    bool remove = false;
};

// "gz,gc" (or "-gz,gq" when removing is allowed). An empty field is no code (true); an empty or
// bad item fails the whole field.
bool parse_codes(std::string_view field, std::size_t max_length, bool allow_remove,
                 std::vector<CodeItem>* out) {
    out->clear();
    field = trim(field);
    if (field.empty()) return true;
    for (std::string_view item : split(field, ',')) {
        item = trim(item);
        CodeItem code;
        if (allow_remove && !item.empty() && item.front() == '-') {
            code.remove = true;
            item.remove_prefix(1);
        }
        if (!is_code_letters(item) || item.size() > max_length) return false;
        code.code.assign(item.data(), item.size());
        out->push_back(std::move(code));
    }
    return true;
}

}  // namespace

// ---- Schemes ----

std::size_t aux_code_max_length(AuxScheme scheme) {
    switch (scheme) {
    case AuxScheme::kComponents: return 2;
    case AuxScheme::kWubi: return 4;
    case AuxScheme::kStrokes: return 8;
    case AuxScheme::kUser: return 6;
    case AuxScheme::kCustom: {
        // An imported pack: its own length (the table the server loaded for it).
        const std::shared_ptr<const AuxCodeTable> table = AuxCodeTable::shared();
        return table && table->max_code_length() > 0 ? table->max_code_length() : 24;
    }
    }
    return 0;
}

bool parse_aux_scheme(std::string_view name, AuxScheme* out) {
    static constexpr std::pair<const char*, AuxScheme> kNames[] = {
        {"components", AuxScheme::kComponents},
        {"wubi", AuxScheme::kWubi},
        {"strokes", AuxScheme::kStrokes},
        {"user", AuxScheme::kUser},
    };
    for (const auto& [text, scheme] : kNames) {
        if (name == text) {
            *out = scheme;
            return true;
        }
    }
    SchemeRef ref;
    if (parse_scheme_ref(name, &ref) && ref.custom) {  // an imported pack (F8)
        *out = AuxScheme::kCustom;
        return true;
    }
    return false;
}

const char* aux_scheme_name(AuxScheme scheme) {
    switch (scheme) {
    case AuxScheme::kComponents: return "components";
    case AuxScheme::kWubi: return "wubi";
    case AuxScheme::kStrokes: return "strokes";
    case AuxScheme::kUser: return "user";
    case AuxScheme::kCustom: return "custom";
    }
    return "";
}

bool parse_aux_match_mode(std::string_view name, AuxMatchMode* out) {
    if (name == "last") {
        *out = AuxMatchMode::kLast;
        return true;
    }
    if (name == "any") {
        *out = AuxMatchMode::kAny;
        return true;
    }
    return false;
}

// ---- Files ----

std::string aux_code_directory() { return user_data_path(kAuxCodeFolder); }

std::string aux_data_file_name(int version) { return "aux_chars.v" + std::to_string(version) + ".tsv"; }

bool parse_aux_data_file_name(std::string_view name, int* version) {
    constexpr std::string_view kPrefix = "aux_chars.v";
    constexpr std::string_view kSuffix = ".tsv";
    if (name.size() <= kPrefix.size() + kSuffix.size() || name.substr(0, kPrefix.size()) != kPrefix ||
        name.substr(name.size() - kSuffix.size()) != kSuffix) {
        return false;
    }
    const std::string_view digits = name.substr(kPrefix.size(), name.size() - kPrefix.size() - kSuffix.size());
    if (digits.empty() || digits.size() > 9) return false;
    int value = 0;
    for (const char c : digits) {
        if (c < '0' || c > '9') return false;
        value = value * 10 + (c - '0');
    }
    if (value < 1) return false;
    *version = value;
    return true;
}

std::string find_aux_data_file(const std::string& directory, int* version) {
    if (directory.empty()) return {};
    // state.json first (written by Settings when it installs a version).
    std::string state;
    if (read_file(join_path(directory, kAuxCodeStateFile), kMaxStateBytes, &state)) {
        const nlohmann::json json = nlohmann::json::parse(state, nullptr, false);
        if (json.is_object()) {
            std::string name;
            if (json.contains("file") && json["file"].is_string()) {
                name = json["file"].get<std::string>();
            } else if (json.contains("version") && json["version"].is_number_integer()) {
                const auto value = json["version"].get<long long>();
                if (value >= 1 && value <= 999999999) name = aux_data_file_name(static_cast<int>(value));
            }
            int named = 0;
            if (!name.empty() && parse_aux_data_file_name(name, &named) &&
                file_exists(join_path(directory, name))) {
                if (version) *version = named;
                return join_path(directory, name);
            }
        }
    }
    // Else the highest version there.
    WIN32_FIND_DATAW data = {};
    HANDLE find = FindFirstFileW(widen(join_path(directory, "aux_chars.v*.tsv")).c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) return {};
    int best = 0;
    std::string best_name;
    do {
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        const std::string name = narrow(data.cFileName);
        int value = 0;
        if (parse_aux_data_file_name(name, &value) && value > best) {
            best = value;
            best_name = name;
        }
    } while (FindNextFileW(find, &data));
    FindClose(find);
    if (best_name.empty()) return {};
    if (version) *version = best;
    return join_path(directory, best_name);
}

// ---- The table ----

// Codes by character while the files are read.
struct AuxCodeTable::Builder {
    std::unordered_map<char32_t, std::vector<std::string>> codes[kAuxSchemeCount];

    void add(AuxScheme scheme, char32_t character, const std::string& code) {
        auto& list = codes[static_cast<int>(scheme)][character];
        if (std::find(list.begin(), list.end(), code) == list.end()) list.push_back(code);
    }
    void remove(AuxScheme scheme, char32_t character, const std::string& code) {
        auto& map = codes[static_cast<int>(scheme)];
        const auto it = map.find(character);
        if (it == map.end()) return;
        auto& list = it->second;
        list.erase(std::remove(list.begin(), list.end(), code), list.end());
    }
};

AuxCodeTable::AuxCodeTable() : version_(g_next_version.fetch_add(1)) {}

std::shared_ptr<const AuxCodeTable> AuxCodeTable::parse(const AuxCodeFiles& files) {
    std::shared_ptr<AuxCodeTable> table(new AuxCodeTable());
    Builder builder;
    std::vector<CodeItem> items;

    // aux_chars.v<N>.tsv: char, components, wubi, strokes (later columns ignored).
    AuxFileStats& data = table->stats_[static_cast<int>(AuxCodeSource::kData)];
    data.present = files.data_present || !files.data.empty();
    for_each_line(files.data, [&](std::string_view line) {
        const std::vector<std::string_view> fields = split(line, '\t');
        char32_t character = 0;
        if (fields.size() < 2 || !single_character(fields[0], &character)) {
            ++data.skipped;
            return;
        }
        std::vector<CodeItem> columns[kAuxBuiltinSchemeCount];
        bool any = false;
        for (int s = 0; s < kAuxBuiltinSchemeCount; ++s) {
            const std::size_t column = static_cast<std::size_t>(s) + 1;
            if (column >= fields.size()) break;
            if (!parse_codes(fields[column], kMaxDataCodeLength, false, &columns[s])) {
                ++data.skipped;
                return;
            }
            any = any || !columns[s].empty();
        }
        if (!any) {
            ++data.skipped;
            return;
        }
        for (int s = 0; s < kAuxBuiltinSchemeCount; ++s) {
            for (const CodeItem& item : columns[s]) builder.add(static_cast<AuxScheme>(s), character, item.code);
        }
        ++data.chars;
    });
    if (!files.data.empty() && data.chars == 0) return nullptr;  // not a data file: a broken download
    if (data.chars > 0) table->data_version_ = files.data_version;

    // The user's files: char<TAB>codes.
    const auto read_user = [&](std::string_view text, AuxCodeSource source, AuxScheme scheme, bool supplement) {
        AuxFileStats& stats = table->stats_[static_cast<int>(source)];
        for_each_line(text, [&](std::string_view line) {
            const std::vector<std::string_view> fields = split(line, '\t');
            char32_t character = 0;
            if (fields.size() < 2 || !single_character(fields[0], &character) ||
                !parse_codes(fields[1], kMaxUserCodeLength, supplement, &items) || items.empty()) {
                ++stats.skipped;
                return;
            }
            for (const CodeItem& item : items) {
                if (item.remove) {
                    builder.remove(scheme, character, item.code);
                } else {
                    builder.add(scheme, character, item.code);
                }
            }
            ++stats.chars;
        });
    };
    table->stats_[static_cast<int>(AuxCodeSource::kUser)].present = files.user_present || !files.user.empty();
    read_user(files.user, AuxCodeSource::kUser, AuxScheme::kUser, false);
    for (int s = 0; s < kAuxBuiltinSchemeCount; ++s) {
        table->stats_[s].present = files.supplements_present[s] || !files.supplements[s].empty();
        read_user(files.supplements[s], static_cast<AuxCodeSource>(s), static_cast<AuxScheme>(s), true);
    }

    pack_codes(table.get(), &builder);
    return table;
}

std::shared_ptr<const AuxCodeTable> AuxCodeTable::load(const std::string& directory,
                                                       const std::string& fallback_directory) {
    AuxCodeFiles files;
    std::string data_path = find_aux_data_file(directory, &files.data_version);
    if (data_path.empty()) data_path = find_aux_data_file(fallback_directory, &files.data_version);
    if (!data_path.empty()) {
        if (!read_file(data_path, kMaxFileBytes, &files.data)) return nullptr;
        files.data_present = true;
    }
    if (!directory.empty()) {
        const auto read_user = [&](const char* name, std::string* text, bool* present) {
            const std::string path = join_path(directory, name);
            if (!file_exists(path)) return true;
            *present = true;
            return read_file(path, kMaxFileBytes, text);
        };
        if (!read_user(kAuxUserFile, &files.user, &files.user_present)) return nullptr;
        for (int s = 0; s < kAuxBuiltinSchemeCount; ++s) {
            if (!read_user(kAuxUserSupplementFiles[s], &files.supplements[s], &files.supplements_present[s])) {
                return nullptr;
            }
        }
    }
    return parse(files);
}

std::shared_ptr<const AuxCodeTable> AuxCodeTable::shared() {
    std::lock_guard<std::mutex> lock(g_shared_mutex);
    return g_shared;
}

void AuxCodeTable::set_shared(std::shared_ptr<const AuxCodeTable> table) {
    std::lock_guard<std::mutex> lock(g_shared_mutex);
    g_shared = std::move(table);
}

bool AuxCodeTable::ready(AuxScheme scheme) const {
    if (!scheme_ref_.empty()) return !failed() && scheme == pack_scheme_ && size(scheme) > 0;  // a pack table
    if (scheme == AuxScheme::kUser) return size(scheme) > 0;
    return stats(AuxCodeSource::kData).chars > 0 && size(scheme) > 0;
}

std::size_t AuxCodeTable::size(AuxScheme scheme) const {
    return schemes_[static_cast<int>(scheme)].chars.size();
}

int AuxCodeTable::find(const SchemeCodes& scheme, char32_t character) const {
    const auto it = std::lower_bound(scheme.chars.begin(), scheme.chars.end(), character);
    if (it == scheme.chars.end() || *it != character) return -1;
    return static_cast<int>(it - scheme.chars.begin());
}

std::vector<std::string_view> AuxCodeTable::codes(char32_t character, AuxScheme scheme) const {
    std::vector<std::string_view> out;
    const SchemeCodes& codes = schemes_[static_cast<int>(scheme)];
    const int index = find(codes, character);
    if (index < 0) return out;
    for (std::uint32_t k = codes.first[index]; k < codes.first[index + 1]; ++k) {
        out.emplace_back(text_.data() + codes.codes[k].first, codes.codes[k].second);
    }
    return out;
}

int AuxCodeTable::match_character(char32_t character, std::string_view aux, AuxScheme scheme,
                                  std::string_view* code) const {
    const SchemeCodes& codes = schemes_[static_cast<int>(scheme)];
    const int index = find(codes, character);
    if (index < 0) return -1;
    int best = -1;
    for (std::uint32_t k = codes.first[index]; k < codes.first[index + 1]; ++k) {
        const std::string_view value(text_.data() + codes.codes[k].first, codes.codes[k].second);
        if (value.size() < aux.size() || value.compare(0, aux.size(), aux) != 0) continue;
        if (value.size() == aux.size()) {
            *code = value;
            return 0;
        }
        if (best < 0) {
            *code = value;
            best = 1;
        }
    }
    return best;
}

AuxMatch AuxCodeTable::match(std::string_view text, std::string_view aux, AuxScheme scheme,
                             AuxMatchMode mode) const {
    AuxMatch result;
    if (aux.empty()) {
        result.matched = true;
        return result;
    }
    if (!is_code_letters(aux)) return result;

    // The last letter, digit or Chinese character (kLast's pick when Chinese); with kAny, the best
    // other Chinese character on the way (a later one on a tie).
    char32_t last = 0;
    std::size_t last_offset = 0;
    std::size_t last_length = 0;
    AuxMatch other;
    int other_tier = 4;
    for (std::size_t i = 0; i < text.size();) {
        const std::size_t start = i;
        const char32_t c = next_code_point(text, &i);
        const bool han = is_han(c);
        if (!han && !is_word_character(c)) continue;
        last = han ? c : 0;
        last_offset = start;
        last_length = i - start;
        if (!han || mode != AuxMatchMode::kAny) continue;
        std::string_view code;
        const int tier = match_character(c, aux, scheme, &code);
        if (tier >= 0 && tier + 2 <= other_tier) {
            other_tier = tier + 2;
            other.matched = true;
            other.character = c;
            other.offset = start;
            other.length = i - start;
            other.code = code;
            other.exact = tier == 0;
            other.tier = other_tier;
        }
    }
    if (last != 0) {
        std::string_view code;
        const int tier = match_character(last, aux, scheme, &code);
        if (tier >= 0) {
            result.matched = true;
            result.character = last;
            result.offset = last_offset;
            result.length = last_length;
            result.code = code;
            result.exact = tier == 0;
            result.last = true;
            result.tier = tier;
            return result;
        }
    }
    return mode == AuxMatchMode::kAny ? other : result;
}

std::string aux_code_hint_with(std::string_view hint, std::string_view typed) {
    if (hint.empty()) return std::string(typed);
    if (typed.empty()) return std::string(hint);
    std::string merged(hint);
    merged.append(" · ").append(typed);  // as the other merged hints
    // The comment keeps a terminating NUL (candidate_presentation, ui): less than its capacity.
    if (merged.size() < kCandidateCommentCapacity) return merged;
    return std::string(typed);
}

// ---- Scheme packs (F8 §2.5, §4.4) ----

namespace {

constexpr std::size_t kMaxCustomCodeLength = 24;  // the format's max_code_len

// A regular file, not a link or junction (nor its folder), at most `limit` bytes; false with the
// reason in *error ("" when it is simply not there).
bool read_pack_file(const std::string& path, std::size_t limit, std::string* text, std::string* error) {
    text->clear();
    error->clear();
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(widen(path).c_str(), GetFileExInfoStandard, &data)) return false;
    if (data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) {
        *error = "scheme.err_not_package: not a plain file";
        return false;
    }
    const std::size_t slash = path.find_last_of("\\/");
    if (slash != std::string::npos) {
        const DWORD folder = GetFileAttributesW(widen(path.substr(0, slash)).c_str());
        if (folder != INVALID_FILE_ATTRIBUTES && (folder & FILE_ATTRIBUTE_REPARSE_POINT)) {
            *error = "scheme.err_not_package: the folder is a link";
            return false;
        }
    }
    const std::uint64_t size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    if (size > limit) {
        *error = "scheme.err_too_big: " + std::to_string(size) + " bytes";
        return false;
    }
    if (!read_file(path, limit, text)) {
        *error = "scheme.err_not_package: cannot read the file";
        return false;
    }
    return true;
}

bool is_builtin_aux_id(std::string_view id) { return id == "components" || id == "wubi" || id == "strokes"; }

}  // namespace

AuxPackRoots default_aux_pack_roots() {
    AuxPackRoots roots;
    roots.builtin = aux_code_directory();
    roots.builtin_fallback = join_path(data_dir(), kAuxCodeFolder);
    roots.custom = user_data_path("schemes\\aux_code");
    return roots;
}

std::vector<std::string> aux_pack_folders(std::string_view configured, const AuxPackRoots& roots) {
    std::vector<std::string> folders;
    if (!roots.builtin.empty()) folders.push_back(roots.builtin);
    if (!roots.builtin_fallback.empty()) folders.push_back(roots.builtin_fallback);
    SchemeRef ref;
    if (parse_scheme_ref(configured, &ref) && ref.custom && !roots.custom.empty()) {
        folders.push_back(join_path(roots.custom, ref.id));
    }
    return folders;
}

void AuxCodeTable::pack_codes(AuxCodeTable* table, Builder* builder) {
    // Packed: per scheme the characters in order, each with its codes in the table's text.
    for (int s = 0; s < kAuxSchemeCount; ++s) {
        std::vector<char32_t> characters;
        characters.reserve(builder->codes[s].size());
        for (const auto& [character, list] : builder->codes[s]) {
            if (!list.empty()) characters.push_back(character);
        }
        std::sort(characters.begin(), characters.end());
        SchemeCodes& out = table->schemes_[s];
        out.chars = characters;
        out.first.reserve(characters.size() + 1);
        for (const char32_t character : characters) {
            out.first.push_back(static_cast<std::uint32_t>(out.codes.size()));
            for (const std::string& code : builder->codes[s][character]) {
                out.codes.emplace_back(static_cast<std::uint32_t>(table->text_.size()),
                                       static_cast<std::uint8_t>(code.size()));
                table->text_ += code;
            }
        }
        out.first.push_back(static_cast<std::uint32_t>(out.codes.size()));
        builder->codes[s].clear();
    }
}

std::shared_ptr<const AuxCodeTable> AuxCodeTable::load_scheme(std::string_view configured,
                                                              const AuxPackRoots& roots) {
    std::shared_ptr<AuxCodeTable> table(new AuxCodeTable());
    table->scheme_ref_ = std::string(configured);
    const auto fail = [&](std::string why) {
        table->load_error_ = why.empty() ? std::string("scheme.err_load_failed") : std::move(why);
        return table;
    };
    AuxScheme slot = AuxScheme::kComponents;
    if (!parse_aux_scheme(configured, &slot)) {
        SchemeRef ref;
        return fail(parse_scheme_ref(configured, &ref) ? "scheme.err_load_failed: no such built-in scheme"
                                                       : "scheme.err_field: not a scheme id");
    }
    table->pack_scheme_ = slot;

    SchemeRef ref;
    parse_scheme_ref(configured, &ref);
    AuxCodeSpec spec;
    SchemeOrigin origin = SchemeOrigin::kBuiltin;
    std::string data, error;
    if (slot == AuxScheme::kUser) {
        // "user": aux_user.tsv with a manifest of our own (a-z, 6 letters).
        spec.alphabet = "abcdefghijklmnopqrstuvwxyz";
        spec.max_code_len = static_cast<int>(kMaxUserCodeLength);
        origin = SchemeOrigin::kImported;
        if (!read_pack_file(join_path(roots.builtin, kAuxUserFile), kMaxFileBytes, &data, &error)) {
            if (!error.empty()) return fail(error);
            table->max_code_length_ = kMaxUserCodeLength;
            return table;  // no table of the user's: no data
        }
    } else {
        std::string manifest_text;
        std::string data_path;
        SchemeParseOptions options;
        options.folder_id = ref.id;
        if (slot == AuxScheme::kCustom) {
            origin = SchemeOrigin::kImported;
            const std::string folder = roots.custom.empty() ? std::string() : join_path(roots.custom, ref.id);
            if (folder.empty() ||
                !read_pack_file(join_path(folder, "scheme.json"), kSchemeJsonMaxBytes, &manifest_text, &error)) {
                return fail(error.empty() ? "scheme.err_load_failed: the imported scheme is not there" : error);
            }
            data_path = join_path(folder, "chars.tsv");
        } else {
            // Built in: the program's (the installer's), else one an older version downloaded
            // into the user's folder (left there, read only when the program's is missing).
            for (const std::string& root : {roots.builtin_fallback, roots.builtin}) {
                if (root.empty()) continue;
                const std::string path = join_path(root, flat_scheme_file_name(ref.id, "scheme.json"));
                if (read_pack_file(path, kSchemeJsonMaxBytes, &manifest_text, &error)) {
                    data_path = join_path(root, flat_scheme_file_name(ref.id, "chars.tsv"));
                    break;
                }
                if (!error.empty()) return fail(error);
            }
            if (data_path.empty()) {
                // No pack: the column of the release's aux_chars.v<N>.tsv (before the packs).
                const auto legacy = load(roots.builtin, roots.builtin_fallback);
                if (!legacy || !legacy->ready(slot)) {
                    table->max_code_length_ = aux_code_max_length(slot);
                    return table;  // no data (an incomplete install)
                }
                Builder builder;
                for (const char32_t c : legacy->schemes_[static_cast<int>(slot)].chars) {
                    for (const std::string_view code : legacy->codes(c, slot)) {
                        builder.codes[static_cast<int>(slot)][c].emplace_back(code);
                    }
                }
                table->data_version_ = legacy->data_version();
                table->stats_[static_cast<int>(AuxCodeSource::kData)] = legacy->stats(AuxCodeSource::kData);
                table->stats_[static_cast<int>(slot)] = legacy->stats(static_cast<AuxCodeSource>(slot));
                table->max_code_length_ = aux_code_max_length(slot);
                pack_codes(table.get(), &builder);
                return table;
            }
        }
        options.origin = origin;
        SchemeManifest manifest;
        SchemeReport report;
        if (!parse_scheme_manifest(manifest_text, options, &manifest, &report)) return fail(report.summary());
        if (manifest.kind != SchemeKind::kAuxCode) return fail("scheme.err_field: kind is not aux_code");
        spec = manifest.aux_code;
        if (!read_pack_file(data_path, AuxCharsLimits{}.max_bytes, &data, &error)) {
            return fail(error.empty() ? "scheme.err_load_failed: chars.tsv is not there" : error);
        }
        if (!check_aux_data_hash(data, spec, origin, &report)) return fail(report.summary());
        int version = 0;
        for (const char c : manifest.version) {
            if (c < '0' || c > '9' || version > 99999999) {
                version = 0;
                break;
            }
            version = version * 10 + (c - '0');
        }
        table->data_version_ = version;
    }
    table->max_code_length_ = static_cast<std::size_t>(spec.max_code_len);

    AuxCharsTable chars;
    SchemeReport report;
    if (!read_aux_chars(data, spec, AuxCharsKind::kData, &chars, &report)) return fail(report.summary());
    AuxFileStats& stats = table->stats_[static_cast<int>(AuxCodeSource::kData)];
    stats.present = true;
    stats.chars = chars.stats().chars;
    stats.skipped = chars.stats().skipped;
    // The user's codes for this scheme (aux_user.<id>.tsv); "user" is its own file.
    if (slot != AuxScheme::kUser && !roots.builtin.empty()) {
        std::string supplement;
        if (read_pack_file(join_path(roots.builtin, aux_supplement_file_name(ref)), kMaxFileBytes, &supplement,
                           &error)) {
            SchemeReport ignored;  // a bad line of the user's is skipped, never the scheme
            read_aux_chars(supplement, spec, AuxCharsKind::kSupplement, &chars, &ignored);
            if (slot != AuxScheme::kCustom) table->stats_[static_cast<int>(slot)].present = true;
        }
    }
    Builder builder;
    auto& codes = builder.codes[static_cast<int>(slot)];
    for (const AuxCharsEntry& entry : chars.entries()) {
        auto& list = codes[entry.character];
        for (const std::string& code : entry.codes) {
            if (code.size() <= 255 && std::find(list.begin(), list.end(), code) == list.end()) list.push_back(code);
        }
    }
    pack_codes(table.get(), &builder);
    return table;
}

bool AuxCodeTable::ready_for(std::string_view configured) const {
    AuxScheme scheme = AuxScheme::kComponents;
    if (!parse_aux_scheme(configured, &scheme)) return false;
    if (scheme_ref_.empty()) return scheme != AuxScheme::kCustom && ready(scheme);
    return configured == scheme_ref_ && ready(scheme);
}

}  // namespace cxxime
