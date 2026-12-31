// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "lists_view_model.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>

#include <windows.h>

#include <cxxime/config_skin.h>
#include <cxxime/import_text.h>
#include <cxxime/word_list.h>

namespace cxxime {
namespace settings {
namespace lists {
namespace {

constexpr char kEllipsis[] = "\xE2\x80\xA6";  // …
constexpr char kDot[] = " \xC2\xB7 ";         // " · "
constexpr char kBullet[] = "\n\xE2\x80\xA2 "; // "\n• "
constexpr std::size_t kSchemeIssuesShown = 12;
constexpr std::size_t kImportWarningsShown = 8;

std::string number(std::uint64_t value) { return std::to_string(value); }

// UTF-8 <-> code points (invalid bytes become U+FFFD).
std::u32string decode(const std::string& text) {
    std::u32string out;
    for (std::size_t i = 0; i < text.size();) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        std::size_t length = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 0;
        if (length == 0 || i + length > text.size()) {
            out.push_back(0xFFFD);
            ++i;
            continue;
        }
        char32_t cp = length == 1 ? c : length == 2 ? (c & 0x1F) : length == 3 ? (c & 0x0F) : (c & 0x07);
        bool ok = true;
        for (std::size_t k = 1; k < length; ++k) {
            const unsigned char d = static_cast<unsigned char>(text[i + k]);
            if ((d & 0xC0) != 0x80) ok = false;
            cp = (cp << 6) | (d & 0x3F);
        }
        out.push_back(ok ? cp : 0xFFFD);
        i += ok ? length : 1;
    }
    return out;
}

std::string encode(const std::u32string& text) {
    std::string out;
    for (char32_t cp : text) {
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }
    return out;
}

std::string hex(int colorref) {
    char buffer[8];
    std::snprintf(buffer, sizeof(buffer), "#%02x%02x%02x", colorref & 0xFF, (colorref >> 8) & 0xFF,
                  (colorref >> 16) & 0xFF);
    return buffer;
}

int rgb(int r, int g, int b) { return r | (g << 8) | (b << 16); }

int scheme_color(int value, int otherwise) { return value < 0 ? otherwise : value; }

int color_of(const std::optional<SkinColor>& skin, int otherwise, int under) {
    if (!skin) return otherwise;
    const SkinColor flat = skin_flatten(*skin, SkinColor{static_cast<std::uint8_t>(under & 0xFF),
                                                         static_cast<std::uint8_t>((under >> 8) & 0xFF),
                                                         static_cast<std::uint8_t>((under >> 16) & 0xFF), 255});
    return rgb(flat.r, flat.g, flat.b);
}

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r'; }

}  // namespace

std::string fill(const std::string& text, const std::vector<std::pair<std::string, std::string>>& values) {
    std::string out;
    for (std::size_t i = 0; i < text.size();) {
        if (text[i] == '{') {
            const std::size_t close = text.find('}', i + 1);
            if (close != std::string::npos && close - i <= 16) {
                const std::string name = text.substr(i + 1, close - i - 1);
                const auto found = std::find_if(values.begin(), values.end(),
                                                [&](const auto& value) { return value.first == name; });
                if (found != values.end()) {
                    out += found->second;
                    i = close + 1;
                    continue;
                }
            }
        }
        out += text[i++];
    }
    return out;
}

std::string one_line(const std::string& utf8) {
    std::u32string text = decode(utf8);
    for (char32_t& ch : text) {
        if (ch < 0x20 || (ch >= 0x7F && ch <= 0x9F) || (ch >= 0x2028 && ch <= 0x202E) ||
            (ch >= 0x2066 && ch <= 0x2069)) {
            ch = U' ';
        }
    }
    return encode(text);
}

// ---------------------------------------------------------------- settings

const std::vector<std::string>& paths() {
    static const std::vector<std::string> list = {
        "style.font_point",     "style.layout",         "engine.page_size",     "phrases.enable",
        "phrases.builtin_date", "phrases.builtin_time", "phrases.builtin_week", "style.pinyin_in_candidates",
        "style.expand_on_down",
    };
    return list;
}

nlohmann::json value(const Config& config, const std::string& path) {
    if (path == "style.font_point") {
        if (config.font_size <= kFontXSmall) return "xsmall";
        if (config.font_size <= kFontSmall) return "small";
        if (config.font_size >= kFontXXLarge) return "xxlarge";
        if (config.font_size >= kFontXLarge) return "xlarge";
        if (config.font_size >= kFontLarge) return "large";
        return "medium";
    }
    if (path == "style.layout") return config.layout == "horizontal" ? "horizontal" : "vertical";
    if (path == "style.pinyin_in_candidates") return config.pinyin_in_candidates;
    if (path == "style.expand_on_down") return config.expand_on_down;
    if (path == "engine.page_size") return std::clamp(config.page_size, kMinPageSize, kMaxPageSize);
    if (path == "phrases.enable") return config.phrases.enable;
    if (path == "phrases.builtin_date") return config.phrases.builtin_date;
    if (path == "phrases.builtin_time") return config.phrases.builtin_time;
    if (path == "phrases.builtin_week") return config.phrases.builtin_week;
    return nullptr;
}

bool enabled(const Config& config, const std::string& path) {
    if (path == "phrases.builtin_date" || path == "phrases.builtin_time" || path == "phrases.builtin_week") {
        return config.phrases.enable;
    }
    // Issue #69: the expanded panel is for the horizontal layout only.
    if (path == "style.expand_on_down") return config.layout == "horizontal";
    return std::find(paths().begin(), paths().end(), path) != paths().end();
}

general::SetError set(Config& config, const std::string& path, const nlohmann::json& value) {
    using general::SetError;
    if (std::find(paths().begin(), paths().end(), path) == paths().end()) return SetError::kUnknownPath;
    if (!enabled(config, path)) return SetError::kDisabled;
    if (path == "engine.page_size") {
        if (!value.is_number_integer()) return SetError::kWrongType;
        const int count = value.get<int>();
        if (count < kMinPageSize || count > kMaxPageSize) return SetError::kBadValue;
        config.page_size = count;
        return SetError::kNone;
    }
    if (path.rfind("phrases.", 0) == 0) {
        if (!value.is_boolean()) return SetError::kWrongType;
        const bool on = value.get<bool>();
        if (path == "phrases.enable") config.phrases.enable = on;
        if (path == "phrases.builtin_date") config.phrases.builtin_date = on;
        if (path == "phrases.builtin_time") config.phrases.builtin_time = on;
        if (path == "phrases.builtin_week") config.phrases.builtin_week = on;
        return SetError::kNone;
    }
    if (path == "style.pinyin_in_candidates") {
        if (!value.is_boolean()) return SetError::kWrongType;
        config.pinyin_in_candidates = value.get<bool>();
        return SetError::kNone;
    }
    if (path == "style.expand_on_down") {
        if (!value.is_boolean()) return SetError::kWrongType;
        config.expand_on_down = value.get<bool>();
        return SetError::kNone;
    }
    if (!value.is_string()) return SetError::kWrongType;
    const std::string text = value.get<std::string>();
    if (path == "style.font_point") {
        if (text == "xsmall") config.font_size = kFontXSmall;
        else if (text == "small") config.font_size = kFontSmall;
        else if (text == "medium") config.font_size = kFontMedium;
        else if (text == "large") config.font_size = kFontLarge;
        else if (text == "xlarge") config.font_size = kFontXLarge;
        else if (text == "xxlarge") config.font_size = kFontXXLarge;
        else return SetError::kBadValue;
        return SetError::kNone;
    }
    // style.layout
    if (text != "vertical" && text != "horizontal") return SetError::kBadValue;
    config.layout = text;
    return SetError::kNone;
}

// ---------------------------------------------------------------- skins

SkinLook skin_look(const SkinEntry& entry, const Config& config) {
    std::string base = entry.id == kSkinDarkId ? "moon_dark" : "moon_light";
    const SkinPackage* package = entry.package.get();
    if (package) base = package->base;
    else if (!entry.builtin_look() && !entry.base.empty()) base = entry.base;
    const bool dark = base == "moon_dark";
    int background = dark ? rgb(32, 32, 32) : rgb(255, 255, 255);
    int border = dark ? rgb(70, 70, 70) : rgb(200, 200, 200);
    int text = dark ? rgb(240, 240, 240) : rgb(40, 40, 40);
    int highlight_background = dark ? rgb(0, 95, 184) : rgb(0, 103, 192);
    int highlight_text = rgb(255, 255, 255);
    // A skin takes the colours it does not give from its frozen base (apply_skin_to_config,
    // skin_base_scheme), not from today's themes.json: the built-in looks became glass on 2026-12-09.
    const Config::SchemeColors* frozen = package ? cxxime::skin_base_scheme(base) : nullptr;
    const auto scheme = config.preset_color_schemes.find(base);
    const Config::SchemeColors* base_colors =
        frozen ? frozen : scheme != config.preset_color_schemes.end() ? &scheme->second : nullptr;
    if (base_colors) {
        const Config::SchemeColors& colors = *base_colors;
        background = scheme_color(colors.back_color, background);
        border = scheme_color(colors.border_color, border);
        text = scheme_color(colors.candidate_text_color, text);
        highlight_background = scheme_color(colors.hilited_candidate_back_color, highlight_background);
        highlight_text = scheme_color(colors.hilited_candidate_text_color, highlight_text);
    }
    if (package) {
        // The orientation the box uses (config.layout), as apply_skin_to_config does.
        const SkinColors& colors = package->candidate(config.layout).colors;
        const int under = background;
        background = color_of(colors.background, background, under);
        border = color_of(colors.border, border, background);
        text = color_of(colors.text, text, background);
        highlight_background = color_of(colors.highlight_background, highlight_background, background);
        highlight_text = color_of(colors.highlight_text, highlight_text, highlight_background);
    }
    return {hex(background), hex(border), hex(text), hex(highlight_background), hex(highlight_text)};
}

bool skin_follows(const Config& config) { return config.skin.empty() && config.theme_follow_system; }

std::string skin_mode_id(const Config& config, bool dark) {
    const std::string& skin = dark ? config.skin_dark : config.skin_light;
    if (!skin.empty()) return skin;
    return dark ? kSkinDarkId : kSkinLightId;
}

std::string skin_in_use(const Config& config) {
    if (skin_follows(config)) return {};
    return skin_entry_id(SkinSelection{config.skin, config.theme});
}

std::string skin_diagnostic_text(const SkinDiagnostic& item, bool english) {
    std::string text = english ? item.en : item.zh;
    if (!item.pointer.empty()) text += " (" + item.pointer + ")";
    return text;
}

nlohmann::json skin_rows(const std::vector<SkinEntry>& entries, const Config& config, bool english,
                         const Text& text) {
    struct Row {
        SkinEntry entry;
        std::string name;
        bool missing = false;
    };
    std::vector<Row> rows;
    for (const SkinEntry& entry : entries) {
        Row row;
        row.entry = entry;
        if (entry.builtin_look()) {
            row.name = text(entry.id == kSkinDarkId ? "skin.builtin_dark" : "skin.builtin_light");
        } else {
            row.name = one_line(skin_display_name(entry, english));
            if (row.name.empty()) row.name = entry.id;
        }
        rows.push_back(std::move(row));
    }
    const auto index_of = [&](const std::string& id) {
        for (std::size_t i = 0; i < rows.size(); ++i) {
            if (rows[i].entry.id == id) return static_cast<int>(i);
        }
        return -1;
    };
    // The configured skin (or, while following Windows, each mode's) stays listed when its folder
    // is gone, so saving does not drop it.
    const bool following = skin_follows(config);
    std::vector<std::string> configured = {config.skin};
    if (following) configured = {config.skin_light, config.skin_dark};
    for (const std::string& id : configured) {
        if (id.empty() || index_of(id) >= 0) continue;
        Row row;
        row.entry.id = id;
        row.entry.origin = SkinOrigin::kUser;
        row.entry.ok = false;
        row.missing = true;
        row.name = one_line(id);
        rows.push_back(std::move(row));
    }
    // Two skins of one name are told apart by their folder names.
    for (std::size_t i = 0; i < rows.size(); ++i) {
        for (std::size_t j = i + 1; j < rows.size(); ++j) {
            if (rows[i].name != rows[j].name) continue;
            for (std::size_t k : {i, j}) {
                const std::string suffix = " (" + rows[k].entry.id + ")";
                if (rows[k].name.find(suffix) == std::string::npos) rows[k].name += suffix;
            }
        }
    }
    const std::string in_use = skin_in_use(config);
    const std::string light_id = following ? skin_mode_id(config, false) : std::string();
    const std::string dark_id = following ? skin_mode_id(config, true) : std::string();
    nlohmann::json out = nlohmann::json::array();
    for (const Row& row : rows) {
        const SkinEntry& entry = row.entry;
        const bool builtin = entry.builtin_look();
        nlohmann::json tags = nlohmann::json::array();
        if (entry.id == in_use) tags.push_back({{"text", text("skin.tag_in_use")}, {"kind", "use"}});
        // While following Windows: the look of each mode, built-in or the skin chosen for it.
        const bool for_light = entry.id == light_id;
        const bool for_dark = entry.id == dark_id;
        if (for_light) tags.push_back({{"text", text("skin.tag_light")}, {"kind", "use"}});
        if (for_dark) tags.push_back({{"text", text("skin.tag_dark")}, {"kind", "use"}});
        if (builtin) tags.push_back({{"text", text("skin.tag_builtin")}, {"kind", "plain"}});
        if (entry.origin == SkinOrigin::kPackaged) tags.push_back({{"text", text("skin.tag_packaged")}, {"kind", "plain"}});
        if (row.missing || (!builtin && !entry.ok)) {
            tags.push_back({{"text", text("skin.tag_broken")}, {"kind", "error"}});
        } else if (entry.warnings > 0) {
            tags.push_back({{"text", text("skin.tag_warnings")}, {"kind", "plain"}});
        }
        std::string detail;
        bool error = false;
        if (builtin) {
            detail = text(entry.id == kSkinDarkId ? "skin.builtin_dark_hint" : "skin.builtin_light_hint");
        } else if (row.missing) {
            detail = text("skin.status_missing");
            error = true;
        } else if (!entry.ok) {
            detail = one_line(english ? entry.problem_en : entry.problem_zh);
            error = true;
        } else {
            for (const std::string& part :
                 {entry.author, entry.version.empty() ? std::string() : "v" + entry.version, entry.description}) {
                const std::string line = one_line(part);
                if (line.empty()) continue;
                if (!detail.empty()) detail += kDot;
                detail += line;
            }
        }
        const SkinLook look = skin_look(entry, config);
        const bool can_use = entry.ok && !row.missing;
        out.push_back({
            {"id", entry.id},
            {"name", row.name},
            {"tags", tags},
            {"detail", detail},
            {"error", error},
            {"builtin", builtin},
            {"missing", row.missing},
            {"inUse", entry.id == in_use},
            {"canUse", can_use},
            {"forLight", for_light},
            {"forDark", for_dark},
            // A built-in look is the look of its own mode only (an empty skin_light / skin_dark).
            {"canLight", can_use && entry.id != kSkinDarkId},
            {"canDark", can_use && entry.id != kSkinLightId},
            {"canRename", !row.missing && entry.renamable()},
            {"canDelete", !row.missing && entry.deletable()},
            {"look",
             {{"background", look.background},
              {"border", look.border},
              {"text", look.text},
              {"highlightBackground", look.highlight_background},
              {"highlightText", look.highlight_text}}},
        });
    }
    return out;
}

std::string skin_rename_start(const std::string& shown_name, const std::string& id) {
    const std::string suffix = " (" + id + ")";
    if (shown_name.size() > suffix.size() &&
        shown_name.compare(shown_name.size() - suffix.size(), suffix.size(), suffix) == 0) {
        return shown_name.substr(0, shown_name.size() - suffix.size());
    }
    return shown_name;
}

SkinUse skin_use(const SkinEntry& entry, const Config& config) {
    SkinUse use;
    use.selection = select_skin_entry(entry, SkinSelection{config.skin, config.theme});
    use.patch = skin_selection_patch(use.selection);
    use.patch["theme_follow_system"] = false;
    return use;
}

nlohmann::json skin_mode_patch(const SkinEntry& entry, bool dark) {
    if (entry.id == (dark ? kSkinLightId : kSkinDarkId)) return nullptr;
    return {{dark ? "skin_dark" : "skin_light", entry.builtin_look() ? std::string() : entry.id}};
}

nlohmann::json skin_follow_patch(bool on, const std::vector<SkinEntry>& entries, const Config& config,
                                 bool system_light) {
    if (on) return {{"theme_follow_system", true}, {"skin", ""}};
    const std::string id = skin_mode_id(config, !system_light);
    SkinEntry entry = builtin_skin_entry(!system_light);
    for (const SkinEntry& item : entries) {
        if (item.id == id && item.ok) entry = item;
    }
    return skin_use(entry, config).patch;
}

std::string skin_status_text(bool builtin, bool missing, bool in_use, bool following, const SkinLoadResult& skin,
                             const SkinStatus* reported, bool english, const Text& text) {
    if (builtin) return text(following ? "skin.status_builtin_mode" : "skin.status_builtin");
    if (missing) return text("skin.status_missing");
    if (!skin.ok()) {
        const auto error = std::find_if(skin.diagnostics.begin(), skin.diagnostics.end(),
                                        [](const SkinDiagnostic& item) { return item.error; });
        return fill(text(reported && reported->using_last_good ? "skin.status_last_good" : "skin.status_error"),
                    {{"0", error != skin.diagnostics.end() ? one_line(skin_diagnostic_text(*error, english))
                                                           : std::string()}});
    }
    if (reported && reported->images_disabled && !reported->warnings.empty()) {
        return one_line(skin_diagnostic_text(reported->warnings.back(), english));  // the crash guard's
    }
    if (!skin.diagnostics.empty()) {
        return fill(text("skin.status_warning"), {{"0", one_line(skin_diagnostic_text(skin.diagnostics.front(), english))}});
    }
    if (following) return text(in_use ? "skin.status_mode_in_use" : "skin.status_pick_mode");
    return text(in_use ? "skin.status_in_use" : "skin.status_pick");
}

std::string skin_import_failed_text(const SkinImportResult& result, bool english, const Text& text) {
    std::string reason;
    for (const SkinDiagnostic& item : result.diagnostics) {
        if (!item.error) continue;
        reason = skin_diagnostic_text(item, english);
        break;
    }
    if (reason.empty()) reason = english ? result.error_en : result.error_zh;
    if (reason.empty()) reason = text("skin.import_unknown");
    return fill(text("skin.import_failed"), {{"0", one_line(reason)}});
}

std::string skin_import_done_text(const SkinImportResult& result, bool english, const Text& text) {
    std::string out = fill(text("skin.import_done"), {{"0", result.id}});
    for (const SkinDiagnostic& item : result.diagnostics) {
        if (item.error) continue;
        out += std::string(1, '\n') + fill(text("skin.status_warning"), {{"0", one_line(skin_diagnostic_text(item, english))}});
        break;
    }
    return out;
}

// ---------------------------------------------------------------- phrases

std::string phrase_code(const std::string& typed) {
    std::string code;
    for (char c : typed) code += (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    return code;
}

std::string phrase_text(const std::string& typed) {
    std::string out;
    for (char c : typed) {
        if (c != '\r') out += c;
    }
    while (!out.empty() && (out.back() == '\n' || out.back() == ' ')) out.pop_back();
    return out;
}

std::string phrase_problem(const CustomPhrase& phrase, const std::string& code_before) {
    const bool starts_mode = phrase.code[0] == 'u' || phrase.code[0] == 'v';
    if (!is_valid_custom_phrase_code(phrase.code) || (starts_mode && phrase.code != code_before)) {
        return "phrases.err_code";
    }
    if (phrase.position < 1 || phrase.position > kMaxCustomPhrasePosition) return "phrases.err_position";
    if (!phrase.is_template() && is_blank_custom_phrase(phrase.text)) return "phrases.err_text";
    if (phrase.text.size() > kMaxCustomPhraseBytes) return "phrases.err_too_long";
    return {};
}

std::vector<CustomPhrase> parse_any_phrase_file(const std::string& bytes, PhraseSkips* skips) {
    PhraseSkips sogou_skips;
    PhraseSkips rime_skips;
    std::vector<CustomPhrase> sogou = parse_custom_phrases(bytes, &sogou_skips, true);
    std::vector<CustomPhrase> rime = parse_rime_custom_phrases(bytes, &rime_skips);
    // With as many phrases (none, say), the format that has more of the lines right.
    const bool is_rime =
        rime.size() != sogou.size() ? rime.size() > sogou.size() : rime_skips.bad_row < sogou_skips.bad_row;
    if (skips) *skips = is_rime ? rime_skips : sogou_skips;
    return is_rime ? rime : sogou;
}

static std::string with_phrase_skips(const std::string& imported, const PhraseSkips& skips, const Text& text) {
    if (skips.total() == 0) return imported;
    const std::pair<std::size_t, const char*> counts[] = {{skips.bad_code, "phrases.skip_code"},
                                                          {skips.bad_text, "phrases.skip_text"},
                                                          {skips.bad_row, "phrases.skip_row"},
                                                          {skips.over_limit, "phrases.skip_limit"}};
    std::string reasons;
    for (const auto& [count, key] : counts) {
        if (count == 0) continue;
        if (!reasons.empty()) reasons += text("phrases.skip_separator");
        reasons += fill(text(key), {{"count", number(count)}});
    }
    return fill(text("phrases.imported_skipped"),
                {{"imported", imported}, {"count", number(skips.total())}, {"reasons", reasons}});
}

std::string phrases_imported_text(std::size_t added, std::size_t read, const PhraseSkips& skips, const Text& text) {
    return with_phrase_skips(
        fill(text("phrases.imported"), {{"added", number(added)}, {"read", number(read)}}), skips, text);
}

std::string phrases_not_imported_text(const PhraseSkips& skips, const Text& text) {
    // Only lines of no phrase at all: another kind of file, whose lines are not worth counting.
    const bool phrase_file = skips.total() > skips.bad_row;
    return with_phrase_skips(text("phrases.error_format"), phrase_file ? skips : PhraseSkips{}, text);
}

std::string export_phrases(const std::vector<CustomPhrase>& phrases, bool rime, std::size_t* skipped) {
    std::size_t left_out = 0;
    std::string bytes;
    if (rime) {
        bytes = serialize_rime_custom_phrases(phrases, &left_out);
    } else {
        const std::string utf8 = serialize_custom_phrases(phrases);
        const int length = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
        std::wstring text(static_cast<std::size_t>((std::max)(0, length)), L'\0');
        if (length > 0) MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), text.data(), length);
        bytes = "\xFF\xFE";
        bytes.append(reinterpret_cast<const char*>(text.data()), text.size() * sizeof(wchar_t));
    }
    if (skipped) *skipped = left_out;
    return bytes;
}

bool export_as_rime(const std::wstring& path) {
    if (path.size() < 4) return false;
    std::wstring tail = path.substr(path.size() - 4);
    for (wchar_t& c : tail) c = static_cast<wchar_t>(towlower(c));
    return tail == L".txt";
}

bool read_phrase_file(const std::wstring& path, std::vector<CustomPhrase>* phrases) {
    phrases->clear();
    std::error_code error;
    if (!std::filesystem::exists(path, error)) return true;  // none yet
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    *phrases = parse_custom_phrases(bytes);
    return true;
}

bool write_phrase_file(const std::wstring& path, const std::vector<CustomPhrase>& phrases) {
    std::error_code error;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), error);
    const std::wstring temporary = path + L".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out << "\xEF\xBB\xBF" << serialize_custom_phrases(phrases);
        if (!out) return false;
    }
    return MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

