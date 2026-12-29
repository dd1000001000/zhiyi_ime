// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/script_convert.h>

#include <algorithm>
#include <atomic>
#include <vector>

#include <cxxime/data_path.h>
#include <cxxime/logging.h>
#include <cxxime/utf8_path.h>

namespace cxxime {

namespace {

// Bytes of the UTF-8 sequence starting with `lead` (1 for a stray byte, so it is passed through).
std::size_t sequence_length(unsigned char lead) {
    if (lead >= 0xF0) return 4;
    if (lead >= 0xE0) return 3;
    if (lead >= 0xC0) return 2;
    return 1;
}

std::size_t code_points(std::string_view text) {
    std::size_t count = 0;
    for (std::size_t i = 0; i < text.size(); i += sequence_length(static_cast<unsigned char>(text[i]))) {
        ++count;
    }
    return count;
}

}  // namespace

std::optional<Variant> parse_variant(std::string_view id) {
    if (id == "generic") return Variant::kGeneric;
    if (id == "tw") return Variant::kTaiwan;
    if (id == "hk") return Variant::kHongKong;
    return std::nullopt;
}

std::shared_ptr<const ScriptConverter> ScriptConverter::load(const std::string& folder) {
    auto converter = std::make_shared<ScriptConverter>();
    // Reads one OpenCC table into `table`: "key<TAB>value [value...]" lines, # comments. A key
    // already there is kept, so of two tables read into one the first wins a tie (OpenCC's
    // dictionary group: phrases before characters).
    // `characters` (null: none) collects the keys that are none of their own values.
    auto read = [&folder](const char* name, Table& table, std::unordered_set<std::string>* characters = nullptr) {
        const std::string path = folder + "\\" + name;
        std::string text;
        if (!read_text_file_utf8(path, &text)) {
            CXXIME_LOG(L"ScriptConvert: cannot read %ls", utf8_to_wide_path(path).c_str());
            return;
        }
        std::size_t start = 0;
        while (start < text.size()) {
            std::size_t end = text.find('\n', start);
            if (end == std::string::npos) end = text.size();
            std::string_view line(text.data() + start, end - start);
            start = end + 1;
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            const std::size_t tab = line.find('\t');
            if (line.empty() || line[0] == '#' || tab == 0 || tab == std::string_view::npos) continue;
            const std::string_view values = line.substr(tab + 1);
            const std::string_view value = values.substr(0, values.find(' '));  // the first value is the default
            if (value.empty()) continue;
            const std::string_view key = line.substr(0, tab);
            // As bytes: no character's UTF-8 is a part of another's.
            if (characters && values.find(key) == std::string_view::npos) characters->emplace(key);
            if (table.values.emplace(key, value).second) {
                table.longest = (std::max)(table.longest, code_points(key));
            }
        }
    };
    read("STPhrases.txt", converter->to_hant_);
    read("STCharacters.txt", converter->to_hant_, &converter->simplified_only_);
    read("TSPhrases.txt", converter->to_hans_);
    read("TSCharacters.txt", converter->to_hans_);
    read("TWVariants.txt", converter->taiwan_);
    read("HKVariants.txt", converter->hong_kong_);
    // Traditional characters too: those with a Simplified form of their own, and those the tables write.
    for (const auto& [key, value] : converter->to_hans_.values) converter->simplified_only_.erase(key);
    for (const Table* table : {&converter->to_hant_, &converter->taiwan_, &converter->hong_kong_}) {
        for (const auto& [key, value] : table->values) {
            for (std::size_t at = 0; at < value.size();) {
                const std::size_t length = sequence_length(static_cast<unsigned char>(value[at]));
                converter->simplified_only_.erase(value.substr(at, length));
                at += length;
            }
        }
    }
    return converter;
}

namespace {
std::atomic<bool> shared_asked{false};
}  // namespace

std::shared_ptr<const ScriptConverter> ScriptConverter::shared() {
    shared_asked = true;
    static const std::shared_ptr<const ScriptConverter> converter = load(data_path("opencc"));
    return converter;
}

bool ScriptConverter::shared_loaded() { return shared_asked; }

std::string ScriptConverter::convert(std::string_view text, ConvertDirection direction) const {
    return longest_match(text, direction == ConvertDirection::kToTraditional ? to_hant_ : to_hans_);
}

std::string ScriptConverter::apply_variants(std::string_view text, Variant variant) const {
    switch (variant) {
    case Variant::kTaiwan: return longest_match(text, taiwan_);
    case Variant::kHongKong: return longest_match(text, hong_kong_);
    case Variant::kGeneric: break;
    }
    return std::string(text);
}

std::string ScriptConverter::traditional_text(std::string_view text, Variant variant) const {
    return apply_variants(convert(text, ConvertDirection::kToTraditional), variant);
}

bool ScriptConverter::written_simplified(std::string_view text) const {
    return convert(text, ConvertDirection::kToSimplified) == text &&
           convert(text, ConvertDirection::kToTraditional) != text && traditional_text(text, Variant::kTaiwan) != text &&
           traditional_text(text, Variant::kHongKong) != text;
}

bool ScriptConverter::has_simplified_only(std::string_view text) const {
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t length = sequence_length(static_cast<unsigned char>(text[at]));
        if (simplified_only_.count(std::string(text.substr(at, length))) > 0) return true;
        at += length;
    }
    return false;
}

// From the left: the longest key starting here gives its value, else one code point as it is.
std::string ScriptConverter::longest_match(std::string_view text, const Table& table) {
    if (table.values.empty()) return std::string(text);
    std::string out;
    out.reserve(text.size());
    std::vector<std::size_t> ends;  // byte ends of the next 1, 2, ... code points
    std::size_t i = 0;
    while (i < text.size()) {
        ends.clear();
        for (std::size_t end = i; end < text.size() && ends.size() < table.longest;) {
            end = (std::min)(text.size(), end + sequence_length(static_cast<unsigned char>(text[end])));
            ends.push_back(end);
        }
        std::size_t next = ends.front();
        std::string_view replacement = text.substr(i, next - i);
        for (std::size_t n = ends.size(); n > 0; --n) {
            const auto found = table.values.find(std::string(text.substr(i, ends[n - 1] - i)));
            if (found != table.values.end()) {
                next = ends[n - 1];
                replacement = found->second;
                break;
            }
        }
        out.append(replacement);
        i = next;
    }
    return out;
}

}  // namespace cxxime
