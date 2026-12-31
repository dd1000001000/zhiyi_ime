// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#ifndef CXXIME_CONFIG_H_
#define CXXIME_CONFIG_H_

#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <cxxime/diagnostics_config.h>
#include <cxxime/input_methods.h>
#include <cxxime/ipc_protocol.h>
#include <cxxime/keyboard_shortcut.h>
#include <cxxime/lattice_config.h>
#include <cxxime/punct_types.h>
#include <cxxime/reading_penalty.h>

namespace cxxime {

struct LayoutConfig {
    int min_width = 160;
    int max_width = 0;
    int max_height = 0;
    int margin_x = 12;
    int margin_y = 12;
    int spacing = 10;          // preedit to candidates gap
    int candidate_spacing = 8; // between candidate cells
    int row_spacing = 4;       // between candidate rows (vertical layout, expanded panel)
    int hilite_spacing = 4;    // inner gap: label↔text
    int hilite_padding_x = 4;  // highlight rect horizontal padding (InflateRect)
    int hilite_padding_y = 2;  // highlight rect vertical padding (InflateRect)
    int round_corner = 4;      // highlight rect corner radius
    int round_corner_ex = 4;   // window corner radius
    int border_width = 1;      // window border
    int label_font_point = 0;  // preedit font size, 0 = derive from font_point
    int preedit_confirmed_gap = 6;          // confirmed text to active input
    int preedit_boundary_gap = 1;           // spacing on either side of focused input
    // Issue #69: the narrowest cell of the expanded panel's grid; 0 = from the font. Skins:
    // candidate.layouts.horizontal.expanded.cell_min_width. The grid's row gap is row_spacing.
    int expanded_cell_min_width = 0;
};

// engine.input_style: the Chinese input style, Wubi (input_mode 1) or a pinyin style.
inline const char* input_style_name(int input_mode, PinyinStyle style) {
    return input_mode == 1                    ? "wubi"
           : style == PinyinStyle::kShuangpin ? "shuangpin"
                                              : "full";
}

struct SkinPackage;  // cxxime/skin_package.h

// A fuzzy pinyin preset the user saved (engine.fuzzy_presets, issue #77): a name and the
// FuzzyGroup bits.
struct FuzzyPreset {
    std::string name;
    uint16_t groups = 0;

    bool operator==(const FuzzyPreset& other) const {
        return name == other.name && groups == other.groups;
    }
};
inline constexpr size_t kMaxFuzzyPresets = 20;
inline constexpr size_t kMaxFuzzyPresetNameChars = 20;
// The name with spaces around it (U+3000 too) removed, or "" when that is empty or longer than
// kMaxFuzzyPresetNameChars characters.
std::string fuzzy_preset_name(const std::string& text);
// Adds a preset when the name is valid (fuzzy_preset_name) and not used yet, at least one pair
// is chosen and the list has room.
bool add_fuzzy_preset(std::vector<FuzzyPreset>& presets, const std::string& name, uint16_t groups);

struct Config {
    bool load(const std::string& path);
    bool load_user(const std::string& path);
    bool load_json(const std::string& json_text);
    bool load_user_json(const std::string& json_text);
    bool load_runtime_json(const std::string& json_text);
    bool load_themes(const std::string& path);  // load themes.json separately
    std::string to_user_json() const;
    std::string to_runtime_json() const;

    // engine
    // Candidates per page (settings: 3-10). Laya compares the first 2 * page_size candidates.
    int page_size = 7;
    // engine.input_style (full | wubi | shuangpin) is read into these two: Chinese
    // input 0=pinyin, 1=wubi, and the pinyin style. The style key cycles full pinyin,
    // Wubi and shuangpin. Older configs: engine.input_mode and engine.pinyin_initials.
    int input_mode = 0;
    PinyinStyle pinyin_style = PinyinStyle::kFull;
    // The base spelling table: full pinyin (a shuangpin id here is read as shuangpin_scheme).
    std::string pinyin_scheme = "full_pinyin";
    // engine.shuangpin_scheme: microsoft_shuangpin | xiaohe_shuangpin | ziranma_shuangpin |
    // sogou_shuangpin | abc_shuangpin | shoudao_shuangpin.
    std::string shuangpin_scheme = "xiaohe_shuangpin";
    bool wubi_auto_commit = true;  // Auto-commit the only candidate at four codes.
    // engine.auto_space (issue #28): in English mode, and for learning-mode translations, a word
    // of a language written with spaces (learning.space_languages; English words are "en")
    // committed with a number, the mouse or Enter gets a space after it. Committed with Space or
    // a punctuation mark it gets that mark either way.
    bool auto_space = true;
    // Issue #62: in Chinese input (user 2026-12-11, with "en" among the languages: mixed_spaced) an
    // English word gets one space between it and a Chinese character or another English word next
    // to it (我用 python 写代码; word_gap.h). Not a key of its own: the pinyin method's mixed_space
    // (methods.<language>.<method>.mixed_space), from engine.auto_space in a file without "methods".
    bool mixed_space = true;
    // engine.emoji_candidates: on the pinyin pages, symbols and emoji follow the words they stand for
    // (上 then ↑, 笑 then 😄; symbols.json "symbol_words" (#59, hand-written, first) and "emoji_words"):
    // no limit per word, at most page_size / 2 a page, the rest open the next page (later_pages.h).
    bool emoji_candidates = true;
    // engine.slash_symbols: / opens symbol input (Engine::symbol_input_enabled); off, / goes to the
    // program as the key itself, as under English punctuation.
    bool slash_symbols = true;
    bool wubi_commit_first_on_fifth_key = true;  // Commit the first choice before code 5.
    bool wubi_restart_on_fifth_after_miss = true;
    bool wubi_code_hint = false;  // Show the shortest remaining Wubi code in candidates.
    // engine.wubi_pinyin_lookup: Wubi 86's temporary pinyin (` then pinyin, issue #76). The package
    // file has it (true); a whole user file from before 1.9 (it has engine.wubi_auto_commit) does
    // not, and reads as false (load_input_methods), so ` keeps typing · there.
    bool wubi_pinyin_lookup = true;
    // Issue #76: the settings of the table method in use (Wubi 86's in the base configuration;
    // method_config puts another table's) and the table's own properties. The engine reads these;
    // the wubi_* fields above stay in step with Wubi 86's for the code that reads them.
    TableOptions table;
    TableTraits table_traits;
    bool wubi_sentence_input() const {
        return table.sentence_input && script == Language::kHans && table_traits.method == "wubi";
    }
    // tables.import_max_entries / tables.import_max_bad_ratio: an imported table with more entries,
    // or a larger share of lines that cannot be read, is refused (SHAPE_DESIGN §2).
    int tables_import_max_entries = 1000000;
    double tables_import_max_bad_ratio = 0.05;
    // tables.import_utf8_bad_ratio: a UTF-8 table file with a smaller share of broken lines is still
    // read as UTF-8 (those lines are bad lines), not as GB18030 / Big5.
    double tables_import_utf8_bad_ratio = 0.01;
    // tables.import_full_code_share: an imported table counts as an N-key table for its
    // auto-commit defaults when at least this share of its codes have N keys or fewer.
    double tables_import_full_code_share = 0.95;
    // tables.pinyin_lookup_candidates: how many candidates temporary pinyin lists for its pages
    // (whole-input words of the pinyin dictionary, each with its code in the table).
    int tables_pinyin_lookup_candidates = 100;
    // tables.auto_word_min_chars / tables.auto_word_max_chars: 造词 by typing (table_words.h) makes a
    // word of this many single characters committed one after another from a table.
    int tables_auto_word_min_chars = 2;
    int tables_auto_word_max_chars = 4;
    // lattice.*: the prices and limits of the candidate search (settings file only).
    LatticeConfig lattice;
    // engine.candidate_order, settings file only: "lattice", and anything else = the candidates of full pinyin,
    // shuangpin, zhuyin and jyutping come from that search (Engine::translate_lattice); "classic" = from the translators, as
    // every other method's.
    std::string candidate_order = default_candidate_order;
    // What a file without the key means. The tests run with both (test/support/testutil.cc).
    inline static std::string default_candidate_order = "lattice";
    bool candidate_learning = true;   // self-learning: picked candidates move up
    // User experience improvement program, two opt-in tiers (experience_log.h,
    // docs/privacy.md): privacy.experience_program logs versions, settings and health;
    // privacy.collect_input (needs the first) also logs usage statistics and the input itself.
    bool experience_program = false;
    bool collect_input = false;
    // update.notify: the settings program checks GitHub for a new version when it opens and
    // offers to install it (settings/update_page; the Update page can always check by hand).
    bool update_notify = true;
    // startup.autostart: zhiyi-server starts when the user signs in (the installer's Run entry
    // passes --autostart and the server exits at once when this is off); otherwise the input
    // method starts it the first time it is switched to.
    bool autostart = true;
    // Issue #78: the counts of the Profile page (profile_stats.h, docs/privacy.md). On by default;
    // off stops counting and keeps the file.
    struct ProfileConfig {
        bool enabled = true;
        int keep_days = 400;      // days kept in profile_stats.json
        int flush_seconds = 60;   // written at most this often while something changed
        // The models' time per call is counted in buckets: < 2 ms, < 5 ms, ..., >= 500 ms.
        std::vector<int> latency_bounds_ms = {2, 5, 10, 20, 50, 100, 200, 500};
    };
    ProfileConfig profile;
    // playground.mcp: an AI app may see and change settings through zhiyi-mcp (settings/mcp_methods.h).
    struct McpConfig {
        bool enable = false;
        std::map<std::string, bool> methods;  // by name; one not written is off
        int history_count = 200;       // changes kept in ai_changes.json
        int history_shown = 5;         // changes the Settings page shows first
        int changes_per_reply = 20;    // changes in one answer
        int settings_per_reply = 60;   // settings in one answer
        int changes_per_call = 20;     // settings changed by one call
        int calls_per_minute = 120;    // all apps together, changes included
        int writes_per_minute = 60;
        int name_max_chars = 40;       // an app's name, cut to this

