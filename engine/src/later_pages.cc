// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "later_pages.h"

#include <algorithm>
#include <iterator>
#include <string>
#include <utility>
#include <variant>

namespace cxxime {

namespace {

std::size_t consumed_bytes(const CandidateEntry& entry, std::size_t input_bytes) {
    const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    return action ? action->consumed_input_bytes : input_bytes;
}

}  // namespace

bool is_extension_word(const CandidateEntry& entry, std::size_t input_bytes) {
    const Candidate& candidate = entry.candidate;
    // As the translator's defer_extension_candidates counts them (pinyin_translator.cc).
    return candidate.source == CandidateSource::kPinyin && scores_as_extension(candidate) &&
           std::holds_alternative<TextSelectionAction>(entry.selection) &&
           consumed_bytes(entry, input_bytes) >= input_bytes;
}

bool is_rare_entry(const CandidateEntry& entry) {
    return entry.candidate.source == CandidateSource::kPinyin && is_rare_character(entry.candidate) &&
           !scores_as_extension(entry.candidate) && std::holds_alternative<TextSelectionAction>(entry.selection);
}

std::vector<CandidateEntry> take_trailing_entries(std::vector<CandidateEntry>& entries, std::size_t input_bytes,
                                                  int extensions_before,
                                                  const std::function<bool(const CandidateEntry&)>& shown) {
    std::vector<CandidateEntry> extensions;
    std::vector<CandidateEntry> rare;
    std::vector<CandidateEntry> kept;
    kept.reserve(entries.size());
    int counted = extensions_before;
    for (CandidateEntry& entry : entries) {
        if (is_extension_word(entry, input_bytes)) {
            if (shown && shown(entry)) {
                kept.push_back(std::move(entry));
            } else if (++counted > kLeadingExtensionWords) {
                extensions.push_back(std::move(entry));
            } else {
                kept.push_back(std::move(entry));
            }
        } else if (is_rare_entry(entry) && !(shown && shown(entry))) {
            rare.push_back(std::move(entry));
        } else {
            kept.push_back(std::move(entry));
        }
    }
    entries = std::move(kept);
    for (CandidateEntry& entry : rare) extensions.push_back(std::move(entry));
    return extensions;
}

std::string paging_identity(const CandidateEntry& entry) {
    if (const auto* action = std::get_if<TextSelectionAction>(&entry.selection)) {
        return "t" + std::to_string(action->consumed_input_bytes) + ":" + action->text + "\x1f" + entry.candidate.text;
    }
    const auto& replace = std::get<ReplaceActiveInputAction>(entry.selection);
    return "r" + std::to_string(static_cast<int>(replace.scheme)) + ":" + std::to_string(replace.cursor) + ":" +
           replace.input + "\x1f" + entry.candidate.text;
}

// For these candidates a label can be a shortened preview, or consume only a
// prefix. paging_identity already includes both the actual text and the span.
static bool use_display_dedup(const CandidateEntry& entry) {
    return entry.candidate.source != CandidateSource::kWubi &&
           entry.candidate.source != CandidateSource::kPhrase &&
           std::holds_alternative<TextSelectionAction>(entry.selection);
}

void PagingAdmission::see(const CandidateEntry& entry) {
    if (!state_.seen_ids.insert(paging_identity(entry)).second) return;
    if (use_display_dedup(entry)) state_.seen_texts.insert(entry.candidate.text);
    if (is_extension_word(entry, input_bytes_)) ++state_.extension_words;
}

bool PagingAdmission::admit(const CandidateEntry& entry) {
    if (state_.seen_ids.count(paging_identity(entry)) != 0) return false;
    if (use_display_dedup(entry) &&
        state_.seen_texts.count(entry.candidate.text) != 0) {
        return false;
    }
    see(entry);
    return true;
}

bool PagingAdmission::seen(const CandidateEntry& entry) const {
    if (state_.seen_ids.count(paging_identity(entry)) != 0) return true;
    return use_display_dedup(entry) &&
           state_.seen_texts.count(entry.candidate.text) != 0;
}

void order_later_pages(std::vector<PagingSource> sources, PagingAdmission& admission, bool aux,
                       std::vector<CandidateEntry>& seq, std::vector<std::uint8_t>& in_block) {
    // E (F1: the block), P, L (F1: the tail), T (the extension words past the first few), R (rare characters:
    // the whole input's, the parts').
    std::vector<CandidateEntry> groups[6];
    const auto is_part = [&](const CandidateEntry& entry) {
        const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
        return action && action->consumed_input_bytes < admission.input_bytes();
    };
    // The pool's L: its whole-input entries after its first part (for a wholes_by_pool source).
    std::unordered_set<std::string> pool_late;
    if (!aux && !sources.empty()) {
        bool part_seen = false;
        for (const CandidateEntry& entry : sources.back().entries) {
            if (entry.candidate.source != CandidateSource::kPinyin) continue;
            const bool part = is_part(entry);
            part_seen = part_seen || part;
            if (!part && part_seen) pool_late.insert(paging_identity(entry));
        }
    }
    int previous_put = 0;
    for (PagingSource& source : sources) {
        int group = 0;
        bool part_seen = false;
        for (std::size_t i = 0; i < source.entries.size(); ++i) {
            CandidateEntry& entry = source.entries[i];
            if (aux) {
                group = static_cast<int>(i) < source.aux_block ? 0 : 2;
            } else if (entry.candidate.source == CandidateSource::kPinyin) {
                const bool part = is_part(entry);
                part_seen = part_seen || part;
                if (part) {
                    group = 1;
                } else if (source.wholes_by_pool) {
                    group = pool_late.count(paging_identity(entry)) != 0 ? 2 : 0;
                } else {
                    group = part_seen ? 2 : 0;
                }
            }  // else (an emoji, an entry at a fixed place): the group of the entry before it
            int put = group;
            if (entry.candidate.source == CandidateSource::kPinyin) {
                if (!(aux && group == 0)) {
                    // Counted before it is admitted: the first few extension words keep their places.
                    if (is_extension_word(entry, admission.input_bytes())) {
                        if (admission.extension_words() >= kLeadingExtensionWords) put = 3;
                    } else if (is_rare_entry(entry)) {
                        put = is_part(entry) ? 5 : 4;
                    }
                }
                previous_put = put;
            } else if (!aux || group != 0) {
                // An emoji or an entry at a fixed place goes with the entry before it (F1: in the tail).
                put = aux && previous_put == 0 ? group : previous_put;
            }
            if (admission.admit(entry)) groups[put].push_back(std::move(entry));
        }
    }
    // T by frequency (the pool lists it so; Lead's come from the first page's list, in the same order).
    std::stable_sort(groups[3].begin(), groups[3].end(), [](const CandidateEntry& a, const CandidateEntry& b) {
        return a.candidate.frequency > b.candidate.frequency;
    });
    for (int group = 0; group < 6; ++group) {
        for (CandidateEntry& entry : groups[group]) {
            seq.push_back(std::move(entry));
            in_block.push_back(aux && group == 0 ? 1 : 0);
        }
    }
}

int max_followers_per_page(int page_size) {
    return (std::max)(0, page_size / 2);
}

bool is_follower(const CandidateEntry& entry) {
    return entry.candidate.source == CandidateSource::kSymbol ||
           (entry.candidate.word_follower && !entry.fixed_follower);
}

std::vector<CandidateEntry> lay_out_followers(std::vector<CandidateEntry> entries, FollowerLayout& layout,
                                              const FollowersOf& followers_of, bool fill,
                                              std::vector<std::uint8_t>* in_block, std::size_t* mark) {
    const int page_size = (std::max)(1, layout.page_size);
    const int cap = max_followers_per_page(page_size);
    std::vector<CandidateEntry> out;
    std::vector<std::uint8_t> flags;
    out.reserve(entries.size() + layout.pending.size());
    std::size_t marked = mark ? *mark : 0;
    // The last entry's (at the start: the first entry's, which the followers pending there come before).
    std::uint8_t last_block = in_block && !in_block->empty() ? (*in_block)[0] : 0;
    const auto put = [&](CandidateEntry entry, bool follower, std::uint8_t block) {
        out.push_back(std::move(entry));
        flags.push_back(block);
        last_block = block;
        if (follower) ++layout.followers;
        if (++layout.at >= page_size) {
            layout.at = 0;
            layout.followers = 0;
        }
    };
    const auto flush = [&](bool whole_pages) {
        while (!layout.pending.empty() &&
               (whole_pages || layout.followers < cap || layout.pending.front().candidate.word_follower)) {
            CandidateEntry follower = std::move(layout.pending.front());
            layout.pending.pop_front();
            const bool capped = !follower.candidate.word_follower;
            put(std::move(follower), capped, layout.block_takes_followers ? last_block : 0);
        }
    };
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const std::uint8_t block = in_block && i < in_block->size() ? (*in_block)[i] : 0;
        if (!entries[i].raw_input && (!block || layout.block_takes_followers)) flush(false);
        if (mark && *mark == i) marked = out.size();
        std::vector<CandidateEntry> followers;
        if (followers_of) followers = followers_of(entries[i]);
        put(std::move(entries[i]), false, block);
        for (CandidateEntry& follower : followers) {
            // The emoji quota for an earlier word must not hold back a user's own table.
            if (follower.candidate.word_follower) put(std::move(follower), false, 0);
            else layout.pending.push_back(std::move(follower));
        }
    }
    flush(fill);
    if (mark && *mark >= entries.size()) marked = out.size();
    if (mark) *mark = marked;
    if (in_block) *in_block = std::move(flags);
    return out;
}

