// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The shuangpin compiler (cxxime/shuangpin_compiler.h, F8). A port of the shuangpin part of
// data/tools/generate_pinyin_spellings.py (build_shuangpin_script) and of the trie writer in
// data/tools/dict_builder/pinyin_spellings.py, with the defaults of the new format added.

#include <cxxime/shuangpin_compiler.h>

#include <cxxime/letter_units.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <set>
#include <tuple>

namespace cxxime {
namespace {

constexpr int kNormal = 0;
constexpr int kFuzzy = 1;
constexpr int kAbbreviation = 2;
// librime's penalty for a fuzzy spelling: log(0.5), kept as a double and stored as a float.
constexpr double kFuzzyPenalty = -0.6931471805599453;
// A letter unit's spelling (letter_units.h): its own key, an abbreviation of credibility ln 0.5,
// as the full pinyin table (data/tools/generate_pinyin_spellings.py).
constexpr double kLetterCredibility = -0.6931471805599453;
constexpr std::size_t kMaxImportedCollisionGroups = 20;
// More syllables than this on one code is an error even when imported or declared: no scheme
// means that, and a group that size reads like a table taken for the wrong format.
constexpr std::size_t kMaxCollisionGroupSize = 8;
// The file's counts of a node's spellings and children are one byte each.
constexpr std::size_t kMaxTrieCount = 255;
constexpr double kMinImportedCoverage = 0.95;

constexpr const char* kStandardInitials[] = {"zh", "ch", "sh", "b", "p", "m", "f", "d", "t", "n", "l", "g",
                                             "k",  "h",  "j",  "q", "x", "r", "z", "c", "s", "y", "w"};

// ---- Fuzzy pairs (the old files' fuzzy_groups, as code: no regular expressions) ----

struct FuzzyRule {
    enum Kind : std::uint8_t { kPrefix, kAddH, kSuffix, kWhole } kind;
    const char* from;
    const char* to;
};

struct FuzzyGroup {
    std::uint16_t bit;
    FuzzyRule rules[2];
};

// In bit order, two rules each, as the old files' fuzz/…/…/ rules.
const FuzzyGroup kFuzzyGroups[] = {
    {1, {{FuzzyRule::kPrefix, "zh", "z"}, {FuzzyRule::kAddH, "z", "zh"}}},        // ^zh/z, ^z([^h]|$)/zh$1
    {2, {{FuzzyRule::kPrefix, "ch", "c"}, {FuzzyRule::kAddH, "c", "ch"}}},
    {4, {{FuzzyRule::kPrefix, "sh", "s"}, {FuzzyRule::kAddH, "s", "sh"}}},
    {8, {{FuzzyRule::kPrefix, "n", "l"}, {FuzzyRule::kPrefix, "l", "n"}}},
    {16, {{FuzzyRule::kSuffix, "ang", "an"}, {FuzzyRule::kSuffix, "an", "ang"}}},
    {32, {{FuzzyRule::kSuffix, "eng", "en"}, {FuzzyRule::kSuffix, "en", "eng"}}},
    {64, {{FuzzyRule::kSuffix, "ing", "in"}, {FuzzyRule::kSuffix, "in", "ing"}}},
    {128, {{FuzzyRule::kPrefix, "l", "r"}, {FuzzyRule::kPrefix, "r", "l"}}},
    {256, {{FuzzyRule::kPrefix, "f", "h"}, {FuzzyRule::kPrefix, "h", "f"}}},
    {512, {{FuzzyRule::kWhole, "wang", "huang"}, {FuzzyRule::kWhole, "huang", "wang"}}},
};

bool starts_with(std::string_view s, std::string_view prefix) { return s.substr(0, prefix.size()) == prefix; }
bool ends_with(std::string_view s, std::string_view suffix) {
    return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
}

// The rule's spelling of `s`; empty when it does not apply.
std::string apply_rule(const FuzzyRule& rule, std::string_view s) {
    const std::string_view from = rule.from;
    switch (rule.kind) {
    case FuzzyRule::kPrefix:
        if (starts_with(s, from)) return rule.to + std::string(s.substr(from.size()));
        break;
    case FuzzyRule::kAddH:  // ^z([^h]|$) -> zh$1
        if (!s.empty() && s[0] == from[0] && (s.size() == 1 || s[1] != 'h')) {
            return rule.to + std::string(s.substr(1));
        }
        break;
    case FuzzyRule::kSuffix:
        if (ends_with(s, from)) return std::string(s.substr(0, s.size() - from.size())) + rule.to;
        break;
    case FuzzyRule::kWhole:
        if (s == from) return rule.to;
        break;
    }
    return {};
}

// lo (咯) has the keys of luo in most schemes and would share them with 落, 罗, 网络: full pinyin only.
const std::set<std::string>& ignored_set() {
    static const std::set<std::string> set = {"0", "1", "lo"};
    return set;
}

int popcount(unsigned value) {
    int n = 0;
    for (; value; value &= value - 1) ++n;
    return n;
}

// The standard initial `s` starts with (two-letter ones first), whatever the scheme's tables;
// empty for the zero-initial syllables (a, ai, er, ...).
std::string standard_initial_of(std::string_view s) {
    for (const char* name : kStandardInitials) {
        if (starts_with(s, name)) return name;
    }
    return {};
}

// ---- The script: code -> spellings (generate_pinyin_spellings.Script) ----

struct Spelling {
    std::string syllable;
    int type = kNormal;
    double credibility = 0.0;
    std::uint16_t groups = 0;
};

class Script {
public:
    // Script.merge with one source spelling of type normal, credibility 0, no groups.
    void merge(const std::string& code, int rule_type, double rule_credibility, const std::string& syllable,
               std::uint16_t rule_groups) {
        std::vector<Spelling>& target = codes_[code];
        const int new_type = (std::max)(rule_type, kNormal);
        const double new_credibility = 0.0 + rule_credibility;
        const std::uint16_t new_groups = rule_groups;
        for (Spelling& existing : target) {
            if (existing.syllable != syllable) continue;
            if (new_type < existing.type ||
                (new_type == existing.type && popcount(new_groups) < popcount(existing.groups))) {
                existing.groups = new_groups;
            }
            existing.type = (std::min)(existing.type, new_type);
            existing.credibility = (std::max)(existing.credibility, new_credibility);
            return;
        }
        target.push_back({syllable, new_type, new_credibility, new_groups});
    }
    const std::map<std::string, std::vector<Spelling>>& codes() const { return codes_; }

private:
    std::map<std::string, std::vector<Spelling>> codes_;  // sorted by code, as the rows written
};

// ---- Encoding ----

// A final replaced by another before encoding: (initial, final, replacement).
using AliasUse = std::tuple<std::string, std::string, std::string>;

struct Encoded {
    std::vector<std::string> codes;
    std::vector<AliasUse> via;  // per code: the default ü spelling it came from (empty fields: none)
};

class Encoder {
public:
    Encoder(const ShuangpinSpec& spec, const std::set<AliasUse>& dropped) : spec_(spec), dropped_(dropped) {
        // Finals with the defaults: a e i o u v are themselves, van vn ve those of uan un ue.
        finals_ = spec.finals;
        if (spec.has_finals) {
            for (const char c : std::string("aeiouv")) {
                const std::string name(1, c);
                if (!finals_.count(name) && in_alphabet(c)) finals_[name] = {c};
            }
            for (const auto& [v, u] : {std::pair<const char*, const char*>{"van", "uan"}, {"vn", "un"}, {"ve", "ue"}}) {
                if (!finals_.count(v) && finals_.count(u)) finals_[v] = finals_[u];
            }
            // Initials: written, else the letter itself.
            for (const char* name : kStandardInitials) {
                const auto written = spec.initials.find(name);
                if (written != spec.initials.end()) {
                    initials_[name] = written->second;
                } else if (std::strlen(name) == 1 && in_alphabet(name[0])) {
                    initials_[name] = name[0];
                }
            }
        }
        // The ü spellings after j q x y unless the scheme wrote its own (issue #49).
        if (spec.has_final_aliases) {
            aliases_ = spec.final_aliases_by_initial;
        } else {
            default_aliases_ = true;
            for (const char* initial : {"j", "q", "x", "y"}) {
                aliases_[initial] = {{"u", {"u", "v"}}, {"uan", {"van"}}, {"ue", {"ve"}}, {"un", {"vn"}}};
            }
        }
    }

