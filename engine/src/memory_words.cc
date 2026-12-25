// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// note_words (memory_finder.h): the words in the notes of 记忆. A note is cut into the dictionary's words the way that
// makes the most frequent words; a name is not in the dictionary, so single characters left over in a row are taken as one.
// The rules are those measured in the experiment (test/data/note_words_export.py has them in Python).

#include <cxxime/memory_finder.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <mutex>
#include <optional>
#include <utility>

#include <cxxime/candidate_store.h>
#include <cxxime/dict.h>
#include <cxxime/hant_forms.h>
#include <cxxime/told_words.h>
#include <cxxime/word_gap.h>

namespace cxxime {
namespace {

constexpr std::size_t kLongestWord = 4;  // characters

struct Piece {  // of a run of characters
    std::size_t first = 0;
    std::size_t count = 0;
};

// The texts of a dictionary, 1 to 4 characters long, with their frequencies.
class WordTexts {
public:
    static std::shared_ptr<const WordTexts> of(const Dict& dict);
    std::optional<std::int32_t> frequency(std::string_view text) const {
        const std::size_t hash = std::hash<std::string_view>{}(text);
        const auto found = std::lower_bound(words_.begin(), words_.end(), hash, [](const Word& word, std::size_t h) { return word.hash < h; });
        return found != words_.end() && found->hash == hash ? std::optional(found->frequency) : std::nullopt;
    }
    double ln_total() const { return ln_total_; }

private:
    struct Word {  // the text itself is not needed: 64 bits hardly ever meet
        std::size_t hash = 0;
        std::int32_t frequency = 0;
    };
    std::vector<Word> words_;  // by hash
    double ln_total_ = 0;
};

std::shared_ptr<const WordTexts> WordTexts::of(const Dict& dict) {
    const CandidateStoreView store = dict.candidate_store();
    const std::shared_ptr<const HantForms> forms = dict.hant_forms();
    static std::mutex mutex;
    static std::uint64_t dictionary = 0;  // one is kept: next words come in one language at a time
    static std::shared_ptr<const HantForms> kept_forms;
    static std::shared_ptr<const WordTexts> kept;
    const std::lock_guard<std::mutex> lock(mutex);
    if (kept && dictionary == store.fingerprint && kept_forms == forms) return kept;

    auto made = std::make_shared<WordTexts>();
    const auto add = [&](std::string_view text, std::int32_t frequency) {
        made->words_.push_back({std::hash<std::string_view>{}(text), frequency});
    };
    for (std::uint32_t i = 0; i < store.entry_count; ++i) {
        const CandidateStoreEntry& entry = store.entries[i];
        if (!candidate_store_entry_valid(store, i)) continue;
        const std::string_view text(store.strings + entry.text_offset, entry.text_len);
        const auto characters = static_cast<std::size_t>(
            std::count_if(text.begin(), text.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
        if (characters > kLongestWord) continue;
        add(text, entry.frequency);
        if (!forms) continue;
        const std::string shown = forms->shown(text);
        if (shown != text) add(shown, entry.frequency);
    }
    // Of a word with several readings the most frequent one.
    std::vector<Word>& words = made->words_;
    std::sort(words.begin(), words.end(), [](const Word& a, const Word& b) {
        return a.hash != b.hash ? a.hash < b.hash : a.frequency > b.frequency;
    });
    words.erase(std::unique(words.begin(), words.end(), [](const Word& a, const Word& b) { return a.hash == b.hash; }), words.end());
    words.shrink_to_fit();
    double total = 1;
    for (const Word& word : words) total += (std::max)(0, word.frequency);
    made->ln_total_ = std::log(total);
    dictionary = store.fingerprint;
    kept_forms = forms;
    kept = made;
    return made;
}

// The words of a run of Chinese characters: the most probable cut, a character the dictionary does not have as rare as
// can be.
std::vector<Piece> cut(std::string_view run, const std::vector<std::size_t>& starts, const WordTexts& words) {
    const std::size_t count = starts.size() - 1;
    struct Best {
        double score = -std::numeric_limits<double>::infinity();
        std::size_t from = 0;
    };
    std::vector<Best> best(count + 1);  // of the characters up to i
    best[0].score = 0;
    for (std::size_t i = 0; i < count; ++i) {
        for (std::size_t length = 1; length <= kLongestWord && i + length <= count; ++length) {
            const auto frequency = words.frequency(run.substr(starts[i], starts[i + length] - starts[i]));
            if (!frequency && length > 1) continue;
            const double score = best[i].score + std::log((std::max)(frequency.value_or(1), 1)) - words.ln_total();
            if (score > best[i + length].score) best[i + length] = {score, i};
        }
    }
    std::vector<Piece> pieces;
    for (std::size_t end = count; end > 0; end = best[end].from) pieces.push_back({best[end].from, end - best[end].from});
    std::reverse(pieces.begin(), pieces.end());
    return pieces;
}

// 2 to 4 single characters in a row are one word: a name, mostly.
std::vector<Piece> with_names(const std::vector<Piece>& pieces) {
    std::vector<Piece> out;
    Piece singles;
    const auto end_singles = [&] {
        if (singles.count >= 2 && singles.count <= kLongestWord) out.push_back(singles);
        singles = {};
    };
    for (const Piece& piece : pieces) {
        if (piece.count == 1) {
            if (singles.count++ == 0) singles.first = piece.first;
            continue;
        }
        end_singles();
        out.push_back(piece);
    }
    end_singles();
    return out;
}

bool is_letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool in_word(char c) { return is_letter(c) || (c >= '0' && c <= '9') || c == '\'' || c == '+' || c == '.' || c == '-'; }

}  // namespace

std::vector<std::string> note_words(const std::vector<std::string>& notes, const Dict& dict, std::size_t most) {
    if (notes.empty() || most == 0) return {};
    const std::shared_ptr<const WordTexts> words = WordTexts::of(dict);
    struct Found {
        std::string text;
        std::int32_t frequency = 0;  // 0: not in the dictionary
    };
    std::vector<Found> found;
    const auto add = [&](std::string_view word) {
        if (std::any_of(found.begin(), found.end(), [&](const Found& one) { return one.text == word; })) return;
        found.push_back({std::string(word), words->frequency(word).value_or(0)});
    };
    const auto add_chinese = [&](std::string_view run) {
        std::vector<std::size_t> starts;  // of each character, and the end
        for (std::size_t i = 0; i < run.size(); utf8_code_point_at(run, &i)) starts.push_back(i);
        starts.push_back(run.size());
        const auto text = [&](std::size_t first, std::size_t count) {
            return run.substr(starts[first], starts[first + count] - starts[first]);
        };
        const std::vector<Piece> pieces = with_names(cut(run, starts, *words));
        for (const Piece& piece : pieces) {
            const std::string_view whole = text(piece.first, piece.count), word = without_little_words(whole);
            // A name goes without them (叫林晓梅: 林晓梅); of a dictionary's piece (我女儿) the words inside follow.
            if (word == whole || (word.size() > text(piece.first, 1).size() && !words->frequency(whole))) add(word);
        }
        // The words inside the longer ones: 测试 of 测试组.
        for (const Piece& piece : pieces) {
            for (std::size_t count = piece.count - 1; count >= 2; --count) {
                for (std::size_t at = piece.first; at + count <= piece.first + piece.count; ++at) {
                    const std::string_view word = text(at, count);
                    if (words->frequency(word) && without_little_words(word) == word) add(word);
                }
            }
        }
    };
    for (const std::string& note : notes) {
        const std::string_view text = note;
        for (std::size_t i = 0; i < text.size();) {
            const std::size_t from = i;
            std::size_t next = i;
            const auto chinese = [](char32_t c) { return c >= 0x4E00 && c <= 0x9FFF; };
            while (i < text.size() && chinese(utf8_code_point_at(text, &next))) i = next;
            if (i > from) {
                add_chinese(text.substr(from, i - from));
            } else if (is_letter(text[i])) {
                while (i < text.size() && in_word(text[i])) ++i;
                std::size_t end = i;
                while (text[end - 1] == '.' || text[end - 1] == '-' || text[end - 1] == '\'') --end;
                if (end - from > 1) add(text.substr(from, end - from));
            } else {
                i = next;
            }
        }
    }
    // What the dictionary hardly knows is what the present model does not propose.
    std::stable_sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.frequency < b.frequency; });
    std::vector<std::string> out;
    for (std::size_t i = 0; i < found.size() && i < most; ++i) out.push_back(std::move(found[i].text));
    return out;
}

}  // namespace cxxime