nlohmann::json phrase_rows(const std::vector<CustomPhrase>& phrases, const Text& text) {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_s(&local, &now);
    nlohmann::json rows = nlohmann::json::array();
    for (std::size_t i = 0; i < phrases.size() && i < kMaxPhraseRows; ++i) {
        const CustomPhrase& phrase = phrases[i];
        std::string first = phrase.is_template() ? phrase.outputs.front() : phrase.text;
        if (phrase.program) {
            const auto preview = evaluate_phrase_template(phrase.program, local);
            if (!preview.empty() && !preview.front().empty()) first = preview.front();
        }
        const std::size_t line_end = first.find('\n');
        if (line_end != std::string::npos) first = first.substr(0, line_end) + kEllipsis;
        const std::u32string shown = decode(first);
        if (shown.size() > 40) first = encode(shown.substr(0, 40)) + kEllipsis;
        const auto position = fill(text("phrases.position_n"), {{"n", number(phrase.position)}});
        const auto label = phrase.code + "    " + position + "    " + first;
        rows.push_back({{"i", i}, {"code", phrase.code}, {"position", phrase.position}, {"text", phrase.text},
                        {"first", first}, {"positionText", position},
                        {"removeText", fill(text("phrases.remove_confirm"), {{"phrase", label}})}});
        if (phrase.is_template()) {
            rows.back()["templateVersion"] = 1;
            rows.back()["outputs"] = phrase.outputs;
        }
    }
    return {{"total", phrases.size()}, {"more", phrases.size() > kMaxPhraseRows}, {"rows", rows},
            {"full", phrases.size() >= kMaxCustomPhrases}};
}

