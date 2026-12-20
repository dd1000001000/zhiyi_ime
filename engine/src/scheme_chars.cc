// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// chars.tsv of aux-code scheme packs (cxxime/scheme_chars.h, F8 §2.5, §3.5).

#include <cxxime/scheme_chars.h>

#include <algorithm>
#include <array>
#include <utility>

#include <windows.h>
#include <bcrypt.h>

namespace cxxime {
namespace {

#include "cjk_compatibility_fold.inc"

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

// One code point at `i`, advanced past it; false for anything that is not well-formed UTF-8
// (overlong forms, surrogates, past U+10FFFF, a cut sequence).
bool decode(std::string_view text, std::size_t* i, char32_t* out) {
    const unsigned char lead = static_cast<unsigned char>(text[*i]);
    std::size_t length = 0;
    char32_t value = 0;
    if (lead < 0x80) {
        *out = lead;
        ++*i;
        return true;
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
        return false;
    }
    if (*i + length > text.size()) return false;
    for (std::size_t k = 1; k < length; ++k) {
        const unsigned char c = static_cast<unsigned char>(text[*i + k]);
        if ((c & 0xC0) != 0x80) return false;
        value = (value << 6) | (c & 0x3F);
    }
    static constexpr char32_t kMinimum[] = {0, 0, 0x80, 0x800, 0x10000};
    if (value < kMinimum[length] || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) return false;
    *i += length;
    *out = value;
    return true;
}

// The line of the first byte that is not UTF-8; 0 when all of it is.
std::size_t first_bad_line(std::string_view text) {
    std::size_t line = 1;
    std::size_t i = 0;
    while (i < text.size()) {
        if (text[i] == '\n') ++line;
        char32_t c = 0;
        if (!decode(text, &i, &c)) return line;
    }
    return 0;
}

bool private_use(char32_t c) {
    return (c >= 0xE000 && c <= 0xF8FF) || (c >= 0xF0000 && c <= 0xFFFFD) || (c >= 0x100000 && c <= 0x10FFFD);
}

// Why a line was skipped, in the order of the report.
enum Reason : int { kTooLong, kNotOneCharacter, kBadCharacter, kNotChinese, kNoCode, kBadCode, kReasonCount };
const char* const kReasonNames[kReasonCount] = {
    "line longer than 1 KB", "not one character", "U+FFFD, private use or control character",
    "not a Chinese character", "no code", "a code with keys outside the alphabet"};

}  // namespace

const AuxCharsEntry* AuxCharsTable::find(char32_t character) const {
    const auto it = index_.find(character);
    return it == index_.end() ? nullptr : &entries_[it->second];
}

bool is_aux_han(char32_t c) {
    static constexpr std::pair<char32_t, char32_t> kRanges[] = {
        {0x3007, 0x3007},    // 〇 (the engine counts it as Chinese)
        {0x3400, 0x4DBF},    // extension A
        {0x4E00, 0x9FFF},    // unified ideographs
        {0x20000, 0x2A6DF},  // B
        {0x2A700, 0x2B73F},  // C
        {0x2B740, 0x2B81F},  // D
        {0x2B820, 0x2CEAF},  // E
        {0x2CEB0, 0x2EBEF},  // F
        {0x2EBF0, 0x2EE5F},  // I
        {0x30000, 0x3134F},  // G
        {0x31350, 0x323AF},  // H
        {0x323B0, 0x3347F},  // J (Unicode 17; rime-ice has a few of them)
    };
    for (const auto& [low, high] : kRanges) {
        if (c >= low && c <= high) return true;
    }
    return std::find(std::begin(kUnifiedInCompatibilityBlock), std::end(kUnifiedInCompatibilityBlock), c) !=
           std::end(kUnifiedInCompatibilityBlock);
}

char32_t fold_cjk_compatibility(char32_t c) {
    const auto it = std::lower_bound(std::begin(kCjkCompatibilityFold), std::end(kCjkCompatibilityFold),
                                     std::pair<char32_t, char32_t>{c, 0},
                                     [](const auto& a, const auto& b) { return a.first < b.first; });
    return it != std::end(kCjkCompatibilityFold) && it->first == c ? it->second : c;
}

bool read_aux_chars(std::string_view text, const AuxCodeSpec& spec, AuxCharsKind kind, AuxCharsTable* table,
                    SchemeReport* report, const AuxCharsLimits& limits) {
    const std::string file = kind == AuxCharsKind::kData ? "chars.tsv" : "aux_user.tsv";
    const std::size_t errors_before = report->error_count();
    if (text.size() > limits.max_bytes) {
        report->error("scheme.err_too_big", {std::to_string(text.size()) + " bytes", "64 MB"}, file);
        return false;
    }
    if (const std::size_t line = first_bad_line(text)) {
        report->error("scheme.err_encoding", {file, std::to_string(line)}, file + ":" + std::to_string(line));
        return false;
    }
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    if (spec.max_code_len < 1 || spec.alphabet.empty()) {
        report->error("scheme.err_field", {"/aux_code", "no alphabet or max_code_len"}, file);
        return false;
    }
    bool in_alphabet[256] = {};
    for (const char c : spec.alphabet) in_alphabet[static_cast<unsigned char>(c)] = true;
    const std::size_t max_length = static_cast<std::size_t>(spec.max_code_len);

    AuxCharsTable::Stats& stats = table->stats_;
    const std::size_t chars_before = stats.chars;
    const std::size_t truncated_before = stats.truncated, folded_before = stats.folded, dropped_before = stats.dropped;
    std::array<std::size_t, kReasonCount> skipped = {};
    std::array<std::vector<std::string>, kReasonCount> examples;
    std::size_t lines = 0;
    std::size_t line_number = 0;
    std::vector<std::pair<std::string, bool>> items;  // (code, remove)

    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(start, end - start);
        start = end + 1;
        ++line_number;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        const std::string_view t = trim(line);
        if (t.empty() || t.front() == '#') {
            if (end == text.size()) break;
            continue;
        }
        if (++lines > limits.max_lines) {
            report->error("scheme.err_too_big",
                          {std::to_string(lines) + " lines", std::to_string(limits.max_lines) + " lines"}, file);
            return false;
        }
        ++stats.lines;
        const auto skip = [&](Reason reason) {
            ++skipped[reason];
            ++stats.skipped;
            if (examples[reason].size() < 3) {
                std::string shown(line.substr(0, 60));
                examples[reason].push_back(std::to_string(line_number) + ": " + shown);
            }
        };
        if (line.size() > limits.max_line_bytes) {
            skip(kTooLong);
        } else {
            std::vector<std::string_view> fields = split(line, '\t');
            if (fields.size() == 1) {
                // No tab: "字=码" or "字 码" (issue #91: tables of rime-lua-aux-code dropped in as they are).
                const std::string_view t = trim(line);
                std::size_t n = 0;
                char32_t c = 0;
                if (!t.empty() && decode(t, &n, &c) && n < t.size() && (t[n] == '=' || t[n] == ' ')) {
                    fields = {t.substr(0, n), t.substr(n + 1)};
                }
            }
            const std::string_view first = trim(fields[0]);
            std::size_t i = 0;
            char32_t character = 0;
            Reason reason = kReasonCount;
            if (first.empty() || !decode(first, &i, &character) || i != first.size()) {
                reason = kNotOneCharacter;
            } else if (character == 0xFFFD || private_use(character) || character < 0x20 ||
                       (character >= 0x7F && character <= 0x9F)) {
                reason = kBadCharacter;
            } else {
                const char32_t folded = fold_cjk_compatibility(character);
                if (folded != character) {
                    ++stats.folded;
                    character = folded;
                }
                if (!is_aux_han(character)) reason = kNotChinese;
            }
            const std::string_view codes_field = fields.size() >= 2 ? trim(fields[1]) : std::string_view();
            if (reason == kReasonCount && codes_field.empty()) reason = kNoCode;
            items.clear();
            if (reason == kReasonCount) {
                for (std::string_view item : split(codes_field, ',')) {
                    item = trim(item);
                    bool remove = false;
                    if (kind == AuxCharsKind::kSupplement && !item.empty() && item.front() == '-') {
                        remove = true;
                        item.remove_prefix(1);
                    }
                    if (item.empty() || std::any_of(item.begin(), item.end(), [&](char c) {
                            return !in_alphabet[static_cast<unsigned char>(c)];
                        })) {
                        reason = kBadCode;
                        break;
                    }
                    if (item.size() > max_length) {
                        item = item.substr(0, max_length);
                        ++stats.truncated;
                    }
                    items.emplace_back(std::string(item), remove);
                }
            }
            if (reason != kReasonCount) {
                skip(reason);
            } else {
                auto found = table->index_.find(character);
                const bool any_add = std::any_of(items.begin(), items.end(), [](const auto& item) { return !item.second; });
                if (found == table->index_.end() && any_add) {
                    found = table->index_.emplace(character, table->entries_.size()).first;
                    table->entries_.push_back({character, {}, {}});
                }
                if (found != table->index_.end()) {
                    AuxCharsEntry& entry = table->entries_[found->second];
                    for (const auto& [code, remove] : items) {
                        const auto at = std::find(entry.codes.begin(), entry.codes.end(), code);
                        if (remove) {
                            if (at != entry.codes.end()) {
                                entry.codes.erase(at);
                                ++stats.removed;
                                --table->total_codes_;
                            }
                        } else if (at == entry.codes.end()) {
                            if (entry.codes.size() >= limits.max_codes_per_char) {
                                ++stats.dropped;
                            } else {
                                entry.codes.push_back(code);
                                if (++table->total_codes_ > limits.max_total_codes) {
                                    report->error("scheme.err_too_big",
                                                  {std::to_string(table->total_codes_) + " codes",
                                                   std::to_string(limits.max_total_codes) + " codes"},
                                                  file);
                                    return false;
                                }
                            }
                        }
                    }
                    if (spec.hint_column && entry.hint.empty() && fields.size() >= 3) {
                        entry.hint = std::string(trim(fields[2]));
                    }
                }
                ++stats.chars;
            }
        }
        if (end == text.size()) break;
    }

