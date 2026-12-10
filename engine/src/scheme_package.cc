// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Input-scheme packs (cxxime/scheme_package.h, F8): reading and checking scheme.json.

#include <cxxime/scheme_package.h>

#include <algorithm>
#include <set>
#include <utility>

#include <cxxime/skin_package.h>
#include <json.hpp>

namespace cxxime {
namespace {

using json = nlohmann::json;

constexpr char kInitials[][3] = {"b", "p", "m", "f", "d", "t", "n", "l", "g", "k", "h", "j",
                                 "q", "x", "zh", "ch", "sh", "r", "z", "c", "s", "y", "w"};
constexpr const char* kFinals[] = {
    "a",  "ai", "an",  "ang", "ao",  "e",   "ei",   "en", "eng",  "er", "i",   "ia", "ian", "iang",
    "iao", "ie", "in", "ing", "iong", "iu", "o",    "ong", "ou",  "u",  "ua",  "uai", "uan",
    "uang", "ue", "ui", "un", "uo",   "v",  "van",  "ve", "vn",   "ng", "m",   "n",  "hm", "hng",
    "\xC3\xAA"};  // ê
constexpr std::size_t kMaxSyllableTable = 1000;
constexpr std::size_t kMaxKeysPerFinal = 4;
constexpr std::size_t kMaxCodesPerSpelling = 4;

bool is_initial(const std::string& name) {
    return std::any_of(std::begin(kInitials), std::end(kInitials),
                       [&](const char* i) { return name == i; });
}

bool is_final(const std::string& name) {
    return std::any_of(std::begin(kFinals), std::end(kFinals), [&](const char* f) { return name == f; });
}

// ^[a-zê]{1,6}$ counted in characters.
bool is_spelling(const std::string& text) {
    std::size_t count = 0;
    for (std::size_t i = 0; i < text.size(); ++count) {
        if (text[i] >= 'a' && text[i] <= 'z') {
            ++i;
        } else if (text.compare(i, 2, "\xC3\xAA") == 0) {
            i += 2;
        } else {
            return false;
        }
    }
    return count >= 1 && count <= 6;
}

std::string escape_pointer(const std::string& key) {
    std::string out;
    for (const char c : key) {
        if (c == '~') {
            out += "~0";
        } else if (c == '/') {
            out += "~1";
        } else {
            out += c;
        }
    }
    return out;
}

std::string child(const std::string& pointer, const std::string& key) { return pointer + "/" + escape_pointer(key); }

// Duplicate keys and nesting depth, found while parsing (nlohmann keeps the last of two keys).
class StructureCheck : public nlohmann::json_sax<json> {
public:
    std::string duplicate;  // the key seen twice
    bool too_deep = false;
    std::size_t error_byte = 0;
    std::string error_message;

    bool null() override { return true; }
    bool boolean(bool) override { return true; }
    bool number_integer(number_integer_t) override { return true; }
    bool number_unsigned(number_unsigned_t) override { return true; }
    bool number_float(number_float_t, const string_t&) override { return true; }
    bool string(string_t&) override { return true; }
    bool binary(binary_t&) override { return true; }
    bool start_object(std::size_t) override {
        keys_.emplace_back();
        keys_.back().first = true;
        return deeper();
    }
    bool key(string_t& value) override {
        if (!keys_.back().second.insert(value).second) {
            duplicate = value;
            return false;
        }
        return true;
    }
    bool end_object() override {
        keys_.pop_back();
        return true;
    }
    bool start_array(std::size_t) override {
        keys_.emplace_back();
        return deeper();
    }
    bool end_array() override {
        keys_.pop_back();
        return true;
    }
    bool parse_error(std::size_t position, const std::string&, const nlohmann::detail::exception& e) override {
        error_byte = position;
        error_message = e.what();
        return false;
    }

private:
    bool deeper() {
        if (static_cast<int>(keys_.size()) > kSchemeJsonMaxDepth) {
            too_deep = true;
            return false;
        }
        return true;
    }
    std::vector<std::pair<bool, std::set<std::string>>> keys_;
};

std::string line_of(std::string_view text, std::size_t byte) {
    byte = (std::min)(byte, text.size());
    return std::to_string(1 + std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(byte), '\n'));
}

// Decodes one code point at `i` (advanced past it); 0xFFFD for a broken byte.
char32_t next_code_point(std::string_view text, std::size_t* i) {
    const unsigned char lead = static_cast<unsigned char>(text[*i]);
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
        const unsigned char c = static_cast<unsigned char>(text[*i + k]);
        if ((c & 0xC0) != 0x80) {
            ++*i;
            return 0xFFFD;
        }
        value = (value << 6) | (c & 0x3F);
    }
    *i += length;
    return value;
}

