// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/plugin_sentences.h>

#include <cstdint>
#include <map>
#include <set>
#include <utility>

#include <cxxime/spellings_index.h>

namespace cxxime {

namespace {

// One code point per element, as UTF-8; false for anything that is not well-formed UTF-8.
bool split_characters(const std::string& text, std::vector<std::string>* out) {
    out->clear();
    std::size_t i = 0;
    while (i < text.size()) {
        const unsigned char lead = static_cast<unsigned char>(text[i]);
        std::size_t length = 0;
        std::uint32_t code = 0;
        if (lead < 0x80) {
            length = 1;
            code = lead;
        } else if (lead >= 0xC2 && lead <= 0xDF) {
            length = 2;
            code = lead & 0x1F;
        } else if (lead >= 0xE0 && lead <= 0xEF) {
            length = 3;
            code = lead & 0x0F;
        } else if (lead >= 0xF0 && lead <= 0xF4) {
            length = 4;
            code = lead & 0x07;
        } else {
            return false;
        }
        if (i + length > text.size()) return false;
        for (std::size_t k = 1; k < length; ++k) {
            const unsigned char next = static_cast<unsigned char>(text[i + k]);
            if ((next & 0xC0) != 0x80) return false;
            code = (code << 6) | (next & 0x3F);
        }
        const std::uint32_t minimum = length == 1 ? 0 : length == 2 ? 0x80 : length == 3 ? 0x800 : 0x10000;
        if (code < minimum || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) return false;
        out->push_back(text.substr(i, length));
        i += length;
    }
    return true;
}

constexpr int kNoCost = 1 << 20;

struct Step {
    int cost = kNoCost;       // summed spelling types of the cheapest reading reaching this cell
    std::size_t from = 0;     // the input position the last character started at
    std::string syllable;     // the syllable it was read as
};

// The cheapest reading of `characters` as the whole of `typed`, or false. `erhua_key`: the key
// that types a final 儿 (PinyinResourceSet::erhua_key; 0: none).
bool read_characters(const SyllableGraph& graph, const CharReads& char_reads, const std::string& typed,
                     const std::vector<std::string>& characters, char erhua_key, std::string* syllables) {
    const std::size_t total = characters.size();
    const std::size_t width = typed.size();
    // cells[k][p]: the first k characters read as typed[0, p).
    std::vector<std::vector<Step>> cells(total + 1, std::vector<Step>(width + 1));
    cells[0][0].cost = 0;
    std::map<std::pair<std::string, std::string>, bool> memo;
    auto reads = [&](const std::string& character, const std::string& syllable) {
        const auto key = std::make_pair(character, syllable);
        auto found = memo.find(key);
        if (found == memo.end()) found = memo.emplace(key, char_reads(character, syllable)).first;
        return found->second;
    };
    auto relax = [&](std::size_t k, std::size_t p, std::size_t q, int type, const std::string& syllable) {
        Step& target = cells[k + 1][q];
        const int cost = cells[k][p].cost + type;
        if (cost < target.cost) {
            target.cost = cost;
            target.from = p;
            target.syllable = syllable;
        }
    };
    for (std::size_t k = 0; k < total; ++k) {
        const bool last = k + 1 == total;
        for (std::size_t p = 0; p < width; ++p) {
            if (cells[k][p].cost >= kNoCost) continue;
            const auto groups = graph.find(p);
            if (groups != graph.end()) {
                for (const auto& [q, edges] : groups->second) {
                    if (q > width) continue;
                    for (const SyllableEdge& edge : edges) {
                        // An unfinished syllable is only the last one, at the end of the code.
                        if (edge.type == kCompletionSpelling && !(last && q == width)) continue;
                        if (!reads(characters[k], edge.syllable)) continue;
                        relax(k, p, q, edge.type, edge.syllable);
                    }
                }
            }
            // Erhua: the last character 儿 (Traditional 兒; after at least one other) typed as the
            // final "r" (in shuangpin the scheme's r key).
            const bool er = characters[k] == "\xE5\x84\xBF" || characters[k] == "\xE5\x85\x92";
            if (last && total >= 2 && er && erhua_key != 0 && typed[p] == erhua_key &&
                typed.find_first_not_of('\'', p + 1) == std::string::npos) {
                relax(k, p, width, kNormalSpelling, "er");  // apostrophes after the r belong to it
            }
        }
    }
    if (cells[total][width].cost >= kNoCost) return false;
    std::vector<std::string> chosen(total);
    std::size_t position = width;
    for (std::size_t k = total; k > 0; --k) {
        chosen[k - 1] = cells[k][position].syllable;
        position = cells[k][position].from;
    }
    syllables->clear();
    for (std::size_t k = 0; k < total; ++k) {
        if (k > 0) *syllables += ':';
        *syllables += chosen[k];
    }
    return true;
}

}  // namespace

std::vector<ReadSentence> read_plugin_sentences(const PinyinResourceSet& resources,
                                                const PinyinQueryPolicy& policy, const CharReads& char_reads,
                                                const std::string& typed,
                                                const std::vector<PluginSentence>& proposals) {
    std::vector<ReadSentence> out;
    if (typed.empty() || proposals.empty() || !char_reads) return out;
    const SyllableGraph graph = resources.syllable_graph(typed, policy);
    if (graph.empty()) return out;
    std::set<std::string> seen;
    std::vector<std::string> characters;
    for (const PluginSentence& proposal : proposals) {
        if (proposal.text.empty() || !split_characters(proposal.text, &characters)) continue;
        if (characters.empty() || characters.size() > kPluginMaxProposalChars || characters.size() > typed.size()) {
            continue;
        }
        if (!seen.insert(proposal.text).second) continue;
        ReadSentence read;
        if (!read_characters(graph, char_reads, typed, characters, resources.erhua_key(), &read.syllables)) {
            continue;
        }
        read.text = proposal.text;
        read.score = proposal.score;
        out.push_back(std::move(read));
    }
    return out;
}

}  // namespace cxxime
