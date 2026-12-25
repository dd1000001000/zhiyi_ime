// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Typed keys cut into units (key_segments.h).

#include "key_segments.h"

#include <cctype>
#include <climits>
#include <set>

#include <cxxime/english_lexicon.h>
#include <cxxime/pinyin_resource.h>
#include <cxxime/segmentor.h>

#include "english_sentence_lane.h"

namespace cxxime {
namespace {

// A full syllable: the letters are one syllable of the syllable list (an initial alone is not).
bool full_syllable(const std::string& s) {
    static const PinyinSegmentor seg;
    return seg.is_typed_syllable(s);
}

// An English word the path may hold among syllables and initials: a word of the list of `min_len` letters or more
// (3: a common one, Zipf >= 4.5: app, bug, not ldd or dec).
bool english_word(const EnglishLexicon& lex, const std::string& s, std::size_t min_len = 4) {
    if (s.size() < min_len || s.size() < 3 || s.size() > 24 || !lex.contains(s)) return false;
    if (s.size() >= 4) return true;
    for (const EnglishWord& w : lex.lookup(s, 4, 0))
        if (w.exact && w.score >= 450) return true;
    return false;
}

bool initial_letters(const std::string& s) {
    if (s == "zh" || s == "ch" || s == "sh") return true;
    return s.size() == 1 && std::string("bpmfdtnlgkhjqxrzcsyw").find(s[0]) != std::string::npos;
}

// Every start of a syllable ("zho" of zhong): the syllables are initials x finals that the syllable list knows.
bool syllable_prefix(const std::string& s) {
    static const std::set<std::string> prefixes = [] {
        std::set<std::string> out;
        const char* initials[] = {"", "b", "p", "m", "f", "d", "t", "n", "l", "g", "k", "h", "j", "q", "x", "r", "z",
                                  "c", "s", "y", "w", "zh", "ch", "sh"};
        const char* finals[] = {"a", "o", "e", "i", "u", "v", "ai", "ei", "ao", "ou", "an", "en", "ang", "eng", "ong",
                                "er", "ia", "ie", "iao", "iu", "ian", "in", "iang", "ing", "iong", "ua", "uo", "uai",
                                "ui", "uan", "un", "uang", "ue", "ve", "van", "vn", "n", "ng", "m", "hm", "hng"};
        for (const char* a : initials)
            for (const char* b : finals) {
                const std::string syl = std::string(a) + b;
                if (!full_syllable(syl)) continue;
                for (std::size_t k = 1; k <= syl.size(); ++k) out.insert(syl.substr(0, k));
            }
        return out;
    }();
    return prefixes.count(s) > 0;
}

// A path over `run` (lowercase letters) as units starting at `base`.
// - The syllabifier's first path when it is all full syllables (plain full pinyin: its order is the dictionary's,
//   xian not xi + an).
// - Otherwise (initials, an unfinished end, English words among initials) the path over full syllables, English words
//   of the list of 3 letters or more, initials (a consonant, zh / ch / sh) and at the very end the start of a
//   syllable, reading the most letters (full syllables + English words), then with the fewest units: the
//   syllabifier's own abbreviated paths come in a poor order and are cut short on long runs
//   (haodtuixiaoyweilddaokehxr -> ha od tui xiao yw ei ...), and the lane takes no initials.
bool syllable_units(const PinyinResourceSet& res, const EnglishLexicon& lex, const std::string& run,
                    std::size_t base, std::size_t min_en, std::vector<KeySegment>& out) {
    SyllabifierOptions o;
    o.collect_path_metadata = true;
    const SegmentResult r = res.segment(run, nullptr, o);
    if (!r.paths.empty() && r.paths[0].input_lengths.size() == r.paths[0].syllables.size()) {
        const SegmentedPath& p = r.paths[0];
        std::size_t at = 0;
        std::vector<KeySegment> units;
        bool all_full = true;
        for (std::size_t i = 0; i < p.syllables.size(); ++i) {
            const std::size_t n = p.input_lengths[i];
            all_full = all_full && full_syllable(run.substr(at, n));
            units.push_back({base + at, base + at + n, 'f'});
            at += n;
        }
        if (all_full && at == run.size()) {
            out.insert(out.end(), units.begin(), units.end());
            return true;
        }
    }
    // full[i], units[i]: (score, units) of the best path over run[0, i); score below.
    const std::size_t n = run.size();
    constexpr long kEnglishCost = 4;
    std::vector<long> full(n + 1, LONG_MIN), units(n + 1, 0);
    std::vector<std::size_t> from(n + 1, 0);
    std::vector<char> type(n + 1, 0);
    full[0] = 0;
    for (std::size_t i = 0; i < n; ++i) {
        if (full[i] == LONG_MIN) continue;
        for (std::size_t len = 1; len <= 24 && i + len <= n; ++len) {
            const std::string s = run.substr(i, len);
            char t = 0;
            if (len <= 6 && full_syllable(s)) t = 'f';
            else if (english_word(lex, s, min_en)) t = 'e';
            else if (len <= 6 && (initial_letters(s) || (i + len == n && syllable_prefix(s)))) t = 'p';
            if (!t) continue;
            // Letters read, x2; an English word costs two letters so that syllables win
            // near-ties (jiage: jia ge, not ji + age; wufazhuandma: wu fa zhuan d ma, not fat + and).
            const long f = full[i] + (t == 'p' ? 0 : 2 * static_cast<long>(len)) - (t == 'e' ? kEnglishCost : 0);
            const long u = units[i] + 1;
            const std::size_t j = i + len;
            if (full[j] == LONG_MIN || f > full[j] || (f == full[j] && u < units[j])) {
                full[j] = f;
                units[j] = u;
                from[j] = i;
                type[j] = t;
            }
        }
    }
    if (full[n] == LONG_MIN) return false;
    std::vector<KeySegment> path;
    for (std::size_t j = n; j > 0; j = from[j]) path.push_back({base + from[j], base + j, type[j]});
    out.insert(out.end(), path.rbegin(), path.rend());
    return true;
}

void letter_units(const PinyinResourceSet& res, const Dict& dict, const EnglishLexicon& lex,
                  const KeySegmentOptions& options, const std::string& run, std::size_t base, bool spaced,
                  std::vector<KeySegment>& out) {
    EnglishLaneOptions opt;
    opt.weight = options.lane_weight;
    opt.max_sentences = options.lane_sentences;
    opt.deadline_ms = options.lane_deadline_ms;
    const EnglishLaneResult lane = run_english_lane(run, res, dict, lex, opt);
    std::vector<KeySegment> syl;
    bool have_syl = syllable_units(res, lex, run, base, 3, syl);
    bool all_full = have_syl;
    // all_full: no initial before the end (full syllables and English words; the last unit may be unfinished).
    for (std::size_t i = 0; have_syl && i + 1 < syl.size(); ++i) all_full = all_full && syl[i].type != 'p';
    // Typing by initials: more than half of the path's units are initials (pupm, dbqtrtos), not a few English
    // letters the path could not read (wozaicheckprdestatus: wo zai check p r de status).
    std::size_t initials = 0;
    for (const KeySegment& u : syl) initials += u.type == 'p';
    const bool by_initials = have_syl && initials * 2 > syl.size();
    if (by_initials) {
        // Among initials a short English word is mostly chance (zfb, bmi, any): only words of 5 letters or more, and
        // not the lane (it takes no initials and finds 2-3 letter words in them).
        syl.clear();
        have_syl = syllable_units(res, lex, run, base, 5, syl);
    }
    const bool first = english_lane_place(lane, options.lane_lead_margin) == EnglishLanePlace::kFirst;
    // A run that is one word of the list and is not full syllables to its end (spaces typed around an English
    // word, modeless typing: diy is not di + y): the word, whatever the lane's placement says.
    const bool whole_full = all_full && have_syl && syl.back().type == 'f';
    // Only next to a typed space: a short run between punctuation in initials typing (zfb, pm) is not a word.
    if (spaced && !whole_full && run.size() >= 2 && lex.contains(run)) {
        out.push_back({base, base + run.size(), 'e'});
        return;
    }
    // The lane's first sentence as units, and how many letters it reads (English words + full syllables).
    std::vector<KeySegment> lane_units;
    std::size_t lane_read = 0;
    if (!lane.sentences.empty()) {
        const EnglishLaneSentence& s = lane.sentences.front();
        std::vector<std::size_t> cuts{0};
        cuts.insert(cuts.end(), s.boundaries.begin(), s.boundaries.end());
        cuts.push_back(run.size());
        std::size_t full_count = 0;  // full syllables in the sentence
        for (std::size_t i = 0; i + 1 < cuts.size(); ++i)
            full_count += cuts[i + 1] > cuts[i] && full_syllable(run.substr(cuts[i], cuts[i + 1] - cuts[i]));
        for (std::size_t i = 0; i + 1 < cuts.size(); ++i) {
            const std::size_t b = cuts[i], e = cuts[i + 1];
            if (e <= b) continue;
            bool english = false;
            for (const auto& span : s.english) english = english || (span.first == b && span.second == e);
            const char type = english ? 'e' : full_syllable(run.substr(b, e - b)) ? 'f' : 'p';
            // A word of 3 letters or more counts as read; a 2-letter one only when the engine puts the sentence first
            // over a reading without English and the sentence has 2 full syllables or more (okwozhidaole: ok;
            // zhgrmgh, pupm, dbqt: initials).
            const bool counts = type == 'f' ||
                                (type == 'e' && (e - b >= 3 ||
                                                 (e - b == 2 && first && lane.has_reference && full_count >= 2)));
            lane_read += counts ? e - b : 0;
            // A 2-letter English unit of the lane may as well be two initials (pr, ok vs dn, xf): type 'a', the
            // models decide from the context.
            lane_units.push_back({base + b, base + e, type == 'e' && e - b == 2 ? 'a' : type});
        }
    }
    std::size_t syl_read = 0;
    for (const KeySegment& u : syl) syl_read += u.type == 'p' ? 0 : u.end - u.begin;
    // The lane (not in typing by initials) when it reads more of the letters than the path above, or nearly as many
    // and the engine puts its sentence first (wozaicheckprdestatus: pr).
    if (!lane_units.empty() && !by_initials && (lane_read > syl_read || (first && lane_read + 2 >= syl_read))) {
        out.insert(out.end(), lane_units.begin(), lane_units.end());
        return;
    }
    if (have_syl) out.insert(out.end(), syl.begin(), syl.end());
    else out.push_back({base, base + run.size(), 'x'});
}

}  // namespace

std::vector<KeySegment> segment_keys(const std::string& keys, const PinyinResourceSet& resources, const Dict& dict,
                                     const EnglishLexicon& english, const KeySegmentOptions& options) {
    const auto letter = [&](std::size_t i) { return std::isalpha(static_cast<unsigned char>(keys[i])) != 0; };
    const auto digit = [&](std::size_t i) { return std::isdigit(static_cast<unsigned char>(keys[i])) != 0; };
    std::vector<KeySegment> units;
    std::size_t i = 0;
    while (i < keys.size()) {
        std::size_t j = i + 1;
        if (letter(i)) {
            while (j < keys.size() && letter(j)) ++j;
            std::string run = keys.substr(i, j - i);
            for (char& c : run) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            const bool spaced = (i > 0 && keys[i - 1] == ' ') || (j < keys.size() && keys[j] == ' ');
            letter_units(resources, dict, english, options, run, i, spaced, units);
        } else if (digit(i)) {
            while (j < keys.size() && digit(j)) ++j;
            units.push_back({i, j, 'd'});
        } else if (keys[i] != ' ' && keys[i] != '\t') {
            // One character (a UTF-8 sequence stays whole).
            while (j < keys.size() && (static_cast<unsigned char>(keys[j]) & 0xC0) == 0x80) ++j;
            units.push_back({i, j, keys[i] == '\'' ? '\'' : 's'});
        }
        i = j;
    }
    return units;
}

}  // namespace cxxime