// Unicode general categories Cc and Cf.
bool invisible(char32_t c) {
    if (c < 0x20 || (c >= 0x7F && c <= 0x9F)) return true;
    static constexpr std::pair<char32_t, char32_t> kFormat[] = {
        {0x00AD, 0x00AD}, {0x0600, 0x0605}, {0x061C, 0x061C}, {0x06DD, 0x06DD}, {0x070F, 0x070F},
        {0x0890, 0x0891}, {0x08E2, 0x08E2}, {0x180E, 0x180E}, {0x200B, 0x200F}, {0x202A, 0x202E},
        {0x2060, 0x2064}, {0x2066, 0x206F}, {0xFEFF, 0xFEFF}, {0xFFF9, 0xFFFB}, {0x110BD, 0x110BD},
        {0x110CD, 0x110CD}, {0x13430, 0x1343F}, {0x1BCA0, 0x1BCA3}, {0x1D173, 0x1D17A},
        {0xE0001, 0xE0001}, {0xE0020, 0xE007F}};
    return std::any_of(std::begin(kFormat), std::end(kFormat),
                       [c](const auto& range) { return c >= range.first && c <= range.second; });
}

const char* mode_name(ZeroInitialMode mode) {
    switch (mode) {
    case ZeroInitialMode::kExplicit: return "explicit";
    case ZeroInitialMode::kDoubleFirst: return "double_first";
    case ZeroInitialMode::kFirstPlusFinal: return "first_plus_final";
    case ZeroInitialMode::kFixedKey: return "fixed_key";
    }
    return "";
}

bool parse_mode(const json& value, ZeroInitialMode* out) {
    if (!value.is_string()) return false;
    for (const ZeroInitialMode mode : {ZeroInitialMode::kExplicit, ZeroInitialMode::kDoubleFirst,
                                       ZeroInitialMode::kFirstPlusFinal, ZeroInitialMode::kFixedKey}) {
        if (value.get<std::string>() == mode_name(mode)) {
            *out = mode;
            return true;
        }
    }
    return false;
}

// Reads one manifest; every check that needs only the file.
class Reader {
public:
    Reader(const SchemeParseOptions& options, SchemeManifest* out, SchemeReport* report)
        : options_(options), out_(*out), report_(*report) {}