    bool in_alphabet(char c) const { return spec_.alphabet.find(c) != std::string::npos; }
    bool default_aliases() const { return default_aliases_; }
    bool can_split() const { return spec_.has_finals; }
    const std::map<std::string, char>& initials() const { return initials_; }
    const std::map<std::string, std::vector<char>>& finals() const { return finals_; }

    // The initial `s` starts with (the longest); empty when none.
    std::string initial_of(std::string_view s) const {
        for (const char* name : kStandardInitials) {  // two-letter ones first
            if (starts_with(s, name) && initials_.count(name)) return name;
        }
        return {};
    }

    Encoded encode(const std::string& s, std::set<std::string>* used_initials = nullptr,
                   std::set<std::string>* used_finals = nullptr) const {
        Encoded out;
        if (ignored_set().count(s)) return out;
        if (const auto it = spec_.syllables.find(s); it != spec_.syllables.end()) {
            for (const std::string& code : it->second) add(&out, code, {});
            return out;
        }
        if (const auto it = spec_.zero_initials.find(s); it != spec_.zero_initials.end()) {
            for (const std::string& code : it->second) add(&out, code, {});
            return out;
        }
        if (!can_split()) return out;
        const std::string initial = initial_of(s);
        if (initial.empty()) {
            zero_initial(s, spec_.zero_initial.mode, &out);
            if (spec_.zero_initial.has_also) zero_initial(s, spec_.zero_initial.also, &out);
            if (spec_.zero_initial.keep_literal && s.size() == 2) add(&out, s, {});
            if (used_finals && !out.codes.empty() && finals_.count(s)) used_finals->insert(s);
            return out;
        }
        const std::string final = s.substr(initial.size());
        if (final.empty()) return out;
        // The finals to encode: the alias list (minus dropped ones), else the final itself.
        std::vector<std::pair<std::string, AliasUse>> targets;
        const auto initial_aliases = aliases_.find(initial);
        if (initial_aliases != aliases_.end()) {
            const auto alias = initial_aliases->second.find(final);
            if (alias != initial_aliases->second.end()) {
                for (const std::string& target : alias->second) {
                    AliasUse use{initial, final, target};
                    if (default_aliases_ && (dropped_.count(use) || !finals_.count(target))) continue;
                    targets.emplace_back(target, target == final ? AliasUse{} : use);
                }
                if (targets.empty()) targets.emplace_back(final, AliasUse{});
            }
        }
        if (targets.empty()) targets.emplace_back(final, AliasUse{});
        const char initial_key = initials_.at(initial);
        for (const auto& [target, use] : targets) {
            const auto keys = finals_.find(target);
            if (keys == finals_.end()) continue;
            if (used_finals) used_finals->insert(target);
            if (used_initials) used_initials->insert(initial);
            for (const char key : keys->second) add(&out, std::string(1, initial_key) + key, use);
        }
        return out;
    }