    for (int r = 0; r < kReasonCount; ++r) {
        if (skipped[r] == 0) continue;
        std::string shown = kReasonNames[r];
        for (const std::string& example : examples[r]) shown += "; " + example;
        report->warning("scheme.warn_skipped", {std::to_string(skipped[r]), shown}, file);
    }
    if (stats.truncated > truncated_before) {
        report->warning("scheme.warn_truncated",
                        {std::to_string(stats.truncated - truncated_before), std::to_string(max_length)}, file);
    }
    if (stats.folded > folded_before) {
        report->warning("scheme.warn_compat_folded", {std::to_string(stats.folded - folded_before)}, file);
    }
    if (stats.dropped > dropped_before) {
        report->warning("scheme.warn_codes_dropped",
                        {std::to_string(stats.dropped - dropped_before), std::to_string(limits.max_codes_per_char)},
                        file);
    }
    if (kind == AuxCharsKind::kData) {
        if (stats.chars == chars_before) {
            report->error("scheme.err_no_rows", {}, file);
            return false;
        }
        // "Only short codes": one code a character and most of them shorter than the longest
        // (a simple-code table, e.g. Wubi's: typing the full code finds nothing).
        std::size_t single = 0, short_codes = 0, codes = 0;
        for (const AuxCharsEntry& entry : table->entries_) {
            if (entry.codes.size() == 1) ++single;
            for (const std::string& code : entry.codes) {
                ++codes;
                if (code.size() < max_length) ++short_codes;
            }
        }
        if (max_length > 1 && !table->entries_.empty() && single * 20 >= table->entries_.size() * 19 &&
            short_codes * 2 > codes) {
            report->warning("scheme.warn_short_codes", {}, file);
        }
    }
    return report->error_count() == errors_before;
}

std::string sha256_hex(std::string_view bytes) {
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return {};
    unsigned char digest[32] = {};
    BCRYPT_HASH_HANDLE hash = nullptr;
    bool ok = BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) == 0;
    std::size_t done = 0;
    while (ok && done < bytes.size()) {
        const ULONG chunk = static_cast<ULONG>((std::min)(bytes.size() - done, static_cast<std::size_t>(1) << 30));
        ok = BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data() + done)), chunk, 0) == 0;
        done += chunk;
    }
    ok = ok && BCryptFinishHash(hash, digest, sizeof(digest), 0) == 0;
    if (hash) BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (!ok) return {};
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    for (const unsigned char b : digest) {
        out += kHex[b >> 4];
        out += kHex[b & 15];
    }
    return out;
}

bool check_aux_data_hash(std::string_view text, const AuxCodeSpec& spec, SchemeOrigin origin,
                         SchemeReport* report) {
    if (origin != SchemeOrigin::kBuiltin) return true;
    const std::string actual = sha256_hex(text);
    if (spec.data_sha256.empty() || actual != spec.data_sha256) {
        report->error("scheme.err_hash", {spec.data, spec.data_sha256, actual}, spec.data);
        return false;
    }
    return true;
}

}  // namespace cxxime