    void read(const json& root);

private:
    void field_error(const std::string& where, const std::string& reason) {
        report_.error("scheme.err_field", {where.empty() ? "/" : where, reason}, where);
    }
    void unknown_keys(const json& object, std::initializer_list<const char*> known, const std::string& where) {
        for (auto it = object.begin(); it != object.end(); ++it) {
            if (std::none_of(known.begin(), known.end(), [&](const char* k) { return it.key() == k; })) {
                report_.warning("scheme.warn_unknown_field", {child(where, it.key())}, child(where, it.key()));
            }
        }
    }
    // A string field; false (and an error) when present and not a string of `min`..`max` code points.
    bool text(const json& object, const char* key, const std::string& where, std::size_t min, std::size_t max,
              std::string* out, bool strip = false, bool required = false) {
        const auto it = object.find(key);
        const std::string at = child(where, key);
        if (it == object.end()) {
            if (required) field_error(at, "missing");
            return !required;
        }
        if (!it->is_string()) {
            field_error(at, "not a string");
            return false;
        }
        std::string value = strip ? strip_invisible_characters(it->get<std::string>()) : it->get<std::string>();
        const std::size_t length = utf8_length(value);
        if (length < min || length > max) {
            field_error(at, length < min ? "empty" : "longer than " + std::to_string(max) + " characters");
            return false;
        }
        *out = std::move(value);
        return true;
    }
    bool boolean(const json& object, const char* key, const std::string& where, bool* out) {
        const auto it = object.find(key);
        if (it == object.end()) return true;
        if (!it->is_boolean()) {
            field_error(child(where, key), "not true or false");
            return false;
        }
        *out = it->get<bool>();
        return true;
    }
    // One key: a string of one character in [a-z;], and in the alphabet.
    bool key_char(const json& value, const std::string& where, char* out) {
        if (!value.is_string() || value.get<std::string>().size() != 1) {
            field_error(where, "not one key");
            return false;
        }
        const char c = value.get<std::string>()[0];
        if (!((c >= 'a' && c <= 'z') || c == ';')) {
            field_error(where, "a key must be a-z or ;");
            return false;
        }
        if (alphabet_.find(c) == std::string::npos) {
            report_.error("scheme.err_key", {where, std::string(1, c)}, where);
            return false;
        }
        *out = c;
        return true;
    }
    // A code (1-2 keys, not starting with ';') or a list of 1-4 different codes.
    bool codes(const json& value, const std::string& where, std::vector<std::string>* out) {
        std::vector<std::string> list;
        if (value.is_string()) {
            list.push_back(value.get<std::string>());
        } else if (value.is_array() && !value.empty() && value.size() <= kMaxCodesPerSpelling) {
            for (const json& item : value) {
                if (!item.is_string()) {
                    field_error(where, "codes must be strings");
                    return false;
                }
                list.push_back(item.get<std::string>());
            }
        } else {
            field_error(where, "not a code or a list of 1-4 codes");
            return false;
        }
        bool ok = true;
        for (const std::string& code : list) {
            if (code.empty() || code.size() > 2) {
                report_.error("scheme.err_code_len", {where, code}, where);
                ok = false;
                continue;
            }
            if (code[0] == ';') {
                field_error(where, "a code cannot start with ;");
                ok = false;
                continue;
            }
            for (const char c : code) {
                if (!((c >= 'a' && c <= 'z') || c == ';')) {
                    field_error(where, "a code is keys a-z or ;");
                    ok = false;
                    break;
                }
                if (alphabet_.find(c) == std::string::npos) {
                    report_.error("scheme.err_key", {where, std::string(1, c)}, where);
                    ok = false;
                    break;
                }
            }
        }
        std::vector<std::string> unique = list;
        std::sort(unique.begin(), unique.end());
        if (std::unique(unique.begin(), unique.end()) != unique.end()) {
            field_error(where, "the same code twice");
            ok = false;
        }
        if (ok) *out = std::move(list);
        return ok;
    }
    bool spelling_codes(const json& object, const std::string& where, std::size_t max_entries, SchemeCodeMap* out) {
        if (!object.is_object()) {
            field_error(where, "not an object");
            return false;
        }
        if (object.size() > max_entries) {
            field_error(where, "more than " + std::to_string(max_entries) + " entries");
            return false;
        }
        bool ok = true;
        for (auto it = object.begin(); it != object.end(); ++it) {
            const std::string at = child(where, it.key());
            if (!is_spelling(it.key())) {
                field_error(at, "not a pinyin spelling");
                ok = false;
                continue;
            }
            std::vector<std::string> list;
            if (codes(it.value(), at, &list)) {
                (*out)[it.key()] = std::move(list);
            } else {
                ok = false;
            }
        }
        return ok;
    }

    void read_shuangpin(const json& value);
    void read_aux_code(const json& value);

    const SchemeParseOptions& options_;
    SchemeManifest& out_;
    SchemeReport& report_;
    std::string alphabet_;
};