    // The zero-initial codes of `s` by `mode` (§2.4). er: the mode's first key + finals.er,
    // or "er" itself when finals has no er (double_first, first_plus_final).
    void zero_initial(const std::string& s, ZeroInitialMode mode, Encoded* out) const {
        if (mode == ZeroInitialMode::kExplicit || s.empty() || static_cast<unsigned char>(s[0]) >= 0x80) return;
        const char fixed = spec_.zero_initial.key;
        const char first = mode == ZeroInitialMode::kFixedKey ? fixed : s[0];
        if (mode == ZeroInitialMode::kFixedKey && fixed == 0) return;
        const auto keys = finals_.find(s);
        if (s == "er") {
            if (keys != finals_.end()) {
                for (const char key : keys->second) add(out, std::string(1, mode == ZeroInitialMode::kFixedKey ? fixed : 'e') + key, {});
            } else if (mode != ZeroInitialMode::kFixedKey) {
                add(out, "er", {});
            }
            return;
        }
        if (mode == ZeroInitialMode::kDoubleFirst) {
            if (s.size() == 1) {
                add(out, s + s, {});
                return;
            }
            if (s.size() == 2) add(out, s, {});
        }
        if (keys == finals_.end()) return;
        for (const char key : keys->second) add(out, std::string(1, first) + key, {});
    }

private:
    void add(Encoded* out, const std::string& code, const AliasUse& use) const {
        if (code.empty() || code.size() > 2 || code[0] == ';') return;
        for (const char c : code) {
            if (!in_alphabet(c)) return;
        }
        if (std::find(out->codes.begin(), out->codes.end(), code) != out->codes.end()) return;
        out->codes.push_back(code);
        out->via.push_back(use);
    }

