// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_WUBI_PREFIX_INDEX_H_
#define CXXIME_WUBI_PREFIX_INDEX_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace cxxime {

struct WubiPrefixIndexKey;

struct WubiPrefixMatch {
    const uint32_t* entry_indexes = nullptr;
    uint32_t count = 0;
};

class WubiPrefixIndex {
public:
    WubiPrefixIndex() = default;
    ~WubiPrefixIndex();
    WubiPrefixIndex(const WubiPrefixIndex&) = delete;
    WubiPrefixIndex& operator=(const WubiPrefixIndex&) = delete;

    bool load(const std::string& path, uint32_t expected_dict_entry_count);
    void unload();
    bool is_loaded() const { return data_ != nullptr; }
    bool find(std::string_view code, WubiPrefixMatch* match) const;

    // The code keys and the longest code, from the header (v1: a-z and 4). Empty / 0 when not loaded.
    const std::string& alphabet() const { return alphabet_; }
    uint32_t max_code_length() const { return max_code_length_; }

private:
    bool pack_code(std::string_view code, uint32_t* packed) const;

    char* data_ = nullptr;
    size_t data_size_ = 0;
    const WubiPrefixIndexKey* keys_ = nullptr;
    const uint32_t* postings_ = nullptr;
    uint32_t key_count_ = 0;
    std::string alphabet_;
    uint32_t max_code_length_ = 0;
};

} // namespace cxxime

#endif // CXXIME_WUBI_PREFIX_INDEX_H_
