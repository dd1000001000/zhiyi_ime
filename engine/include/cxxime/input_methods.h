// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

// Issue #62: the languages the user switches between and each input method's own settings
// (docs/settings-guide.md "语言与输入方式"). In the user's default.json:
//
//   "languages": { "order": [...], "cycle": [...], "memory_scope": "global" | "app",
//                  "zh_hans": {"order": [...], "methods": [...]}, "en": {...},
//                  "zh_hant": {"order": [...], "methods": [...], "input_style", "variant", "auto_variant"},
//                  "mixed": {"input_style"} },
//   "methods":   { "zh_hans": {"full": {...}, "shuangpin": {...}, "wubi": {...}, "table:<id>": {...}},
//                  "en": {"words": {...}},
//                  "zh_hant": {"full": {...}, "shuangpin": {...}, "zhuyin": {...}, "jyutping": {...},
//                              "wubi": {...}, "table:<id>": {...}},
//                  "mixed": {"hans", "hant", "space", "expand_on_down", "en"} },
//   "shape_tables": [ {"id", "name", "lang", "file", "schema", "entries", "sha256"}, ... ]
//
// Issue #76: a shape-code table is a method of one Chinese language: Wubi 86 ("wubi") or an
// imported table ("table:<id>", listed in "shape_tables"). Each has its TableOptions.
//
// A layer of JSON without "methods" (every file before 1.9, and always the package's
// data/default.json) fills each method from that layer's old flat keys (engine.fuzzy_pinyin,
// advanced.aux_code*, ...), so nothing is written back to migrate. The flat fields of Config stay
// Simplified full pinyin's settings; method_config gives the engine another method's.

#ifndef CXXIME_INPUT_METHODS_H_
#define CXXIME_INPUT_METHODS_H_

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <json.hpp>