    const ShuangpinSpec& spec_;
    const std::set<AliasUse>& dropped_;
    std::map<std::string, char> initials_;
    std::map<std::string, std::vector<char>> finals_;
    std::map<std::string, SchemeCodeMap> aliases_;
    bool default_aliases_ = false;
};

// Two spellings of one reading: lue and lve, ju and jv.
std::string reading_of(const std::string& s) {
    for (const char* initial : {"j", "q", "x", "y"}) {
        if (starts_with(s, initial) && s.size() > 1 && s[1] == 'u') return std::string(initial) + "v" + s.substr(2);
    }
    for (const char* initial : {"l", "n"}) {
        if (s == std::string(initial) + "ue") return std::string(initial) + "ve";
    }
    return s;
}

std::string join(const std::vector<std::string>& items, std::size_t most = 20, const char* separator = ", ") {
    std::string out;
    for (std::size_t i = 0; i < items.size() && i < most; ++i) {
        if (i) out += separator;
        out += items[i];
    }
    if (items.size() > most) out += " … (" + std::to_string(items.size()) + ")";
    return out;
}

std::string alias_name(const AliasUse& use) {
    return std::get<0>(use) + ":" + std::get<1>(use) + ">" + std::get<2>(use);
}

// ---- The trie (dict_builder/pinyin_spellings.PatriciaTrie) ----

struct TrieNode {
    std::string key;
    std::vector<std::tuple<std::string, int, float>> spellings;  // syllable, type | groups << 8, credibility
    std::map<unsigned char, std::unique_ptr<TrieNode>> children;
};

void trie_insert(TrieNode* node, std::string_view key, const std::string& syllable, int type, float credibility) {
    while (true) {
        if (key.empty()) {
            node->spellings.emplace_back(syllable, type, credibility);
            return;
        }
        const unsigned char first = static_cast<unsigned char>(key[0]);
        auto found = node->children.find(first);
        if (found == node->children.end()) {
            auto leaf = std::make_unique<TrieNode>();
            leaf->key = std::string(key);
            leaf->spellings.emplace_back(syllable, type, credibility);
            node->children[first] = std::move(leaf);
            return;
        }
        TrieNode* existing = found->second.get();
        std::size_t common = 0;
        while (common < key.size() && common < existing->key.size() && key[common] == existing->key[common]) ++common;
        if (common == existing->key.size()) {
            node = existing;
            key.remove_prefix(common);
            continue;
        }
        // Split the existing child at `common` (never 0: the first byte is the same).
        auto split = std::make_unique<TrieNode>();
        split->key = existing->key.substr(0, common);
        std::unique_ptr<TrieNode> old = std::move(found->second);
        old->key = old->key.substr(common);
        const unsigned char old_first = static_cast<unsigned char>(old->key[0]);
        split->children[old_first] = std::move(old);
        const std::string_view rest = key.substr(common);
        if (!rest.empty()) {
            auto leaf = std::make_unique<TrieNode>();
            leaf->key = std::string(rest);
            leaf->spellings.emplace_back(syllable, type, credibility);
            split->children[static_cast<unsigned char>(rest[0])] = std::move(leaf);
        } else {
            split->spellings.emplace_back(syllable, type, credibility);
        }
        node->children[first] = std::move(split);
        return;
    }
}

template <class T>
void put(std::vector<std::uint8_t>* out, T value) {
    const std::size_t at = out->size();
    out->resize(at + sizeof(T));
    std::memcpy(out->data() + at, &value, sizeof(T));
}

}  // namespace

// ---- Public ----

std::vector<std::uint8_t> serialize_spellings_trie(const std::vector<SpellingRecord>& records) {
    TrieNode root;
    for (const SpellingRecord& record : records) {
        if (record.type < -128 || record.type > 127) return {};  // written as an int8
        trie_insert(&root, record.input, record.syllable,
                    (record.type & 0xFF) | (static_cast<int>(record.fuzzy_groups) << 8), record.credibility);
    }
    // Breadth first, children by their first byte.
    std::vector<const TrieNode*> order;
    std::deque<const TrieNode*> queue = {&root};
    std::map<const TrieNode*, std::uint32_t> index = {{&root, 0}};
    while (!queue.empty()) {
        const TrieNode* node = queue.front();
        queue.pop_front();
        // The counts are one byte each: refuse instead of writing them cut (415 -> 159).
        if (node->spellings.size() > kMaxTrieCount || node->children.size() > kMaxTrieCount) return {};
        order.push_back(node);
        for (const auto& [first, child] : node->children) {
            (void)first;
            index[child.get()] = static_cast<std::uint32_t>(index.size());
            queue.push_back(child.get());
        }
    }
    if (order.size() > UINT32_MAX) return {};
    std::string strings;
    std::map<std::string, std::uint32_t> interned;
    const auto intern = [&](const std::string& value) {
        const auto it = interned.find(value);
        if (it != interned.end()) return it->second;
        const std::uint32_t offset = static_cast<std::uint32_t>(strings.size());
        strings += value;
        interned.emplace(value, offset);
        return offset;
    };
    std::vector<std::uint8_t> nodes;
    for (const TrieNode* node : order) {
        put<std::uint32_t>(&nodes, intern(node->key));
        put<std::uint32_t>(&nodes, static_cast<std::uint32_t>(node->key.size()));
        put<std::uint8_t>(&nodes, static_cast<std::uint8_t>(node->spellings.size()));
        put<std::uint8_t>(&nodes, static_cast<std::uint8_t>(node->children.size()));
        put<std::uint16_t>(&nodes, 0);
        for (const auto& [syllable, type, credibility] : node->spellings) {
            put<std::uint32_t>(&nodes, intern(syllable));
            put<std::uint32_t>(&nodes, static_cast<std::uint32_t>(syllable.size()));
            put<std::int8_t>(&nodes, static_cast<std::int8_t>(type & 0xFF));
            put<std::uint16_t>(&nodes, static_cast<std::uint16_t>((type >> 8) & 0xFFFF));
            put<float>(&nodes, credibility);
        }
        for (const auto& [first, child] : node->children) {
            put<std::uint8_t>(&nodes, first);
            put<std::uint8_t>(&nodes, 0);
            put<std::uint16_t>(&nodes, 0);
            put<std::uint32_t>(&nodes, index.at(child.get()));
        }
    }
    // Offsets and lengths are 32-bit: the strings, the nodes and the header must fit.
    if (strings.size() > UINT32_MAX || nodes.size() > UINT32_MAX - 28 - strings.size()) return {};
    std::vector<std::uint8_t> out;
    static const char kMagic[8] = {'C', 'X', 'S', 'P', 'L', '\x03', '\0', '\0'};
    out.insert(out.end(), kMagic, kMagic + 8);
    constexpr std::uint32_t kHeaderSize = 28;
    put<std::uint32_t>(&out, 3);
    put<std::uint32_t>(&out, static_cast<std::uint32_t>(order.size()));
    put<std::uint32_t>(&out, static_cast<std::uint32_t>(strings.size()));
    put<std::uint32_t>(&out, kHeaderSize);
    put<std::uint32_t>(&out, kHeaderSize + static_cast<std::uint32_t>(nodes.size()));
    out.insert(out.end(), nodes.begin(), nodes.end());
    out.insert(out.end(), strings.begin(), strings.end());
    return out;
}

bool read_spellings_syllables(const std::uint8_t* data, std::size_t size, std::vector<std::string>* out) {
    out->clear();
    if (size < 28 || std::memcmp(data, "CXSPL", 6) != 0) return false;
    const auto u32 = [&](std::size_t at) {
        std::uint32_t v;
        std::memcpy(&v, data + at, 4);
        return v;
    };
    if (u32(8) != 3) return false;
    const std::uint32_t node_count = u32(12), string_size = u32(16), nodes_offset = u32(20), strings_offset = u32(24);
    // The nodes lie between the header and the strings; every offset and index stays inside.
    if (nodes_offset < 28 || strings_offset < nodes_offset || strings_offset > size ||
        string_size > size - strings_offset || node_count == 0) {
        return false;
    }
    const auto in_strings = [&](std::uint32_t offset, std::uint32_t length) {
        return offset <= string_size && length <= string_size - offset;
    };
    std::set<std::string> syllables;
    std::size_t pos = nodes_offset;
    for (std::uint32_t n = 0; n < node_count; ++n) {
        if (strings_offset - pos < 12) return false;
        if (!in_strings(u32(pos), u32(pos + 4))) return false;  // the node's key
        const std::size_t spellings = data[pos + 8], children = data[pos + 9];
        pos += 12;
        if (strings_offset - pos < spellings * 15 + children * 8) return false;
        for (std::size_t s = 0; s < spellings; ++s) {
            const std::uint32_t offset = u32(pos), length = u32(pos + 4);
            if (!in_strings(offset, length)) return false;
            syllables.emplace(reinterpret_cast<const char*>(data) + strings_offset + offset, length);
            pos += 15;
        }
        for (std::size_t c = 0; c < children; ++c) {
            if (u32(pos + 4) >= node_count) return false;  // the child's node index
            pos += 8;
        }
    }
    out->assign(syllables.begin(), syllables.end());
    return true;
}

const std::vector<std::string>& shuangpin_ignored_syllables() {
    static const std::vector<std::string> list(ignored_set().begin(), ignored_set().end());
    return list;
}

std::vector<std::pair<std::string, std::uint16_t>> fuzzy_aliases_of(std::string_view syllable) {
    std::vector<std::pair<std::string, std::uint16_t>> out;
    for (const FuzzyGroup& group : kFuzzyGroups) {
        for (const FuzzyRule& rule : group.rules) {
            std::string alias = apply_rule(rule, syllable);
            if (alias.empty() || alias == syllable) continue;
            out.emplace_back(std::move(alias), group.bit);
        }
    }
    return out;
}

std::vector<std::string> fuzzy_only_spellings(const std::vector<std::string>& syllabary) {
    const std::set<std::string> real(syllabary.begin(), syllabary.end());
    std::set<std::string> out;
    for (const std::string& s : real) {
        for (const auto& [alias, bit] : fuzzy_aliases_of(s)) {
            (void)bit;
            if (!real.count(alias)) out.insert(alias);
        }
    }
    return std::vector<std::string>(out.begin(), out.end());
}

bool compile_shuangpin(const ShuangpinSpec& spec, const std::vector<std::string>& syllabary_in,
                       const ShuangpinCompileOptions& options, ShuangpinCompiled* out, SchemeReport* report) {
    *out = ShuangpinCompiled();
    const std::size_t errors_before = report->error_count();
    const bool builtin = options.origin == SchemeOrigin::kBuiltin;
    // The letter units of letter words (U盘's u, letter_units.h) are no syllables of the scheme: each
    // is typed by its own key, outside the scheme's codes, its coverage and its fuzzy pairs.
    std::vector<std::string> letters;
    const std::vector<std::string> syllabary = [&] {
        std::set<std::string> unique;
        for (const std::string& s : syllabary_in) {
            if (is_letter_unit(s)) {
                letters.push_back(s);
            } else {
                unique.insert(s);
            }
        }
        return std::vector<std::string>(unique.begin(), unique.end());  // sorted(syllabary)
    }();
    std::sort(letters.begin(), letters.end());
    letters.erase(std::unique(letters.begin(), letters.end()), letters.end());
    const std::set<std::string> real(syllabary.begin(), syllabary.end());
    if (spec.alphabet.empty()) {
        report->error("scheme.err_field", {"/shuangpin/alphabet", "missing"});
        return false;
    }

    // The spellings a scheme may name: the syllables, the fuzzy spellings, the other ü spelling.
    // A letter unit's name too (schemes written for the old one-letter syllables f g i l n r u v
    // still load); what a scheme writes for it is not used (each letter is its own key).
    std::set<std::string> known = real;
    for (char c = 'b'; c <= 'z'; ++c) {
        if (is_letter_unit(std::string(1, c))) known.insert(std::string(1, c));
    }
    for (const std::string& s : fuzzy_only_spellings(syllabary)) known.insert(s);
    for (const std::string& s : syllabary) {
        if (s.size() == 3 && (s[0] == 'l' || s[0] == 'n') && s.substr(1) == "ve") known.insert(s.substr(0, 1) + "ue");
        if (s.size() == 3 && (s[0] == 'l' || s[0] == 'n') && s.substr(1) == "ue") known.insert(s.substr(0, 1) + "ve");
    }
    const auto check_known = [&](const SchemeCodeMap& map, const char* field) {
        for (const auto& [spelling, codes] : map) {
            (void)codes;
            if (!known.count(spelling)) {
                report->error("scheme.err_field", {std::string("/shuangpin/") + field + "/" + spelling,
                                                   "not a syllable or a fuzzy spelling of one"});
            }
        }
    };
    check_known(spec.syllables, "syllables");
    check_known(spec.zero_initials, "zero_initials");
    for (const auto& [code, spellings] : spec.expected_collisions) {
        for (const std::string& s : spellings) {
            if (!known.count(s)) {
                report->error("scheme.err_field", {"/shuangpin/expected_collisions/" + code + "/" + s,
                                                   "not a syllable"});
            }
        }
    }
    if (report->error_count() != errors_before) return false;

    // Codes of every syllable; default ü spellings that collide are dropped one by one.
    std::set<AliasUse> dropped;
    std::map<std::string, Encoded> encoded;
    const auto problem_groups = [&](const std::map<std::string, Encoded>& by_syllable) {
        std::map<std::string, std::set<std::string>> by_code;
        for (const auto& [s, e] : by_syllable) {
            for (const std::string& code : e.codes) by_code[code].insert(s);
        }
        std::map<std::string, std::set<std::string>> problems;
        for (const auto& [code, set] : by_code) {
            if (set.size() < 2) continue;
            std::set<std::string> readings;
            for (const std::string& s : set) readings.insert(reading_of(s));
            if (readings.size() == 1) continue;
            const auto declared = spec.expected_collisions.find(code);
            if (declared != spec.expected_collisions.end() &&
                std::all_of(set.begin(), set.end(), [&](const std::string& s) {
                    return std::find(declared->second.begin(), declared->second.end(), s) != declared->second.end();
                })) {
                continue;
            }
            problems[code] = set;
        }
        return problems;
    };
    for (int round = 0; round < 64; ++round) {
        encoded.clear();
        Encoder encoder(spec, dropped);
        for (const std::string& s : syllabary) {
            if (ignored_set().count(s)) continue;
            encoded[s] = encoder.encode(s);
        }
        if (!encoder.default_aliases()) break;
        bool more = false;
        for (const auto& [code, set] : problem_groups(encoded)) {
            for (const std::string& s : set) {
                const Encoded& e = encoded[s];
                for (std::size_t i = 0; i < e.codes.size(); ++i) {
                    if (e.codes[i] == code && !std::get<0>(e.via[i]).empty() && dropped.insert(e.via[i]).second) {
                        more = true;
                    }
                }
            }
        }
        if (!more) break;
    }
    const Encoder encoder(spec, dropped);
    for (const AliasUse& use : dropped) out->dropped_aliases.push_back(alias_name(use));
    if (!out->dropped_aliases.empty()) {
        report->warning("scheme.warn_uv_dropped", {join(out->dropped_aliases)});
    }

    // Coverage: every syllable typed. Imported: zero-initial ones filled by double_first (or the
    // fixed key), the rest listed as not typed; under 95%, or no finals to fall back on, is an error.
    // Only a scheme with finals is filled: the default codes are made from its finals, and a
    // scheme of syllables alone has nothing to make them from (§3.3: it must list every one).
    // Zero-initial by the standard initials, not the scheme's (it may not write them all).
    std::vector<std::string> missing;
    for (auto& [s, e] : encoded) {
        if (!e.codes.empty()) continue;
        if (!builtin && spec.has_finals && standard_initial_of(s).empty()) {
            Encoded filled;
            encoder.zero_initial(s, spec.zero_initial.key ? ZeroInitialMode::kFixedKey : ZeroInitialMode::kDoubleFirst,
                                 &filled);
            if (!filled.codes.empty()) {
                e = filled;
                out->filled.push_back(s);
                continue;
            }
        }
        missing.push_back(s);
    }
    const std::size_t total = encoded.size();
    if (builtin && (!missing.empty() || !out->filled.empty())) {
        report->error("scheme.err_missing", {std::to_string(missing.size()), join(missing)});
    } else if (!missing.empty() &&
               (!spec.has_finals || total == 0 ||
                static_cast<double>(total - missing.size()) < kMinImportedCoverage * static_cast<double>(total))) {
        report->error("scheme.err_missing", {std::to_string(missing.size()), join(missing)});
    } else {
        if (!out->filled.empty()) {
            std::vector<std::string> listed = out->filled;
            for (std::string& s : listed) s += "=" + encoded[s].codes.front();
            report->warning("scheme.warn_filled", {std::to_string(listed.size()), join(listed)});
        }
        if (!missing.empty()) {
            // These cannot be typed: name the finals to add too.
            std::set<std::string> finals;
            for (const std::string& s : missing) {
                const std::string final = s.substr(standard_initial_of(s).size());
                finals.insert(final.empty() ? "syllables." + s : "finals." + final);
            }
            report->warning("scheme.warn_missing",
                            {std::to_string(missing.size()),
                             join(missing) + " (" + join(std::vector<std::string>(finals.begin(), finals.end())) + ")"});
        }
    }

    // Collisions: only two spellings of one reading, or what the scheme declared. A group of
    // more than 8 syllables is an error whatever the origin, declared or not.
    {
        std::map<std::string, std::set<std::string>> by_code;
        for (const auto& [s, e] : encoded) {
            for (const std::string& code : e.codes) by_code[code].insert(s);
        }
        // The spellings only the fuzzy rules make count too (12-08 review: all 57 of them on
        // one code passed the check), as the trie below gets them.
        for (const FuzzyGroup& group : kFuzzyGroups) {
            for (const std::string& s : syllabary) {
                for (const FuzzyRule& rule : group.rules) {
                    const std::string alias = apply_rule(rule, s);
                    if (alias.empty() || alias == s || real.count(alias) || encoded.count(alias)) continue;
                    for (const std::string& code : encoder.encode(alias).codes) by_code[code].insert(alias);
                }
            }
        }
        std::vector<std::string> big;
        for (const auto& [code, set] : by_code) {
            if (set.size() > kMaxCollisionGroupSize) {
                big.push_back(code + "=" + join(std::vector<std::string>(set.begin(), set.end()), 8, "/"));
            }
        }
        if (!big.empty()) {
            report->error("scheme.err_collision", {std::to_string(big.size()), join(big)});
            return false;
        }
    }
    const std::map<std::string, std::set<std::string>> problems = problem_groups(encoded);
    if (!problems.empty()) {
        std::vector<std::string> groups;
        for (const auto& [code, set] : problems) {
            groups.push_back(code + "=" + join(std::vector<std::string>(set.begin(), set.end()), 8, "/"));
        }
        if (builtin || problems.size() > kMaxImportedCollisionGroups) {
            report->error("scheme.err_collision", {std::to_string(problems.size()), join(groups)});
        } else {
            report->warning("scheme.warn_collision", {join(groups)});
        }
    }
    if (report->error_count() != errors_before) return false;

    // The script: syllables in order, then each fuzzy pair's spellings.
    Script script;
    std::set<std::string> used_initials, used_finals;
    for (const std::string& s : syllabary) {
        if (ignored_set().count(s)) continue;
        encoder.encode(s, &used_initials, &used_finals);  // what the scheme's tables were used for
        for (const std::string& code : encoded[s].codes) script.merge(code, kNormal, 0.0, s, 0);
    }
    for (const std::string& letter : letters) script.merge(letter, kAbbreviation, kLetterCredibility, letter, 0);
    std::set<std::string> partial;
    std::map<std::string, std::vector<std::string>> alias_codes;
    for (const FuzzyGroup& group : kFuzzyGroups) {
        for (const std::string& s : syllabary) {
            if (ignored_set().count(s)) continue;
            for (const FuzzyRule& rule : group.rules) {
                const std::string alias = apply_rule(rule, s);
                if (alias.empty() || alias == s) continue;
                std::vector<std::string> codes;
                const auto known_codes = encoded.find(alias);
                if (known_codes != encoded.end()) {
                    codes = known_codes->second.codes;
                } else {
                    codes = encoder.encode(alias).codes;
                    if (!real.count(alias) && !codes.empty()) alias_codes[alias] = codes;
                }
                if (codes.empty() && !ignored_set().count(alias)) partial.insert(alias);
                for (const std::string& code : codes) script.merge(code, kFuzzy, kFuzzyPenalty, s, group.bit);
            }
        }
    }
    if (!partial.empty()) {
        report->warning("scheme.warn_fuzzy_partial",
                        {join(std::vector<std::string>(partial.begin(), partial.end()))});
    }
    // A syllable given its own code while its fuzzy spellings are still split (§2.4 rule 7).
    if (encoder.can_split()) {
        std::vector<std::string> stale;
        for (const auto& [s, codes] : spec.syllables) {
            (void)codes;
            if (!real.count(s)) continue;
            for (const auto& [alias, bit] : fuzzy_aliases_of(s)) {
                (void)bit;
                if (!real.count(alias) && !spec.syllables.count(alias)) stale.push_back(s + ">" + alias);
            }
        }
        if (!stale.empty()) report->warning("scheme.warn_fuzzy_alias_split", {join(stale)});
    }

    // The records, in the order the file is written.
    std::vector<SpellingRecord> records;
    for (const auto& [code, spellings] : script.codes()) {
        std::vector<Spelling> list = spellings;
        if (options.order == SpellingOrder::kBySyllable) {
            std::stable_sort(list.begin(), list.end(), [](const Spelling& a, const Spelling& b) {
                return std::tie(a.syllable, a.type) < std::tie(b.syllable, b.type);
            });
        }
        for (const Spelling& sp : list) {
            records.push_back({code, sp.syllable, sp.type, sp.groups, static_cast<float>(sp.credibility)});
        }
    }
    // The file holds at most 255 spellings a code (the fuzzy ones included).
    {
        std::map<std::string, std::size_t> per_code;
        std::vector<std::string> crowded;
        for (const SpellingRecord& record : records) {
            if (++per_code[record.input] == kMaxTrieCount + 1) crowded.push_back(record.input);
        }
        for (std::string& code : crowded) code += " (" + std::to_string(per_code[code]) + ")";
        if (!crowded.empty()) {
            report->error("scheme.err_too_big", {"spellings on one code: " + join(crowded), "255"});
            *out = ShuangpinCompiled();
            return false;
        }
    }
    out->bytes = serialize_spellings_trie(records);
    if (out->bytes.empty()) {
        report->error("scheme.err_too_big", {std::to_string(records.size()) + " spellings", "the file format"});
        *out = ShuangpinCompiled();
        return false;
    }
    out->spelling_count = records.size();

    // Results and derived values.
    for (const auto& [s, e] : encoded) {
        if (!e.codes.empty()) out->codes[s] = e.codes;
    }
    for (auto& [alias, codes] : alias_codes) out->alias_codes[alias] = codes;
    out->uses_semicolon = spec.alphabet.find(';') != std::string::npos;
    std::set<std::string> single;
    for (const auto& [s, e] : encoded) {
        for (const std::string& code : e.codes) {
            if (code.size() == 1) single.insert(code);
        }
    }
    out->single_key_codes.assign(single.begin(), single.end());
    if (!out->single_key_codes.empty()) {
        report->warning("scheme.warn_single_key", {join(out->single_key_codes)});
    }
    if (encoder.can_split() || !spec.initials.empty()) {
        const auto r = encoder.initials().find("r");
        if (r != encoder.initials().end()) {
            out->erhua_key = r->second;
        } else if (const auto written = spec.initials.find("r"); written != spec.initials.end()) {
            out->erhua_key = written->second;
        }
    }
    if (out->erhua_key == 0) {
        const auto ri = out->codes.find("ri");
        if (ri != out->codes.end() && !ri->second.empty()) out->erhua_key = ri->second.front()[0];
    }
    if (out->erhua_key != 'r') {
        report->warning("scheme.warn_erhua", {out->erhua_key ? std::string(1, out->erhua_key) : std::string()});
    }

    // The ü spellings stand for uan, un, ue when both have the same keys (lve is typed with ue's key).
    for (const auto& [v, u] : {std::pair<const char*, const char*>{"van", "uan"}, {"vn", "un"}, {"ve", "ue"}}) {
        const auto v_keys = encoder.finals().find(v), u_keys = encoder.finals().find(u);
        if (used_finals.count(v) && u_keys != encoder.finals().end() && v_keys->second == u_keys->second) {
            used_finals.insert(u);
        }
    }

    // Mappings that nothing used (the old strict check's "unreachable"), as a warning.
    std::vector<std::string> unused;
    for (const auto& [name, key] : spec.initials) {
        (void)key;
        if (!used_initials.count(name)) unused.push_back("initials." + name);
    }
    for (const auto& [name, keys] : spec.finals) {
        (void)keys;
        if (!used_finals.count(name)) unused.push_back("finals." + name);
    }
    for (const auto& [name, codes] : spec.zero_initials) {
        (void)codes;
        if (!real.count(name)) unused.push_back("zero_initials." + name);
    }
    if (!unused.empty()) report->warning("scheme.warn_unused", {std::to_string(unused.size()), join(unused)});

    // ü after j q x y: both keys, unless the scheme said otherwise ({}), or a dropped default.
    if (spec.has_final_aliases && !spec.final_aliases_by_initial.empty() && encoder.can_split()) {
        std::vector<std::string> one_key;
        for (const std::string& s : syllabary) {
            const std::string initial = encoder.initial_of(s);
            if (initial.size() != 1 || std::string("jqxy").find(initial[0]) == std::string::npos) continue;
            const std::string final = s.substr(1);
            if (final.empty() || final[0] != 'u') continue;
            const auto u_keys = encoder.finals().find(final);
            const auto v_keys = encoder.finals().find("v" + final.substr(1));
            if (u_keys == encoder.finals().end() || v_keys == encoder.finals().end() || u_keys->second == v_keys->second) {
                continue;
            }
            const std::vector<std::string>& codes = encoded[s].codes;
            const auto has = [&](char key) {
                return std::find(codes.begin(), codes.end(), std::string(1, encoder.initials().at(initial)) + key) !=
                       codes.end();
            };
            if (!has(u_keys->second.front()) || !has(v_keys->second.front())) one_key.push_back(s);
        }
        if (!one_key.empty()) report->warning("scheme.warn_uv", {join(one_key)});
    }

    // The example's keys must be codes, two at a time.
    if (!spec.example_keys.empty()) {
        std::set<std::string> all_codes;
        for (const auto& [code, spellings] : script.codes()) {
            for (const Spelling& sp : spellings) {
                if (sp.type == kNormal) all_codes.insert(code);
            }
        }
        bool typed = spec.example_keys.size() % 2 == 0;
        for (std::size_t i = 0; typed && i < spec.example_keys.size(); i += 2) {
            typed = all_codes.count(spec.example_keys.substr(i, 2)) > 0;
        }
        if (!typed) report->warning("scheme.warn_example", {spec.example_text, spec.example_keys});
    }
    return report->error_count() == errors_before;
}

}  // namespace cxxime