void Reader::read(const json& root) {
    if (!root.is_object()) {
        field_error("", "the file must be one JSON object");
        return;
    }
    unknown_keys(root,
                 {"$schema", "schema_version", "kind", "id", "name", "name_en", "short_name", "short_name_en",
                  "version", "author", "license", "source_url", "description", "description_en",
                  "converted_from", "shuangpin", "aux_code"},
                 "");
    // schema_version first: a newer format is refused as such, whatever else it has.
    const auto version = root.find("schema_version");
    if (version == root.end()) {
        field_error("/schema_version", "missing");
    } else if (!version->is_number_integer()) {
        field_error("/schema_version", "not a whole number");
    } else if (version->get<std::int64_t>() > kSchemeFormatVersion) {
        report_.error("scheme.err_version", {std::to_string(version->get<std::int64_t>())}, "/schema_version");
        return;
    } else if (version->get<std::int64_t>() < 1) {
        field_error("/schema_version", "must be 1");
    } else {
        out_.schema_version = static_cast<int>(version->get<std::int64_t>());
    }

    const auto kind = root.find("kind");
    bool kind_ok = false;
    if (kind == root.end() || !kind->is_string()) {
        field_error("/kind", kind == root.end() ? "missing" : "not a string");
    } else if (kind->get<std::string>() == "shuangpin") {
        out_.kind = SchemeKind::kShuangpin;
        kind_ok = true;
    } else if (kind->get<std::string>() == "aux_code") {
        out_.kind = SchemeKind::kAuxCode;
        kind_ok = true;
    } else {
        field_error("/kind", "must be shuangpin or aux_code");
    }

    // id: the folder's name when there is a folder; `id` must agree with it.
    std::string id;
    const auto id_field = root.find("id");
    if (id_field != root.end()) {
        if (!id_field->is_string() || !valid_scheme_id(id_field->get<std::string>())) {
            field_error("/id", "not a valid id (a-z 0-9 . _ -, up to 64, no trailing .)");
        } else {
            id = id_field->get<std::string>();
            if (!options_.folder_id.empty() && id != options_.folder_id) {
                field_error("/id", "differs from the folder's name " + options_.folder_id);
            }
        }
    } else if (!options_.folder_id.empty()) {
        id = options_.folder_id;
    } else if (!options_.fallback_id.empty()) {
        id = options_.fallback_id;
    } else {
        field_error("/id", "missing");
    }
    if (!id.empty() && !valid_scheme_id(id)) field_error("/id", "not a valid id");
    out_.id = id;

    text(root, "name", "", 1, 40, &out_.name, true, true);
    text(root, "name_en", "", 1, 80, &out_.name_en, true);
    text(root, "short_name", "", 1, 8, &out_.short_name, true);
    text(root, "short_name_en", "", 1, 16, &out_.short_name_en, true);
    text(root, "version", "", 0, 32, &out_.version, true);
    text(root, "author", "", 0, 80, &out_.author, true);
    text(root, "license", "", 0, 80, &out_.license, true);
    if (out_.license.empty() && options_.origin == SchemeOrigin::kImported) out_.license = "用户自备";
    if (text(root, "source_url", "", 0, 300, &out_.source_url) && !out_.source_url.empty() &&
        out_.source_url.compare(0, 8, "https://") != 0) {
        field_error("/source_url", "only https:// links");
        out_.source_url.clear();
    }
    text(root, "description", "", 0, 400, &out_.description, true);
    text(root, "description_en", "", 0, 400, &out_.description_en, true);

    const auto converted = root.find("converted_from");
    if (converted != root.end()) {
        if (!converted->is_object()) {
            field_error("/converted_from", "not an object");
        } else {
            unknown_keys(*converted, {"format", "file", "sha256", "options"}, "/converted_from");
            out_.has_converted_from = true;
            text(*converted, "format", "/converted_from", 0, 32, &out_.converted_from.format);
            text(*converted, "file", "/converted_from", 0, 260, &out_.converted_from.file);
            text(*converted, "sha256", "/converted_from", 0, 64, &out_.converted_from.sha256);
            const auto options = converted->find("options");
            if (options != converted->end()) {
                if (options->is_object()) {
                    out_.converted_from.options_json = options->dump();
                } else {
                    field_error("/converted_from/options", "not an object");
                }
            }
            // Only the file's name: no folders of the user's machine in a pack.
            const std::string& file = out_.converted_from.file;
            if (file.find_first_of("\\/:") != std::string::npos) {
                field_error("/converted_from/file", "a file name without folders");
            }
        }
    }

    const bool has_shuangpin = root.contains("shuangpin");
    const bool has_aux = root.contains("aux_code");
    if (!kind_ok) return;
    if (out_.kind == SchemeKind::kShuangpin) {
        if (has_aux) field_error("/aux_code", "a shuangpin scheme has no aux_code");
        if (!has_shuangpin) {
            field_error("/shuangpin", "missing");
        } else {
            read_shuangpin(root["shuangpin"]);
        }
    } else {
        if (has_shuangpin) field_error("/shuangpin", "an aux-code scheme has no shuangpin");
        if (!has_aux) {
            field_error("/aux_code", "missing");
        } else {
            read_aux_code(root["aux_code"]);
        }
    }
}