// ---------------------------------------------------------------- word lists

// Why words are left out, with an example of each reason, and the tables a Rime dictionary names
// that were not found; "" when there is nothing to say.
static std::string left_out_text(const WordListInfo& list, const Text& text) {
    std::string out;
    if (!list.skips.empty()) out += "\n\n" + text("wordlists.skips");
    for (const WordListSkipInfo& skip : list.skips) {
        out += kBullet + fill(text("wordlists.skip_line"), {{"reason", text("wordlists.skip_" + skip.reason)},
                                                            {"count", number(skip.count)},
                                                            {"example", one_line(skip.example)}});
    }
    if (list.unused_pinyin.count > 0) {
        out += "\n\n" + fill(text("wordlists.unused_pinyin"), {{"count", number(list.unused_pinyin.count)},
                                                               {"example", one_line(list.unused_pinyin.example)}});
    }
    if (!list.missing_tables.empty()) {
        out += "\n\n" + text("wordlists.missing_tables");
        for (const std::string& table : list.missing_tables) out += kBullet + one_line(table);
    }
    return out;
}

std::string word_list_error_text(const WordListControlResult& result, const Text& text) {
    switch (result.error_code) {
    case kWordListErrorFollowerLimit:
        return text("wordlists.mixed_limit");
    case kWordListErrorDuplicate:
        return fill(text("wordlists.error_duplicate"), {{"name", result.existing_name}});
    case kWordListErrorTooMany:
        if (result.list.format == "followers") return fill(text("wordlists.too_many_groups"), {{"count", number(kMaxWordListsPerLanguage)}});
        return fill(text(result.list.language == "en" ? "wordlists.error_too_many_en" : "wordlists.error_too_many_zh"),
                    {{"count", number(kMaxWordListsPerLanguage)}});
    case kWordListErrorStorage:
        return text("wordlists.error_storage");
    case kWordListErrorExtension:
        return text("wordlists.error_extension");
    case kWordListErrorFormat:
        return text("wordlists.error_format");
    case kWordListErrorNoWords:
        return text("wordlists.error_no_words") + left_out_text(result.list, text);
    case kWordListErrorNoPinyin:
        return text("wordlists.error_no_pinyin");
    case kWordListErrorTooLarge:
        return text("wordlists.error_too_large");
    case kWordListErrorNothingNew:
        return word_list_nothing_new_text(result.list, text);
    case ERROR_OPEN_FAILED:
        return text("wordlists.error_open");
    default:
        return text("wordlists.error_failed");
    }
}