namespace cxxime {

struct Config;
struct DictionaryManifest;

// Language ids in the files: "zh_hans", "en", "zh_hant", "mixed" (an older program drops an id it does not know).
// kMixed is 混输: pinyin, 注音 or 粵拼 with English and numbers in one line. Only the code that switches or lists
// languages sees it (always the last of them); everything that picks a dictionary, punctuation, 字形 or a user file is given a script, kHans
// or kHant. 混输 itself has a third kind of line, kEnglish (mixed_scripts).
enum class Language { kHans, kEnglish, kHant, kMixed };
std::string_view language_id(Language language);
std::optional<Language> parse_language_id(std::string_view id);

// A pinyin method's settings (Simplified / Traditional full pinyin and shuangpin). Values as the
// old keys: fuzzy_groups the FuzzyGroup bits (names in the file), aux_code_* as advanced.aux_code_*.
struct PinyinMethodSettings {
    bool fuzzy_pinyin = false;
    uint16_t fuzzy_groups = 0;
    bool aux_code = false;
    std::string aux_code_scheme = "components";
    std::string aux_code_key = "`";
    std::string aux_code_match = "last";
    bool aux_code_show = false;
    bool aux_direct = false;          // issue #93: shuangpin only (Config::AdvancedConfig)
    std::string aux_gather_key = "/";  // never aux_code_key (normalize_aux_gather_key)
    bool aux_direct_sentence = false;  // issue #96: shuangpin only
    bool aux_direct_first = false;     // issue #116: shuangpin only
    bool mixed_in_chinese = true;
    bool mixed_in_sentence = false;
    bool mixed_space = true;
    std::string shuangpin_scheme = "xiaohe_shuangpin";  // shuangpin only
    // PR #88 (owner 2026-12-18): Shift+letter with nothing typed: "english" starts English (as
    // before 1.9) or "capital" types the capital letter. Neither opens an empty candidate window.
    std::string shift_letter = "english";
    // Issue #96: what Tab does while candidates show: "cycle" goes to the next candidate, "lock" fixes the
    // highlighted one without committing it (CompositionState::lock).
    std::string tab_key = "cycle";
};

// Traditional's zhuyin (注音) settings (ZHUYIN_JYUTPING_DESIGN §7). Select keys are always 1-9.
struct ZhuyinSettings {
    std::string layout = "dachen";      // dachen | eten | eten26 | hsu | ibm | pinyin
    std::string mode = "sentence";      // sentence (整句式) | char (逐字式)
    std::string tone = "optional";      // optional | required
    bool initials_only = true;          // ㄐㄊ -> 今天
    std::string select_from = "before"; // before | after: the cursor's side ↓ lists words of
    std::string space = "select";       // the second Space: select (opens the list) | commit
    std::string esc = "clear";          // clear (the whole input) | close (the list only)
    bool tab_break = false;             // Tab breaks the sentence at the cursor
};

// Traditional's jyutping (粵拼) settings (ZHUYIN_JYUTPING_DESIGN §11).
struct JyutpingSettings {
    bool initials_only = true;  // ngd -> 我哋
    bool lazy = true;           // lazy sounds (懶音) on
    // The lazy pairs ticked, from n_l, ng_zero, gw_g, kw_k, ng_n, k_t, ng_m (all by default).
    std::vector<std::string> lazy_pairs = {"n_l", "ng_zero", "gw_g", "kw_k", "ng_n", "k_t", "ng_m"};
    bool colloquial_first = false;  // 粵語口語優先
    std::string shift_letter = "english";  // as PinyinMethodSettings::shift_letter
    std::string tab_key = "cycle";         // as PinyinMethodSettings::tab_key
};

// A shape-code table method's settings (issue #76, docs/settings-guide.md "码表"). The defaults are
// Wubi 86's as it worked before 1.9, and an imported table's where the file says nothing.
struct TableOptions {
    std::string name;  // shown in the lists; "" = the table's own name (built-in tables: always)
    int max_code_len = 4;  // 2-6: the code is full at this length
    bool auto_commit_unique = true;  // a full code with one candidate goes in by itself
    bool commit_on_overflow = true;  // one more key after a full code commits the first candidate
    // 空码前顶屏: a key that would leave a code with candidates without any commits the first
    // candidate and starts a new code (虎码 yysr + a: 运算, then a). Off for Wubi 86 and the
    // built-in tables; an imported table's file decides (table_compiler.cc table_meta).
    bool commit_before_empty_code = false;
    // A code without candidates: "clear" (it goes), "hint" (shown; the next key starts a new code)
    // or "keep" (shown; the next key adds to it).
    std::string empty_code = "hint";
    // "digits" (1-9, 0), "space_digits" (Space, then 1-9 for the second on) or "custom"
    // (select_keys_custom: up to 10 different ASCII keys, the first picks the first candidate).
    std::string select_keys = "digits";
    std::string select_keys_custom;
    bool short_code_first = true;  // a character with a short code before longer codes
    std::string words = "words";   // "words" or "chars" (single characters only)
    bool code_hint = false;        // each candidate shows the rest of its code
    // Temporary pinyin: pinyin_lookup_key (one ASCII key, ` by default) when nothing is typed, then
    // pinyin; each candidate shows its code in this table. Wubi 86: off for users of an earlier
    // version (` typed · for them), on for new ones (load_input_methods).
    bool pinyin_lookup = true;
    std::string pinyin_lookup_key = "`";
    bool mix_pinyin = false;  // pinyin looked up without the key too (the last package; off)
    bool sentence_input = false;  // Simplified Wubi 86 only, never inherited by another table
};

// The table itself (the server fills it for the table in use; the defaults are Wubi 86's).
struct TableTraits {
    std::string method = "wubi";  // "wubi" or "table:<id>"
    std::string alphabet = "abcdefghijklmnopqrstuvwxyz";  // the code keys
    int max_code_length = 4;
    std::map<char, std::string> key_names;  // shown for a code key (.cin %keyname); none: the key
    std::string select_keys;  // the file's own select keys (.cin %selkey); "" none
    // Rime key_binder's: a mark key -> the candidate (1-10) it picks while candidates show (虎码 ; 2, ' 3)
    std::map<char, int> extra_select_keys;
};

// An imported table ("shape_tables"). lang: kHans or kHant (one table is one language's); file and
// schema relative to the user data folder; entries and sha256 of the file as imported.
struct ShapeTable {
    std::string id;  // a-z, 0-9 and _; the method id is "table:" + id
    std::string name;
    Language lang = Language::kHans;
    std::string file;
    std::string schema;  // Rime's .schema.yaml, "" none
    int64_t entries = 0;
    std::string sha256;
};

struct EnglishWordsSettings {
    bool correction = true;
    bool auto_space = true;
};

// 混输's own settings (methods.mixed): how each script is typed in it. The shuangpin scheme, the zhuyin layout and
// all else are those of 简体 / 繁體.
struct MixedSettings {
    std::string hans = "full";    // full | shuangpin
    std::string hant = "zhuyin";  // full | zhuyin | jyutping
    bool space = true;            // spaces between Chinese and English
    bool expand_on_down = true;   // Down opens the words of a group over several rows (horizontal layout)
    bool en = true;               // 英文 is one of its scripts (mixed_scripts)
};

// A language's methods: the list order (all of them) and the ticked ones, in that order.
struct LanguageList {
    std::vector<std::string> order;
    std::vector<std::string> methods;
};

struct InputMethodsConfig {
    std::vector<Language> language_order = {Language::kHans, Language::kEnglish, Language::kHant, Language::kMixed};
    std::vector<Language> language_cycle = {Language::kHans, Language::kEnglish};  // ticked
    std::string memory_scope = "global";  // #134: "app" remembers input state per application
    // Ctrl+Space's order today: full pinyin, Wubi, shuangpin.
    LanguageList hans = {{"full", "wubi", "shuangpin"}, {"full", "wubi", "shuangpin"}};
    LanguageList en = {{"words", "letters"}, {"words", "letters"}};
    // Traditional's Wubi 86 and built-in tables (issue #76 S11) are listed but not ticked.
    LanguageList hant = {{"full", "shuangpin", "zhuyin", "jyutping", "wubi", "table:cangjie5", "table:cangjie3",
                          "table:quick3", "table:array30"},
                         {"full"}};
    std::string mixed_input_style = "zh_hans";  // 混输's script in use (mixed_scripts: those it can have)
    MixedSettings mixed_settings;
    std::string hant_input_style = "full";  // Traditional's current method
    // Simplified's table method while engine.input_style is a table (input_mode 1): "wubi", or
    // "table:<id>" when engine.input_style is that (an imported table no longer listed: "wubi").
    std::string hans_table_style = "wubi";
    // 字形: auto | generic | tw | hk. "auto" (never picked by the user): zhuyin tw, jyutping hk, any
    // other method hant_auto_variant (by Windows' language, written by the installer).
    std::string hant_variant = "auto";
    std::string hant_auto_variant = "generic";  // generic | tw | hk
    // Not read or written any more (owner 2026-12-18: one punctuation table per language,
    // Config::punctuation_hant). Kept until Settings drops its old switch.
    std::string hant_punct = "corner";
    // Keys "full" and "shuangpin".
    std::map<std::string, PinyinMethodSettings> hans_pinyin = {{"full", {}}, {"shuangpin", {}}};
    std::map<std::string, PinyinMethodSettings> hant_pinyin = {{"full", {}}, {"shuangpin", {}}};
    ZhuyinSettings zhuyin;      // methods.zh_hant.zhuyin
    JyutpingSettings jyutping;  // methods.zh_hant.jyutping
    TableOptions hans_wubi;  // Wubi 86
    // Each language's other tables: key "table:<id>"; Traditional's also "wubi" (Wubi 86 for
    // Traditional, a copy of hans_wubi without "methods.zh_hant"). table_options reads them all.
    std::map<std::string, TableOptions> hans_tables;
    std::map<std::string, TableOptions> hant_tables = {{"wubi", {}}};
    std::vector<ShapeTable> shape_tables;
    EnglishWordsSettings en_words;
    // "languages" / "methods" are written to the user file only when this is set: a file read had
    // them, or the settings code that edits them set it. Until then the old keys stay the ones
    // that count (a file with "methods" puts Simplified full pinyin's settings over them).
    bool in_user_file = false;
    // A layer read had "methods" / "methods.zh_hant": a later layer without them migrates nothing
    // (as Config::context_section_loaded).
    bool methods_loaded = false;
    bool hant_methods_loaded = false;
    int layers_read = 0;  // layers of JSON read so far (the first is the package's)