void Reader::read_shuangpin(const json& value) {
    const std::string at = "/shuangpin";
    if (!value.is_object()) {
        field_error(at, "not an object");
        return;
    }
    ShuangpinSpec& sp = out_.shuangpin;
    unknown_keys(value,
                 {"alphabet", "initials", "finals", "zero_initial", "zero_initials", "final_aliases_by_initial",
                  "syllables", "expected_collisions", "example"},
                 at);

    // alphabet: a-z and ';', each once.
    const auto alphabet = value.find("alphabet");
    if (alphabet == value.end() || !alphabet->is_string()) {
        field_error(at + "/alphabet", alphabet == value.end() ? "missing" : "not a string");
        return;
    }
    const std::string letters = alphabet->get<std::string>();
    std::set<char> seen;
    bool alphabet_ok = !letters.empty() && letters.size() <= 27;
    for (const char c : letters) {
        if (!((c >= 'a' && c <= 'z') || c == ';') || !seen.insert(c).second) alphabet_ok = false;
    }
    if (!alphabet_ok) {
        field_error(at + "/alphabet", "keys a-z and ;, each once");
        return;
    }
    sp.alphabet = letters;
    alphabet_ = letters;

    const auto initials = value.find("initials");
    if (initials != value.end()) {
        if (!initials->is_object()) {
            field_error(at + "/initials", "not an object");
        } else {
            for (auto it = initials->begin(); it != initials->end(); ++it) {
                const std::string where = child(at + "/initials", it.key());
                if (!is_initial(it.key())) {
                    field_error(where, "not an initial");
                    continue;
                }
                char key = 0;
                if (!key_char(it.value(), where, &key)) continue;
                if (key == ';') {
                    field_error(where, "a code cannot start with ;");
                    continue;
                }
                sp.initials[it.key()] = key;
            }
        }
    }

    const auto finals = value.find("finals");
    if (finals != value.end()) {
        if (!finals->is_object()) {
            field_error(at + "/finals", "not an object");
        } else {
            sp.has_finals = true;
            for (auto it = finals->begin(); it != finals->end(); ++it) {
                const std::string where = child(at + "/finals", it.key());
                if (!is_final(it.key())) {
                    field_error(where, "not a final");
                    continue;
                }
                std::vector<char> keys;
                if (it.value().is_string()) {
                    char key = 0;
                    if (key_char(it.value(), where, &key)) keys.push_back(key);
                } else if (it.value().is_array() && !it.value().empty() && it.value().size() <= kMaxKeysPerFinal) {
                    for (const json& item : it.value()) {
                        char key = 0;
                        if (!key_char(item, where, &key)) {
                            keys.clear();
                            break;
                        }
                        if (std::find(keys.begin(), keys.end(), key) != keys.end()) {
                            field_error(where, "the same key twice");
                            keys.clear();
                            break;
                        }
                        keys.push_back(key);
                    }
                } else {
                    field_error(where, "not a key or a list of 1-4 keys");
                }
                if (!keys.empty()) sp.finals[it.key()] = std::move(keys);
            }
            for (const char* initial : {"zh", "ch", "sh"}) {
                if (!sp.initials.count(initial)) {
                    field_error(at + "/initials/" + initial, "zh, ch and sh must be given when finals are");
                }
            }
        }
    }

    const auto zero = value.find("zero_initial");
    if (zero != value.end()) {
        const std::string where = at + "/zero_initial";
        if (!zero->is_object()) {
            field_error(where, "not an object");
        } else {
            ZeroInitialRule& rule = sp.zero_initial;
            for (auto it = zero->begin(); it != zero->end(); ++it) {
                if (it.key() != "mode" && it.key() != "key" && it.key() != "also" && it.key() != "keep_literal") {
                    field_error(child(where, it.key()), "not a field of zero_initial");
                }
            }
            if (!zero->contains("mode") || !parse_mode((*zero)["mode"], &rule.mode)) {
                field_error(where + "/mode", "explicit, double_first, first_plus_final or fixed_key");
            }
            if (zero->contains("also")) {
                if (parse_mode((*zero)["also"], &rule.also) && rule.also != rule.mode) {
                    rule.has_also = true;
                } else {
                    field_error(where + "/also", "another mode");
                }
            }
            boolean(*zero, "keep_literal", where, &rule.keep_literal);
            const bool fixed = rule.mode == ZeroInitialMode::kFixedKey ||
                               (rule.has_also && rule.also == ZeroInitialMode::kFixedKey);
            if (zero->contains("key")) {
                char key = 0;
                if (key_char((*zero)["key"], where + "/key", &key)) {
                    if (key == ';') {
                        field_error(where + "/key", "a code cannot start with ;");
                    } else {
                        rule.key = key;
                    }
                }
            } else if (fixed) {
                field_error(where + "/key", "fixed_key needs a key");
            }
        }
    }

    if (value.contains("zero_initials")) {
        spelling_codes(value["zero_initials"], at + "/zero_initials", kMaxSyllableTable, &sp.zero_initials);
    }
    if (value.contains("syllables")) {
        spelling_codes(value["syllables"], at + "/syllables", kMaxSyllableTable, &sp.syllables);
    }

    // er under a fixed key: the key + finals.er, so one of the two must give it.
    const ZeroInitialRule& rule = sp.zero_initial;
    if ((rule.mode == ZeroInitialMode::kFixedKey || (rule.has_also && rule.also == ZeroInitialMode::kFixedKey)) &&
        !sp.finals.count("er") && !sp.zero_initials.count("er") && !sp.syllables.count("er")) {
        field_error(at + "/finals/er", "fixed_key needs finals.er or a code for er in zero_initials");
    }

    const auto aliases = value.find("final_aliases_by_initial");
    if (aliases != value.end()) {
        const std::string where = at + "/final_aliases_by_initial";
        if (!aliases->is_object()) {
            field_error(where, "not an object");
        } else {
            sp.has_final_aliases = true;
            for (auto it = aliases->begin(); it != aliases->end(); ++it) {
                const std::string initial_at = child(where, it.key());
                if (!is_initial(it.key()) || !it.value().is_object()) {
                    field_error(initial_at, "an initial with an object of finals");
                    continue;
                }
                SchemeCodeMap& map = sp.final_aliases_by_initial[it.key()];
                for (auto f = it.value().begin(); f != it.value().end(); ++f) {
                    const std::string final_at = child(initial_at, f.key());
                    std::vector<std::string> targets;
                    if (f.value().is_string()) {
                        targets.push_back(f.value().get<std::string>());
                    } else if (f.value().is_array() && !f.value().empty() && f.value().size() <= 4) {
                        for (const json& t : f.value()) targets.push_back(t.is_string() ? t.get<std::string>() : "");
                    }
                    const bool names_ok =
                        is_final(f.key()) && !targets.empty() &&
                        std::all_of(targets.begin(), targets.end(), [](const std::string& t) { return is_final(t); });
                    if (!names_ok) {
                        field_error(final_at, "a final with a final or a list of 1-4 finals");
                        continue;
                    }
                    map[f.key()] = std::move(targets);
                }
            }
        }
    }

    if (value.contains("expected_collisions")) {
        const json& collisions = value["expected_collisions"];
        const std::string where = at + "/expected_collisions";
        if (!collisions.is_object()) {
            field_error(where, "not an object");
        } else {
            for (auto it = collisions.begin(); it != collisions.end(); ++it) {
                const std::string code_at = child(where, it.key());
                std::vector<std::string> code;
                if (!codes(json(it.key()), code_at, &code)) continue;
                std::vector<std::string> spellings;
                if (it.value().is_array() && it.value().size() >= 2 && it.value().size() <= 8) {
                    for (const json& s : it.value()) {
                        if (s.is_string() && is_spelling(s.get<std::string>())) spellings.push_back(s.get<std::string>());
                    }
                }
                if (spellings.size() != it.value().size() || spellings.empty()) {
                    field_error(code_at, "a list of 2-8 syllables");
                    continue;
                }
                sp.expected_collisions[it.key()] = std::move(spellings);
            }
        }
    }

    if (value.contains("example")) {
        const json& example = value["example"];
        const std::string where = at + "/example";
        if (!example.is_object()) {
            field_error(where, "not an object");
        } else {
            text(example, "text", where, 1, 8, &sp.example_text, true, true);
            if (text(example, "keys", where, 1, 16, &sp.example_keys, false, true)) {
                if (sp.example_keys.find_first_not_of("abcdefghijklmnopqrstuvwxyz;") != std::string::npos) {
                    field_error(where + "/keys", "keys a-z and ;");
                    sp.example_keys.clear();
                }
            }
        }
    }

    // The validator checks aliases the scheme wrote: their finals must have keys (with the
    // defaults of §2.4). The default aliases only work where they can (no error).
    if (sp.has_finals) {
        const auto has_final = [&](const std::string& f) {
            if (sp.finals.count(f)) return true;
            if (f.size() == 1 && std::string("aeiouv").find(f[0]) != std::string::npos) return true;
            if (f == "van") return sp.finals.count("uan") > 0;
            if (f == "vn") return sp.finals.count("un") > 0;
            if (f == "ve") return sp.finals.count("ue") > 0;
            return false;
        };
        for (const auto& [initial, map] : sp.final_aliases_by_initial) {
            for (const auto& [source, targets] : map) {
                for (const std::string& target : targets) {
                    if (!has_final(target)) {
                        field_error(at + "/final_aliases_by_initial/" + initial + "/" + source,
                                    "the final " + target + " has no key");
                    }
                }
            }
        }
    } else if (sp.syllables.empty()) {
        field_error(at + "/finals", "a scheme without finals must list its syllables");
    }
}