int later_pages_min_first_chars(int page_size) {
    return (std::max)(2, (page_size - 1) / 2);
}

namespace {

std::size_t consumed_of(const CandidateEntry& entry, std::size_t input_bytes) {
    const auto* action = std::get_if<TextSelectionAction>(&entry.selection);
    return action ? action->consumed_input_bytes : input_bytes;
}

std::size_t code_points(const std::string& text) {
    std::size_t count = 0;
    for (const char c : text) {
        if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) ++count;
    }
    return count;
}

std::string first_code_point(const std::string& text) {
    if (text.empty()) return {};
    std::size_t end = 1;
    while (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) ++end;
    return text.substr(0, end);
}

bool contains(const std::vector<CandidateEntry>& entries, const CandidateEntry& entry) {
    return std::any_of(entries.begin(), entries.end(), [&](const CandidateEntry& other) {
        return same_candidate_entry_identity(other, entry);
    });
}

struct Pinned {
    std::size_t index = 0;  // in the continuation list
    CandidateEntry entry;
    std::string word;       // an emoji: the text of the entry it follows
};

}  // namespace

std::vector<CandidateEntry> arrange_later_pages(std::vector<CandidateEntry> list, const LaterPagesInput& input,
                                                std::size_t* late_begin) {
    static const std::vector<CandidateEntry> kNone;
    const std::vector<CandidateEntry>& first_page = input.first_page ? *input.first_page : kNone;
    const std::size_t shown =
        static_cast<std::size_t>((std::clamp)(input.first_page_shown, 0, static_cast<int>(first_page.size())));
    const std::vector<CandidateEntry> first_shown(first_page.begin(), first_page.begin() + shown);
    const int page_size = (std::max)(1, input.page_size);
    const std::size_t whole = input.input_bytes;

    // A part ending after the caret cannot be taken (CompositionState::confirm_prefix).
    auto after_caret = [&](const CandidateEntry& entry) {
        const std::size_t consumed = consumed_of(entry, whole);
        return consumed < whole && consumed > input.caret;
    };
    auto is_sentence = [&](const CandidateEntry& entry) {
        return consumed_of(entry, whole) >= whole || entry.candidate.origin == CandidateOrigin::kComposed;
    };

    std::vector<CandidateEntry> sequence;
    sequence.reserve(list.size() + first_page.size() + 1);
    auto admissible = [&](const CandidateEntry& entry) {
        return !after_caret(entry) && !contains(first_shown, entry) && !contains(sequence, entry);
    };

    // L: the first page's entries the window had no room for, in its order.
    for (std::size_t i = shown; i < first_page.size(); ++i) {
        if (admissible(first_page[i])) sequence.push_back(first_page[i]);
    }
    const bool truncated = !sequence.empty();
    // The parts the first page set aside that the list does not hold (the model or a plugin wrote them): they
    // open the second page's block (the list's own come in their places below).
    if (input.set_aside) {
        for (const CandidateEntry& entry : *input.set_aside) {
            if (entry.candidate.source != CandidateSource::kPinyin || consumed_of(entry, whole) >= whole ||
                is_rare_entry(entry) || !admissible(entry) || contains(list, entry)) {
                continue;
            }
            sequence.push_back(entry);
        }
    }

    // The rest of the list, by kind.
    std::vector<Pinned> pinned;
    std::vector<CandidateEntry> sentences;
    std::vector<CandidateEntry> words;
    std::vector<CandidateEntry> characters;
    std::string last_word;
    for (std::size_t i = 0; i < list.size(); ++i) {
        CandidateEntry& entry = list[i];
        const bool symbol = entry.candidate.source == CandidateSource::kSymbol;
        if (!symbol) last_word = entry.candidate.text;
        if (!admissible(entry)) continue;
        if (entry.candidate.source != CandidateSource::kPinyin) {
            pinned.push_back({i, std::move(entry), symbol ? last_word : std::string()});
        } else if (is_sentence(entry)) {
            sentences.push_back(std::move(entry));
        } else if (code_points(entry.candidate.text) >= 2) {
            words.push_back(std::move(entry));
        } else {
            characters.push_back(std::move(entry));
        }
    }

    // The first sentence of the first page: its first character's reading leads C, and without its
    // last word it is the first entry of the second page. Not an aux reading when one was put first: that has more
    // keys than its syllables.
    const bool aux_first = !first_page.empty() && first_page.front().aux_reading;
    const auto first_sentence = std::find_if(first_page.begin(), first_page.end(), [&](const CandidateEntry& entry) {
        return entry.candidate.source == CandidateSource::kPinyin && !(aux_first && entry.aux_reading) &&
               entry.candidate.origin == CandidateOrigin::kComposed && consumed_of(entry, whole) >= whole;
    });
    std::optional<CandidateEntry> prefix;
    if (first_sentence != first_page.end() && input.sentence_prefix) {
        prefix = input.sentence_prefix(*first_sentence);
        if (prefix && (!admissible(*prefix) || consumed_of(*prefix, whole) >= whole ||
                       consumed_of(*prefix, whole) == 0)) {
            prefix.reset();
        }
        if (prefix) {
            // The same part listed already: that entry, in the first place.
            const auto same = std::find_if(words.begin(), words.end(), [&](const CandidateEntry& word) {
                return word.candidate.text == prefix->candidate.text &&
                       consumed_of(word, whole) == consumed_of(*prefix, whole);
            });
            if (same != words.end()) {
                prefix = std::move(*same);
                words.erase(same);
            }
        }
    }

    // W: longer first, else the list's order (the dictionary's, learning and manual order included).
    std::stable_sort(words.begin(), words.end(), [](const CandidateEntry& a, const CandidateEntry& b) {
        return code_points(a.candidate.text) > code_points(b.candidate.text);
    });
    // C: the first sentence's first reading, then the others (longer first); exact before fuzzy;
    // then manual order, learned, frequency.
    std::size_t lead_consumed = 0;
    if (first_sentence != first_page.end()) {
        const std::string lead = first_code_point(first_sentence->candidate.text);
        for (const CandidateEntry& character : characters) {
            if (character.candidate.text == lead) {
                lead_consumed = consumed_of(character, whole);
                break;
            }
        }
    }
    {
        struct Keyed {
            std::size_t group = 0;
            bool fuzzy = false;
            CandidateEntry entry;
        };
        std::vector<Keyed> keyed;
        keyed.reserve(characters.size());
        for (CandidateEntry& character : characters) {
            const std::size_t consumed = consumed_of(character, whole);
            // Group 0 is the lead reading; the others by length, longer first.
            const std::size_t group = consumed == lead_consumed && lead_consumed != 0 ? 0 : whole + 1 - consumed;
            const bool fuzzy = input.spells_exactly && !input.spells_exactly(character);
            keyed.push_back({group, fuzzy, std::move(character)});
        }
        std::stable_sort(keyed.begin(), keyed.end(), [](const Keyed& a, const Keyed& b) {
            if (a.group != b.group) return a.group < b.group;
            if (a.fuzzy != b.fuzzy) return !a.fuzzy;
            if (a.entry.candidate.pinned != b.entry.candidate.pinned) return a.entry.candidate.pinned;
            if (a.entry.candidate.learned != b.entry.candidate.learned) return a.entry.candidate.learned;
            return a.entry.candidate.frequency > b.entry.candidate.frequency;
        });
        characters.clear();
        for (Keyed& item : keyed) characters.push_back(std::move(item.entry));
    }

    // The second page's block (the page_size entries after L).
    const int prefix_count = prefix ? 1 : 0;
    const int room = (std::max)(0, page_size - prefix_count);
    const int min_chars = (std::min)(room, later_pages_min_first_chars(page_size));
    const int word_count = static_cast<int>(words.size());
    const int char_count = static_cast<int>(characters.size());
    const int chars_taken = (std::min)(char_count, room - (std::min)(word_count, room - min_chars));
    const int words_taken = (std::min)(word_count, room - chars_taken);
    if (prefix) sequence.push_back(std::move(*prefix));
    auto take_words = [&](int from, int to) {
        for (int i = from; i < to; ++i) sequence.push_back(std::move(words[static_cast<std::size_t>(i)]));
    };
    auto take_characters = [&](int from, int to) {
        for (int i = from; i < to; ++i) sequence.push_back(std::move(characters[static_cast<std::size_t>(i)]));
    };
    if (truncated) {
        take_characters(0, chars_taken);
        take_words(0, words_taken);
    } else {
        take_words(0, words_taken);
        take_characters(0, chars_taken);
    }

    // The other sentences: a few at the start of the third page, the rest last.
    std::vector<CandidateEntry> late_sentences;
    std::vector<std::string> sentence_texts;
    for (const CandidateEntry& entry : first_shown) {
        if (is_sentence(entry)) sentence_texts.push_back(entry.candidate.text);
    }
    for (const CandidateEntry& entry : sequence) {
        if (is_sentence(entry)) sentence_texts.push_back(entry.candidate.text);
    }
    std::size_t early = 0;
    for (CandidateEntry& sentence : sentences) {
        if (std::find(sentence_texts.begin(), sentence_texts.end(), sentence.candidate.text) != sentence_texts.end()) {
            continue;  // one sentence per text
        }
        sentence_texts.push_back(sentence.candidate.text);
        if (early < kLaterPagesSentences) {
            sequence.push_back(std::move(sentence));
            ++early;
        } else {
            late_sentences.push_back(std::move(sentence));
        }
    }
    take_words(words_taken, word_count);
    take_characters(chars_taken, char_count);
    std::size_t late_at = sequence.size();
    for (CandidateEntry& sentence : late_sentences) sequence.push_back(std::move(sentence));

    // The entries at fixed places: where the list had them (counted from the first page's start), an
    // emoji after its word when that word is listed here.
    for (Pinned& item : pinned) {
        std::size_t at = item.index > shown ? item.index - shown : 0;
        if (!item.word.empty()) {
            const auto word = std::find_if(sequence.begin(), sequence.end(), [&](const CandidateEntry& entry) {
                return entry.candidate.source != CandidateSource::kSymbol && entry.candidate.text == item.word;
            });
            if (word != sequence.end()) {
                auto after = word + 1;
                while (after != sequence.end() && after->candidate.source == CandidateSource::kSymbol) ++after;
                at = static_cast<std::size_t>(after - sequence.begin());
            }
        }
        at = (std::min)(at, sequence.size());
        if (at <= late_at) ++late_at;
        sequence.insert(sequence.begin() + static_cast<std::ptrdiff_t>(at), std::move(item.entry));
    }
    if (late_begin) *late_begin = late_at;
    return sequence;
}

}  // namespace cxxime
