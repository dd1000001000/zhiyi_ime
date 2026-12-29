// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
// SpellingsIndex — Prism layer: maps input strings to syllable interpretations.
// Loads from binary spellings.bin via memory-mapped file (Patricia trie format v3).

#ifndef CXXIME_SPELLINGS_INDEX_H_
#define CXXIME_SPELLINGS_INDEX_H_

#include <cstdint>
#include <functional>
#include <cxxime/letter_units.h>
#include <cxxime/mapped_file.h>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace cxxime {

enum SpellingType {
    kNormalSpelling = 0,
    kFuzzySpelling = 1,
    kAbbreviation = 2,
    kCompletionSpelling = 3,
};

// Whether a spelling types its unit in full: a whole syllable (a normal spelling), or a letter of a
// letter word (U盘's u, letter_units.h), whose one key is the whole unit although the table lists it
// as an abbreviation (it ranks like an initial). Fuzzy spellings are whole syllables too; the
// callers that take them say so. The one rule for "typed in full" (the syllabifier's letter-word
// readings, TypedReadingMatcher).
inline bool spelling_types_unit_in_full(int type, std::string_view syllable) {
    return type == kNormalSpelling || (type == kAbbreviation && is_letter_unit(syllable));
}

// Fuzzy pinyin groups. A fuzzy spelling records the groups it needs in the byte after its type
// (SpellingEntry::padding); it is used only when all of them are enabled.
enum FuzzyGroup : uint16_t {
    kFuzzyZZh = 1 << 0,    // z = zh
    kFuzzyCCh = 1 << 1,    // c = ch
    kFuzzySSh = 1 << 2,    // s = sh
    kFuzzyNL = 1 << 3,     // n = l
    kFuzzyAnAng = 1 << 4,  // an = ang
    kFuzzyEnEng = 1 << 5,  // en = eng
    kFuzzyInIng = 1 << 6,  // in = ing
    kFuzzyLR = 1 << 7,     // l = r
    kFuzzyFH = 1 << 8,     // f = h
    kFuzzyWangHuang = 1 << 9,  // wang = huang
};
inline constexpr uint16_t kAllFuzzyGroups = 0x3FF;

struct SpellingMatch {
    std::string syllable;
    int type = kNormalSpelling;
    float credibility = 0.0f;
    uint32_t input_key_len = 0;  // length of input key that produced this match
    uint16_t fuzzy_groups = 0;   // FuzzyGroup bits a fuzzy spelling needs
};

#pragma pack(push, 1)

struct SpellingsHeader {
    char magic[8];       // "CXSPL\x02\0\0"
    uint32_t version;    // 3
    uint32_t node_count;
    uint32_t string_data_size;
    uint32_t nodes_offset;
    uint32_t strings_offset;
};

// Each trie node (variable size in file):
//   uint32_t key_offset, key_len
//   uint8_t  num_spellings, num_children
//   uint16_t padding
//   SpellingEntry[num_spellings]
//   ChildEntry[num_children]

// v3 trie per-node spelling
struct SpellingEntry {
    uint32_t syllable_offset;
    uint32_t syllable_len;
    uint8_t type;
    uint16_t fuzzy_groups;  // FuzzyGroup bits this spelling needs (0: none)
    float credibility;
};

struct ChildEntry {
    uint8_t first_char;
    uint8_t padding[3];
    uint32_t node_index;
};

#pragma pack(pop)

class SpellingsIndex {
public:
    SpellingsIndex() = default;
    ~SpellingsIndex();
    SpellingsIndex(const SpellingsIndex&) = delete;
    SpellingsIndex& operator=(const SpellingsIndex&) = delete;

    bool load(const std::string& bin_path);
    // The same table from bytes in memory (F8: a shuangpin scheme pack compiled when loaded,
    // shuangpin_compiler.h); the index keeps them. Every offset is checked as in load().
    bool load_from_bytes(std::vector<uint8_t> bytes);
    void unload();
    bool has_spellings() const { return has_spelling_entries_; }

    // O(k) trie walk: returns all spellings where the stored key is a prefix of `prefix`.
    // `fuzzy_groups`: enabled FuzzyGroup bits (used when enable_fuzzy).
    std::vector<SpellingMatch> prefix_search(std::string_view prefix,
                                            bool enable_fuzzy = true,
                                            uint16_t fuzzy_groups = kAllFuzzyGroups) const;

    // Returns spellings whose stored input key is strictly longer than and starts with `prefix`.
    std::vector<SpellingMatch> completion_search(std::string_view prefix,
                                                 bool enable_fuzzy = true,
                                                 uint16_t fuzzy_groups = kAllFuzzyGroups) const;

    // Every row of the table: the keys typed and what they spell (input_key_len: the keys' count). The candidate
    // search makes its own table of them (lattice/spelling_rules.h).
    void visit(const std::function<void(std::string_view keys, const SpellingMatch& match)>& row) const;

    // For tests: create a v3 trie binary file from entries (input, syllable, type, credibility);
    // FuzzyGroup bits go in bits 8-23 of the type.
    static bool create_test_trie(const std::string& path,
                                 const std::vector<std::tuple<std::string, std::string, int, float>>& entries);

private:
    // Checks the header and every node, key, spelling and child of data_/data_size_ and fills
    // the node table; false (and unloaded) when anything points outside the file.
    bool attach();

    MappedFile file_;                  // the whole .spellings.bin, mapped read-only
    std::vector<uint8_t> owned_;       // or the bytes of load_from_bytes
    const char* data_ = nullptr;
    size_t data_size_ = 0;
    const char* nodes_ = nullptr;      // raw node data
    const char* strings_ = nullptr;
    uint32_t node_count_ = 0;
    bool has_spelling_entries_ = false;

    // Pre-built offset table for O(1) node access.
    std::unique_ptr<uint32_t[]> node_offsets_;
};

} // namespace cxxime

#endif // CXXIME_SPELLINGS_INDEX_H_