std::string word_list_change_error(const WordListControlResult& result, const std::string& fallback_key,
                                   const Text& text) {
    if (result.error_code == kWordListErrorFollowerLimit) return text("wordlists.mixed_limit");
    return text(result.error_code == kWordListErrorStorage ? "wordlists.error_storage" : fallback_key);
}

static std::string format_name(const std::string& format, const Text& text) {
    if (format == "scel") return text("wordlists.format_scel");
    if (format == "rime") return text("wordlists.format_rime");
    if (format == "english_text") return text("wordlists.format_english_text");
    return text("wordlists.format_pinyin_text");
}

nlohmann::json word_lists_json(const std::vector<WordListInfo>& lists, const Text& text) {
    nlohmann::json out_lists = nlohmann::json::array();
    bool mine = false, mine_enabled = false, mine_unavailable = false;
    std::uint64_t mine_count = 0, mine_groups = 0, mine_followers = 0;
    std::string detail, time;
    for (const WordListInfo& list : lists) {
        if (is_my_word_list_id(list.id)) {
            mine = true;
            mine_enabled = mine_enabled || list.enabled;
            mine_count += list.added;
            mine_groups += list.groups;
            mine_followers += list.followers;
            mine_unavailable = mine_unavailable || list.followers_unavailable;
            if (!detail.empty()) detail += kDot;
            if (list.language == "en") {
                detail += fill(text("wordlists.mine_en"), {{"count", number(list.added)}});
            } else {
                detail += fill(text("wordlists.mine_zh"), {{"count", number(list.added)}, {"wubi", number(list.wubi)}});
            }
            time = (std::max)(time, list.imported_at);
            continue;
        }
        const bool english = list.language == "en";
        std::string line = fill(text(english ? "wordlists.detail_en" : "wordlists.detail_zh"),
                                {{"added", number(list.added)},
                                 {"existing", number(list.existing)},
                                 {"wubi", number(list.wubi)},
                                 {"time", list.imported_at}});
        if (!english && list.guessed > 0) {
            line += fill(text("wordlists.detail_guessed"), {{"guessed", number(list.guessed)}});
        }
        out_lists.push_back({{"id", list.id},
                             {"name", one_line(list.name)},
                             {"enabled", list.enabled},
                             {"detail", line},
                             {"guessed", list.guessed},
                             {"groups", list.groups}, {"followers", list.followers},
                             {"followersUnavailable", list.followers_unavailable},
                             {"count", list.added}, {"positions", list.positions},
                             {"format", format_name(list.format, text)},
                             {"language", list.language}});
    }
    if (!time.empty()) detail += kDot + fill(text("wordlists.mine_time"), {{"time", time}});
    return {{"mine", {{"present", mine}, {"enabled", mine_enabled}, {"count", mine_count}, {"groups", mine_groups},
                      {"followers", mine_followers}, {"followersUnavailable", mine_unavailable}, {"detail", detail}}},
            {"lists", out_lists}};
}