void Reader::read_aux_code(const json& value) {
    const std::string at = "/aux_code";
    if (!value.is_object()) {
        field_error(at, "not an object");
        return;
    }
    AuxCodeSpec& aux = out_.aux_code;
    unknown_keys(value,
                 {"alphabet", "max_code_len", "data", "data_sha256", "root_initial_keys", "match",
                  "suggested_match", "example", "hint_column"},
                 at);
    // The lead keys, ';' and '\'' are never code letters (F1 §7).
    const auto alphabet = value.find("alphabet");
    std::set<char> seen;
    bool alphabet_ok = alphabet != value.end() && alphabet->is_string();
    if (alphabet_ok) {
        const std::string letters = alphabet->get<std::string>();
        alphabet_ok = !letters.empty() && letters.size() <= 26;
        for (const char c : letters) {
            if (c < 'a' || c > 'z' || !seen.insert(c).second) alphabet_ok = false;
        }
        if (alphabet_ok) aux.alphabet = letters;
    }
    if (!alphabet_ok) field_error(at + "/alphabet", "letters a-z, each once");

    const auto max = value.find("max_code_len");
    if (max == value.end() || !max->is_number_integer() || max->get<std::int64_t>() < 1 ||
        max->get<std::int64_t>() > 24) {
        field_error(at + "/max_code_len", "a whole number 1-24");
    } else {
        aux.max_code_len = static_cast<int>(max->get<std::int64_t>());
    }

    const auto data = value.find("data");
    if (data == value.end() || !data->is_string() || data->get<std::string>() != "chars.tsv") {
        field_error(at + "/data", "must be chars.tsv");
    }

    const auto hash = value.find("data_sha256");
    if (hash != value.end()) {
        const bool hex = hash->is_string() && hash->get<std::string>().size() == 64 &&
                         hash->get<std::string>().find_first_not_of("0123456789abcdef") == std::string::npos;
        if (hex) {
            aux.data_sha256 = hash->get<std::string>();
        } else {
            field_error(at + "/data_sha256", "64 lowercase hex digits");
        }
    } else if (options_.origin == SchemeOrigin::kBuiltin) {
        field_error(at + "/data_sha256", "a built-in scheme must give its data's hash");
    }

    const auto roots = value.find("root_initial_keys");
    if (roots != value.end()) {
        if (!roots->is_object()) {
            field_error(at + "/root_initial_keys", "not an object");
        } else {
            for (auto it = roots->begin(); it != roots->end(); ++it) {
                const std::string where = child(at + "/root_initial_keys", it.key());
                const std::string key = it.value().is_string() ? it.value().get<std::string>() : std::string();
                if ((it.key() != "zh" && it.key() != "ch" && it.key() != "sh") || key.size() != 1 ||
                    !((key[0] >= 'a' && key[0] <= 'z') || key[0] == ';')) {
                    field_error(where, "zh, ch or sh with one key");
                    continue;
                }
                aux.root_initial_keys[it.key()] = key[0];
            }
        }
    }

    const auto match = value.find("match");
    if (match != value.end() && (!match->is_string() || match->get<std::string>() != "prefix")) {
        field_error(at + "/match", "only prefix");
    }
    boolean(value, "hint_column", at, &aux.hint_column);
    const auto suggested = value.find("suggested_match");
    if (suggested != value.end()) {
        if (suggested->is_string() && (suggested->get<std::string>() == "last" || suggested->get<std::string>() == "any")) {
            aux.suggested_match = suggested->get<std::string>();
        } else {
            field_error(at + "/suggested_match", "last or any");
        }
    }
    const auto example = value.find("example");
    if (example != value.end()) {
        if (example->is_string()) {
            text(value, "example", at, 0, 40, &aux.example_zh, true);
        } else if (example->is_object()) {
            unknown_keys(*example, {"zh", "en"}, at + "/example");
            text(*example, "zh", at + "/example", 0, 40, &aux.example_zh, true);
            text(*example, "en", at + "/example", 0, 80, &aux.example_en, true);
        } else {
            field_error(at + "/example", "a text or {zh, en}");
        }
    }
}

}  // namespace