        bool method_on(const std::string& name) const {
            const auto found = methods.find(name);
            return enable && found != methods.end() && found->second;
        }
    };
    McpConfig mcp;
    // playground.uni: 高级模型 (uni_model.h), a downloaded model of 0.5B or 1.7B.
    struct UniConfig {
        bool enable = false;
        std::string model = "0.5b";    // or "1.7b", for all functions; also while it is not downloaded
        bool large_model() const { return model == "1.7b"; }
        std::string device;            // "" = none chosen yet, "cpu", or a card key (gpu_adapters.h)
        int cpu_threads = 4;
        int idle_seconds = 300;        // unloaded after this long without a request
        int min_gpu_memory_mb = 1500;  // cards offered
        struct Large {                 // the 1.7B's own
            int context_tokens = 6144;     // llama-server's -c, less than the 0.5B gets: it is what costs memory; 0: as the 0.5B
            int min_gpu_memory_mb = 3500;
        };
        Large large;
        // A word of an imported list that the dictionary uses this often (我的) is any word, not one of the user's own
        // (listed_words.h).
        int common_word = 5000;
        struct Correct {                     // 改错 (text_correction.h, server/src/correction_service.h)
            bool enable = false;
            int max_chars = 1000;            // the longest selection, UTF-16 units; the message holds no more
            int sentence_chars = 256;        // read before the caret when nothing is selected
            int before_chars = 128;          // of the text before a piece, for 改错 (not 整理) to look at only; 0: none
            int after_chars = 64;            // of the text behind it, for both, when the piece ends a sentence
            int piece_chars = 128;           // given to the model at once; without Chinese twice as many
            int tidy_shorter = 2;            // 整理 is used when it makes the piece this much shorter
            int max_change_chars = 4;        // a longer change of 改错 is taken back
            double max_changed_ratio = 0.3;  // more of the piece than this: all of them
            int piece_timeout_ms = 10000;
            int message_ms = 2000;           // how long "nothing to change" and the like stay
            int slow_ms = 1000;              // a slower computer: Settings advises against it
            double note_min_score = 8.0;     // 记忆: a note under it does not fit the piece
            int user_words = 5;              // the user's own words that read as a part of the piece, given to it; 0: none
        };
        Correct correct;

        // The functions of 高级模型 served by the user's own model, a plugin (PluginsConfig::convert ...).
        struct OwnModel {
            int timeout_ms = 30000;          // one question, 1000-45000
            // Of the text before the caret, one of kContextSteps (context_budget.h); 改错's does not change.
            int rank_chars = 256;
            int next_chars = 512;
            int convert_chars = 512;
        };
        OwnModel own_model;

        // playground.uni.memory: 记忆 (memory_finder.h) and 自动记忆 (memory_rules.h). Only `enable` and `model_access`
        // are in Settings.
        struct Memory {
            bool enable = false;
            std::string model_access = "read";  // 自动记忆, what the model may do with the notes: "read", "add", "edit" (add,
                                                // change and delete)
            int notes_per_prompt = 10;   // given to the model, the global ones included
            int found_per_prompt = 8;    // and of these the found ones
            int prompt_chars = 2000;     // and their characters together
            double min_score = 5.0;      // a note under it does not fit what is typed
            double k1 = 1.2;             // BM25, as measured
            double b = 0.75;
            int min_count = 1000;
            int max_notes = 1000;
            int note_chars = 256;        // one note
            int max_global = 5;
            int global_chars = 1000;     // the global ones together
            int change_count = 50;       // changes of 自动记忆 listed
            int auto_shown = 8;          // notes the model sees with the text
            int auto_idle_seconds = 30;  // without a key, before it is asked
            int auto_min_chars = 10;     // of the text typed
            int auto_max_chars = 512;
            int auto_max_tokens = 256;
            int auto_timeout_ms = 20000;
            double sure_add = -1.0;      // the lowest ln probability of a token of the edit
            double sure_change = -0.7;
            double sure_delete = -0.2;

