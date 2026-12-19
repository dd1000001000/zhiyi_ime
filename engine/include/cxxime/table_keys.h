// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

// Issue #76: the keys of the shape-code table in use (Wubi 86 or another table), from
// config.table (the user's settings) and config.table_traits (the table's own). See
// dev/design/issue62/phase1/impl_shape.md §2.4 and R1, docs/settings-guide.md "码表".
//
// When two uses want the same key the order is: code key > select key > page key > punctuation.
// A table whose code keys take a page key pages with PageUp / PageDown and - / = only.

#ifndef CXXIME_TABLE_KEYS_H_
#define CXXIME_TABLE_KEYS_H_

#include <cstddef>
#include <map>
#include <string>

#include <cxxime/key_event.h>

namespace cxxime {

struct Config;
struct CompositionPresentation;
class CompositionState;
struct TableTraits;

// The keys temporary pinyin may lead with, in the order one is picked when the configured key is
// taken (settings/tables_service.cc picks an imported table's the same way).
inline constexpr char kPinyinLookupKeys[] = "`';[]/";

// The defaults are Wubi 86's (a-z, four keys, 1-9 and 0).
struct TableKeys {
    std::string alphabet = "abcdefghijklmnopqrstuvwxyz";  // the code keys
    std::size_t full_length = 4;                           // a code of this length is full
    // Key i picks candidate i of the page. A space (space_digits' first) is Space's, which picks
    // the highlighted candidate as in every table. No code key is a select key.
    std::string select_keys = "1234567890";
    // A Rime table's key_binder keys (虎码: ; the second, ' the third): key -> page index. They pick
    // while candidates show, even when they are code keys too (a key that only starts codes, ;q).
    std::map<char, int> extra_select;
    std::map<char, std::string> key_names;  // shown for a code key; none: the key itself
    // Temporary pinyin's lead key (config.table.pinyin_lookup_key, typed with nothing composed);
    // 0 when pinyin_lookup is off. When the table takes that key as a code or select key, the
    // first free one of kPinyinLookupKeys; 0 when none is free.
    char pinyin_lead = 0;

    bool is_code(char key) const;
    int select_index(char key) const;  // -1: not a select key
    // The key types a code now: a code key, unless it picks (extra_select) while candidates show.
    bool types_code(char key, bool candidates_shown) const;
};

// The keys of the table method configured in `config` (config.table, config.table_traits).
TableKeys table_keys(const Config& config);

// The length at which a code is full: the table's setting (max_code_len), at most the longest
// code of the table (table_traits.max_code_length).
std::size_t full_code_length(const Config& config);

// The key as a table reads it: a key-down of a letter (lower case), a main-keyboard digit or an
// unshifted mark, without Shift, Ctrl or Alt; 0 for anything else (the numeric keypad too).
char plain_key_char(const KeyEvent& event);

// The page key a table method uses for `configured` (shortcuts.page_up / page_down): itself, or
// `fallback` ('-' / '=') when the table takes it as a code or select key, or 0 when it takes that
// too.
char table_page_key(char configured, char fallback, const TableKeys& keys);

// The server, for the table it loaded: `traits` on config.table_traits (the method id stays) and
// candidates a page at most as many as the table has select keys (impl_shape.md R1-7).
void apply_table_traits(Config& config, const TableTraits& traits);

// A code as shown: each code key as its key name (倉頡 "ab" -> "日月"); a key without a name as
// itself.
std::string table_display_code(const std::string& code, const TableKeys& keys);

// The preedit of a table composition with the key names (nothing changes without key names, or
// when the names would not fit the transport). The code itself stays as typed.
void show_table_key_names(CompositionPresentation& presentation, const CompositionState& state,
                          const TableKeys& keys);

} // namespace cxxime

#endif // CXXIME_TABLE_KEYS_H_