// ---- SchemeReport ----

void SchemeReport::error(std::string key, std::vector<std::string> args, std::string where) {
    issues_.push_back({true, std::move(key), std::move(args), std::move(where)});
    ++errors_;
}

void SchemeReport::warning(std::string key, std::vector<std::string> args, std::string where) {
    issues_.push_back({false, std::move(key), std::move(args), std::move(where)});
}

const SchemeIssue* SchemeReport::find(std::string_view key) const {
    for (const SchemeIssue& issue : issues_) {
        if (issue.key == key) return &issue;
    }
    return nullptr;
}

std::size_t SchemeReport::count(std::string_view key) const {
    return static_cast<std::size_t>(
        std::count_if(issues_.begin(), issues_.end(), [&](const SchemeIssue& i) { return i.key == key; }));
}

std::string SchemeReport::summary() const {
    std::string out;
    for (const SchemeIssue& issue : issues_) {
        out += issue.error ? "\n  error " : "\n  warning ";
        out += issue.key;
        if (!issue.where.empty()) out += " [" + issue.where + "]";
        for (const std::string& arg : issue.args) out += " | " + arg;
    }
    return out;
}

// ---- SchemeManifest ----

const std::string& SchemeManifest::display_name(bool chinese) const {
    return chinese || name_en.empty() ? name : name_en;
}