            bool model_may_add() const { return model_access == "add" || model_may_edit(); }
            bool model_may_edit() const { return model_access == "edit"; }
        };
        Memory memory;
        struct Choice {                // 高级选词; works while laya.rank is on
            bool enable = false;
            double weight = 0.55;      // its share against the built-in model
            double other_weight = 0.5; // the same where one of the two is a plugin, or for a LoRA before 1.9.5
            int context_chars = 256;   // before the caret; what the LoRA was trained with
            int after_chars = 16;      // after it
            int user_words = 5;        // the user's own words among the candidates, given to it; 0: none
            int timeout_ms = 2000;     // one question, loading included; 高级联想's too
            int slow_ms = 400;         // the speed line slower than this: the page advises against it
        };
        struct Predict {               // 高级联想; works while laya.next_words is on
            bool enable = false;
            double weight = 0.5;
            int context_chars = 512;
            int after_chars = 16;      // after the caret. Measured: 64 are a little worse, 128 no better than none
            int pool = 30;             // words the built-in model proposes; the n-gram's are laya.next_ngram_pool
            int note_words = 40;       // at most so many words of the notes in the prompt (记忆) join them
            int note_text_chars = 64;  // notes are looked for with so much of the text before the caret
            double note_min_score = 5.0;  // a note under it does not fit that text
            int user_words = 3;        // the user's own words the text before the caret begins, given to it
            int wait_ms = 200;         // from the commit; later: the present model's page
        };
        Choice choice;
        Predict predict;
    };
    UniConfig uni;
    // playground.uni.mixed: the numbers of 混输 (mixed_input.h). Not in Settings; 混输 is switched on by
    // "mixed" in languages.cycle, its settings are methods.mixed (input_methods.h).
    struct MixedConfig {
        int max_keys = 256;             // the longest line, in bytes typed
        int before_chars = 512;         // text around the caret given to the model
        int after_chars = 128;
        int user_words = 10;            // the user's own words given to it (Dict::is_own_word); 10 words in all
        int dictionary_words = 5;       // then long words of the built-in dictionary (told_words.h)
        int note_chars = 300;           // 记忆: characters of the found notes together; more make Tab slower
        int timeout_ms = 3000;          // its time for one Tab, all requests together
        int note_ms = 2000;             // of it with found notes, when there is a long text before the caret; then once
                                        // more without them
        int note_text_chars = 128;      // so long
        int late_ms = 60000;            // how long its sentence may still replace the engine's (it was loading)
        double unsure = 0.70;           // a word group below this probability is marked
        double unsure_no_context = 0.60;  // the same without text before the caret
        int max_marks = 3;              // marks a sentence, the least sure first
        double english_bias = -1.0;     // log10 added to the English reading of a chunk
        double unknown_english = -3.0;  // log10 P of a word not in the list: this + unknown_english_letter x letters
        double unknown_english_letter = -1.2;
        double tie_band = 1.0;          // 双拼: chunks this close are tried both ways by the model ...
        int tie_max = 3;                // ... at most this many,
        int tie_ms = 500;               // ... in this time together
        double fuzzy_cost = 2.0;        // 模糊音: ln, what each changed syllable takes off a reading (mixed_fuzzy.h)
        int changed_ms = 1200;          // how long a word the model changed stays marked
    };
    MixedConfig mixed;
    // Learning mode (docs/learning-mode.md): the language of the translations shown after
    // Chinese and English candidates; empty: none. A language pack must be installed.
    std::string chinese_gloss_target;  // en ja ko fr de es ru
    std::string english_gloss_target;  // zh ja ko fr de es ru
    // learning.space_languages: languages written with spaces between words; their words and
    // translations get the space of engine.auto_space after them.
    std::vector<std::string> translation_space_languages = {"en", "ko", "fr", "de", "es", "ru"};
    // engine.auto_space for English words: on, and "en" among learning.space_languages.
    bool english_spaced() const;
    // mixed_space for English words in Chinese input: on, and "en" among learning.space_languages.
    bool mixed_spaced() const;
    // learning.digits_type_translation: 1..9 type the translation and Ctrl+1..9 the candidate
    // itself (Ctrl+1..9 type the translation by default).
    bool digits_type_translation = false;
    // Offline translation (docs/learning-mode.md): candidates the language pack has no
    // translation for are translated by a downloaded model (Hy-MT2) on a graphics card.
    bool mt_enable = false;        // learning.translator
    // learning.translator_only (issue #125): with a translator on, it translates every candidate and the
    // language pack serves only where the translator cannot be asked or has no answer.
    bool mt_only = false;
    std::string mt_device;         // learning.translator_device: a card key (gpu_adapters.h)
    int mt_idle_seconds = 60;      // learning.translator_idle_seconds: unloaded after this
    int mt_min_gpu_memory_mb = 1000;  // learning.translator_min_gpu_memory_mb: cards offered
    // The parts of speech shown before a model translation (a model with a part-of-speech head):
    // those at least this likely (learning.translator_pos_min_probability, 0-1), at most this
    // many (learning.translator_pos_max_labels, 0-5; 0 shows none).
    double mt_pos_min_probability = 0.4;
    int mt_pos_max_labels = 3;
    // Voice input (docs/voice-input.md): the server records while the voice key is on and turns
    // the speech into text with the downloaded model (voice_recognizer.h, voice_files.h).
    bool voice_enable = false;            // voice.enable
    // voice.model: "sensevoice" (SenseVoice-Small) or "qwen3-asr" (Qwen3-ASR-0.6B, the text shown
    // while speaking, CPU only); voice_files.h.
    std::string voice_model = "sensevoice";
    std::string voice_device;             // voice.device: "" the CPU, else a card key (gpu_adapters.h)
    std::string voice_language = "auto";  // voice.language: auto, zh, en or yue
    bool voice_itn = true;                // voice.itn: numbers and dates as digits ("3点")
    // voice.text_in_box (issue #117): the text while speaking is shown in the input box, not on the voice bar.
    bool voice_text_in_box = false;
    int voice_max_seconds = 120;          // voice.max_seconds: recording stops by itself after this
    // voice.key_mode: "tap" (press to start, press again to stop) or "hold" (speak while the key
    // is held, docs/key-gestures.md).
    std::string voice_key_mode = "tap";
    // voice.auto_stop_ms: with "tap", recording ends by itself after this long without speech
    // (at least 5 s before any speech) and the text goes in at once; 0 never, else 500-10000.
    int voice_auto_stop_ms = 2000;
    int voice_message_ms = 2200;          // voice.message_ms: how long "No speech detected" and the like stay on the bar
    int voice_min_gpu_memory_mb = 1000;   // voice.min_gpu_memory_mb: cards offered
    // Issue #118 (own_voice.h): voice.own_voice, only the voice of the user's sample is recognized; it needs the
    // downloaded speaker model and the sample. The user speaks where the model's probability is above
    // voice.own_voice_threshold (0.05-0.95); that much is kept before and after (own_voice_margin_ms, 0-1000), faded
    // over own_voice_fade_ms (0-100), with at least own_voice_lead_ms (0-1000) of sound before the first word.
    bool voice_own_voice = false;
    double voice_own_voice_threshold = 0.5;
    int voice_own_voice_margin_ms = 100;
    int voice_own_voice_fade_ms = 20;
    int voice_own_voice_lead_ms = 300;
    // The sample recorded in Settings: at most own_voice_sample_max_seconds (5-30), and at least
    // own_voice_sample_min_ms (1000-10000) of speech in it.
    int voice_own_voice_sample_max_seconds = 15;
    int voice_own_voice_sample_min_ms = 4000;
    // A "learning" section was read. User configs written before it hold style.layout
    // "horizontal" without the user having chosen it (there was no setting), so load_user keeps
    // the default (vertical) for them.
    bool learning_section_loaded = false;
    // Issue #62: the languages and each input method's own settings ("languages", "methods";
    // input_methods.h). The flat fields here (fuzzy_pinyin, advanced.aux_code*, english.mixed_in_*,
    // mixed_space, shuangpin_scheme, the wubi_* options, english.correction, auto_space) are
    // Simplified full pinyin's (Simplified shuangpin's scheme, Wubi's, English words') settings;
    // method_config puts another method's on them.
    InputMethodsConfig input_methods;
    // The Chinese script of a configuration from method_config (the base configuration: kHans).
    Language script = Language::kHans;
    // The method id of a configuration from method_config ("full" for the base configuration).
    std::string method = "full";
    // PR #88: what Shift+letter does with nothing typed (PinyinMethodSettings::shift_letter of the
    // pinyin method in use; "english" for table methods, as before 1.9). Not a key of its own.
    std::string shift_letter = "english";
    // Issue #96: what Tab does (PinyinMethodSettings::tab_key of the pinyin method in use; "cycle" for
    // zhuyin and table methods). Not a key of its own.
    std::string tab_key = "cycle";
    // Tunables of zhuyin and jyutping (data/default.json "zhuyin" / "jyutping"; not in Settings).
    // zhuyin.tone_relax: tones that leave no candidate are ignored. A candidate whose characters do not
    // take the first tone a Space typed (tones optional): zhuyin.space_tone_demote places down in the
    // engine's order, zhuyin.space_tone_penalty off its score in the model's word choice (0: not at
    // all). jyutping.lazy_penalty: score
    // taken off a reading matched through a lazy pair; jyutping.colloquial_boost: score added to a
    // colloquial Cantonese word with 粵語口語優先 on.
    bool zhuyin_tone_relax = true;
    int zhuyin_space_tone_demote = 3;
    double zhuyin_space_tone_penalty = 2.0;
    // zhuyin.pick_max_syllables: the longest word Down lists at the caret (Z5); zhuyin.pick_char_limit:
    // how many characters it lists for one syllable (逐字式 pages its own list).
    int zhuyin_pick_max_syllables = 4;
    int zhuyin_pick_char_limit = 60;
    double jyutping_lazy_penalty = 1.5;
    double jyutping_colloquial_boost = 0.8;
    // zh_hant.extension_extra_chars (data/default.json; not in Settings): Traditional's pinyin methods
    // (full, shuangpin, zhuyin, jyutping) list a word longer than the syllables typed only when it goes
    // on by at most this many characters (頭髮上 for "toufa", not 頭髮花白; 我哋 for "ngodei", not
    // 我哋食咩好). -1: no limit (Simplified's lists have none).
    int hant_extension_extra_chars = 1;
    // Fuzzy pinyin: master switch and the enabled pairs (FuzzyGroup bits, spellings_index.h).
    bool fuzzy_pinyin = false;
    uint16_t fuzzy_groups = 0;
    // engine.fuzzy_presets: the user's saved presets, listed after the regions in Settings.
    std::vector<FuzzyPreset> fuzzy_presets;
    // engine.typo_composer_weight: issue #64 step 2's gate (pinyin_typo.h). Input that reads as
    // typed is corrected only when the dictionary composer reads the changed keys' window better
    // than the same keys as typed by more than this (ln). Larger = fewer corrections; 0-100
    // (100: in practice none). No control in the settings program (maintainer 2026-12-11: 18).
    double typo_composer_weight = kTypoComposerWeight;
    // How many whole-input sentences the composer wrote lead the first page of pinyin (issue #80,
    // #89; Engine move_extra_sentences_back); the others go after the parts of the input. No control
    // in the settings program.
    // engine.shown_sentences: at most this many when the last syllable is typed in full and the
    // input is shorter than long_input_syllables (and at most kSentencesPerReading of one reading); 1-12.
    int shown_sentences = 5;
    // engine.unfinished_sentence_gap: the last syllable not typed in full (the last letters only
    // begin one or two, "womenquchifanb", "...zaitl"), or a long input (long_input_syllables): one sentence, and a second only when its
    // composer score (ln) is at most this much below the first's (as librime's
    // sentence_cutoff_threshold); 0 = never a second; the others open the second page. 0-20.
    double unfinished_sentence_gap = 1.5;
    // engine.long_input_syllables: an input typed in full of at least this many syllables (the fewest
    // any reading has; "womenquchifan" 5) gets the same one or two sentences (owner 2026-12-19, #89);
    // a shorter one keeps engine.shown_sentences. 0 = off; 0-30. Not for Wubi or English.
    int long_input_syllables = 4;
    // engine.unfinished_prefix_sentence: in that state, the sentence of the syllables typed in full
    // right after the whole-input sentences: the first one's characters for them (我们去吃饭 of
    // 我们去吃饭吧 for "womenquchifanb").
    bool unfinished_prefix_sentence = true;
    // Issue #119, the user's own long word at the 2nd place before it is typed to the end (Engine::own_word_request):
    // one of My words, or one the user has committed several times. No control in the settings program.
    // engine.own_word_min_chars: characters of the word at least; 2-30.
    int own_word_min_chars = 5;
    // engine.own_word_min_syllables: syllables typed at least, an initial alone being one; 0 = off, 0-30.
    int own_word_min_syllables = 4;
    // engine.own_word_min_uses: commits of a word that is not in My words; 2-100. Three: a word committed twice is
    // never forgotten (candidate_preference.h), so 2 would let in any sentence ever typed twice.
    int own_word_min_uses = 3;