    // Whether Tab locks in some pinyin method (tab_key "lock"): all the TSF client needs to know.
    bool any_tab_locks() const;
};

// Reads one layer of JSON (Config's apply_config_json, after the old keys). Without "methods" in
// the layer (and in the layers before) every method gets the old keys as read so far; without
// "methods.zh_hant" Traditional's methods are copies of Simplified's. Then the flat fields of
// `config` get Simplified full pinyin's settings (shuangpin's scheme, Wubi's and English words').
// "shape_tables" in a layer replaces the list. Wubi 86's pinyin_lookup from the old keys is
// engine.wubi_pinyin_lookup, false in a layer after the first that has engine.wubi_auto_commit but
// lacks it (a whole user file from before 1.9).
void load_input_methods(const nlohmann::json& layer, Config& config);
// Adds "languages" and "methods" to a JSON written by Config, when input_methods.in_user_file.
void write_input_methods(const Config& config, nlohmann::json& j);
// Drops unknown and repeated ids ("table:<id>" is known while "shape_tables" lists it for that
// language; a table with a bad or repeated id goes, and so do the settings of a table no longer
// listed); puts missing ones at the end of each order; sorts the ticked
// languages and methods by the order; at least one ticked (none: Simplified, a language's first
// method). Unknown Traditional input style or variant: the default.
void normalize_languages(InputMethodsConfig& methods);
// The ordinary switch key's round: ticked languages, Traditional only with its data,
// never 混输 (it has its own shortcut). If none are usable, return Simplified.
std::vector<Language> usable_cycle(const Config& config, bool hant_ready);
// Whether 混输 is enabled in languages.cycle, before checking its model and shortcut.
bool mixed_wanted(const Config& config);
// The scripts 混输 can type now: those of the ticked languages, in their order, Traditional only when hant_ready; none
// left: Simplified. Behind the first of them kEnglish (methods.mixed.en): lines that hold no Chinese.
std::vector<Language> mixed_scripts(const Config& config, bool hant_ready);
// The method `script` is typed with in 混输 (methods.mixed.hans / .hant; kEnglish: full pinyin, its keys are the letters).
std::string mixed_method(const Config& config, Language script);
// Traditional is typed at all, or `method` of it: in its own list, or 混输's method for it.
bool hant_wanted(const Config& config);
bool hant_method_wanted(const Config& config, std::string_view method);
// The language after `now` in `cycle` (around to the first); `now` not in it: the first. One
// language: itself (the switch keys do nothing).
Language next_language(const std::vector<Language>& cycle, Language now);
// The configuration the engine uses for a Chinese method: `base` with that method's settings on
// its flat fields, input_mode / pinyin_style set to the method and `script` to the language.
// method: "full", "shuangpin", "zhuyin", "jyutping", "wubi" or "table:<id>" (anything else reads
// as "full"; config.method gets the id read). A table method sets input_mode 1, config.table to its
// options and table_traits.method to its id (the rest of table_traits is the server's to fill).
// Zhuyin and jyutping (Traditional only) are pinyin methods without fuzzy pinyin, aux codes or
// mixed English; zhuyin's Shift+letter types the capital letter.
Config method_config(const Config& base, Language chinese, const std::string& method);
// Traditional's 字形 for a method ("generic", "tw" or "hk"): hant_variant unless "auto" (above).
std::string hant_variant_for(const InputMethodsConfig& methods, std::string_view method);
// Normalizing a method's values: unknown ones become the defaults (unknown lazy pairs go).
void normalize_zhuyin(ZhuyinSettings& settings);
void normalize_jyutping(JyutpingSettings& settings);
// Jyutping's lazy pairs as fuzzy group bits (issue #62 J2): bit i for the i-th pair of n_l, ng_zero,
// gw_g, kw_k, ng_n, k_t, ng_m when ticked; 0 when lazy sounds are off.
uint16_t jyutping_lazy_groups(const JyutpingSettings& settings);

// Issue #76: table method ids. "table:<id>" -> "<id>" ("" when not a table: id).
std::string_view table_id_of(std::string_view method);
bool is_table_method(std::string_view method);  // "wubi" or "table:<id>"
// An id an imported table can have: 1-64 of a-z, 0-9 and _, not a built-in table's.
bool valid_table_id(std::string_view id);
bool is_builtin_table_id(std::string_view id);  // cangjie5, ... (kBuiltinTableIds)
// A new imported table's id from its file name ("Tiger Code.dict.yaml" -> "tiger_code"): lower
// case, a-z / 0-9 / _ only (other characters become _), "table" when nothing is left, a number
// added when `taken` (or a built-in table) has it. Never changed afterwards.
std::string make_table_id(std::string_view file_name, const std::vector<std::string>& taken);
// The settings of a language's table method ("wubi" / "table:<id>"); defaults when it has none.
TableOptions table_options(const InputMethodsConfig& methods, Language chinese, const std::string& method);
// Settings to edit (made from the defaults when missing).
TableOptions& table_options_for_edit(InputMethodsConfig& methods, Language chinese, const std::string& method);
// Reads a table's settings from `j` (the keys of methods.<language>.<table>, each optional) over
// `options`, then normalize_table_options. Also for the .json of a compiled table (options_from_file).
void read_table_options(const nlohmann::json& j, TableOptions& options);
// Checks one table's settings: unknown values become the defaults, numbers within their range, a
// custom select key list without repeats (empty: "digits").
void normalize_table_options(TableOptions& options);
// Traditional's pinyin data is installed: the manifest lists pinyin_hant_dict, _idx and _topn and
// the files are there at their sizes (pinyin_hant_regions is optional).
bool hant_data_installed(const DictionaryManifest& manifest);
// Traditional can be offered: its data is installed (issue #62 P20: nothing else hides it).
bool hant_ready(const DictionaryManifest& manifest);
// 粵拼's dictionary and spellings are listed (an older bundle has not).
bool jyutping_data_installed(const DictionaryManifest& manifest);
// A Traditional method's own files are listed (issue #76 S11): Wubi 86 (Traditional)
// wubi_hant_dict / _prefix_index, a built-in table table_<id>_dict / _index / _meta, 粵拼 as
// jyutping_data_installed. Pinyin, shuangpin, zhuyin and imported tables: true (hant_ready decides
// for Traditional as a whole). Settings, the tray, the server and the installer's helper all offer
// a Traditional method only when this is true.
bool hant_method_installed(const DictionaryManifest& manifest, std::string_view method);
// The built-in Traditional methods (builtin_methods(kHant)) whose files are not installed.
std::vector<std::string> hant_methods_not_installed(const DictionaryManifest& manifest);
// Each language's built-in methods in their default list order (imported tables follow them):
// Simplified full, wubi, shuangpin; English words, letters; Traditional full, shuangpin, zhuyin,
// jyutping, wubi, table:cangjie5, table:cangjie3, table:quick3, table:array30; 混输 its scripts zh_hans, zh_hant.
const std::vector<std::string>& builtin_methods(Language language);

// Shared with config.cc: fuzzy pair names <-> FuzzyGroup bits, and the aux code values' checks
// (an unknown value is the default; old built-in scheme ids read as today's).
uint16_t fuzzy_groups_of(const nlohmann::json& names);
nlohmann::json fuzzy_group_names(uint16_t groups);
void normalize_aux_code_values(std::string& scheme, std::string& key, std::string& match);
// Issue #93: the gather key is "/", "`" or "," (#97) and never the lead key `key` (then the other of
// "/" and "`").
void normalize_aux_gather_key(const std::string& key, std::string& gather);

} // namespace cxxime

#endif // CXXIME_INPUT_METHODS_H_