std::string word_list_nothing_new_text(const WordListInfo& list, const Text& text) {
    if (list.invalid == 0 && list.missing_tables.empty()) return text("wordlists.error_nothing_new");
    return fill(text("wordlists.error_none_usable"), {{"read", number(list.read)},
                                                      {"existing", number(list.existing)},
                                                      {"invalid", number(list.invalid)}}) +
           left_out_text(list, text);
}

std::string word_list_preview_text(const WordListInfo& list, const Text& text, std::size_t skipped) {
    auto out = fill(text("wordlists.preview"), {{"name", one_line(list.name)},
                                                {"words", number(list.added + list.existing)},
                                                {"followers", number(list.followers)},
                                                {"skipped", number(skipped + list.invalid)}});
    if (list.guessed) out += fill(text("wordlists.detail_guessed"), {{"guessed", number(list.guessed)}});
    if (list.positions) out += "\n" + fill(text("wordlists.position_summary"), {{"positions", number(list.positions)}});
    return out + left_out_text(list, text);
}

std::string guessed_words_text(const WordListInfo& list,
                               const std::vector<std::pair<std::string, std::string>>& words, const Text& text) {
    std::string out = fill(text("wordlists.guessed_intro"), {{"name", one_line(list.name)}}) + "\n";
    for (std::size_t i = 0; i < words.size() && i < kShownGuessedWords; ++i) {
        out += "\n" + one_line(words[i].first) + "    " + one_line(words[i].second);
    }
    if (list.guessed > kShownGuessedWords) {
        out += "\n\n" + fill(text("wordlists.guessed_more"), {{"count", number(list.guessed)}});
    }
    return out;
}

std::size_t word_line_count(const std::string& text) {
    std::size_t count = 0;
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::size_t a = start;
        while (a < end && is_space(text[a])) ++a;
        if (a < end && text[a] != '#') ++count;
        start = end + 1;
    }
    return count;
}

std::string word_box_text(const std::string& typed) {
    std::string out;
    for (std::size_t i = 0; i < typed.size(); ++i) {
        if (typed[i] == '\r') {
            out += '\n';
            if (i + 1 < typed.size() && typed[i + 1] == '\n') ++i;
        } else {
            out += typed[i];
        }
    }
    return out;
}

std::string my_word_problem_text(const std::string& problem, const Text& text) {
    for (const char* known :
         {"not_pinyin", "syllable_count", "no_reading", "extra_text", "mixed", "not_text", "too_long"}) {
        if (problem == known) return text("words.problem_" + problem);
    }
    return text("words.problem_not_text");
}