    // Older versions' "initial_state" (width and punctuation a new session started with). The
    // server now saves the current state in input_state.json and reads these only when that file
    // does not exist yet; they are no longer written.
    bool initial_full_shape = false;
    bool initial_chinese_punct = true;
    bool legacy_initial_state = false;  // "initial_state" was read (the server removes it)

    // style
    std::string font_name = "Microsoft YaHei UI";
    int font_size = 14;
    std::string layout = "vertical";  // vertical | horizontal (translations under the candidates)
    // Issue #69: in the horizontal layout Down opens the expanded candidate panel (rows of the
    // later pages under the page). Off, and in the vertical layout: Down is the next candidate.
    // style.expand_on_down.
    bool expand_on_down = true;
    std::string render_backend = "d2d";  // gdi | d2d
    // What is typed is shown in the document, underlined (pinyin with syllable boundaries,
    // the English word being typed). Always on, not a setting: the popup-only mode left a
    // placeholder character in the document.
    bool inline_preedit = true;
    std::string preedit_type = "composition";
    // Issue #61: in Chinese mode the candidate window also shows what is typed (the pinyin with
    // the syllable marks the engine puts in, as in the document) on a line above the candidates.
    // Off = the line only where it was before (no candidates, the "preview" style, hosts that
    // draw no composition). The text in the document is the same either way. style.pinyin_in_candidates.
    bool pinyin_in_candidates = false;
    // Issue #128: after the user switches the language, the one switched to is shown by the text caret for
    // language_notice_ms. style.language_notice, style.language_notice_ms.
    bool language_notice = false;
    int language_notice_ms = 800;
    // Issue #131: how often a popup that moves is drawn, and how often a program that draws the popups itself asks for
    // one that waits for something. style.popup_frame_ms, style.popup_refresh_ms.
    int popup_frame_ms = 33;
    int popup_refresh_ms = 1000;