const std::string& SchemeManifest::menu_name(bool chinese) const {
    if (chinese) return short_name.empty() ? name : short_name;
    if (!short_name_en.empty()) return short_name_en;
    return name_en.empty() ? (short_name.empty() ? name : short_name) : name_en;
}

// ---- Parsing ----

bool parse_scheme_manifest(std::string_view text, const SchemeParseOptions& options, SchemeManifest* out,
                           SchemeReport* report) {
    *out = SchemeManifest();
    const std::size_t errors_before = report->error_count();
    if (text.size() > kSchemeJsonMaxBytes) {
        report->error("scheme.err_too_big", {std::to_string(text.size()) + " bytes", "256 KB"}, "scheme.json");
        return false;
    }
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    StructureCheck check;
    const bool structure_ok = json::sax_parse(text, &check);
    if (!structure_ok) {
        if (check.too_deep) {
            report->error("scheme.err_json", {"1", "nested more than 32 levels"}, "scheme.json");
        } else if (!check.duplicate.empty()) {
            report->error("scheme.err_json", {"?", "the key \"" + check.duplicate + "\" appears twice"},
                          "scheme.json");
        } else {
            report->error("scheme.err_json", {line_of(text, check.error_byte), check.error_message}, "scheme.json");
        }
        return false;
    }
    json root;
    try {
        root = json::parse(text);
    } catch (const json::exception& e) {
        report->error("scheme.err_json", {"?", e.what()}, "scheme.json");
        return false;
    }
    Reader(options, out, report).read(root);
    return report->error_count() == errors_before;
}

bool valid_scheme_id(std::string_view id) { return valid_skin_id(std::string(id)); }

std::string strip_invisible_characters(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        const std::size_t start = i;
        const char32_t c = next_code_point(text, &i);
        if (!invisible(c)) out.append(text.substr(start, i - start));
    }
    return out;
}

std::size_t utf8_length(std::string_view text) {
    std::size_t count = 0;
    std::size_t i = 0;
    while (i < text.size()) {
        next_code_point(text, &i);
        ++count;
    }
    return count;
}

// ---- Names in the configuration ----

bool parse_scheme_ref(std::string_view value, SchemeRef* out) {
    constexpr std::string_view prefix = kCustomSchemePrefix;
    SchemeRef ref;
    if (value.substr(0, prefix.size()) == prefix) {
        ref.custom = true;
        value.remove_prefix(prefix.size());
    }
    if (!valid_scheme_id(value)) return false;
    ref.id.assign(value.data(), value.size());
    *out = std::move(ref);
    return true;
}

std::string scheme_ref_string(const SchemeRef& ref) { return (ref.custom ? kCustomSchemePrefix : "") + ref.id; }

std::string flat_scheme_file_name(std::string_view id, std::string_view file) {
    return std::string(id) + "." + std::string(file);
}

std::string aux_supplement_file_name(const SchemeRef& ref) {
    return "aux_user." + std::string(ref.custom ? "custom_" : "") + ref.id + ".tsv";
}

}  // namespace cxxime
