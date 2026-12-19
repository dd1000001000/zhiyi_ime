// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
#include "zhuyin_layout.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <sstream>
#include <utility>

#include <json.hpp>

#include <cxxime/utf8_path.h>

namespace cxxime {
namespace {

constexpr std::string_view kInitials = "ㄅㄆㄇㄈㄉㄊㄋㄌㄍㄎㄏㄐㄑㄒㄓㄔㄕㄖㄗㄘㄙ";
constexpr std::string_view kMedials = "ㄧㄨㄩ";
constexpr std::string_view kRimes = "ㄚㄛㄜㄝㄞㄟㄠㄡㄢㄣㄤㄥㄦ";
constexpr std::size_t kMaxPinyinLetters = 10;  // as libchewing

enum class Slot { kNone, kInitial, kMedial, kRime };

// Every symbol is 3 bytes of UTF-8 in one block, so a byte search finds whole symbols only.
Slot slot_of(std::string_view symbol) {
    if (symbol.size() != 3) return Slot::kNone;
    if (kInitials.find(symbol) != std::string_view::npos) return Slot::kInitial;
    if (kMedials.find(symbol) != std::string_view::npos) return Slot::kMedial;
    if (kRimes.find(symbol) != std::string_view::npos) return Slot::kRime;
    return Slot::kNone;
}

std::string& slot(ZhuyinSyllable& syllable, Slot which) {
    if (which == Slot::kInitial) return syllable.initial;
    if (which == Slot::kMedial) return syllable.medial;
    return syllable.rime;
}

void put(ZhuyinSyllable& syllable, const std::string& symbol) { slot(syllable, slot_of(symbol)) = symbol; }

const std::string* changed(const std::vector<ZhuyinLayout::Change>& changes, const std::string& from) {
    for (const auto& change : changes) {
        if (change.from == from) return &change.to;
    }
    return nullptr;
}

void change_initial(const std::vector<ZhuyinLayout::Change>& changes, ZhuyinSyllable& syllable) {
    if (const std::string* to = changed(changes, syllable.initial)) syllable.initial = *to;
}

bool medial_i_or_yu(const std::string& medial) { return medial == "ㄧ" || medial == "ㄩ"; }

int tone_of_key(const ZhuyinLayout& layout, char key) {
    if (key == ' ') return 1;
    for (const auto& [tone_key, tone] : layout.tones) {
        if (tone_key == key) return tone;
    }
    return 0;
}

const ZhuyinLayout::Key* find_key(const ZhuyinLayout& layout, char key) {
    for (const auto& entry : layout.keys) {
        if (entry.key == key) return &entry;
    }
    return nullptr;
}

// 26-key layouts (libchewing src/editor/zhuyin_layout/hsu.rs, et26.rs).
bool feed_26key(const ZhuyinLayout& layout, char key, ZhuyinSyllable& now, bool* finished) {
    const int tone = tone_of_key(layout, key);
    if (tone != 0 && !now.empty()) {
        if (now.medial.empty() && now.rime.empty()) {
            if (const std::string* to = changed(layout.alone_at_tone, now.initial)) {
                const std::string symbol = *to;
                now.initial.clear();
                put(now, symbol);
            }
        }
        if (medial_i_or_yu(now.medial)) change_initial(layout.after_i_yu, now);
        now.tone = tone;
        *finished = true;
        return true;
    }
    const ZhuyinLayout::Key* entry = find_key(layout, key);
    if (entry == nullptr) return false;
    const bool use_second = !entry->second.empty() &&
                            (!slot(now, slot_of(entry->first)).empty() || !now.medial.empty());
    const std::string& symbol = use_second ? entry->second : entry->first;
    if (medial_i_or_yu(now.medial)) change_initial(layout.after_i_yu, now);
    if (symbol == "ㄨ" || (slot_of(symbol) == Slot::kRime && now.medial.empty())) {
        change_initial(layout.before_u_or_rime, now);
    }
    if (medial_i_or_yu(symbol)) change_initial(layout.before_i_yu, now);
    put(now, symbol);
    return true;
}

bool feed_pinyin(const ZhuyinLayout& layout, char key, ZhuyinSyllable& now, bool* finished) {
    if (key >= 'a' && key <= 'z') {
        if (now.letters.size() >= kMaxPinyinLetters) return false;
        now.letters.push_back(key);
        return true;
    }
    const int tone = tone_of_key(layout, key);
    if (tone == 0 || now.letters.empty()) return false;
    const std::string symbols = pinyin_to_zhuyin(now.letters);
    if (symbols.empty()) return false;
    ZhuyinSyllable done;
    for (std::size_t i = 0; i + 3 <= symbols.size(); i += 3) put(done, symbols.substr(i, 3));
    done.tone = tone;
    now = std::move(done);
    *finished = true;
    return true;
}

bool feed_direct(const ZhuyinLayout& layout, char key, ZhuyinSyllable& now, bool* finished) {
    const int tone = tone_of_key(layout, key);
    if (tone != 0) {
        if (now.empty()) return false;
        now.tone = tone;
        *finished = true;
        return true;
    }
    const ZhuyinLayout::Key* entry = find_key(layout, key);
    if (entry == nullptr) return false;
    put(now, entry->first);
    return true;
}

// data/tools/dict_builder/zhuyin_pinyin.py, table for table.
const std::pair<std::string_view, std::string_view> kInitialPinyin[] = {
    {"ㄅ", "b"}, {"ㄆ", "p"}, {"ㄇ", "m"}, {"ㄈ", "f"}, {"ㄉ", "d"}, {"ㄊ", "t"}, {"ㄋ", "n"},
    {"ㄌ", "l"}, {"ㄍ", "g"}, {"ㄎ", "k"}, {"ㄏ", "h"}, {"ㄐ", "j"}, {"ㄑ", "q"}, {"ㄒ", "x"},
    {"ㄓ", "zh"}, {"ㄔ", "ch"}, {"ㄕ", "sh"}, {"ㄖ", "r"}, {"ㄗ", "z"}, {"ㄘ", "c"}, {"ㄙ", "s"},
};
// Finals after an initial.
const std::pair<std::string_view, std::string_view> kFinalPinyin[] = {
    {"", "i"},
    {"ㄚ", "a"}, {"ㄛ", "o"}, {"ㄜ", "e"}, {"ㄝ", "e"}, {"ㄞ", "ai"}, {"ㄟ", "ei"}, {"ㄠ", "ao"},
    {"ㄡ", "ou"}, {"ㄢ", "an"}, {"ㄣ", "en"}, {"ㄤ", "ang"}, {"ㄥ", "eng"}, {"ㄦ", "er"},
    {"ㄧ", "i"}, {"ㄧㄚ", "ia"}, {"ㄧㄛ", "io"}, {"ㄧㄝ", "ie"}, {"ㄧㄞ", "iai"}, {"ㄧㄠ", "iao"},
    {"ㄧㄡ", "iu"}, {"ㄧㄢ", "ian"}, {"ㄧㄣ", "in"}, {"ㄧㄤ", "iang"}, {"ㄧㄥ", "ing"},
    {"ㄨ", "u"}, {"ㄨㄚ", "ua"}, {"ㄨㄛ", "uo"}, {"ㄨㄞ", "uai"}, {"ㄨㄟ", "ui"}, {"ㄨㄢ", "uan"},
    {"ㄨㄣ", "un"}, {"ㄨㄤ", "uang"}, {"ㄨㄥ", "ong"},
    {"ㄩ", "v"}, {"ㄩㄝ", "ve"}, {"ㄩㄢ", "van"}, {"ㄩㄣ", "vn"}, {"ㄩㄥ", "iong"},
};
// Finals with no initial.
const std::pair<std::string_view, std::string_view> kAlonePinyin[] = {
    {"ㄚ", "a"}, {"ㄛ", "o"}, {"ㄜ", "e"}, {"ㄝ", "e"}, {"ㄞ", "ai"}, {"ㄟ", "ei"}, {"ㄠ", "ao"},
    {"ㄡ", "ou"}, {"ㄢ", "an"}, {"ㄣ", "en"}, {"ㄤ", "ang"}, {"ㄥ", "eng"}, {"ㄦ", "er"},
    {"ㄧ", "yi"}, {"ㄧㄚ", "ya"}, {"ㄧㄛ", "yo"}, {"ㄧㄝ", "ye"}, {"ㄧㄞ", "yai"}, {"ㄧㄠ", "yao"},
    {"ㄧㄡ", "you"}, {"ㄧㄢ", "yan"}, {"ㄧㄣ", "yin"}, {"ㄧㄤ", "yang"}, {"ㄧㄥ", "ying"},
    {"ㄨ", "wu"}, {"ㄨㄚ", "wa"}, {"ㄨㄛ", "wo"}, {"ㄨㄞ", "wai"}, {"ㄨㄟ", "wei"}, {"ㄨㄢ", "wan"},
    {"ㄨㄣ", "wen"}, {"ㄨㄤ", "wang"}, {"ㄨㄥ", "weng"},
    {"ㄩ", "yu"}, {"ㄩㄝ", "yue"}, {"ㄩㄢ", "yuan"}, {"ㄩㄣ", "yun"}, {"ㄩㄥ", "yong"},
};

template <std::size_t N>
std::optional<std::string_view> lookup(const std::pair<std::string_view, std::string_view> (&table)[N],
                                       std::string_view key) {
    for (const auto& [zhuyin, pinyin] : table) {
        if (zhuyin == key) return pinyin;
    }
    return std::nullopt;
}

bool is_tone_mark(std::string_view text, std::size_t at, std::size_t* length) {
    for (std::string_view mark : {"ˊ", "ˇ", "ˋ", "˙"}) {
        if (text.substr(at, mark.size()) == mark) {
            *length = mark.size();
            return true;
        }
    }
    return false;
}

// pinyin -> Zhuyin for every syllable zhuyin_to_pinyin writes; the first spelling wins where two give the
// same letters (ㄌㄜ before ㄌㄝ, ㄅㄛ before ㄅㄨㄛ). ㄐㄑㄒ take only ㄧ / ㄩ (ju is ㄐㄩ, not ㄐㄨ).
const std::map<std::string, std::string, std::less<>>& pinyin_zhuyin_table() {
    static const auto table = [] {
        std::map<std::string, std::string, std::less<>> out;
        auto add = [&out](const std::string& zhuyin) {
            if (auto pinyin = zhuyin_to_pinyin(zhuyin)) out.emplace(*pinyin, zhuyin);
        };
        for (const auto& [initial, letters] : kInitialPinyin) {
            const bool jqx = letters == "j" || letters == "q" || letters == "x";
            for (const auto& [final_zhuyin, final_letters] : kFinalPinyin) {
                const std::string_view medial = final_zhuyin.substr(0, std::min<std::size_t>(3, final_zhuyin.size()));
                if (jqx && medial != "ㄧ" && medial != "ㄩ") continue;
                add(std::string(initial) + std::string(final_zhuyin));
            }
        }
        for (const auto& [zhuyin, letters] : kAlonePinyin) add(std::string(zhuyin));
        return out;
    }();
    return table;
}

}  // namespace

std::string ZhuyinSyllable::text() const {
    if (!letters.empty()) return letters;
    return symbols() + std::string(zhuyin_tone_mark(tone));
}

bool parse_zhuyin_layouts(std::string_view json_text, std::vector<ZhuyinLayout>* layouts, std::string* error) {
    const nlohmann::json json = nlohmann::json::parse(json_text, nullptr, false);
    auto fail = [error](const std::string& message) {
        if (error != nullptr) *error = message;
        return false;
    };
    if (json.is_discarded() || !json.is_object() || !json.contains("layouts") || !json["layouts"].is_array()) {
        return fail("zhuyin layouts: not a JSON object with \"layouts\"");
    }
    auto single_key = [](const std::string& text) { return text.size() == 1 ? text[0] : '\0'; };
    auto read_changes = [&](const nlohmann::json& object, const char* name, const std::string& id,
                            std::vector<ZhuyinLayout::Change>* out) {
        if (!object.contains(name)) return true;
        if (!object[name].is_object()) return fail(id + ": " + name + " is not an object");
        for (const auto& [from, to] : object[name].items()) {
            if (!to.is_string() || slot_of(from) != Slot::kInitial || slot_of(to.get<std::string>()) == Slot::kNone) {
                return fail(id + ": bad " + name + " entry " + from);
            }
            out->push_back({from, to.get<std::string>()});
        }
        return true;
    };
    std::vector<ZhuyinLayout> result;
    for (const auto& item : json["layouts"]) {
        ZhuyinLayout layout;
        if (!item.is_object() || !item.value("id", nlohmann::json()).is_string()) return fail("zhuyin layout without id");
        layout.id = item["id"].get<std::string>();
        const std::string kind = item.value("kind", std::string());
        if (kind == "direct") {
            layout.kind = ZhuyinLayoutKind::kDirect;
        } else if (kind == "26key") {
            layout.kind = ZhuyinLayoutKind::k26Key;
        } else if (kind == "pinyin") {
            layout.kind = ZhuyinLayoutKind::kPinyin;
        } else {
            return fail(layout.id + ": unknown kind \"" + kind + "\"");
        }
        const nlohmann::json keys = item.value("keys", nlohmann::json::object());
        const nlohmann::json tones = item.value("tones", nlohmann::json::object());
        for (const auto& [key, value] : keys.items()) {
            ZhuyinLayout::Key entry;
            entry.key = single_key(key);
            if (value.is_string()) {
                entry.first = value.get<std::string>();
            } else if (value.is_array() && value.size() == 2 && value[0].is_string() && value[1].is_string()) {
                entry.first = value[0].get<std::string>();
                entry.second = value[1].get<std::string>();
            }
            const bool second_ok = entry.second.empty() || slot_of(entry.second) != Slot::kNone;
            if (entry.key == '\0' || entry.key == ' ' || slot_of(entry.first) == Slot::kNone || !second_ok) {
                return fail(layout.id + ": bad key \"" + key + "\"");
            }
            layout.keys.push_back(std::move(entry));
        }
        for (const auto& [key, value] : tones.items()) {
            const int tone = value.is_number_integer() ? value.get<int>() : 0;
            if (single_key(key) == '\0' || tone < 1 || tone > 5) return fail(layout.id + ": bad tone key \"" + key + "\"");
            layout.tones.emplace_back(single_key(key), tone);
        }
        if (!read_changes(item, "before_u_or_rime", layout.id, &layout.before_u_or_rime) ||
            !read_changes(item, "before_i_yu", layout.id, &layout.before_i_yu) ||
            !read_changes(item, "after_i_yu", layout.id, &layout.after_i_yu) ||
            !read_changes(item, "alone_at_tone", layout.id, &layout.alone_at_tone)) {
            return false;
        }
        result.push_back(std::move(layout));
    }
    *layouts = std::move(result);
    return true;
}

bool load_zhuyin_layouts(const std::string& path, std::vector<ZhuyinLayout>* layouts, std::string* error) {
    std::ifstream stream(utf8_fs_path(path), std::ios::binary);
    if (!stream) {
        if (error != nullptr) *error = "cannot read " + path;
        return false;
    }
    std::ostringstream text;
    text << stream.rdbuf();
    return parse_zhuyin_layouts(text.str(), layouts, error);
}

const ZhuyinLayout* find_zhuyin_layout(const std::vector<ZhuyinLayout>& layouts, std::string_view id) {
    for (const auto& layout : layouts) {
        if (layout.id == id) return &layout;
    }
    return nullptr;
}

bool zhuyin_feed(const ZhuyinLayout& layout, char key, ZhuyinSyllable& now, bool* finished) {
    *finished = false;
    ZhuyinSyllable next = now;
    bool taken = false;
    switch (layout.kind) {
        case ZhuyinLayoutKind::kDirect: taken = feed_direct(layout, key, next, finished); break;
        case ZhuyinLayoutKind::k26Key: taken = feed_26key(layout, key, next, finished); break;
        case ZhuyinLayoutKind::kPinyin: taken = feed_pinyin(layout, key, next, finished); break;
    }
    if (taken) now = std::move(next);
    return taken;
}

std::optional<std::string> zhuyin_to_pinyin(std::string_view zhuyin) {
    std::string text;
    for (std::size_t i = 0; i < zhuyin.size();) {
        std::size_t length = 0;
        if (is_tone_mark(zhuyin, i, &length)) {
            i += length;
        } else {
            text.push_back(zhuyin[i++]);
        }
    }
    if (text.empty()) return std::nullopt;
    const auto initial = text.size() >= 3 ? lookup(kInitialPinyin, std::string_view(text).substr(0, 3))
                                          : std::nullopt;
    if (!initial) {
        if (auto alone = lookup(kAlonePinyin, text)) return std::string(*alone);
        return std::nullopt;
    }
    const std::string_view rest = std::string_view(text).substr(3);
    auto final_letters = lookup(kFinalPinyin, rest);
    if (!final_letters) return std::nullopt;
    const std::string_view i = *initial;
    const bool buzzing = i == "zh" || i == "ch" || i == "sh" || i == "r" || i == "z" || i == "c" || i == "s";
    if (rest.empty() && !buzzing) return std::nullopt;
    std::string final_text(*final_letters);
    if ((i == "j" || i == "q" || i == "x") && final_text[0] == 'v') final_text = "u" + final_text.substr(1);
    if ((i == "b" || i == "p" || i == "m" || i == "f") && final_text == "uo") final_text = "o";
    return std::string(i) + final_text;
}

std::string pinyin_to_zhuyin(std::string_view pinyin) {
    const auto& table = pinyin_zhuyin_table();
    // The other common ways to write ü, as libchewing reads them: lue / nue (= lve / nve), jv / qv / xv
    // (= ju / qu / xu, also jve jvan jvn).
    std::string spelling(pinyin);
    if (spelling == "lue" || spelling == "nue") spelling[1] = 'v';
    if (spelling.size() >= 2 && (spelling[0] == 'j' || spelling[0] == 'q' || spelling[0] == 'x') && spelling[1] == 'v') {
        spelling[1] = 'u';
    }
    const auto found = table.find(spelling);
    return found == table.end() ? std::string() : found->second;
}

std::string_view zhuyin_tone_mark(int tone) {
    switch (tone) {
        case 2: return "ˊ";
        case 3: return "ˇ";
        case 4: return "ˋ";
        case 5: return "˙";
        default: return {};
    }
}

}  // namespace cxxime