    // theme
    std::string theme = "moon_light";  // "moon_light" (light) or "moon_dark" (dark)
    // User 2026-12-09: the candidate window follows Windows' app mode (AppsUseLightTheme) between
    // moon_light and moon_dark, live; `theme` keeps the fixed choice for when this is off and for
    // everything else that reads it. Ignored while a skin is applied (a skin is one look). In the
    // file: "theme_follow_system": true (also read from "theme": "system", which keeps `theme`).
    bool theme_follow_system = false;
    // How the glass candidate window gets its backdrop (docs/candidate-window.md): "auto",
    // "system", "accent" or "opaque", optionally ":<tint percent>". An internal switch for trying
    // the methods on a real desktop, not in Settings; written only when not "auto".
    std::string candidate_backdrop = "auto";
    // A user skin (docs/skins.md): the folder name under <user data>\skins or <install>\data\skins;
    // empty = none. `theme` still chooses the light or dark look.
    std::string skin;
    // While the box follows Windows' app mode (theme_follow_system) and `skin` is empty: the skin
    // for the light mode and the one for the dark mode; empty = the built-in look of that mode.
    // The server applies the one of the current mode, again when the mode changes (skin_loader.h).
    std::string skin_light;
    std::string skin_dark;
    // The loaded skin, set by the server from `skin` (never serialized). The TSF modules get the
    // skin's colors and geometry through the runtime config; the package only in a program whose
    // candidate window they draw, by asking the server for `skin_version` (local_skin.h).
    std::shared_ptr<const SkinPackage> skin_package;
    // Names the files of that package; empty: there is none to ask for. Runtime configuration only.
    std::string skin_version;
    // style.local_skin_max_kb: the largest skin, all its files together, given to such programs, each
    // of which keeps a copy. A larger one shows there with its colors only; 0: every one does.
    int local_skin_max_kb = 8192;
    // style.local_skin_retries: how often such a program asks again for a skin a busy server did not give, after 1 s, 2 s,
    // 4 s and so on.
    int local_skin_retries = 8;
    // A skin was applied to this configuration. Carried by the runtime configuration only, so
    // that the TSF modules shape the box's corners as the server does.
    bool skin_applied = false;
    // The applied skin asked for the glass backdrop ("glass": true in skin.json). Runtime
    // configuration only, like skin_applied.
    bool skin_glass = false;
    // With a skin applied: this configuration without it, for what the skin does not style
    // (the voice input overlay). Empty otherwise.
    std::shared_ptr<const Config> unskinned_config;

    // User model plugins (docs/model-plugins.md, off by default): programs under
    // <user data>\plugins that the server runs. Each needs the user's consent, kept on this
    // machine only (not here, so a backup never carries it).
    struct PluginsConfig {
        bool enable = false;
        // Each scenario is served by the built-in model (empty id) or by the plugin (an id, with enable on),
        // never both: a chosen plugin replaces the model for it (model_provider.h).
        std::string next;  // plugin id for next words (联想); empty = the built-in model
        std::string rank;  // plugin id for word choice (选词); empty = the built-in model
        std::string compose;  // plugin id for sentence composition (组句); empty = built-in
        // F3: the learning-mode translations (翻译) and speech recognition (语音); empty = the built-in
        // translator / recognizer.
        std::string translate;
        std::string voice;
        // 高级模型's functions (own_model, model_provider.h): 混输, 改错, 自动记忆, 高级选词, 高级联想; empty = the
        // downloaded model (uni_model.h).
        std::string convert;
        std::string correct;
        std::string remember;
        std::string advanced_rank;
        std::string advanced_next;
        // 2026-12-10 (dev/settings_models_pages/DESIGN.md 4.1): the plugin chosen for translation / voice while
        // that feature is switched off. Only Settings reads and writes these; the engine and the plugin host
        // never look at them, so a paused plugin gets nothing. At most one of translate / translate_paused
        // (voice / voice_paused) is set.
        std::string translate_paused;
        std::string voice_paused;
        // The user's plugins may also be used in private boxes and those not known to be none (plugins_allowed). Only
        // the user switches it, on the General page.
        bool in_private_boxes = false;
        // F4: no context number here: each role has its own (context.*, role_chars). "plugins.context_chars"
        // in the file is read into legacy_context (a migration input) and written as the downgrade mirror
        // (min(rank, compose, next), at most 256).
        int generation = 0;      // raised by "reload plugins": the server restarts them
    };
    PluginsConfig plugins;
    // F4 (docs/settings-guide.md, dev/skin_model_plugin_design/v4/F4_context_per_role_design.md): how many
    // characters (code points) before the caret a plugin gets at most for each role: one of kContextSteps, 0 = none.
    // The built-in models always get the defaults here. The "context" section; read through role_chars
    // (context_budget.h).
    struct ContextConfig {
        int rank = 128;      // 选词 (also English word completion)
        int compose = 128;   // 组句
        int next = 256;      // 联想
        int translate = 32;  // 翻译 (learning-mode translations)
    };
    ContextConfig context;
    // The keys before F4, as read from the files (merged layer by layer): only the migration's inputs
    // for a file without a "context" section (config.cc), never used otherwise.
    struct LegacyContextKeys {
        int plugin_chars = 32;      // plugins.context_chars (0-256)
        int laya_chars = 128;       // laya.context_chars (0-1024)
        int translator_chars = 32;  // learning.translator_context_chars (0-256)
    };
    LegacyContextKeys legacy_context;
    // A layer had a "context" object: a later layer without one keeps the numbers (no new migration).
    bool context_section_loaded = false;
    // Settings UI language: "auto" (follow Windows) or a data/ui.<code>.json code.
    std::string ui_language = "auto";
    // The Settings window's own light / dark look: "system", "light", "dark", or empty = not chosen
    // yet, which Settings reads as "system" (user 2026-12-09; settings/settings_theme.h). The input
    // box has its own: skin + `theme`.
    std::string settings_theme;

    // layout (spacing and sizing)
    LayoutConfig layout_config;

    // ascii_composer
    std::unordered_map<std::string, std::string> ascii_switch_key;

    // shortcuts
    KeyboardShortcut activate_ime_shortcut;
    // Switches English mode between word completion and letter-by-letter input.
    KeyboardShortcut english_style_shortcut = {kKeyModifierControl, 0x20 /* VK_SPACE */};
    // Chinese/English switch by a key combination (shortcuts.ascii_toggle, e.g. Ctrl+Shift+E),
    // instead of or next to tapping a modifier alone (ascii_composer.switch_key).
    KeyboardShortcut ascii_toggle_shortcut;
    // Chinese/English punctuation (shortcuts.punct_toggle) and full/half width
    // (shortcuts.shape_toggle). None by default since 1.9.5; a user file without the two keys is an
    // earlier user's and has the old ones (load_user, load_user_json).
    KeyboardShortcut punct_toggle_shortcut;
    KeyboardShortcut shape_toggle_shortcut;
    // Voice input (shortcuts.voice_input, or a tapped Shift / Ctrl bound to "toggle_voice" in
    // ascii_composer.switch_key): starts recording, and stops it. None by default.
    KeyboardShortcut voice_input_shortcut;
    // 改错 (shortcuts.correct), a combination only. Not one of switch_keys_valid's: this one gives way to them.
    KeyboardShortcut correct_shortcut = {kKeyModifierControl | kKeyModifierAlt, 'G'};
    // Keep the requested key even if an older binding takes precedence (Settings reports the conflict).
    KeyboardShortcut mixed_shortcut = {kKeyModifierControl | kKeyModifierAlt, 'M'};
    // Candidate paging besides PageUp/PageDown, pressed alone while candidates are shown:
    // shortcuts.page_up is "-", "," or "[", shortcuts.page_down "=", "." or "]". - and = by
    // default (issue #57, as before 1.4.3); 0 ("" in the file, and anything else found there) is
    // none. A user file that says "" keeps none (no migration).
    char page_up_key = '-';
    char page_down_key = '=';
    // shortcuts.select_second_third (issue #98): the keys that pick the second and the third candidate as 2
    // and 3 do, "semicolon_quote" (; and '), "shift" or "ctrl" (left and right, tapped); "" is none, and so
    // is anything else found there.
    std::string select_second_third;
    // shortcuts.hold_ms: how long a shortcut is held before it is a long press (the voice key:
    // speak while holding it), 100-2000 ms (docs/key-gestures.md).
    int shortcut_hold_ms = 400;


    // Users control only trace_mode; rotation and thresholds remain package settings.
    DiagnosticsConfig diagnostics;