static std::string reading_text(const std::string& syllables, bool guessed, const std::string& wubi,
                                const Text& text) {
    std::string out;
    if (!syllables.empty()) {
        out = syllables;
        if (guessed) out += text("words.guessed");
        out += kDot;
    }
    out += wubi.empty() ? text("words.wubi_none") : fill(text("words.wubi"), {{"code", wubi}});
    return out;
}

static std::string line_status(const MyWordLineInfo& line, const Text& text) {
    if (line.status == "added") {
        // Nothing new to type, but added: the user's own word (Dict::is_own_word).
        if (line.pinyin_known && (line.wubi_known || line.wubi.empty())) return text("words.status_existing");
        if (line.pinyin_known) return text("words.status_added_wubi");
        if (line.wubi_known) return text("words.status_added_pinyin");
        return text("words.status_added");
    }
    if (line.status == "existing") return text("words.status_existing");
    if (line.status == "in_list") return text("words.status_in_list");
    if (line.status == "repeated") return text("words.status_repeated");
    return fill(text("words.status_invalid"), {{"problem", my_word_problem_text(line.problem, text)}});
}

nlohmann::json my_words_preview_json(const std::vector<MyWordLineInfo>& lines, const Text& text) {
    std::size_t zh = 0, en = 0, known = 0, invalid = 0;
    nlohmann::json rows = nlohmann::json::array();
    for (const MyWordLineInfo& line : lines) {
        std::string kind;
        if (line.status == "added") {
            ++(line.language == "en" ? en : zh);
            kind = "added";
        } else if (line.status == "invalid") {
            ++invalid;
            kind = "invalid";
        } else {
            ++known;
            kind = "known";
        }
        std::string reading;
        if (line.status != "invalid") {
            reading = line.language == "en" ? fill(text("words.typed_as"), {{"code", line.code}})
                                            : reading_text(line.syllables, line.guessed, line.wubi, text);
        }
        rows.push_back({{"line", line.line},
                        {"text", one_line(line.text)},
                        {"reading", reading},
                        {"status", line_status(line, text)},
                        {"known", line.pinyin_known || line.status == "in_list" || line.status == "existing"},
                        {"kind", kind}});
    }
    const std::size_t added = zh + en;
    return {{"rows", rows},
            {"added", added},
            {"summary", fill(text("words.summary"), {{"added", number(added)},
                                                     {"zh", number(zh)},
                                                     {"en", number(en)},
                                                     {"known", number(known)},
                                                     {"invalid", number(invalid)}})}};
}

nlohmann::json my_words_page_json(const std::vector<MyWordInfo>& words, std::size_t offset, std::uint64_t total,
                                  const Text& text) {
    nlohmann::json rows = nlohmann::json::array();
    for (std::size_t i = 0; i < words.size(); ++i) {
        const MyWordInfo& word = words[i];
        std::string reading;
        if (word.language == "en") {
            reading = text("words.english");
        } else {
            reading = reading_text(word.syllables, word.guessed, word.wubi, text);
            // No reading of its own: the system dictionary types it with pinyin already.
            if (word.syllables.empty()) reading += kDot + text("words.pinyin_in_dictionary");
        }
        rows.push_back({{"i", i},
                        {"text", one_line(word.text)},
                        {"reading", reading},
                        {"syllables", word.syllables},
                        {"chinese", word.language == "zh"}});
    }
    const std::string page = total == 0 ? text("words.page_empty")
                                        : fill(text("words.page"), {{"from", number(offset + 1)},
                                                                    {"to", number(offset + words.size())},
                                                                    {"total", number(total)}});
    return {{"rows", rows},
            {"page", page},
            {"total", total},
            {"offset", offset},
            {"more", offset + words.size() < total}};
}

std::string set_reading_error_text(const WordListControlResult& result, const Text& text) {
    if (result.error_code == kWordListErrorReading) {
        return fill(text("words.reading_bad"), {{"problem", my_word_problem_text(result.problem, text)}});
    }
    if (result.error_code == kWordListErrorReadingKnown) return text("words.reading_known");
    return text("words.error_change");
}

std::string my_words_export_text(const std::vector<MyWordInfo>& words, const std::string& header) {
    std::string out;
    std::size_t start = 0;
    while (start <= header.size() && !header.empty()) {
        std::size_t end = header.find('\n', start);
        if (end == std::string::npos) end = header.size();
        std::string line = header.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        out += line.empty() ? "#\r\n" : "# " + line + "\r\n";
        start = end + 1;
    }
    for (const char* language : {"zh", "en"}) {
        for (auto word = words.rbegin(); word != words.rend(); ++word) {
            if (word->language != language || word->text.empty()) continue;
            out += word->text;
            if (word->language == "zh" && !word->syllables.empty()) out += " " + word->syllables;
            out += "\r\n";
        }
    }
    return out;
}

std::string my_words_file_text(const std::string& bytes) { return word_box_text(decode_import_text(bytes)); }

std::vector<std::string> my_words_boxes(const std::string& text, std::size_t* too_long) {
    std::vector<std::string> boxes;
    std::string box;
    std::size_t lines = 0;
    if (too_long) *too_long = 0;
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        const std::string line = text.substr(start, end - start);
        start = end + 1;
        if (word_line_count(line) == 0) continue;  // empty or a comment
        if (line.size() + 1 > kMaxMyWordTextBytes) {
            if (too_long) ++*too_long;
            continue;
        }
        if (lines == kMaxMyWordLines || box.size() + line.size() + 1 > kMaxMyWordTextBytes) {
            boxes.push_back(std::move(box));
            box.clear();
            lines = 0;
        }
        box += line;
        box += '\n';
        ++lines;
    }
    if (lines > 0) boxes.push_back(std::move(box));
    return boxes;
}

// ---------------------------------------------------------------- schemes

namespace sm = scheme_manager;

std::string scheme_error_text(const std::string& error, const Text& text) {
    if (error.empty()) return text("scheme.err_load_failed");
    const std::size_t colon = error.find(':');
    std::vector<std::pair<std::string, std::string>> args;
    if (colon != std::string::npos && colon + 2 <= error.size()) args.push_back({"0", error.substr(colon + 2)});
    return fill(text(error.substr(0, colon)), args);
}

std::string scheme_issue_text(const SchemeIssue& issue, const Text& text) {
    std::vector<std::pair<std::string, std::string>> args;
    for (std::size_t i = 0; i < issue.args.size() && i < 10; ++i) args.push_back({std::to_string(i), issue.args[i]});
    std::string out = fill(text(issue.key), args);
    if (!issue.where.empty()) out += " (" + issue.where + ")";
    return out;
}

std::string scheme_name(const sm::Entry& entry, const Text& text) {
    if (!entry.label_key.empty()) return text(entry.label_key);
    return one_line(entry.name.empty() ? entry.id : entry.name);
}

