// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "lattice/zhuyin_spellings.h"

#include <algorithm>
#include <map>
#include <optional>
#include <utility>
#include <vector>

#include <cxxime/zhuyin_input.h>

#include "lattice/spelling_rules.h"

namespace cxxime::lattice {

namespace {

// The keys of one syllable's symbols, without its tone.
struct Typed {
    std::string keys;
    SyllableId syllable = kNoSyllable;
    bool in_order = true;
};

int filled(const ZhuyinSyllable& s) { return !s.initial.empty() + !s.medial.empty() + !s.rime.empty(); }
int last_filled(const ZhuyinSyllable& s) { return !s.rime.empty() ? 3 : !s.medial.empty() ? 2 : !s.initial.empty() ? 1 : 0; }

// Every way to type a syllable in at most three keys that each add a symbol.
void type_symbols(const ZhuyinLayout& layout, const Syllables& syllables, const Typed& typed, const ZhuyinSyllable& now,
                  std::vector<Typed>* all) {
    if (typed.keys.size() == 3) return;
    for (const ZhuyinLayout::Key& key : layout.keys) {
        ZhuyinSyllable next = now;
        bool finished = false;
        if (!zhuyin_feed(layout, key.key, next, &finished) || finished || filled(next) != filled(now) + 1) continue;
        Typed more{typed.keys + key.key, kNoSyllable, typed.in_order && last_filled(next) > last_filled(now)};
        type_symbols(layout, syllables, more, next, all);
        // What it is, a 26-key layout says at the end (ㄍ or ㄜ).
        if (!zhuyin_feed(layout, ' ', next, &finished)) continue;
        const std::optional<std::string> pinyin = zhuyin_to_pinyin(next.symbols());
        if (pinyin) more.syllable = syllables.id(*pinyin);
        if (more.syllable != kNoSyllable) all->push_back(std::move(more));
    }
}

// The pinyin layout: letters. ju is typed jv and lve lue too.
void type_letters(const Syllables& syllables, std::vector<Typed>* all) {
    for (std::size_t id = 0; id < syllables.size(); ++id) {
        const std::string& name = syllables.name(static_cast<SyllableId>(id));
        if (pinyin_to_zhuyin(name).empty()) continue;
        all->push_back({name, static_cast<SyllableId>(id), true});
        std::string other = name;
        if (name == "lve" || name == "nve") other[1] = 'u';
        if (name.size() > 1 && std::string_view("jqx").find(name[0]) != std::string_view::npos && name[1] == 'u') other[1] = 'v';
        if (other != name) all->push_back({std::move(other), static_cast<SyllableId>(id), true});
    }
}

std::size_t initial_length(const ZhuyinLayout& layout, const std::string& keys) {
    return layout.kind == ZhuyinLayoutKind::kPinyin && keys.size() > 1 && keys[1] == 'h' ? 2 : 1;
}

}  // namespace

std::shared_ptr<const SpellingTable> zhuyin_spelling_table(const ZhuyinLayout& layout, const SpellingsIndex& pinyin,
                                                           const Syllables& syllables,
                                                           const ZhuyinSpellingOptions& options,
                                                           const LatticeConfig& config) {
    std::vector<Typed> all;
    if (layout.kind == ZhuyinLayoutKind::kPinyin) type_letters(syllables, &all);
    else type_symbols(layout, syllables, {}, {}, &all);

    // The syllables that sound like the one typed.
    std::multimap<SyllableId, SyllableId> alike;
    pinyin.visit([&](std::string_view keys, const SpellingMatch& match) {
        const bool one = match.fuzzy_groups != 0 && (match.fuzzy_groups & (match.fuzzy_groups - 1)) == 0;
        if (match.type != kFuzzySpelling || !one || (match.fuzzy_groups & options.sounds) == 0) return;
        const SyllableId typed = syllables.id(keys), meant = syllables.id(match.syllable);
        if (typed != kNoSyllable && meant != kNoSyllable) alike.emplace(typed, meant);
    });

    std::vector<std::pair<std::string, std::uint16_t>> ends = {
        {" ", options.tones_required ? std::uint16_t{1} : std::uint16_t{kSpaceTone}}};  // the tone keys, or no tone
    std::string alphabet = " ";
    for (const auto& [key, tone] : layout.tones) ends.emplace_back(std::string(1, key), static_cast<std::uint16_t>(tone));
    if (!options.tones_required) ends.emplace_back("", std::uint16_t{0});
    for (const auto& [key, tone] : ends) alphabet += key;
    for (const ZhuyinLayout::Key& key : layout.keys) alphabet += key.key;
    if (layout.kind == ZhuyinLayoutKind::kPinyin) alphabet += "abcdefghijklmnopqrstuvwxyz";

    auto table = std::make_shared<SpellingTable>();
    // The last syllable by its first symbol. A key that is a tone as well (許氏: ㄉ and ˊ) is rather the tone.
    const auto open_price = [&](const std::string& keys) {
        const bool tone = std::any_of(layout.tones.begin(), layout.tones.end(), [&](const auto& t) { return keys[0] == t.first; });
        return tone ? config.initial : config.open;
    };
    for (const Typed& typed : all) {
        Spelling way;
        way.syllable = typed.syllable;
        const auto add = [&](const std::string& keys, ReadAs read_as, double price, bool last = false) {
            Spelling spelling = way;
            spelling.read_as = read_as;
            spelling.price = static_cast<float>(price);
            table->add(keys, spelling, last);
        };
        const std::size_t initial = initial_length(layout, typed.keys);
        for (const auto& [key, tone] : ends) {
            way.mark = tone;
            const double price = (tone == 0 ? config.no_tone : 0.0) +
                                 (typed.in_order || options.tones_required ? 0.0 : config.any_order);
            add(typed.keys + key, ReadAs::kFull, price);
            if (!typed.in_order) continue;
            way.price = static_cast<float>(price);
            add_slips(*table, typed.keys + key, way, alphabet, config);
            const auto [first, last] = alike.equal_range(typed.syllable);
            for (auto sound = first; sound != last; ++sound) {
                Spelling other = way;
                other.syllable = sound->second;
                other.read_as = ReadAs::kFuzzy;
                other.price += static_cast<float>(config.alike);
                table->add(typed.keys + key, other);
            }
            // Its first symbol, and what is typed of it so far. A Space after them asks for the candidates; a tone key is
            // only typed after a whole syllable.
            const bool toned = tone != 0 && key != " ";
            if (typed.keys.size() == initial || options.tones_required || toned) continue;
            if (options.initials) add(typed.keys.substr(0, initial) + key, ReadAs::kInitial, config.initial);
            for (std::size_t length = 1; length < typed.keys.size(); ++length) {
                const bool open = length <= initial;
                if (open && !key.empty() && !options.initials) continue;
                add(typed.keys.substr(0, length) + key, open ? ReadAs::kOpen : ReadAs::kUnfinished,
                    open ? open_price(typed.keys) : config.unfinished, true);
            }
        }
        if (options.tones_required && typed.in_order) {  // the last syllable before its tone
            way.mark = 0;
            for (std::size_t length = 1; length <= typed.keys.size(); ++length) {
                const bool open = length <= initial;
                add(typed.keys.substr(0, length), open ? ReadAs::kOpen : ReadAs::kUnfinished,
                    length == typed.keys.size() ? 0.0 : open ? open_price(typed.keys) : config.unfinished, true);
            }
        }
    }
    return table;
}

}  // namespace cxxime::lattice