    // Laya context reranking of the first pinyin page (server side, ONNX model on the CPU; since
    // 1.6.5 the CPU only: laya.device and laya.min_gpu_memory_mb are gone, the installer ships
    // only the one graph below).
    struct LayaConfig {
        // Issue #95: three independent switches (Settings > General), each for the built-in model and the
        // plugin chosen for its scenario (model_provider.h): rank = pick words by the context (the star, the
        // model's order; off: the table / dictionary / learned order), compose = the model's sentences for long
        // input (off: the dictionary composer's alone), next_words (below) = next words after a commit. The
        // model is loaded only when one of them needs it (laya_needs). Before 1.9.1 one switch laya.enable
        // held rank and compose (and next_words with them); a config with it and without these keys is
        // migrated on load (config.cc).
        bool rank = true;
        bool compose = true;
        // Issue #95: where the word the model (or the rank plugin) picks by the context goes, the star:
        // 1 = first (as always); 2 = second when it is not the engine's own first word, which then stays
        // first (Space still commits it); a pick that is the engine's first stays first. Words only, not
        // sentences or next words (place_word_pick, laya_rerank.h). Other values read as 1.
        int promote_position = 1;
        std::string model_dir = "laya";        // relative to the server executable's directory
        std::string onnx = "laya.int8g.onnx";
        int min_candidates = 2;   // fewer comparable candidates: keep the translator's order
        // Pinyin: when a compared candidate spells the input exactly (every syllable in full, a
        // fuzzy reading only with fuzzy pinyin on), only such a candidate goes first; completions
        // (想 for "xian") and initials (了哦 for "lo") keep their places (issue #34). Off by
        // default: typists who stop inside the last syllable (jinti for 今天) lose the model's
        // pick (bench eng_test, last syllable cut short: 67.2 -> 50.4%; full pinyin 86.7 -> 87.2).
        bool exact_pinyin_first = false;
        // The softer rule while that is off: when a compared candidate spells the input exactly, one that
        // does not (国家 for "guoji") loses this much of its ln score, so it goes first only when the
        // context clearly asks for it. Not a learned word. 0: no difference. Not in Settings. 3 against 0
        // (2026-12-21, neutral v3 / v4 rows): typed in full +10 of 2600 right, last syllable cut short -12 of
        // 2600; the strict rule costs the latter 192 of 1200.
        double unfinished_penalty = 3.0;
        // Simplified's code tables: among the words with exactly the code typed, the model's pick must beat the
        // table's first by this much (natural log) to go before it. 1,149 right codes of Wubi 86: 38 rows better and
        // 27 worse without it, 31 and 4 with 3.0 (rqyy stays 的, not 换句话说). The built-in model's own score only: beside
        // 高级选词 it is taken off before the two are averaged, and a rank plugin's scores have no fixed unit.
        double table_margin = 3.0;
        // Leading candidates the model looks at (those covering the whole input are compared);
        // 0 = 2 * page_size. See Config::laya_candidate_count.
        int max_candidates = 0;
        // The model is trained on shuffled candidates (no position preference); the engine's
        // order is added back as a prior: score = log P(model) + weight * log P(right word at
        // this rank), the rank distribution measured on the training data.
        double rank_prior_weight = 0.0;
        double english_rank_prior_weight = 0.2;
        // Long input that no dictionary word covers (the first compared candidate is a sentence
        // the engine composed, at least sentence_min_chars characters): the model, trained to
        // guess a word, alone picks worse sentences than the composer, so its log P is mixed with
        // sentence_score_weight * the composer's ln score (Candidate::composed_score).
        double sentence_score_weight = 1.0;
        int sentence_min_chars = 4;
        // Trailing characters before the caret fed to the model's word choice: always the default of
        // ContextConfig::rank (normalize_context); the file's laya.context_chars is only a migration input
        // (legacy_context).
        int context_chars = 128;
        // The same for its composition; not in the file.
        int compose_context_chars = 128;
        // Where the input box cannot be read, the text typed before is the context; it is
        // forgotten after this many seconds without typing (0 = kept).
        int context_memory_seconds = 60;
        int threads = 4;          // ONNX Runtime intra-op threads
        // Keep a copy of the model with its weights packed for this CPU in the local app data
        // cache (built on first start, ~340 MB on disk). ONNX Runtime maps that file instead of
        // packing the weights onto the heap at every start: ~200 MB less private memory.
        bool cache = true;
        // On the CPU, the model's one graph with a KV cache when it is in model_dir
        // (laya.one.fused.int8g.onnx or laya.one.int8g.onnx, engine/src/laya/reranker.h): the
        // context is computed once and each key runs only the typed input and the candidates
        // (ML-Flash-1103, a page with 100 characters of context, 4 threads: 4.7 -> 3.4 ms). Off, the
        // whole graph (onnx) reads the context again on every key - when it is there (installs
        // have only the one graph, which then runs anyway).
        bool context_cache = true;
        // Next words (联想, docs/next-words.md): after a word is committed, the words most likely to
        // follow, as a page of candidates (digits pick one, Ctrl+digit types its translation in
        // learning mode, the page goes on after each pick). The model's next-word decoder (a one
        // graph with is_step, laya/next_words.h): at most page_size words, beam next_beam; in
        // Chinese mode with the word n-gram's next_ngram_pool next words mixed in (ln P_decoder +
        // next_ngram_weight * ln P_ngram; dev/flashnext_ime: pool 10, weight 0.75 on the dev rows);
        // a word the decoder gives less than next_min_probability is not shown (the n-gram's own
        // words stay), so the page may be shorter. Only a model with the decoder.
        bool next_words = true;
        // 0.001 since 2026-12-08 (any-mode scores; dev/next_any_ime: the page as full as the word-mode 1% left it).
        double next_min_probability = 0.001;
        // User 2026-12-08 (calibration on the dev rows): the cut-off is min(next_min_probability, r x the best
        // decoder probability of the list), r = next_relative_probability: a flat list (after 我 the best word is
        // about 2%) keeps a full page, a steep one the absolute cut. 0..1 (out of range: the default); 0 = the
        // absolute cut alone. The n-gram's own words still stay; nothing fills a cut page.
        double next_relative_probability = 0.05;
        double next_ngram_weight = 0.75;
        int next_ngram_pool = 10;
        // Punctuation marks on a next-words page (user 2026-12-12; config file only, no control): at most this many
        // on every page, and never more than half of it (a page of 1 has none). The marks are the model's own (a
        // model that writes them, zhen-feather-1212), ranked with the words, full-width with Chinese punctuation and
        // half-width otherwise (laya/next_words.h place_marks, MarkStyle). 0 = no marks; 0..10 (out of range: the
        // default).
        int next_marks_per_page = 1;
        int next_beam = 12;  // 1..32 (out of range: 12)
        // Chinese 联想 lengths in characters (config file only, no control; 2026-12-08): min 1 = one list in the
        // decoder's any mode, single characters, words and longer pieces ranked together by one probability; min 2+
        // = words in its word mode (dec_word). max: a hypothesis longer than that is not extended (also caps the
        // beam's cost). Out of range (min 1..max, max 1..8): the default. English is not cut.
        int next_min_chars = 1;
        int next_max_chars = 4;
        // English word mode (see EnglishConfig): completions are reranked too.
        bool english = true;
        // English needs more characters for the same context: english_chars of the same default; not in the file.
        int english_context_chars = 192;
        double english_freq_weight = 0.0;  // weight of log P_freq next to log P_laya
        // Spelling corrections: log10 P penalty per unit of typing cost (1 = a wrong letter
        // costs a factor of 10), so the model does not prefer a correction over a completion
        // of what was typed without a reason.
        double english_correction_weight = 1.0;
        // Long pinyin (the unified model's continuation head, bench unified_common.py): from
        // continuation_min_syllables syllables on, the model reads the typed syllables and
        // scores every character of every dictionary word in the composer's lattice, so the
        // composed sentences are the model's (bench eval_p2c_decode.py: 59.7% of 4-16 character
        // phrases typed in full right, the plain composer 45.9%). Off, or with a model without
        // that head, the composer scores words by frequency alone.
        bool continuation = true;
        double continuation_weight = 0.5;  // the composer's word score next to the model's ln P
        int continuation_min_syllables = 4;
        // A decoder model (unified_vocab.json names its decoder graph, bench unified_dec.py):
        // the sentence is written a character at a time, each given the characters before it,
        // in a beam of decoder_beam paths over the dictionary's words (pinyin_composer.h
        // sequential_compose); decoder_weight is the composer's word score next to the model's
        // ln P there (continuation_weight's part).
        int decoder_beam = 16;
        double decoder_weight = 0.3;
        // A decoder model with its KV cache graphs (decoder_memory / decoder_step in
        // unified_vocab.json): each character is computed from what the earlier ones kept
        // instead of reading all of them again. Off: the whole decoder every character.
        bool decoder_cache = true;
        // Typed segmentations (xian / xi'an) the model reads per key: one model call each; the
        // readings of an abbreviation ("g" as guo, gong, ge...) share a call.
        int continuation_paths = 4;
        // The model starts on a composition only after the typing has paused this long (the
        // server's background worker; CPU and graphics card alike): keys in quick succession
        // make no work that the next key throws away.
        int continuation_delay_ms = 100;
        // The model's sentences then also go through the word choice (as sentences did before):
        // off, the lattice order stands and its first sentence is recommended. On since the
        // Long-L18 choice head (bench long_ngram.py / eval_long_e2e.py, long_test typed in full
        // 61.8 -> 68.7%, partial 30.6 -> 35.4, mixed 16.5 -> 20.4).
        bool continuation_rerank = true;
        // A word trigram model next to the word choice (engine/src/laya/ngram.h): each whole-input
        // candidate's score gains ngram_weight * ln P(candidate | the text before it). Relative to
        // the server executable's directory; "" or a missing file turns it off. The shipped model
        // (bench ngram_prune.py: Youmo IME's with science text mixed in, 4M bigrams and trigrams,
        // 79 MB), weight tuned on choice2 dev; end to end with continuation_rerank (bench
        // e2e_choice2.py, new test set): Chinese words 86.2 -> 87.6%, long input 67.2 -> 74.5%.
        std::string ngram = "ngram/zh.ngram";
        // Issue #62 P17: Traditional's word n-gram (ngram-ml-1024, all Taiwan forms: the candidates and the context
        // are put in Taiwan forms before it reads them), used as laya.ngram is (ngram_weight_hant,
        // model_sentence_ngram_weight) under Traditional. Loaded only while Traditional is ticked (or in use);
        // "" or a missing file: Traditional goes without an n-gram.
        std::string ngram_hant = "ngram/zh-Hant.ngram";
        // Jyutping's, for its candidate search alone (bench/yue_ngram.py): Cantonese words are rare or missing
        // in Traditional's. "" or a missing file: jyutping keeps the classic order (LatticeSource::make).
        std::string ngram_yue = "ngram/zh-yue.ngram";
        double ngram_weight = 1.0;
        // Issue #62 P17: ngram_weight under Traditional (with ngram_hant). Tuned on the Traditional pinyin dev rows
        // (bench/data/ml/dev/zh_hant_luna_pinyin.jsonl, 1000 rows, tools/laya_smoke/hant_eval): without the n-gram
        // 83.5%, weight 0.5 85.0, 0.7 85.2, 1.0 84.1 (Simplified's 1.0 is too much for it).
        double ngram_weight_hant = 0.5;
        // With the n-gram loaded the pinyin word choice runs with nothing before the caret too
        // (the model alone has nothing to go on there; with the n-gram, bench neutral set rows
        // without context 72.2 -> 80.6).
        bool ngram_without_context = true;
        // The continuation head's own sentences (engine/src/laya/model_sentences.h): for every
        // syllable path it read, its model_sentences best rows (each slot's 3 most likely
        // characters, not split into dictionary words), and for the first path also with its last
        // syllable read as a prefix (zu as zuo...: typed so far, not finished). After the word
        // choice, the best of them by ln P + model_sentence_ngram_weight * ln P_ngram goes first
        // when it beats the first candidate, scored the same way, by more than
        // model_sentence_margin (bench sim_prefix_reading.py, tuned on long_test's odd rows; end
        // to end, all 3270 rows: the last syllable typed in part 35.9 -> 47.3%, all styles
        // 33.3 -> 35.9%, typed in full 68.6 -> 67.9%). 0 = off.
        // The weight 1 and margin 2 are zhen-feather-1206's (dev/feather1206_ime/tune/TUNE.md, choice2 dev rows, its
        // decoder's sentences and first candidate scored alike: long input 73.1 -> 76.6% with the n-gram, 68.5 -> 74.8%
        // without, short input and English unchanged); 1127's continuation head had 3.0 and 12.0. Saved files from
        // before schema 1.2 holding exactly 3.0 / 12.0 read as these defaults (engine/src/config.cc, once).
        int model_sentences = 16;
        double model_sentence_ngram_weight = 1.0;
        double model_sentence_margin = 2.0;
        // A model that composes by its decoder (zhen-feather-1206, engine/src/laya/decoder_composer.h): for every
        // syllable path (at most continuation_paths, the first also with its last syllable read as a prefix) the
        // decoder writes whole sentences in a beam of compose_beam, keeps compose_sentences of them and re-ranks
        // them by ln p + compose_lm_weight * ln P, P the same decoder as a language model (the model card's
        // compose_lm, 0.5 for Simplified; 0 = no re-ranking). Its best goes first as the head's sentences do
        // (model_sentence_ngram_weight, model_sentence_margin). The lattice is then the dictionary's alone.
        // compose_lm_weight 0.5 kept after tuning (dev/feather1206_ime/tune/TUNE.md: 0.7 within noise, 0.3 a
        // little worse).
        double compose_lm_weight = 0.5;
        // Issue #62 P17: the same under Traditional (the composition then reads the <zh-Hant> tag; the model card's
        // 0.3 for Traditional pinyin, Zhuyin and Jyutping).
        double compose_lm_weight_hant = 0.3;
        int compose_beam = 8;
        int compose_sentences = 8;
        // Issue #96: such a model also writes sentences while an aux code is typed after the pinyin, their last
        // character one with that code. Not in Settings: a way to turn it off.
        bool compose_in_aux = true;
    };
    LayaConfig laya;
    int laya_candidate_count() const {
        return laya.max_candidates > 0 ? laya.max_candidates : 2 * page_size;
    }

