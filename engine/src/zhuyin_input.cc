// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
#include <cxxime/zhuyin_input.h>

#include <algorithm>
#include <fstream>
#include <mutex>
#include <sstream>
#include <utility>

#include <cxxime/composition_presentation.h>
#include <cxxime/context.h>
#include <cxxime/translation_result.h>
#include <cxxime/utf8_path.h>

namespace cxxime {
namespace {

// The syllables of zhuyin keys: the pieces between ' ("jin'tian", or "'tian" after a confirmed part).
std::vector<std::string_view> pieces(std::string_view keys) {
    std::vector<std::string_view> out;
    std::size_t at = 0;
    while (at <= keys.size()) {
        const std::size_t end = std::min(keys.find('\'', at), keys.size());
        if (end > at) out.push_back(keys.substr(at, end - at));
        at = end + 1;
    }
    return out;
}

// The characters of UTF-8 text.
std::vector<std::string_view> characters(std::string_view text) {
    std::vector<std::string_view> out;
    for (std::size_t at = 0; at < text.size();) {
        const unsigned char lead = static_cast<unsigned char>(text[at]);
        const std::size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
        out.push_back(text.substr(at, length));
        at += length;
    }
    return out;
}

// A code point as UTF-8.
std::string utf8_of(uint32_t code_point) {
    std::string out;
    if (code_point < 0x80) {
        out += static_cast<char>(code_point);
    } else if (code_point < 0x800) {
        out += static_cast<char>(0xC0 | (code_point >> 6));
        out += static_cast<char>(0x80 | (code_point & 0x3F));
    } else if (code_point < 0x10000) {
        out += static_cast<char>(0xE0 | (code_point >> 12));
        out += static_cast<char>(0x80 | ((code_point >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code_point & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (code_point >> 18));
        out += static_cast<char>(0x80 | ((code_point >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((code_point >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code_point & 0x3F));
    }
    return out;
}

const TextSelectionAction* text_action(const CandidateEntry* entry) {
    return entry ? std::get_if<TextSelectionAction>(&entry->selection) : nullptr;
}

std::mutex shared_mutex;
std::shared_ptr<const ZhuyinTones> shared_tones;

}  // namespace

std::size_t zhuyin_active_count(const ZhuyinComposition& zhuyin, const CompositionState& state) {
    if (zhuyin.keys_are_typing || state.active().scheme != CompositionScheme::kPinyin) return 0;
    const std::vector<std::string_view> keys = pieces(state.active().input);
    if (keys.size() > zhuyin.syllables.size()) return 0;
    const std::size_t first = zhuyin.syllables.size() - keys.size();
    for (std::size_t i = 0; i < keys.size(); ++i) {
        if (keys[i] != zhuyin.syllables[first + i].pinyin) return 0;  // not keys this state wrote
    }
    return keys.size();
}

std::vector<uint8_t> zhuyin_active_tones(const ZhuyinComposition& zhuyin, const CompositionState& state) {
    const std::size_t count = zhuyin_active_count(zhuyin, state);
    std::vector<uint8_t> tones;
    for (std::size_t i = zhuyin.syllables.size() - count; i < zhuyin.syllables.size(); ++i) {
        tones.push_back(zhuyin.syllables[i].tone);
    }
    if (std::all_of(tones.begin(), tones.end(), [](uint8_t tone) { return tone == 0; })) tones.clear();
    return tones;
}

std::string zhuyin_keys(const ZhuyinComposition& zhuyin, std::size_t first, std::size_t count) {
    std::string keys;
    for (std::size_t i = first; i < first + count && i < zhuyin.syllables.size(); ++i) {
        if (!keys.empty()) keys += '\'';
        keys += zhuyin.syllables[i].pinyin;
    }
    return keys;
}

std::vector<std::string> zhuyin_typed(const ZhuyinComposition& zhuyin, std::size_t first, std::size_t count) {
    std::vector<std::string> keys;
    for (std::size_t i = first; i < first + count && i < zhuyin.syllables.size(); ++i) {
        if (zhuyin.syllables[i].keys.empty()) return {};
        keys.push_back(zhuyin.syllables[i].keys);
    }
    return keys;
}

std::string zhuyin_raw_keys(const ZhuyinComposition& zhuyin, std::size_t first, std::size_t count) {
    if (first >= zhuyin.syllables.size() || count > zhuyin.syllables.size() - first) return {};
    std::string keys;
    for (std::size_t i = first; i < first + count; ++i) {
        if (zhuyin.syllables[i].keys.empty()) return {};
        keys += zhuyin.syllables[i].keys;
    }
    return keys;
}

std::string zhuyin_model_text(const ZhuyinComposition& zhuyin, std::size_t first, std::size_t count) {
    std::string out;
    for (std::size_t i = first; i < first + count && i < zhuyin.syllables.size(); ++i) {
        if (!out.empty()) out += ' ';
        out += zhuyin.syllables[i].shown;
    }
    return out;
}

std::string zhuyin_active_text(const ZhuyinComposition& zhuyin, const CompositionState& state) {
    const std::size_t count = zhuyin_active_count(zhuyin, state);
    return zhuyin_model_text(zhuyin, zhuyin.syllables.size() - count, count);
}

// Z5 edits. A word picked is let go when an edit cuts into it (keep_lock false).
void zhuyin_insert(ZhuyinComposition& zhuyin, const std::vector<ZhuyinComposition::Syllable>& added) {
    const std::size_t at = std::min(zhuyin.caret, zhuyin.syllables.size());
    const std::size_t count = added.size();
    auto& locks = zhuyin.locks;
    locks.erase(std::remove_if(locks.begin(), locks.end(),
                               [at](const auto& lock) { return lock.first < at && at < lock.first + lock.count; }),
                locks.end());
    for (auto& lock : locks) {
        if (lock.first >= at) lock.first += count;
    }
    for (auto& cut : zhuyin.breaks) {
        if (cut > at) cut += count;  // a break at the caret stays before what is typed there
    }
    zhuyin.syllables.insert(zhuyin.syllables.begin() + static_cast<std::ptrdiff_t>(at), added.begin(), added.end());
    zhuyin.caret = at + count;
}

bool zhuyin_erase(ZhuyinComposition& zhuyin, std::size_t index) {
    if (index >= zhuyin.syllables.size()) return false;
    auto& locks = zhuyin.locks;
    locks.erase(std::remove_if(locks.begin(), locks.end(),
                               [index](const auto& lock) {
                                   return lock.first <= index && index < lock.first + lock.count;
                               }),
                locks.end());
    for (auto& lock : locks) {
        if (lock.first > index) --lock.first;
    }
    zhuyin.syllables.erase(zhuyin.syllables.begin() + static_cast<std::ptrdiff_t>(index));
    const std::size_t size = zhuyin.syllables.size();
    std::vector<std::size_t> breaks;
    for (std::size_t cut : zhuyin.breaks) {
        if (cut > index) --cut;
        if (cut > 0 && cut < size && std::find(breaks.begin(), breaks.end(), cut) == breaks.end()) {
            breaks.push_back(cut);
        }
    }
    zhuyin.breaks = std::move(breaks);
    if (zhuyin.caret > index) --zhuyin.caret;
    zhuyin.caret = std::min(zhuyin.caret, size);
    return true;
}

void zhuyin_add_raw_pick(ZhuyinComposition& zhuyin, std::vector<CandidateEntry>& entries, int page_size) {
    if (entries.empty() || entries.size() != zhuyin.picks.size() || page_size <= 0) return;
    const auto* word = zhuyin_marked_word(zhuyin);
    if (!word) word = &zhuyin.picks.front();
    const std::size_t first = word->first, count = word->count;
    const std::string raw = zhuyin_raw_keys(zhuyin, first, count);
    if (raw.empty() || !candidate_text_fits(raw)) return;
    // The page's entries and the editor's lock targets always share an index.
    const std::size_t at = std::min(entries.size(), static_cast<std::size_t>(page_size));
    const auto same = std::find_if(entries.begin(), entries.end(), [&](const auto& entry) {
        return entry.candidate.text == raw;
    });
    if (same != entries.end()) {
        const auto index = same - entries.begin();
        if (static_cast<std::size_t>(index) < at) return;
        entries.erase(same);
        zhuyin.picks.erase(zhuyin.picks.begin() + index);
    }
    CandidateEntry entry = make_raw_input_entry(raw, zhuyin_keys(zhuyin, first, count).size());
    ZhuyinComposition::Piece pick{first, count, raw, std::get<TextSelectionAction>(entry.selection), true};
    zhuyin.picks.insert(zhuyin.picks.begin() + at, std::move(pick));
    entries.insert(entries.begin() + at, std::move(entry));
}

bool zhuyin_pick(ZhuyinComposition& zhuyin, std::size_t index) {
    if (index >= zhuyin.picks.size()) return false;
    const ZhuyinComposition::Piece pick = zhuyin.picks[index];
    const std::size_t end = pick.first + pick.count;
    if (pick.count == 0 || end > zhuyin.syllables.size()) return false;
    auto& locks = zhuyin.locks;
    locks.erase(std::remove_if(locks.begin(), locks.end(),
                               [&](const auto& lock) { return lock.first < end && pick.first < lock.first + lock.count; }),
                locks.end());
    auto& breaks = zhuyin.breaks;
    breaks.erase(std::remove_if(breaks.begin(), breaks.end(),
                                [&](std::size_t cut) { return pick.first < cut && cut < end; }),
                 breaks.end());
    locks.push_back(pick);
    std::sort(locks.begin(), locks.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    zhuyin_close_window(zhuyin);
    if (zhuyin.by_word) {
        auto& ends = zhuyin.word_ends;
        ends.erase(std::remove_if(ends.begin(), ends.end(),
                                  [&](std::size_t word_end) { return pick.first < word_end && word_end <= end; }),
                   ends.end());
        if (end < zhuyin.caret) ends.push_back(zhuyin.caret);
        zhuyin_mark_after(zhuyin, end);
    }
    return true;
}

void zhuyin_close_window(ZhuyinComposition& zhuyin) {
    zhuyin.window_open = false;
    zhuyin.picks.clear();
    zhuyin.pick_first = 0;
    zhuyin.pick_history.clear();
}

const ZhuyinComposition::Piece* zhuyin_marked_word(const ZhuyinComposition& zhuyin) {
    if (!zhuyin.by_word) return nullptr;
    const auto found = std::find_if(zhuyin.words.begin(), zhuyin.words.end(), [&](const auto& word) {
        return word.first + word.count == zhuyin.caret;
    });
    return found == zhuyin.words.end() ? nullptr : &*found;
}

void zhuyin_mark_after(ZhuyinComposition& zhuyin, std::size_t end) {
    zhuyin.by_word = end < zhuyin.syllables.size();
    zhuyin.caret = zhuyin.by_word ? end + 1 : end;  // Engine::cut_zhuyin_words puts it behind the word
}

bool zhuyin_toggle_break(ZhuyinComposition& zhuyin) {
    const std::size_t at = zhuyin.caret;
    if (at == 0 || at >= zhuyin.syllables.size()) return false;
    auto& breaks = zhuyin.breaks;
    const auto found = std::find(breaks.begin(), breaks.end(), at);
    if (found != breaks.end()) {
        breaks.erase(found);
        return true;
    }
    auto& locks = zhuyin.locks;
    locks.erase(std::remove_if(locks.begin(), locks.end(),
                               [at](const auto& lock) { return lock.first < at && at < lock.first + lock.count; }),
                locks.end());
    breaks.push_back(at);
    std::sort(breaks.begin(), breaks.end());
    return true;
}

std::vector<ZhuyinComposition::Piece> zhuyin_runs(const ZhuyinComposition& zhuyin) {
    std::vector<ZhuyinComposition::Piece> runs;
    // The free syllables [from, to), cut at the breaks inside.
    auto add_free = [&](std::size_t from, std::size_t to) {
        for (std::size_t cut : zhuyin.breaks) {
            if (cut > from && cut < to) {
                runs.push_back({from, cut - from, {}});
                from = cut;
            }
        }
        if (to > from) runs.push_back({from, to - from, {}});
    };
    std::size_t at = 0;
    for (const auto& lock : zhuyin.locks) {
        if (lock.first < at || lock.first + lock.count > zhuyin.syllables.size()) continue;  // never: kept sorted
        add_free(at, lock.first);
        runs.push_back(lock);
        at = lock.first + lock.count;
    }
    add_free(at, zhuyin.syllables.size());
    return runs;
}

std::vector<std::string> zhuyin_cells(const ZhuyinComposition& zhuyin) {
    const std::size_t size = zhuyin.syllables.size();
    std::vector<std::string> cells;
    for (const auto& syllable : zhuyin.syllables) cells.push_back(syllable.shown);
    if (zhuyin.by_char) return cells;
    std::size_t at = 0;
    for (const auto& piece : zhuyin.sentence) {
        if (piece.first != at || piece.count == 0 || piece.first + piece.count > size) return cells;  // not this input's
        at += piece.count;
    }
    if (at != size) return cells;
    for (const auto& piece : zhuyin.sentence) {
        if (piece.raw_input) {
            // A raw lock such as su3cl3 has two editable syllables, not six characters in the first cell.
            for (std::size_t i = piece.first; i < piece.first + piece.count; ++i) cells[i] = zhuyin.syllables[i].keys;
            continue;
        }
        const std::vector<std::string_view> chars = characters(piece.text);
        for (std::size_t i = 0; i < piece.count; ++i) {
            if (chars.size() == piece.count) {
                cells[piece.first + i] = std::string(chars[i]);
            } else {
                cells[piece.first + i] = i == 0 ? piece.text : std::string();
            }
        }
    }
    return cells;
}

std::string zhuyin_shown_text(const Context& context, std::size_t* caret_bytes, std::size_t* focus_start,
                              std::size_t* focus_end) {
    const ZhuyinComposition& zhuyin = context.zhuyin;
    const std::vector<std::string> cells = zhuyin_cells(zhuyin);
    const std::size_t caret = std::min(zhuyin.caret, cells.size());
    // The window's highlighted word, in the place it would take.
    const ZhuyinComposition::Piece* pick = nullptr;
    if (zhuyin.window_open && !zhuyin.picks.empty()) {
        const std::size_t index = zhuyin.pick_first + static_cast<std::size_t>(std::max(context.highlighted(), 0));
        if (index < zhuyin.picks.size()) pick = &zhuyin.picks[index];
    }
    const ZhuyinComposition::Piece* word = pick == nullptr ? zhuyin_marked_word(zhuyin) : nullptr;
    std::string shown;
    std::size_t caret_at = 0;
    std::size_t start = 0;
    std::size_t end = 0;
    for (std::size_t i = 0; i <= cells.size(); ++i) {
        if (i == caret) {
            shown += zhuyin.typing;
            caret_at = shown.size();
        }
        if (i == cells.size()) break;
        if (word != nullptr && i == word->first) start = shown.size();
        if (pick != nullptr && i == pick->first && pick->first + pick->count <= cells.size()) {
            start = shown.size();
            shown += pick->text;
            end = shown.size();
            i += pick->count - 1;
            continue;
        }
        shown += cells[i];
    }
    if (pick == nullptr) end = caret_at;
    if (pick == nullptr && word == nullptr) start = end;
    if (caret_bytes != nullptr) *caret_bytes = caret_at;
    if (focus_start != nullptr) *focus_start = start;
    if (focus_end != nullptr) *focus_end = end;
    return shown;
}

int zhuyin_shown_candidate(const Context& context) {
    const ZhuyinComposition& zhuyin = context.zhuyin;
    if (!zhuyin.typing.empty() || !zhuyin.locks.empty() || !zhuyin.breaks.empty()) return -1;
    const int index = zhuyin.by_char ? std::max(context.highlighted(), 0) : 0;
    const TextSelectionAction* action = text_action(context.candidate_entry(index));
    if (action == nullptr || action->consumed_input_bytes != context.active_input().size()) return -1;
    return zhuyin.by_char || action->text == zhuyin_shown_text(context) ? index : -1;
}

void show_zhuyin(CompositionPresentation& presentation, const Context& context) {
    if (context.composition_scheme() != CompositionScheme::kPinyin || context.zhuyin.empty()) return;
    const std::size_t prefix = presentation.display_converted_prefix_bytes;
    if (prefix > presentation.display_preedit.size()) return;
    std::size_t caret = 0;
    std::size_t start = 0;
    std::size_t end = 0;
    CompositionPresentation shown = presentation;
    shown.display_preedit =
        presentation.display_preedit.substr(0, prefix) + zhuyin_shown_text(context, &caret, &start, &end);
    shown.display_cursor_bytes = prefix + caret;
    shown.focused_preedit_start_bytes = prefix + start;
    shown.focused_preedit_end_bytes = prefix + end;
    shown.corrected_keys.clear();
    if (shown.fits_transport()) presentation = std::move(shown);
}

std::shared_ptr<const ZhuyinTones> ZhuyinTones::parse(std::string_view data) {
    // data/tools/build_zhuyin_tones.py: "ZYTONES\0", u32 version 1, syllable count, syllable bytes, entry
    // count (little-endian); the syllables, each NUL-terminated (id = position); the entries
    // {u32 code point, u16 syllable id, u8 tone bits, u8 0}.
    constexpr std::size_t kHeader = 24;
    constexpr std::size_t kEntry = 8;
    auto u32 = [&](std::size_t at) {
        uint32_t value = 0;
        for (int i = 3; i >= 0; --i) value = (value << 8) | static_cast<unsigned char>(data[at + i]);
        return value;
    };
    if (data.size() < kHeader || data.substr(0, 8) != std::string_view("ZYTONES\0", 8) || u32(8) != 1) {
        return nullptr;
    }
    const std::size_t syllable_count = u32(12);
    const std::size_t syllable_bytes = u32(16);
    const std::size_t entry_count = u32(20);
    if (syllable_bytes > data.size() - kHeader || entry_count > (data.size() - kHeader - syllable_bytes) / kEntry ||
        data.size() != kHeader + syllable_bytes + entry_count * kEntry) {
        return nullptr;
    }
    std::vector<std::string_view> syllables;
    for (std::string_view names = data.substr(kHeader, syllable_bytes); !names.empty();) {
        const std::size_t end = names.find('\0');
        if (end == std::string_view::npos) return nullptr;
        syllables.push_back(names.substr(0, end));
        names.remove_prefix(end + 1);
    }
    if (syllables.size() != syllable_count) return nullptr;
    auto table = std::make_shared<ZhuyinTones>();
    for (std::size_t i = 0; i < entry_count; ++i) {
        const std::size_t at = kHeader + syllable_bytes + i * kEntry;
        const uint32_t code_point = u32(at);
        const std::size_t id = static_cast<unsigned char>(data[at + 4]) | static_cast<unsigned char>(data[at + 5]) << 8;
        const uint8_t bits = static_cast<uint8_t>(data[at + 6]) & 0x1F;
        if (id >= syllables.size() || bits == 0) continue;
        table->tones_[utf8_of(code_point) + '\t' + std::string(syllables[id])] = bits;
    }
    if (table->tones_.empty()) return nullptr;
    return table;
}

std::shared_ptr<const ZhuyinTones> ZhuyinTones::load(const std::string& path) {
    std::ifstream stream(utf8_fs_path(path), std::ios::binary);  // issue #55: a non-ASCII path
    if (!stream) return nullptr;
    std::ostringstream text;
    text << stream.rdbuf();
    return parse(text.str());
}

std::shared_ptr<const ZhuyinTones> ZhuyinTones::shared() {
    std::lock_guard<std::mutex> lock(shared_mutex);
    return shared_tones;
}

void ZhuyinTones::set_shared(std::shared_ptr<const ZhuyinTones> tones) {
    std::lock_guard<std::mutex> lock(shared_mutex);
    shared_tones = std::move(tones);
}

uint8_t ZhuyinTones::tones(std::string_view character, std::string_view pinyin) const {
    std::string key(character);
    key += '\t';
    key += pinyin;
    const auto found = tones_.find(key);
    return found == tones_.end() ? 0 : found->second;
}

bool takes_zhuyin_tones(std::string_view text, std::string_view syllables, const std::string& input,
                        const std::vector<uint8_t>& tones, const ZhuyinTones& table) {
    const std::vector<std::string_view> keys = pieces(input);
    const std::vector<std::string_view> chars = characters(text);
    for (std::size_t i = 0; i < keys.size() && i < tones.size() && !syllables.empty(); ++i) {
        const std::string_view syllable = syllables.substr(0, syllables.find(':'));
        syllables.remove_prefix((std::min)(syllable.size() + 1, syllables.size()));
        if (tones[i] == 0) continue;
        if (syllable.size() > keys[i].size()) return false;
        const int tone = tones[i] == kSpaceTone ? 1 : tones[i];
        const uint8_t taken = i < chars.size() ? table.tones(chars[i], syllable) : 0;
        if (taken != 0 && (taken & (1u << (tone - 1))) == 0) return false;
    }
    return true;
}

void filter_zhuyin_tones(TranslationResult& result, const std::string& input, const std::vector<uint8_t>& tones,
                         const ZhuyinTones& table, bool relax, int space_tone_demote) {
    if (tones.empty()) return;
    // The tones typed with keys (`space` false) or Space's first tones (`space` true), each judged on
    // its own: 1 the candidate takes them, -1 it does not, 0 the table cannot tell (not a character a
    // syllable, or a character it does not know).
    auto judge = [&](const CandidateEntry& entry, bool space) {
        const TextSelectionAction* action = text_action(&entry);
        if (action == nullptr || action->consumed_input_bytes > input.size()) return 0;
        const std::vector<std::string_view> keys =
            pieces(std::string_view(input).substr(0, action->consumed_input_bytes));
        const std::vector<std::string_view> chars = characters(action->text);
        if (chars.size() != keys.size()) return 0;
        int verdict = 0;
        for (std::size_t i = 0; i < keys.size() && i < tones.size(); ++i) {
            if (tones[i] == 0 || (tones[i] == kSpaceTone) != space) continue;
            const int tone = tones[i] == kSpaceTone ? 1 : tones[i];
            const uint8_t taken = table.tones(chars[i], keys[i]);
            if (taken == 0) continue;
            if ((taken & (1u << (tone - 1))) == 0) return -1;
            verdict = 1;
        }
        return verdict;
    };
    auto& entries = result.entries;
    // A tone ends its syllable: a learned word of a longer one (今 jin for ㄐㄧˋ, found by its letters) is
    // not a candidate of it, whatever its tone.
    const auto longer_syllable = [&](const CandidateEntry& entry) {
        const TextSelectionAction* action = text_action(&entry);
        if (action == nullptr || action->consumed_input_bytes > input.size()) return false;
        const std::vector<std::string_view> keys =
            pieces(std::string_view(input).substr(0, action->consumed_input_bytes));
        std::string_view rest = entry.candidate.syllables;  // "jin:tian"
        for (std::size_t i = 0; i < keys.size() && i < tones.size() && !rest.empty(); ++i) {
            const std::string_view syllable = rest.substr(0, rest.find(':'));
            if (tones[i] != 0 && syllable.size() > keys[i].size() && syllable.substr(0, keys[i].size()) == keys[i]) {
                return true;
            }
            rest.remove_prefix((std::min)(syllable.size() + 1, rest.size()));
        }
        return false;
    };
    entries.erase(std::remove_if(entries.begin(), entries.end(), longer_syllable), entries.end());
    const bool any_takes = std::any_of(entries.begin(), entries.end(),
                                       [&](const CandidateEntry& entry) { return judge(entry, false) > 0; });
    // When no character takes the tones typed (relax), they are ignored.
    if (any_takes || !relax) {
        entries.erase(std::remove_if(entries.begin(), entries.end(),
                                     [&](const CandidateEntry& entry) { return judge(entry, false) < 0; }),
                      entries.end());
    }
    // Space's first tone: a candidate that does not take it is marked (the model's penalty) and moves
    // down `space_tone_demote` places.
    for (CandidateEntry& entry : entries) entry.candidate.off_space_tone = judge(entry, true) < 0;
    if (space_tone_demote > 0) {
        // (place, index); at the same place the one that keeps it goes first.
        std::vector<std::pair<std::size_t, std::size_t>> order;
        for (std::size_t i = 0; i < entries.size(); ++i) {
            const bool down = entries[i].candidate.off_space_tone;
            order.emplace_back(2 * (i + (down ? space_tone_demote : 0)) + (down ? 1 : 0), i);
        }
        std::sort(order.begin(), order.end());
        std::vector<CandidateEntry> sorted;
        for (const auto& [place, index] : order) sorted.push_back(std::move(entries[index]));
        entries = std::move(sorted);
    }
    if (result.highlighted >= static_cast<int>(entries.size())) {
        result.highlighted = entries.empty() ? -1 : 0;
    }
}

}  // namespace cxxime
