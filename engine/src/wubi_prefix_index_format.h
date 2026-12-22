// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_WUBI_PREFIX_INDEX_FORMAT_H_
#define CXXIME_WUBI_PREFIX_INDEX_FORMAT_H_

#include <cstddef>
#include <cstdint>

#pragma pack(push, 1)

namespace cxxime {

// The prefix index of a code table (Wubi 86 and the shape tables of issue #76). Every prefix of every
// code has a key; a code packs as 5 bits per code key, first key highest, a key's value = its place in
// the alphabet + 1 (0 = no key); keys are sorted by that number.
//   v1: alphabet a-z, max_code_length 4, keys right after the header (wubi86.dict.idx).
//   v2: max_code_length 1-6; alphabet_offset points at a 32-byte alphabet right after the header
//       (1-31 different printable ASCII keys, NUL padded), so the keys start at 48 + 32.
//   v3: a table with 32-63 code keys (大易): 6 bits per key, max_code_length 1-5, a 64-byte alphabet.
// Writers: data/tools/dict_builder/wubi_prefix_index.py (v1 by default) and table_index.py (v2).
constexpr char kWubiPrefixIndexMagic[8] = {'C', 'X', 'W', 'I', 'D', 'X', '\x01', '\0'};
constexpr uint32_t kWubiPrefixIndexVersion = 1;
constexpr uint32_t kWubiPrefixIndexMaxCodeLength = 4;
constexpr uint32_t kWubiPrefixIndexVersion2 = 2;
constexpr uint32_t kWubiPrefixIndexMaxCodeLengthV2 = 6;
constexpr uint32_t kWubiPrefixIndexAlphabetSize = 32;  // up to 31 keys
constexpr uint32_t kWubiPrefixIndexVersion3 = 3;
constexpr uint32_t kWubiPrefixIndexMaxCodeLengthV3 = 5;
constexpr uint32_t kWubiPrefixIndexAlphabetSizeV3 = 64;  // up to 63 keys
// Bits a key packs to: every value 1..keys, 0 = no key.
constexpr uint32_t wubi_prefix_index_key_bits(size_t keys) { return keys < kWubiPrefixIndexAlphabetSize ? 5 : 6; }
constexpr char kWubiPrefixIndexV1Alphabet[] = "abcdefghijklmnopqrstuvwxyz";

struct WubiPrefixIndexHeader {
    char magic[8];
    uint32_t version;
    uint32_t header_size;
    uint32_t file_size;
    uint32_t dict_entry_count;
    uint32_t key_count;
    uint32_t posting_count;
    uint32_t keys_offset;
    uint32_t postings_offset;
    uint32_t max_code_length;
    uint32_t alphabet_offset;  // v1: 0
};

struct WubiPrefixIndexKey {
    uint32_t packed_code;
    uint32_t posting_offset;
    uint32_t posting_count;
};

} // namespace cxxime

#pragma pack(pop)

static_assert(sizeof(cxxime::WubiPrefixIndexHeader) == 48,
              "WubiPrefixIndexHeader must be 48 bytes");
static_assert(sizeof(cxxime::WubiPrefixIndexKey) == 12, "WubiPrefixIndexKey must be 12 bytes");

#endif // CXXIME_WUBI_PREFIX_INDEX_FORMAT_H_