    // English words (data/english.words.tsv).
    struct EnglishConfig {
        // Chinese pinyin mode: when the typed letters are exactly a word of the list, that word
        // is added to the first page (no completions).
        bool mixed_in_chinese = true;
        int min_input = 3;              // letters typed before English words are looked up
        int position_in_pinyin = 1;     // 0-based slot when the input is valid pinyin (2nd);
                                        // input that is not complete pinyin puts the word first
        // F2 中英混输（整句）: English words typed in lowercase inside a pinyin or shuangpin sentence
        // (english_sentence_lane.h). Off: the pages are as without it.
        bool mixed_in_sentence = false;
        double sentence_weight = 0.01;            // lambda: an English word's share against the dictionary's
        int sentence_ambiguous_position = 2;      // 1-based slot of a close English sentence
        double sentence_progress_margin = 6.907755;  // ln 1000 (mid-syllable lead, close window)
        double sentence_later_margin = 11.0;  // further below the reading without English: not offered at all
        int sentence_max_paths = 4;               // English sentences kept (the first goes on page 1)
        int sentence_deadline_ms = 8;             // the lane's own time
        // English (ASCII) mode: word completion while typing letters ("word" style) or plain
        // letter-by-letter input. word_mode is the current style (switched by
        // shortcuts.english_style and persisted).
        bool completion_in_ascii = true;
        bool word_mode = true;
        int min_score = 300;            // 100 * Zipf; hides rare words (Zipf < 3.0)
        // Spelling correction (teh -> the): candidates only, the typed text stays first.
        bool correction = true;
        int correction_count = 2;       // corrections among the shown words at most
    };
    EnglishConfig english;