static std::string scheme_source(const sm::Entry& entry, const Text& text) {
    if (entry.builtin) return text("scheme.source_builtin");
    if (!entry.format.empty()) return fill(text("scheme.source_converted"), {{"0", entry.format}});
    return text("scheme.source_imported");
}

static std::pair<std::string, std::string> scheme_state(const sm::Entry& entry, const Text& text) {
    switch (entry.state) {
    case sm::State::kOk:
        return {text("scheme.state_ok"), "ok"};
    case sm::State::kWarnings:
        return {fill(text("scheme.state_warnings"), {{"0", number(entry.warnings)}}), "warn"};
    case sm::State::kFailed:
        return {fill(text("scheme.state_failed"), {{"0", scheme_error_text(entry.error, text)}}), "error"};
    case sm::State::kChanged:
        return {text("scheme.changed"), "warn"};
    case sm::State::kNotChecked:
        return {text("scheme.state_not_checked"), "plain"};
    case sm::State::kNoData:
        return {text(entry.id == "user" ? "scheme.state_no_user_table" : "scheme.state_no_data"), "warn"};
    }
    return {"", "plain"};
}

nlohmann::json scheme_rows(const std::vector<sm::Entry>& entries, const std::vector<std::string>& in_use,
                           const Text& text) {
    nlohmann::json rows = nlohmann::json::array();
    for (const sm::Entry& entry : entries) {
        const auto state = scheme_state(entry, text);
        std::string details = scheme_name(entry, text) + "  (" + entry.ref + ")\n" + state.first;
        if (entry.builtin) details += "\n" + text("scheme.builtin_note");
        rows.push_back({{"ref", entry.ref},
                        {"name", scheme_name(entry, text)},
                        {"source", scheme_source(entry, text)},
                        {"version", one_line(entry.version)},
                        {"author", one_line(entry.author)},
                        {"license", one_line(entry.license)},
                        {"state", state.first},
                        {"stateKind", state.second},
                        {"builtin", entry.builtin},
                        {"canExport", entry.can_export()},
                        {"canDelete", entry.can_delete()},
                        {"canRecheck", !entry.builtin},
                        {"hasFolder", !entry.folder.empty()},
                        {"inUse", std::find(in_use.begin(), in_use.end(), entry.ref) != in_use.end()},
                        {"details", details}});
    }
    return rows;
}

std::string scheme_key_map_text(const sm::KeyMap& map, const Text& text) {
    if (!map.ok) return scheme_error_text(map.error, text);
    std::string out = text("scheme.keys_heading") + "\n";
    const std::string initials = text("scheme.keys_initials");
    const std::string finals = text("scheme.keys_finals");
    const auto joined = [](const std::vector<std::string>& items) {
        std::string s;
        for (const std::string& item : items) s += (s.empty() ? "" : " ") + item;
        return s;
    };
    for (const sm::KeyCell& cell : map.keys) {
        if (cell.initials.empty() && cell.finals.empty()) continue;
        out += static_cast<char>(cell.key >= 'a' && cell.key <= 'z' ? cell.key - 'a' + 'A' : cell.key);
        if (!cell.initials.empty()) out += "   " + initials + " " + joined(cell.initials);
        if (!cell.finals.empty()) out += "   " + finals + " " + joined(cell.finals);
        out += "\n";
    }
    const auto pairs = [&](const std::vector<std::pair<std::string, std::vector<std::string>>>& list) {
        std::string s;
        for (const auto& [syllable, codes] : list) s += (s.empty() ? "" : ", ") + syllable + " = " + joined(codes);
        return s;
    };
    if (!map.zero_initials.empty()) out += fill(text("scheme.keys_zero"), {{"0", pairs(map.zero_initials)}}) + "\n";
    if (!map.exceptions.empty()) out += fill(text("scheme.keys_exceptions"), {{"0", pairs(map.exceptions)}}) + "\n";
    if (!map.single_key_codes.empty()) {
        out += fill(text("scheme.keys_single"), {{"0", joined(map.single_key_codes)}}) + "\n";
    }
    out += map.erhua_key ? fill(text("scheme.keys_erhua"), {{"0", std::string(1, map.erhua_key)}})
                         : text("scheme.keys_no_erhua");
    return out;
}

nlohmann::json scheme_keyboard_json(const sm::KeyMap& map) {
    nlohmann::json keys = nlohmann::json::object();
    const auto with_umlaut = [](const std::string& s) { return s[0] == 'v' ? "\xC3\xBC" + s.substr(1) : s; };  // ü
    for (const sm::KeyCell& cell : map.keys) {
        const std::string own(1, cell.key);
        nlohmann::json initials = nlohmann::json::array();
        nlohmann::json finals = nlohmann::json::array();
        for (const std::string& initial : cell.initials) {
            if (initial != own) initials.push_back(initial);
        }
        for (const std::string& final : cell.finals) {
            const bool u_form_here = final[0] == 'v' &&
                std::find(cell.finals.begin(), cell.finals.end(), "u" + final.substr(1)) != cell.finals.end();
            if (final != own && !u_form_here) finals.push_back(with_umlaut(final));
        }
        if (!initials.empty() || !finals.empty()) keys[own] = {{"initials", initials}, {"finals", finals}};
    }
    std::string zero_key;
    for (const sm::KeyCell& cell : map.keys) {
        bool every = !map.zero_initials.empty(), another = false;
        for (const auto& [syllable, codes] : map.zero_initials) {
            if (std::string("aeo").find(syllable[0]) == std::string::npos) continue;  // i, u, v: letters typed alone
            every = every && std::any_of(codes.begin(), codes.end(), [&](const std::string& c) { return c[0] == cell.key; });
            another = another || syllable[0] != cell.key;
        }
        if (every && another) {
            zero_key = std::string(1, cell.key);
            break;
        }
    }
    return {{"ok", map.ok}, {"keys", keys}, {"zeroKey", zero_key}};
}