    // Custom phrases (phrases.ini, custom_phrases.h) and the built-in date / time / weekday.
    struct PhrasesConfig {
        bool enable = true;
        bool builtin_date = true;  // rq
        bool builtin_time = true;  // sj
        bool builtin_week = true;  // xq
    };
    PhrasesConfig phrases;

    // U mode and V mode (uv_mode.h, docs/uv-mode.md): u / v first in full pinyin, Shift+U /
    // Shift+V in shuangpin and Wubi.
    struct AdvancedConfig {
        bool u_mode = true;  // strokes and parts
        bool v_mode = true;  // numbers, dates, times, formulas, codes
        // Auxiliary codes (F1, docs/aux-code.md, aux_code.h): after the pinyin, the lead key and a
        // few shape letters put the candidates whose character has such a code first. Off by default.
        bool aux_code = false;
        std::string aux_code_scheme = "components";  // components | wubi | strokes | user
        std::string aux_code_key = "`";               // ` | /  (never ; ' or \)
        std::string aux_code_match = "last";          // last | any (which characters are looked at)
        bool aux_code_show = false;    // a single character's code after it in the list
        // Issue #93 (docs/aux-code.md), shuangpin only. aux_direct: an odd key count also reads
        // as the code and one aux letter at the end (vfj = zhen + j); its best candidates go in after
        // the first. aux_gather_key ("/", "`" or ",", never aux_code_key): typed after two aux
        // letters it reads them as the last syllable's code (Xiaohe shape vfjb/). Off by default.
        bool aux_direct = false;
        std::string aux_gather_key = "/";
        // How many candidates of that reading go in right after the first (0-3; not in Settings).
        int aux_direct_slots = 2;
        // The four limits below are of the translators only (candidate_order "classic"): the candidate search reads the
        // letters with everything else.
        // The time that reading may take on a key (ms, 0-100; 0: the key's own deadline only); past
        // it the key shows the usual page (not in Settings).
        int aux_direct_budget_ms = 8;
        // Not that reading past this many keys (0: no limit; not in Settings): on long input it rarely
        // ends within its time and rarely changes the page.
        int aux_direct_max_keys = 15;
        // Issue #96 (direct_aux.h), only with aux_code and aux_direct on: shuangpin input also reads with an
        // aux letter after any syllable, not only the last (vfjxm = vf + j, xm); its best candidates take
        // the same places after the first. Off by default.
        bool aux_direct_sentence = false;
        // Issues #116, #126, only with aux_code and aux_direct on: the best word with a code goes before the usual first
        // candidate, which follows it (Engine::code_letters_lead; classic: aux_reading_leads), wherever its letters are, in the input too
        // (aux_direct_sentence need not be on), also a letter after each of 3 or 4 characters. Off by default.
        bool aux_direct_first = false;
        // Up to how many keys (not in Settings): with one such letter (an odd number of keys, 3-64); with
        // two, each after another syllable (an even number, 0-64; 0: two are never read). Two have many
        // more places to stand, so they stop earlier.
        int aux_sentence_max_keys = 25;
        int aux_sentence_two_max_keys = 16;
        // Issue #57: long pinyin's pages after the first list the input's parts (words, the first
        // syllable's characters, the first sentence without its last word); not in Settings.
        bool later_page_segments = true;
        // Issue #94: Source 2 games (Dota 2, Counter-Strike 2) draw the preedit and candidates
        // only for input methods on imemanager.dll's own list; on, the TSF side gives the game
        // Microsoft Pinyin's code while Zhiyi is active (tsf/src/host_compatibility/). Not in
        // Settings.
        bool source2_ime_fix = true;
        // How long the TSF side waits for the server's answer to one request (200-10000 ms) before it
        // takes a new session and types the composition's keys again. The program waits with it, so
        // not much longer. Not in Settings.
        int server_reply_timeout_ms = 2000;
    };
    AdvancedConfig advanced;

    // Settings' custom punctuation (issue #43, punctuation.h, docs/punctuation.md): the keys set
    // differently from the language's default table, one entry per key. Written as one JSON array
    // so a settings file replaces the whole list. Issue #62 (owner 2026-12-18): one table per
    // language. punctuation.keys: Simplified's (as before 1.9); punctuation.zh_hant.keys:
    // Traditional's, a copy of Simplified's while no file read had it (the migration);
    // punctuation.en.keys: English's. punctuation_keys() in punctuation.h picks one.
    std::vector<PunctuationKeyConfig> punctuation;
    std::vector<PunctuationKeyConfig> punctuation_hant;
    std::vector<PunctuationKeyConfig> punctuation_en;
    bool punctuation_hant_loaded = false;  // a layer read had punctuation.zh_hant
    // Issue #63 ("punctuation": {"auto_pair"}, auto_pair.h): an opening symbol is typed with its
    // closing one, the caret between them, where the text around the caret can be read.
    bool punctuation_auto_pair = false;

    // Color scheme loaded from themes.json.
    // Fields default to -1 = "not set" (resolved to Weasel-style fallbacks in load_themes).
    struct SchemeColors {
        std::string name;
        int text_color = -1;
        int back_color = -1;
        int border_color = -1;
        int candidate_text_color = -1;
        int label_text_color = -1;
        int hilited_text_color = -1;
        int hilited_back_color = -1;
        int hilited_candidate_text_color = -1;
        int hilited_candidate_back_color = -1;
        int preedit_cursor_color = -1;
        int comment_text_color = -1;
        int prevpage_color = -1;
        int nextpage_color = -1;
    };
    std::unordered_map<std::string, SchemeColors> preset_color_schemes;
    std::vector<std::string> preset_color_scheme_order;
};

// The switch keys: Chinese/English (a combination, or Shift / Ctrl tapped alone), style,
// punctuation, full/half width and voice input. Valid when every combination is a valid switch key and none
// repeats another or the IME activation shortcut.
bool switch_keys_valid(const Config& config);
// 改错's key becomes none when it is not valid or another key has it: a user who gave Ctrl+Alt+G to another function
// before 改错 came keeps that one.
void drop_taken_correct_shortcut(Config& config);
// Ctrl+digit selects a translation while typing, including through the translation key hook.
bool is_reserved_mixed_shortcut(const KeyboardShortcut& key);
// Empty on conflict or invalid binding. Callers separately check whether mixed typing is enabled and ready.
KeyboardShortcut usable_mixed_shortcut(const Config& config);
// Defaults: tap Shift, Ctrl+Space (left unset when it is the IME activation shortcut), no key for
// punctuation, full/half width and voice.
void reset_switch_keys(Config& config);

} // namespace cxxime

#endif // CXXIME_CONFIG_H_