nlohmann::json scheme_info_json(const sm::Entry& entry, const SchemeManifest* manifest, const sm::KeyMap* map,
                                bool in_use, bool chinese, const Text& text) {
    nlohmann::json info = scheme_rows({entry}, in_use ? std::vector<std::string>{entry.ref} : std::vector<std::string>{},
                                      text)[0];
    info["kind"] = entry.kind == SchemeKind::kShuangpin ? "shuangpin" : "aux";
    info["deleteText"] = scheme_delete_question(entry, in_use, text);
    info["user"] = entry.builtin && entry.id == "user";
    const auto either = [chinese](const std::string& zh, const std::string& en) {
        return one_line(chinese ? (zh.empty() ? en : zh) : (en.empty() ? zh : en));
    };
    info["description"] = manifest ? either(manifest->description, manifest->description_en) : "";
    info["sourceUrl"] = manifest ? one_line(manifest->source_url) : "";
    info["file"] = manifest && manifest->has_converted_from ? one_line(manifest->converted_from.file) : "";
    if (entry.kind == SchemeKind::kShuangpin) {
        nlohmann::json zero = nlohmann::json::array();
        if (map && map->ok) {
            for (const auto& [syllable, codes] : map->zero_initials) zero.push_back({syllable, codes});
        }
        info["zeroInitials"] = zero;
        // lü, nü: the keys of v (itself when left out); lüe, nüe: those of ve, else of ue (scheme_package.h).
        const auto keys_of = [&](const std::string& final, const std::string& fallback) {
            nlohmann::json keys = nlohmann::json::array();
            if (!manifest) return keys;
            const auto& finals = manifest->shuangpin.finals;
            auto it = finals.find(final);
            if (it == finals.end()) it = finals.find(fallback);
            if (it != finals.end()) {
                for (const char key : it->second) keys.push_back(std::string(1, key));
            } else if (fallback == final) {
                keys.push_back(final);
            }
            return keys;
        };
        info["v"] = keys_of("v", "v");
        info["ve"] = keys_of("ve", "ue");
        info["aliases"] = manifest && manifest->shuangpin.has_final_aliases ? "own" : "standard";
        info["example"] = manifest ? nlohmann::json{{"text", one_line(manifest->shuangpin.example_text)},
                                                    {"keys", one_line(manifest->shuangpin.example_keys)}}
                                   : nlohmann::json{{"text", ""}, {"keys", ""}};
    } else {
        const AuxCodeSpec* aux = manifest ? &manifest->aux_code : nullptr;
        info["maxCodeLen"] = aux ? aux->max_code_len : 0;
        info["alphabet"] = aux ? aux->alphabet : "";
        info["suggestedMatch"] = aux ? aux->suggested_match : "";
        info["hintColumn"] = aux && aux->hint_column;
        info["example"] = aux ? either(aux->example_zh, aux->example_en) : "";
        SchemeRef ref;
        info["userFile"] = entry.id != "user" && parse_scheme_ref(entry.ref, &ref) ? aux_supplement_file_name(ref) : "";
    }
    return info;
}

std::string scheme_table_text(const sm::TableSummary& summary, const Text& text) {
    if (!summary.ok) return scheme_error_text(summary.error, text);
    std::string out = fill(text("scheme.table_stats"), {{"0", number(summary.lines_read)},
                                                        {"1", number(summary.skipped)},
                                                        {"2", number(summary.characters)},
                                                        {"3", number(summary.max_code_len)}});
    const std::size_t percent = summary.common_total ? summary.common_covered * 100 / summary.common_total : 0;
    out += "\n" + fill(text("scheme.table_common"), {{"0", number(summary.common_covered)},
                                                     {"1", number(summary.common_total)},
                                                     {"2", number(percent)}});
    std::string samples;
    for (const auto& [character, codes] : summary.samples) {
        std::string item = character + " ";
        for (std::size_t i = 0; i < codes.size(); ++i) item += (i ? "," : "") + codes[i];
        samples += (samples.empty() ? "" : "   ") + item;
    }
    if (!samples.empty()) out += "\n" + fill(text("scheme.table_samples"), {{"0", samples}});
    return out;
}

std::string scheme_recheck_text(const sm::CheckResult& result, const Text& text) {
    const std::size_t warnings = result.report.issues().size() - result.report.error_count();
    std::string out;
    if (result.ok) {
        out = warnings ? fill(text("scheme.recheck_warnings"), {{"0", number(warnings)}}) : text("scheme.recheck_ok");
    } else {
        out = text("scheme.recheck_failed");
    }
    std::size_t shown = 0;
    for (const SchemeIssue& issue : result.report.issues()) {
        if (shown++ >= kSchemeIssuesShown) break;
        out += kBullet + scheme_issue_text(issue, text);
    }
    return out;
}

std::string scheme_fallback_name(SchemeKind kind, const Text& text) {
    return text(kind == SchemeKind::kShuangpin ? "general.shuangpin_xiaohe" : "advanced.aux_code_scheme_components");
}

std::string scheme_delete_question(const sm::Entry& entry, bool in_use, const Text& text) {
    return in_use ? fill(text("scheme.delete_in_use"),
                         {{"0", scheme_name(entry, text)}, {"1", scheme_fallback_name(entry.kind, text)}})
                  : fill(text("scheme.delete_confirm"), {{"0", scheme_name(entry, text)}});
}

std::string scheme_import_failed_text(const schemes::ImportResult& result, const Text& text) {
    std::string reason;
    for (const SchemeIssue& issue : result.report.issues()) {
        if (issue.error) {
            reason = scheme_issue_text(issue, text);
            break;
        }
    }
    if (reason.empty() && !result.error_key.empty()) {
        std::vector<std::pair<std::string, std::string>> args;
        for (std::size_t i = 0; i < result.error_args.size() && i < 10; ++i) {
            args.push_back({std::to_string(i), result.error_args[i]});
        }
        reason = fill(text(result.error_key), args);
    }
    if (reason.empty()) reason = text("scheme.err_not_package");
    return fill(text("scheme.import_failed"), {{"0", reason}});
}

std::string scheme_import_done_text(const schemes::ImportResult& result, bool chosen, const Text& text) {
    std::string out = fill(text(chosen ? "scheme.import_done" : "scheme.import_done_off"), {{"0", result.id}});
    if (result.converted) {
        // A table file made into a pack (issue #91): how it read, and a line it skipped.
        out += kBullet + fill(text("aux_import.done"), {{"0", result.format},
                                                         {"1", result.encoding},
                                                         {"2", number(result.chars)},
                                                         {"3", number(result.skipped)}});
        if (!result.skipped_examples.empty()) {
            out += kBullet + fill(text("aux_import.skipped_example"), {{"0", result.skipped_examples.front()}});
        }
        if (result.dropped > 0) {
            out += kBullet + fill(text("aux_import.dropped"), {{"0", number(result.dropped)},
                                                                {"1", result.dropped_examples.front()}});
        }
        if (!result.reading.empty()) {
            out += kBullet + fill(text("aux_import.reading_removed"), {{"0", text(result.reading)}});
            if (result.no_aux > 0) {
                out += kBullet + fill(text("aux_import.no_aux"), {{"0", number(result.no_aux)}});
            }
        }
    }
    std::size_t shown = 0;
    for (const SchemeIssue& issue : result.report.issues()) {
        if (issue.error || shown >= kImportWarningsShown) continue;
        out += kBullet + scheme_issue_text(issue, text);
        ++shown;
    }
    if (!result.ignored_files.empty()) {
        std::string names;
        for (const std::string& name : result.ignored_files) names += (names.empty() ? "" : ", ") + name;
        out += kBullet + fill(text("scheme.warn_ignored_files"), {{"0", names}});
    }
    return out;
}

}  // namespace lists
}  // namespace settings
}  // namespace cxxime
