// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "session_manager.h"

#include "continuation_worker.h"
#include "model_providers.h"
#include "next_words_scored.h"
#include "next_words_worker.h"
#include "plugin_ranking.h"
#include <windows.h>
#include "machine_translator.h"
#include "mixed_session.h"
#include "model_trace.h"
#include "own_model.h"
#include "word_list_service.h"

#include <algorithm>
#include <cctype>
#include <array>
#include <cstdio>
#include <chrono>
#include <fstream>
#include <limits>
#include <map>

#include <windows.h>

#include <json.hpp>

#include <cxxime/table_keys.h>
#include <cxxime/aux_code.h>
#include <cxxime/data_path.h>
#include <cxxime/candidate_preference.h>
#include <cxxime/candidate_presentation.h>
#include <cxxime/context_budget.h>
#include <cxxime/steady_text.h>
#include <cxxime/diagnostics_config.h>
#include <cxxime/disabled_system_lexicon.h>
#include <cxxime/english_learning.h>
#include <cxxime/english_lexicon.h>
#include <cxxime/experience_log.h>
#include <cxxime/fuzzy_pinyin.h>
#include <cxxime/table_words.h>
#include <cxxime/told_words.h>
#include <cxxime/typo_suppressions.h>
#include <cxxime/dictionary_manifest.h>
#include <cxxime/glossary.h>
#include <cxxime/hant_forms.h>
#include <cxxime/input_limits.h>
#include <cxxime/laya_rerank.h>
#include <cxxime/logging.h>
#include <cxxime/manual_candidate_order.h>
#include <cxxime/memory_finder.h>
#include <cxxime/mixed_align.h>
#include <cxxime/mixed_shortcut.h>
#include <cxxime/ime_menu.h>
#include <cxxime/pinyin_resource.h>
#include <cxxime/pinyin_scheme.h>
#include <cxxime/problem_log.h>
#include <cxxime/profile_stats.h>
#include <cxxime/punctuation.h>
#include <cxxime/query_trace.h>
#include <cxxime/script_convert.h>
#include <cxxime/shuangpin_pack.h>
#include <cxxime/translator.h>
#include <cxxime/user_data_merge.h>
#include <cxxime/user_lexicon.h>
#include <cxxime/word_gap.h>
#include <cxxime/wubi_translator.h>
#include <cxxime/yue_colloquial.h>
#include <cxxime/zhuyin_input.h>

namespace {

std::size_t code_points(const std::string& text) {
    std::size_t n = 0;
    for (const unsigned char c : text) n += (c & 0xC0) != 0x80;
    return n;
}

// F4: what the built-in next words read: `before` (the last max(N, commit) characters before the caret) when
// it ends with the word just committed, else the word alone (the text before the caret was not kept): the
// committed word is always there whole.
std::string builtin_next_context(const std::string& before, const std::string& committed) {
    const bool ends_with_commit = before.size() >= committed.size() &&
                                  before.compare(before.size() - committed.size(), committed.size(), committed) == 0;
    return ends_with_commit ? before : committed;
}

// Line breaks as the models learned them: Notepad and others give "\r" or "\r\n".
std::string plain_line_breaks(const std::string& text) {
    std::string plain;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '\r') {
            plain += text[i];
        } else if (i + 1 >= text.size() || text[i + 1] != '\n') {
            plain += '\n';
        }
    }
    return plain;
}

// F4: the characters before the caret the translator reads: a translate plugin at most context.translate
// (0-1024, as for the other roles' plugins; plugin_host.cc cuts it with steady_text), the built-in translator its cap
// (kTranslateBuiltinChars, what fit_translation_context leaves beside a two-character candidate).
std::size_t translation_context_chars(const cxxime::Config& config) {
    const int chars = cxxime::role_chars(config, cxxime::ContextRole::kTranslate);
    if (cxxime::translate_plugin_chosen(config)) return static_cast<std::size_t>(chars);
    return static_cast<std::size_t>((std::min)(chars, cxxime::approx_builtin_cap(cxxime::ContextRole::kTranslate)));
}

// Ends the next words of a session from outside process_key (a Chinese / English switch from the language
// bar, a preserved key or the program): the client hides the page on such an answer, so the words must
// not stay to take a digit or Esc, and words still being computed are dropped (as process_key does on a
// mode switch).
void drop_next_words(SessionEntry& entry) {
    if (!entry.next_words.empty()) {
        entry.next_words.clear();
        ++entry.candidate_revision;
    }
    ++entry.next_generation;
}

}  // namespace

namespace {

struct DictionaryResources {
    std::shared_ptr<cxxime::Dict> dict;
    std::shared_ptr<cxxime::Dict> wubi_dict;
    std::shared_ptr<const cxxime::PinyinResourceSet> pinyin_resources;
    std::shared_ptr<const cxxime::PinyinResourceSet> shuangpin_resources;  // may be null
    std::string dict_path;
    std::string wubi_dict_path;
    std::string manifest_path;
};

// The user files of a dictionary: user_pinyin.tsv ...; Traditional's (issue #62) end in _hant
// (user_pinyin_hant.tsv; its Wubi 86's are the table's, table_files.h).
std::string user_file_name(const char* stem, cxxime::UserDictKind kind, cxxime::Language script) {
    std::string name = std::string(stem) + (kind == cxxime::UserDictKind::WUBI ? "_wubi" : "_pinyin");
    if (script == cxxime::Language::kHant) name += "_hant";
    return name + ".tsv";
}

// Issue #62 J4: 粵拼's own user files: user_jyutping.tsv, learning_jyutping.tsv,
// candidate_order_jyutping.tsv, disabled_jyutping.tsv (zhuyin shares Traditional pinyin's).
std::string jyutping_file_path(const char* stem) {
    return cxxime::user_data_path((std::string(stem) + "_jyutping.tsv").c_str());
}

std::string user_dict_path_for(cxxime::UserDictKind kind,
                               cxxime::Language script = cxxime::Language::kHans) {
    return cxxime::user_data_path(user_file_name("user", kind, script).c_str());
}

std::string candidate_preference_path_for(cxxime::UserDictKind kind,
                                          cxxime::Language script = cxxime::Language::kHans) {
    return cxxime::user_data_path(user_file_name("learning", kind, script).c_str());
}

std::string manual_candidate_order_path_for(cxxime::UserDictKind kind,
                                            cxxime::Language script = cxxime::Language::kHans) {
    return cxxime::user_data_path(user_file_name("candidate_order", kind, script).c_str());
}

std::string disabled_system_lexicon_path_for(cxxime::UserDictKind kind,
                                             cxxime::Language script = cxxime::Language::kHans) {
    return cxxime::user_data_path(user_file_name("disabled", kind, script).c_str());
}

struct LexiconDataFile {
    const char* name;
    cxxime::LexiconResource resource;
    cxxime::UserDictKind kind;
    cxxime::Language script = cxxime::Language::kHans;
    bool jyutping = false;  // 粵拼's dictionary (issue #62 J4), a Traditional method of its own
};

constexpr std::array<LexiconDataFile, 16> kLexiconDataFiles = {{
    {"user_pinyin.tsv", cxxime::LexiconResource::kUserLexicon, cxxime::UserDictKind::PINYIN},
    {"user_wubi.tsv", cxxime::LexiconResource::kUserLexicon, cxxime::UserDictKind::WUBI},
    {"candidate_order_pinyin.tsv", cxxime::LexiconResource::kManualCandidateOrder,
     cxxime::UserDictKind::PINYIN},
    {"candidate_order_wubi.tsv", cxxime::LexiconResource::kManualCandidateOrder,
     cxxime::UserDictKind::WUBI},
    {"learning_pinyin.tsv", cxxime::LexiconResource::kCandidatePreference,
     cxxime::UserDictKind::PINYIN},
    {"learning_wubi.tsv", cxxime::LexiconResource::kCandidatePreference,
     cxxime::UserDictKind::WUBI},
    {"disabled_pinyin.tsv", cxxime::LexiconResource::kDisabledSystemLexicon,
     cxxime::UserDictKind::PINYIN},
    {"disabled_wubi.tsv", cxxime::LexiconResource::kDisabledSystemLexicon,
     cxxime::UserDictKind::WUBI},
    // Issue #62: the Traditional pinyin dictionary's.
    {"user_pinyin_hant.tsv", cxxime::LexiconResource::kUserLexicon, cxxime::UserDictKind::PINYIN,
     cxxime::Language::kHant},
    {"candidate_order_pinyin_hant.tsv", cxxime::LexiconResource::kManualCandidateOrder,
     cxxime::UserDictKind::PINYIN, cxxime::Language::kHant},
    {"learning_pinyin_hant.tsv", cxxime::LexiconResource::kCandidatePreference,
     cxxime::UserDictKind::PINYIN, cxxime::Language::kHant},
    {"disabled_pinyin_hant.tsv", cxxime::LexiconResource::kDisabledSystemLexicon,
     cxxime::UserDictKind::PINYIN, cxxime::Language::kHant},
    // Issue #62 J4: 粵拼's dictionary's.
    {"user_jyutping.tsv", cxxime::LexiconResource::kUserLexicon, cxxime::UserDictKind::PINYIN,
     cxxime::Language::kHant, true},
    {"candidate_order_jyutping.tsv", cxxime::LexiconResource::kManualCandidateOrder,
     cxxime::UserDictKind::PINYIN, cxxime::Language::kHant, true},
    {"learning_jyutping.tsv", cxxime::LexiconResource::kCandidatePreference,
     cxxime::UserDictKind::PINYIN, cxxime::Language::kHant, true},
    {"disabled_jyutping.tsv", cxxime::LexiconResource::kDisabledSystemLexicon,
     cxxime::UserDictKind::PINYIN, cxxime::Language::kHant, true},
}};

const LexiconDataFile* find_lexicon_data_file(const std::string& name) {
    const auto found = std::find_if(kLexiconDataFiles.begin(), kLexiconDataFiles.end(),
                                    [&](const auto& item) { return name == item.name; });
    return found == kLexiconDataFiles.end() ? nullptr : &*found;
}

constexpr char kEnglishLearningFile[] = "learning_english.json";
constexpr char kFuzzyLearningFile[] = "learning_fuzzy.txt";  // FuzzyPicks of the pinyin dictionary
constexpr char kTypoLearningFile[] = "learning_typo.txt";    // TypoSuppressions of the pinyin dictionary

bool known_user_data_file(const std::string& name) {
    return name == kEnglishLearningFile || name == kFuzzyLearningFile || name == kTypoLearningFile ||
           find_lexicon_data_file(name) != nullptr;
}

bool valid_lexicon_data_file_contents(const LexiconDataFile& file,
                                      const std::string& contents) {
    switch (file.resource) {
    case cxxime::LexiconResource::kUserLexicon:
        return cxxime::UserLexicon::validate_contents(contents, file.kind);
    case cxxime::LexiconResource::kCandidatePreference:
        return cxxime::CandidatePreference::validate_contents(contents);
    case cxxime::LexiconResource::kManualCandidateOrder:
        return cxxime::ManualCandidateOrder::validate_contents(contents, file.kind);
    case cxxime::LexiconResource::kDisabledSystemLexicon:
        return cxxime::DisabledSystemLexicon::validate_contents(contents);
    }
    return false;
}

bool valid_user_data_file_contents(const std::string& name, const std::string& contents) {
    if (name == kEnglishLearningFile) {
        return cxxime::EnglishLearning::validate_contents(contents);
    }
    if (name == kFuzzyLearningFile) {
        return cxxime::FuzzyPicks::validate_contents(contents);
    }
    if (name == kTypoLearningFile) {
        return cxxime::TypoSuppressions::validate_contents(contents);
    }
    const LexiconDataFile* file = find_lexicon_data_file(name);
    return file && valid_lexicon_data_file_contents(*file, contents);
}

// Chinese/English, punctuation and width (SessionManager::save_input_state).
std::string input_state_path() {
    return cxxime::user_data_path("input_state.json");
}

std::wstring utf8_path_to_wide(const std::string& path) {
    if (path.empty()) {
        return {};
    }
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(),
                                          static_cast<int>(path.size()), nullptr, 0);
    if (count <= 0) {
        return {};
    }
    std::wstring result(static_cast<std::size_t>(count), L'\0');
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.data(),
                               static_cast<int>(path.size()), &result[0], count) == count
               ? result
               : std::wstring();
}

bool read_user_data_file(const std::string& name, std::string* contents) {
    const std::wstring path = utf8_path_to_wide(cxxime::user_data_path(name.c_str()));
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND) {
            contents->clear();
            return true;
        }
        return false;
    }
    LARGE_INTEGER size = {};
    bool succeeded = GetFileSizeEx(file, &size) != FALSE && size.QuadPart >= 0 &&
                     size.QuadPart <= 64LL * 1024LL * 1024LL;
    if (succeeded) {
        contents->resize(static_cast<std::size_t>(size.QuadPart));
        DWORD read = 0;
        succeeded =
            contents->empty() || (ReadFile(file, &(*contents)[0],
                                           static_cast<DWORD>(contents->size()), &read, nullptr) &&
                                  read == contents->size());
    }
    CloseHandle(file);
    return succeeded;
}

std::string manifest_role_path(const cxxime::DictionaryManifest& manifest,
                               const char* role) {
    const auto* file = manifest.find_role(role);
    return file ? file->absolute_path : std::string{};
}

bool same_visible_status(const cxxime::ImeStatus& a, const cxxime::ImeStatus& b) {
    return a.flags == b.flags && a.input_mode == b.input_mode;
}

struct CandidateStateToken {
    uint64_t composition_revision = 0;
    cxxime::CandidatePresentationPage presentation;
    cxxime::MixedView mixed;  // the line over the words (混输's, zhuyin_line); the words are `presentation`
    bool composing = false;
};

// Issue #103: the line over the candidates while a word of a zhuyin sentence is marked: the sentence with that word.
// (No line otherwise: the program's own text shows the sentence, but not every program shows which word is marked.)
cxxime::MixedView zhuyin_line(const SessionEntry& entry, uint64_t candidate_revision) {
    cxxime::MixedView view;
    view.candidate_revision = candidate_revision;
    const cxxime::Context& context = entry.engine->context();
    if (!context.composing_zhuyin() || !context.zhuyin.by_word) return view;
    view.text = cxxime::zhuyin_shown_text(context, nullptr, &view.focus.begin, &view.focus.end);
    view.caret = std::string::npos;
    view.open = view.focus.begin < view.focus.end;
    return view;
}

CandidateStateToken candidate_state_token(const SessionEntry& entry) {
    const cxxime::Context& context = entry.engine->context();
    CandidateStateToken token;
    token.composition_revision = context.preedit_revision();
    token.composing = entry.composing();
    if (entry.mixed->composing()) {
        token.mixed = entry.mixed->view(0);
        token.presentation = entry.mixed->page();
    } else {
        token.mixed = zhuyin_line(entry, 0);
        token.presentation = entry.engine->presentation_page();
    }
    return token;
}

bool same_candidate_item(const cxxime::CandidatePresentationItem& left,
                         const cxxime::CandidatePresentationItem& right) {
    return left.text == right.text && left.hint == right.hint &&
           left.recommended == right.recommended && left.learned == right.learned;
}

bool same_candidate_page(const cxxime::CandidatePresentationPage& left,
                         const cxxime::CandidatePresentationPage& right) {
    if (left.page_index != right.page_index || left.page_offset != right.page_offset ||
        left.page_size != right.page_size ||
        left.extent.known_count != right.extent.known_count ||
        left.extent.state != right.extent.state ||
        left.extent.complete != right.extent.complete ||
        left.highlighted != right.highlighted || left.items.size() != right.items.size()) {
        return false;
    }
    return std::equal(left.items.begin(), left.items.end(), right.items.begin(),
                      same_candidate_item);
}

// Issue #69: the client sends the panel's clicks and wheel (an older TSF DLL would drop them).
bool expanded_panel_client(const SessionEntry& entry) {
    return (entry.client_capabilities & cxxime::kClientCapabilityExpandedPanel) != 0;
}

// Next words: the client lets the arrow keys, Tab and Space work on the page and draws it with no
// highlight (an older TSF DLL would close the page on an arrow key and always draw one).
bool next_word_keys_client(const SessionEntry& entry) {
    return (entry.client_capabilities & cxxime::kClientCapabilityNextWordKeys) != 0;
}

bool same_candidate_state(const CandidateStateToken& left, const CandidateStateToken& right) {
    return left.composition_revision == right.composition_revision &&
           same_candidate_page(left.presentation, right.presentation) && left.mixed == right.mixed &&
           left.composing == right.composing;
}

void advance_candidate_revision(SessionEntry& entry, const CandidateStateToken& previous,
                                bool force = false) {
    if (entry.candidate_revision == 0 ||
        (!(force && previous.composing) &&
         same_candidate_state(previous, candidate_state_token(entry)))) {
        return;
    }
    if (entry.candidate_revision != (std::numeric_limits<uint64_t>::max)()) {
        ++entry.candidate_revision;
    }
}

// Whether a settings change can change which next words are offered or by whom (the scenario's provider,
// its switches, how many words a page holds): words computed before it are for the old settings.
bool next_words_settings_differ(const cxxime::Config& before, const cxxime::Config& after) {
    return before.laya.next_words != after.laya.next_words ||
           before.plugins.enable != after.plugins.enable || before.plugins.next != after.plugins.next ||
           before.uni.enable != after.uni.enable || before.uni.model != after.uni.model ||
           before.uni.device != after.uni.device ||
           before.uni.predict.enable != after.uni.predict.enable ||
           before.plugins.advanced_next != after.plugins.advanced_next ||
           before.page_size != after.page_size;
}

// Learning mode: a target language; both layouts show the translations (horizontal: under the
// candidates, since 2026-12-11).
bool learning_mode_shown(const cxxime::Config& config) {
    return !config.chinese_gloss_target.empty() || !config.english_gloss_target.empty();
}

// The plugin whose translations count, empty = the offline model's (MachineTranslator::cached).
std::string translate_plugin(const cxxime::Config& config) {
    return cxxime::translate_plugin_chosen(config) ? config.plugins.translate : std::string();
}

bool translator_enabled(const cxxime::Config& config) {
    return cxxime::translate_plugin_chosen(config) || (config.mt_enable && !config.mt_device.empty());
}

// `profile`: timed for the Profile page (issue #78); a private box's pages are translated, but not timed.
MachineTranslator::Provider translator_provider(const cxxime::Config& config, bool profile) {
    MachineTranslator::Provider provider;
    provider.profile = profile;
    provider.device = config.mt_device;
    provider.idle_seconds = config.mt_idle_seconds;
    provider.plugin = translate_plugin(config);
    return provider;
}

// F3 (5.1): a plugin may get the page only where plugins may be used (the offline model on this computer may anywhere).
bool may_ask_translator(const cxxime::Config& config, const SessionEntry& entry) {
    return !cxxime::translate_plugin_chosen(config) || entry.may_use_plugins(config);
}

cxxime::mt::PosLabels pos_labels(const cxxime::Config& config) {
    return {static_cast<float>(config.mt_pos_min_probability), config.mt_pos_max_labels};
}

const std::string& gloss_target(const cxxime::Config& config, const cxxime::Candidate& candidate) {
    return cxxime::candidate_reads_as_english(candidate) ? config.english_gloss_target
                                                         : config.chinese_gloss_target;
}

// Issue #62 P18: the word a Chinese candidate is looked up by in the language pack, whose words
// are Simplified: a Traditional one as Simplified (說話 -> 说话). Simplified never reads the
// converter. The offline model gets the candidate as shown (its late translations are matched
// by the text shown, UiPresentationController::add_glosses).
std::string language_pack_word(const cxxime::Config& config, const cxxime::Candidate& candidate) {
    if (config.script != cxxime::Language::kHant || cxxime::candidate_reads_as_english(candidate)) {
        return candidate.text;
    }
    return cxxime::ScriptConverter::shared()->convert(candidate.text, cxxime::ConvertDirection::kToSimplified);
}

// Where a box's translations come from: the language pack first and the translator for the words it lacks,
// or, with learning.translator_only (issue #125) and text before the caret, the translator for every word.
struct GlossRules {
    const cxxime::Config& config;
    std::string context;            // the text before the caret, for the translator
    bool translator = false;        // its answers are shown
    bool may_ask = false;           // and it may be asked for more
    bool translator_first = false;  // learning.translator_only
    bool ready = false;             // ... and it can answer now; else the pack is shown
};

GlossRules gloss_rules(const SessionEntry& entry, const cxxime::Config& config) {
    GlossRules rules{config};
    // A private box with learning.translator_only keeps to the language pack, unless a plugin may be used there.
    const bool plugin_here = cxxime::translate_plugin_chosen(config) && entry.may_use_plugins(config);
    rules.translator = translator_enabled(config) && !(config.mt_only && entry.private_input && !plugin_here);
    if (!rules.translator) return rules;
    rules.context = entry.engine->laya_context(translation_context_chars(config));
    rules.may_ask = may_ask_translator(config, entry);
    rules.translator_first = config.mt_only && rules.may_ask && !rules.context.empty();
    rules.ready = rules.translator_first && MachineTranslator::instance().ready(translator_provider(config, false));
    return rules;
}

// What the candidate window shows beside a candidate.
struct ShownGloss {
    std::string text;           // empty: nothing (yet)
    bool by_translator = false;
    bool ask = false;           // the translator was not asked for it yet
    std::string pack;           // `ask`: the language pack's translation
};

// The translation of `candidate`: from the language pack, or one the translator (machine_translator.h) has
// made for it after the context, with the part of speech its head found.
ShownGloss shown_gloss(const GlossRules& rules, const cxxime::Candidate& candidate) {
    ShownGloss shown;
    if (candidate.source == cxxime::CandidateSource::kSymbol ||
        candidate.source == cxxime::CandidateSource::kPhrase) {
        return shown;
    }
    const cxxime::Config& config = rules.config;
    std::string pack = cxxime::candidate_gloss(
        config.chinese_gloss_target, config.english_gloss_target, language_pack_word(config, candidate),
        candidate.syllables, cxxime::candidate_reads_as_english(candidate));
    const std::string& target = gloss_target(config, candidate);
    if (!rules.translator || target.empty() || (!rules.translator_first && !pack.empty())) {
        shown.text = std::move(pack);
        return shown;
    }
    if (MachineTranslator::instance().cached(target, rules.context, candidate.text, pos_labels(config),
                                             translate_plugin(config), &shown.text)) {
        shown.by_translator = !shown.text.empty();
        if (!shown.by_translator) shown.text = std::move(pack);  // it has none
        return shown;
    }
    shown.ask = rules.may_ask && cxxime::mt::translatable(candidate.text);
    // Nothing while the answer is on its way: the pack's translation would change under the user's eyes.
    if (!shown.ask || !rules.ready) shown.text = pack;
    if (shown.ask) shown.pack = std::move(pack);
    return shown;
}

// The translation Ctrl+number types: the first sense the window shows; empty when it shows none. A word not
// asked yet shows none, or the page was left to the pack and says so (MachineTranslator::leave_to_pack).
std::string typed_gloss(const GlossRules& rules, const cxxime::Candidate& candidate, bool* by_translator) {
    const ShownGloss shown = shown_gloss(rules, candidate);
    if (shown.ask) return {};
    *by_translator = shown.by_translator;
    const auto senses = cxxime::decode_candidate_gloss(shown.text);
    return senses.empty() ? std::string() : senses.front().text;
}

// The words of a page the translator is still to be asked for.
struct MissingGlosses {
    std::vector<cxxime::mt::Item> items;
    MachineTranslator::Glosses packs;  // the language pack's translations of them
};

// `candidate`'s translation for the page; the translator's words still to be asked for go to `missing`.
std::string page_gloss(const GlossRules& rules, const cxxime::Candidate& candidate, MissingGlosses* missing) {
    ShownGloss shown = shown_gloss(rules, candidate);
    if (shown.ask) {
        missing->items.push_back({gloss_target(rules.config, candidate), candidate.text,
                                  cxxime::candidate_reads_as_english(candidate) ? "en" : "zh"});
        missing->packs.emplace_back(candidate.text, std::move(shown.pack));
    }
    return std::move(shown.text);
}

void ask_translator(const SessionEntry& entry, const GlossRules& rules, MissingGlosses missing) {
    if (missing.items.empty()) return;
    MachineTranslator& translator = MachineTranslator::instance();
    MachineTranslator::Provider provider = translator_provider(rules.config, entry.profile() != nullptr);
    if (rules.translator_first && !rules.ready) {
        translator.leave_to_pack(missing.items, rules.context, std::move(provider));
        return;
    }
    std::optional<MachineTranslator::Glosses> packs;
    if (rules.translator_first) packs = std::move(missing.packs);
    translator.request(std::move(missing.items), rules.context, std::move(provider), pos_labels(rules.config),
                       std::move(packs), {entry.id, entry.candidate_revision});
}

// Before the translations of `words` (a page, a row) are looked up: what is to be asked again by now is asked again,
// but not for the words on display, which keep what they show: Ctrl, the key before a digit, makes their page again.
void forget_expired_for(const SessionEntry& entry, const std::vector<std::string>& words) {
    std::string page = entry.engine->laya_context(translation_context_chars(entry.resources.runtime->config()));
    for (const std::string& word : words) page += '\x1F' + word;
    if (page == entry.gloss_page) return;
    entry.gloss_page = std::move(page);
    MachineTranslator::instance().forget_expired();
}

// Learning mode (docs/learning-mode.md): the translation of each candidate on the page, shown
// by the candidate window (vertical: on the right; horizontal: under the candidate).
void add_glosses(const SessionEntry& entry, cxxime::CandidatePresentationPage& page) {
    if (!entry.resources.runtime) return;
    const cxxime::Config& config = entry.resources.runtime->config();
    if (!learning_mode_shown(config)) return;
    // Issue #69: the open panel shows the highlighted row's translations only, and asks for
    // those (add_expanded_glosses): one page for the translator, the one shown.
    const bool panel_open = entry.engine->expanded_panel_open();
    if (page.items.empty() && !entry.next_words.empty()) return;  // fill_next_words_presentation has the page
    if (!panel_open) {
        std::vector<std::string> words;
        for (const cxxime::CandidatePresentationItem& item : page.items) words.push_back(item.text);
        forget_expired_for(entry, words);
    }
    const GlossRules rules = gloss_rules(entry, config);
    const auto& entries = entry.engine->context().translation().entries;
    MissingGlosses missing;
    for (std::size_t i = 0; i < page.items.size() && i < entries.size(); ++i) {
        page.items[i].gloss = page_gloss(rules, entries[i].candidate, &missing);
    }
    if (!panel_open) ask_translator(entry, rules, std::move(missing));
}

// Issue #69, learning mode: the translations of the expanded panel's highlighted row, whichever
// row (row 0 too); the other rows have none. The missing ones go to the translator once for
// each highlight (the panel's revision): they arrive later (UiPresentationController::
// add_glosses fills the same row) and never hold up the key.
void add_expanded_glosses(SessionEntry& entry, cxxime::ExpandedCandidateView& view) {
    if (!view.open || !entry.resources.runtime) return;
    const cxxime::Config& config = entry.resources.runtime->config();
    if (!learning_mode_shown(config)) return;
    const int row = cxxime::expanded_view_highlight_row(view);
    if (row < 0) return;
    const std::pair revision(view.revision, view.candidate_revision);
    const bool asked = entry.expanded_gloss_revision == revision;
    const std::size_t count = (std::min)(view.cells.size(), view.places.size());
    std::vector<std::string> words;
    for (std::size_t i = 0; i < count; ++i) {
        if (view.places[i].row == row) words.push_back(view.cells[i].text);
    }
    forget_expired_for(entry, words);
    const GlossRules rules = gloss_rules(entry, config);
    MissingGlosses missing;
    for (std::size_t i = 0; i < count; ++i) {
        if (view.places[i].row != row) continue;
        view.cells[i].gloss = page_gloss(rules, view.cells[i], &missing);
    }
    if (missing.items.empty() || asked) return;
    entry.expanded_gloss_revision = revision;
    ask_translator(entry, rules, std::move(missing));
}

// Next words: a word of the page as a candidate (its translation: learning mode's Chinese or
// English target).
cxxime::Candidate next_word_candidate(const SessionEntry& entry, const std::string& word) {
    cxxime::Candidate candidate;
    candidate.text = word;
    candidate.source =
        entry.next_lang == "en" ? cxxime::CandidateSource::kEnglish : cxxime::CandidateSource::kPinyin;
    return candidate;
}

// Next words: the page shown, with no composition (learning mode: with translations, asked from
// the offline model like a candidate's, after the text just typed).
void fill_next_words_presentation(const SessionEntry& entry, ProcessKeyResult& result) {
    result.composing = false;
    result.predicting = !entry.next_words.empty();
    result.candidate_revision = entry.candidate_revision;
    result.ime_status = entry.ime_status;
    result.presentation = {};
    result.preedit_presentation_flags = 0;
    if (!result.predicting) return;
    const cxxime::Config* config = entry.resources.runtime ? &entry.resources.runtime->config() : nullptr;
    cxxime::CandidatePresentationPage& page = result.presentation;
    const int n = static_cast<int>(entry.next_words.size());
    page.page_size = config ? (std::max)(1, config->page_size) : 9;
    page.highlighted = 0;
    if (next_word_keys_client(entry)) {
        // No highlight until an arrow key moved one onto a word.
        page.highlighted = entry.next_highlight;
        if (page.highlighted < 0) {
            result.preedit_presentation_flags |=
                cxxime::preedit_presentation_flag(cxxime::PreeditPresentationFlag::NoHighlight);
        }
    }
    page.extent = cxxime::make_candidate_extent(n, n, false);
    for (const std::string& word : entry.next_words) {
        cxxime::CandidatePresentationItem item;
        item.text = word;
        page.items.push_back(std::move(item));
    }
    if (!config || !learning_mode_shown(*config)) return;
    forget_expired_for(entry, entry.next_words);
    const GlossRules rules = gloss_rules(entry, *config);
    MissingGlosses missing;
    for (cxxime::CandidatePresentationItem& item : page.items) {
        item.gloss = page_gloss(rules, next_word_candidate(entry, item.text), &missing);
    }
    ask_translator(entry, rules, std::move(missing));
}

// A modifier key alone: it keeps the next words (Ctrl comes before Ctrl+digit).
bool modifier_key(uint32_t vk) {
    return vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || vk == VK_LSHIFT || vk == VK_RSHIFT ||
           vk == VK_LCONTROL || vk == VK_RCONTROL || vk == VK_LMENU || vk == VK_RMENU || vk == VK_LWIN ||
           vk == VK_RWIN || vk == VK_CAPITAL;
}

// CapsLock is on and ends a composition (ascii_composer.switch_key; "append" and an unused CapsLock keep it).
bool caps_lock_ends_composition(const SessionEntry& s, const cxxime::KeyEvent& event) {
    using Style = cxxime::AsciiModeSwitchStyle;
    const Style style = s.engine->ascii_composer().get_binding(VK_CAPITAL);
    return event.is_caps_lock() && (style == Style::CODE || style == Style::CLEAR || style == Style::CANDIDATE);
}

bool arrow_key(uint32_t vk) {
    return vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT;
}

// The first arrow highlights the first word in either layout. Only a horizontal key
// pressed while already at its end counts. On a one-word page the two ends coincide.
bool move_next_highlight(SessionEntry& s, uint32_t vk) {
    const auto count = static_cast<uint32_t>(s.next_words.size());
    const int last = static_cast<int>(s.next_visible_count ? (std::min)(count, s.next_visible_count) : count) - 1;
    // A delayed gloss can push the selected word out of view. Tab and Space must
    // first show the corrected selection, never commit a word the user cannot see.
    if (s.next_highlight > last) {
        s.next_highlight = last;
        s.next_edge_key = 0;
        ++s.candidate_revision;
        return true;
    }
    if (!arrow_key(vk)) return false;
    const int step = vk == VK_UP || vk == VK_LEFT ? -1 : 1;
    const int next = s.next_highlight < 0 ? 0 : std::clamp(s.next_highlight + step, 0, last);
    const bool past_edge = next == s.next_highlight && (vk == VK_LEFT || vk == VK_RIGHT);
    if (past_edge && s.next_edge_key == vk) {
        s.next_edge_key = 0;
        return false;  // #144: close the page and let this very key move the host caret.
    }
    s.next_edge_key = past_edge ? vk : 0;
    if (next != s.next_highlight) {
        s.next_highlight = next;
        ++s.candidate_revision;
    }
    return true;
}

// A main-row digit's place on the page (1 -> 0 ... 9 -> 8, 0 -> 9); -1 for any other key (the
// numeric keypad's digits type digits).
int next_word_digit(uint32_t vk) {
    if (vk >= '1' && vk <= '9') return static_cast<int>(vk - '1');
    if (vk == '0') return 9;
    return -1;
}

// A commit that brings next words. Chinese mode: a picked candidate with letters or characters
// (not raw letters, punctuation or digits). English (word) mode: a word committed with the space
// after it (Space, or a completion picked; Engine::commit_english), not one ended by punctuation.
bool commit_brings_next_words(const std::string& text, cxxime::CommitSource source, bool chinese) {
    if (text.empty()) return false;
    if (chinese) {
        if (source != cxxime::CommitSource::kCandidate) return false;
    } else if (text.back() != ' ') {
        return false;
    }
    for (unsigned char c : text) {
        if (c >= 0x80 || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) return true;
    }
    return false;
}

// F1 aux codes (docs/aux-code.md §6.2): in an aux state a candidate of the matching block shows
// the aux letters as the user typed them; the tail, the literal sentence (是R) and the error state
// none; with advanced.aux_code_show a single character outside the block shows its usual code.
// User 2026-12-09: only the typed letters, not the code they start (shiR: 是(R) 时(R)); their case
// as typed (Shift+letters uppercase, after the lead key lowercase: 是(r)); a word the same, no
// "间:" before it (时间(MR)); a fuzzy pinyin the candidate has comes first in the same parentheses
// (是(shi · R), cxxime::aux_code_hint_with). Nothing without the table or its scheme.
void add_aux_code_hints(const SessionEntry& entry, cxxime::CandidatePresentationPage& page) {
    // Engine::shown_hints (the expanded panel's cells take theirs from there too, issue #69).
    const std::vector<cxxime::CandidateEntry>& entries = entry.engine->context().translation().entries;
    if (entries.size() != page.items.size()) return;
    std::vector<std::string> hints = entry.engine->shown_hints(entries);
    for (std::size_t i = 0; i < page.items.size(); ++i) page.items[i].hint = std::move(hints[i]);
}

// Before the first candidate's own comment, or in its place when there is no room for both.
void put_notice(const std::string& notice, cxxime::CandidatePresentationPage& page) {
    cxxime::CandidatePresentationItem& item = page.items.front();
    std::string merged = item.hint.empty() ? notice : notice + " · " + item.hint;
    item.hint = merged.size() < cxxime::kCandidateCommentCapacity ? std::move(merged) : notice;
}

// F8 §4.4: the shuangpin scheme or the aux-code scheme the configuration names could not be read
// (the server uses Xiaohe / no aux codes instead): the first candidate of the next composition
// says so, once a session ("方案读取失败"), besides the log; Settings shows the reason.
void add_scheme_notice(const SessionEntry& entry, cxxime::CandidatePresentationPage& page) {
    if (page.items.empty() || !entry.resources.runtime) return;
    const cxxime::Config& config = entry.resources.runtime->config();
    std::string key;
    bool aux = false;
    const cxxime::PinyinResourceSet* resources = entry.engine->active_pinyin_resources();
    if (resources && resources->kind() == cxxime::PinyinSchemeKind::kShuangpin && resources->pack_info() &&
        !resources->pack_info()->failed_request.empty()) {
        key = "shuangpin:" + resources->pack_info()->failed_request;
    } else if (config.advanced.aux_code &&
               entry.engine->context().composition_scheme() == cxxime::CompositionScheme::kPinyin) {
        const std::shared_ptr<const cxxime::AuxCodeTable> table =
            cxxime::AuxCodeTable::shared(config.advanced.aux_code_scheme);
        if (table && table->failed()) {
            key = "aux:" + table->scheme_ref();
            aux = true;
        }
    }
    if (key.empty() || key == entry.scheme_notice_done) return;
    entry.scheme_notice_shown = key;
    put_notice(cxxime::scheme_load_failed_notice(cxxime::ime_menu_uses_chinese(config.ui_language), aux), page);
}

// A plugin asked about this composition, or about the next words before it, does not work.
void add_plugin_notice(const SessionEntry& entry, cxxime::CandidatePresentationPage& page) {
    if (page.items.empty() || !entry.resources.runtime || !entry.plugin_notices ||
        !entry.may_use_plugins(entry.resources.runtime->config())) {
        return;
    }
    const cxxime::Engine& engine = *entry.engine;
    const bool pinyin = engine.context().composition_scheme() == cxxime::CompositionScheme::kPinyin;
    const std::string notice = entry.plugin_notices->text(entry.resources.runtime->config(), pinyin && !engine.jyutping_input(),
                                                          engine.jyutping_input(), &entry.plugin_told);
    if (!notice.empty()) put_notice(notice, page);
}

// 混输's line: every answer while it is open carries it (one without a composition ends the program's).
void fill_mixed_presentation(const SessionEntry& entry, ProcessKeyResult& result) {
    const MixedSession::Shown shown = entry.mixed->shown();
    result.preedit = shown.text;
    result.preedit_cursor = shown.caret;
    if ((entry.client_capabilities & cxxime::kClientCapabilitySegmentedPreeditPresentation) == 0) {
        result.focused_preedit_start_bytes = result.focused_preedit_end_bytes = shown.text.size();
    } else if (shown.focus.end > shown.focus.begin) {
        result.focused_preedit_start_bytes = shown.focus.begin;
        result.focused_preedit_end_bytes = shown.focus.end;
    } else {
        result.focused_preedit_start_bytes = 0;
        result.focused_preedit_end_bytes = shown.text.size();
    }
    result.presentation = entry.mixed->page();
    if (entry.word_editing()) {
        result.preedit_presentation_flags |=
            cxxime::preedit_presentation_flag(cxxime::PreeditPresentationFlag::Sentence);
    }
}

bool private_candidates(const cxxime::Context& context) {
    const auto has_phrase = [](const auto& entries) {
        return std::any_of(entries.begin(), entries.end(), [](const auto& entry) {
            // #145 uses the no-learning phrase path for the user's own keys.
            // Showing those same keys reveals no stored phrase or private follower.
            return !entry.raw_input && entry.candidate.source == cxxime::CandidateSource::kPhrase;
        });
    };
    const auto& panel = context.expanded_panel();
    return has_phrase(context.translation().entries) || (panel.open && has_phrase(panel.cells));
}

void fill_session_presentation(SessionEntry& entry, ProcessKeyResult& result) {
    const cxxime::Context& context = entry.engine->context();
    // A refresh or a mouse action may reveal a private candidate without a key.
    if (entry.input_open && private_candidates(context)) entry.input_private = true;
    result.composing = entry.composing();
    result.candidate_revision = entry.candidate_revision;
    result.ime_status = entry.ime_status;
    result.long_text = (entry.client_capabilities & cxxime::kClientCapabilityLongText) != 0;
    if (entry.mixed->composing()) {
        fill_mixed_presentation(entry, result);
        return;
    }
    if (!result.composing) {
        if (!entry.scheme_notice_shown.empty()) {  // shown in a composition that ended: not again
            entry.scheme_notice_done = std::move(entry.scheme_notice_shown);
            entry.scheme_notice_shown.clear();
        }
        entry.plugin_told.reset();
        return;
    }
    std::size_t focused_input_bytes = context.active_input().size();
    std::string preferred_syllables;
    const std::vector<std::size_t>* word_boundaries = nullptr;  // F2: the candidate's own pieces
    const std::vector<std::size_t>* corrected_keys = nullptr;   // issue #64: keys read as others
    bool has_focused_selection = false;
    const bool supports_segmented_preedit =
        (entry.client_capabilities & cxxime::kClientCapabilitySegmentedPreeditPresentation) != 0;
    bool decorate_boundaries = supports_segmented_preedit &&
        context.composition_scheme() == cxxime::CompositionScheme::kPinyin;
    // The highlighted candidate: the expanded panel's when it is on a later one (issue #69).
    const cxxime::CandidateEntry* highlighted = context.highlighted_entry();
    if (highlighted) {
        if (const auto* action =
                std::get_if<cxxime::TextSelectionAction>(&highlighted->selection)) {
            focused_input_bytes = action->consumed_input_bytes;
            has_focused_selection = true;
            if (action->primary_variant < action->variants.size()) {
                preferred_syllables = action->variants[action->primary_variant].syllables;
            }
            if (!action->preedit_boundaries.empty()) word_boundaries = &action->preedit_boundaries;
            corrected_keys = &action->corrected_keys;
        }
    }
    // Issue #96: no character has a code typed inside the input. The clients know an error at the end of the
    // preedit only (AuxSuffix), so it runs from the last such code on, as typed: they may commit that text.
    const cxxime::ActiveSegment& active = context.composition().active();
    // The one typed last when it is known.
    const cxxime::AuxMark* wrong_mark = active.correction ? active.mark_at(active.correction->at) : nullptr;
    if (!wrong_mark && !active.aux_active && !active.aux_marks.empty()) wrong_mark = &active.aux_marks.back();
    const bool slot_error = context.aux_error() && wrong_mark;
    decorate_boundaries = decorate_boundaries && !slot_error;
    // #152: the unconfirmed part keeps its four-key boundaries even when a partial candidate
    // is highlighted, or when an unfinished/invalid group has no candidate. The same wire marks
    // as for pinyin preserve all byte offsets and let older clients recover unspaced raw input.
    const bool table = context.composition_scheme() == cxxime::CompositionScheme::kWubi &&
                       entry.resources.runtime;
    std::vector<std::size_t> wubi_groups;
    if (table && supports_segmented_preedit && entry.resources.runtime->config().wubi_sentence_input() &&
        !active.phrase_gathered() && active.input.size() > cxxime::kMaxWubiCodeLength) {
        wubi_groups = cxxime::wubi_group_starts(active.input);
        word_boundaries = &wubi_groups;
        decorate_boundaries = true;
    }
    const cxxime::PinyinResourceSet* pinyin_resources = entry.engine->active_pinyin_resources();
    cxxime::CompositionPresentation composition = cxxime::derive_composition_presentation(
        context.composition(), pinyin_resources, focused_input_bytes, decorate_boundaries,
        preferred_syllables,
        pinyin_resources && pinyin_resources->kind() == cxxime::PinyinSchemeKind::kShuangpin,
        !entry.resources.runtime || entry.resources.runtime->pinyin_query_policy().enable_fuzzy,
        entry.resources.runtime ? entry.resources.runtime->pinyin_query_policy().fuzzy_groups
                                : cxxime::kAllFuzzyGroups,
        word_boundaries,
        // F1: uppercase aux letters (shiR) are the aux suffix like `r (user 2026-12-09).
        entry.engine->typed_aux_input_bytes(), corrected_keys, context.word_spacing().on);
    if (slot_error) {
        composition.aux_suffix_bytes = active.typed_text().size() -
                                       (active.typed_offset(wrong_mark->at) - wrong_mark->text().size());
    }
    // Issue #76: a table with key names shows its code by them (倉頡 ab as 日月).
    const bool editing_wubi = table && entry.engine->show_wubi_edit(composition);
    if (editing_wubi) {
        decorate_boundaries = false;
        has_focused_selection = true;
    } else if (table && wubi_groups.empty()) {
        cxxime::show_table_key_names(composition, context.composition(),
                                     cxxime::table_keys(entry.resources.runtime->config()));
    }
    // Issue #62 Z4: zhuyin shows its symbols and the sentence, not the pinyin it types.
    if (entry.engine->zhuyin_input()) {
        decorate_boundaries = false;
        cxxime::show_zhuyin(composition, context);
    }
    result.preedit = composition.display_preedit;
    result.preedit_cursor = composition.display_cursor_bytes;
    result.converted_prefix_bytes = composition.display_converted_prefix_bytes;
    result.focused_preedit_start_bytes = composition.focused_preedit_start_bytes;
    result.focused_preedit_end_bytes = composition.focused_preedit_end_bytes;
    result.corrected_keys = std::move(composition.corrected_keys);
    result.preedit_presentation_flags = decorate_boundaries
            ? cxxime::preedit_presentation_flag(
                cxxime::PreeditPresentationFlag::SyllableBoundaries)
            : 0;
    if (context.translation().letter_labels) {
        result.preedit_presentation_flags |=
            cxxime::preedit_presentation_flag(cxxime::PreeditPresentationFlag::LetterLabels);
    }
    // PR #88: English begun by Shift+letter without candidates has no window (an older DLL: as before).
    if (entry.engine->composition_only() &&
        (entry.client_capabilities & cxxime::kClientCapabilityCompositionOnly) != 0) {
        result.preedit_presentation_flags |=
            cxxime::preedit_presentation_flag(cxxime::PreeditPresentationFlag::CompositionOnly);
    }
    // Keep the sentence visible when browsing one group's alternatives, even in preview mode.
    if ((editing_wubi || (context.composing_zhuyin() && context.zhuyin.edited())) &&
        (entry.client_capabilities & cxxime::kClientCapabilityWordEditing) != 0) {
        result.preedit_presentation_flags |=
            cxxime::preedit_presentation_flag(cxxime::PreeditPresentationFlag::Sentence);
    }
    // Aux codes: an older TSF DLL rejects flags it does not know; it sees the suffix as text.
    // The lead key's suffix and the uppercase aux letters alike: AuxError greys the list and draws
    // the letters in the error colour (Context::aux_error, kept on later pages: Engine::paging_aux_state).
    if (composition.aux_suffix_bytes != 0 &&
        (entry.client_capabilities & cxxime::kClientCapabilityAuxCode) != 0) {
        result.aux_suffix_bytes = composition.aux_suffix_bytes;
        result.preedit_presentation_flags |=
            cxxime::preedit_presentation_flag(cxxime::PreeditPresentationFlag::AuxSuffix);
        if (context.aux_error()) {
            result.preedit_presentation_flags |=
                cxxime::preedit_presentation_flag(cxxime::PreeditPresentationFlag::AuxError);
        }
    }
    if (!supports_segmented_preedit) {
        result.focused_preedit_start_bytes = result.preedit.size();
        result.focused_preedit_end_bytes = result.preedit.size();
    } else if (!has_focused_selection) {
        // Up to the aux suffix, if any (the lead key and letters are never the focus).
        const std::size_t focus_end = result.preedit.size() - composition.aux_suffix_bytes;
        result.focused_preedit_start_bytes = context.translation().entries.empty()
            ? result.converted_prefix_bytes
            : focus_end;
        result.focused_preedit_end_bytes = focus_end;
    }
    result.presentation = entry.engine->presentation_page();
    add_glosses(entry, result.presentation);
    add_aux_code_hints(entry, result.presentation);
    add_plugin_notice(entry, result.presentation);
    add_scheme_notice(entry, result.presentation);
}

// ImeStatus::shuangpin_scheme() of the scheme the runtime loaded: 0-5 built in, 7 imported
// (kCustomShuangpinSchemeIndex; its name comes with GET_SCHEME_NAME); the configured one when
// none is loaded.
uint32_t loaded_shuangpin_index(const cxxime::EngineRuntimeState* runtime) {
    if (!runtime) return cxxime::shuangpin_scheme_index(cxxime::kDefaultShuangpinScheme);
    const auto& resources = runtime->shuangpin_resources_ptr();
    return cxxime::shuangpin_scheme_index(resources ? resources->scheme_id()
                                                    : runtime->config().shuangpin_scheme);
}

// Issue #62: the method id of a Chinese input mode and pinyin style ("full", "shuangpin", "wubi").
std::string chinese_method_id(cxxime::InputMode mode, cxxime::PinyinStyle style) {
    if (mode == cxxime::InputMode::WUBI) return "wubi";
    return style == cxxime::PinyinStyle::kShuangpin ? "shuangpin" : "full";
}

// Issue #76: a table method with its own dictionary (every table method but Simplified Wubi 86).
bool opens_own_table(cxxime::Language chinese, const std::string& method) {
    return cxxime::is_table_method(method) && !(chinese == cxxime::Language::kHans && method == "wubi");
}

// Saves what a dictionary keeps of the user (words, picks, removed entries).
bool save_dict_user_data(cxxime::Dict& dict) {
    const bool words = dict.save_user_dict();
    const bool picks = dict.save_candidate_preferences();
    const bool disabled = dict.save_disabled_system_entries();
    return words && picks && disabled;
}

// The method after `now` among `methods` (around to the first); `now` not among them: the first.
std::string next_method(const std::vector<std::string>& methods, const std::string& now) {
    const auto it = std::find(methods.begin(), methods.end(), now);
    if (it == methods.end() || it + 1 == methods.end()) return methods.front();
    return *(it + 1);
}

// 混输's script in the settings (languages.mixed.input_style).
cxxime::Language saved_mixed_script(const cxxime::Config& config) {
    return cxxime::parse_language_id(config.input_methods.mixed_input_style).value_or(cxxime::Language::kHans);
}

cxxime::InputMode next_input_mode(cxxime::InputMode mode) {
    return mode == cxxime::InputMode::PINYIN ? cxxime::InputMode::WUBI
                                             : cxxime::InputMode::PINYIN;
}

bool load_spelling_resources(const cxxime::DictionaryManifest& manifest,
                             const cxxime::PinyinSchemeDescriptor& scheme,
                             std::shared_ptr<const cxxime::PinyinResourceSet>& resources) {
    const std::string spellings_path = manifest_role_path(manifest, scheme.manifest_role);
    auto loaded = cxxime::PinyinResourceSet::create(
        scheme.id, scheme.kind, spellings_path, cxxime::PinyinSpellingRequirement::kRequired);
    if (!loaded) {
        CXXIME_LOG(L"SharedResources: %S spellings load FAILED", scheme.id);
        return false;
    }
    resources = std::move(loaded);
    return true;
}

// The spelling table of shuangpin scheme `scheme_id` (engine.shuangpin_scheme): F8, the scheme
// pack it names compiled in memory (a built-in one in <data>\schemes\shuangpin, an imported
// "custom:<id>" one in <user data>\schemes\shuangpin), Xiaohe when that pack fails (the
// configuration is left as it is); without any pack installed, the bundle's .spellings.bin as
// before F8. Null (shuangpin then reads as full pinyin) when there is neither.
std::shared_ptr<const cxxime::PinyinResourceSet>
load_shuangpin_resources(const cxxime::DictionaryManifest& manifest, const std::string& scheme_id) {
    std::vector<std::string> syllabary;
    if (cxxime::read_syllabary_file(manifest_role_path(manifest, "pinyin_spellings"), &syllabary)) {
        const cxxime::ShuangpinLoadResult pack =
            cxxime::load_shuangpin_pack(scheme_id, cxxime::default_shuangpin_roots(), syllabary);
        if (pack.fell_back) {
            cxxime::log_problem("config", "shuangpin scheme " + pack.requested + " cannot be loaded (" +
                                              pack.error + "); using " + pack.resources->scheme_id());
        }
        if (pack.resources) return pack.resources;
    }
    const auto& scheme = cxxime::resolve_shuangpin_scheme(scheme_id);
    std::string error;
    std::shared_ptr<const cxxime::PinyinResourceSet> resources;
    if (!cxxime::validate_dictionary_manifest_files(manifest, {scheme.manifest_role}, &error) ||
        !load_spelling_resources(manifest, scheme, resources)) {
        CXXIME_LOG(L"SharedResources: %S spellings unavailable: %S", scheme.id, error.c_str());
        return nullptr;
    }
    return resources;
}

bool load_dictionary_resources(const std::string& manifest_path, const std::string& pinyin_scheme,
                               const cxxime::Config& config, DictionaryResources& out) {
    const auto& scheme = cxxime::resolve_pinyin_scheme(pinyin_scheme);
    const std::vector<std::string> runtime_dictionary_roles = {
        "pinyin_dict",
        "pinyin_idx",
        scheme.manifest_role,
        "pinyin_topn",
        "wubi_dict",
        "wubi_prefix_index",
    };
    cxxime::DictionaryManifest manifest;
    std::string manifest_error;
    if (!cxxime::load_dictionary_manifest(manifest_path, manifest, &manifest_error)) {
        CXXIME_LOG(L"SharedResources: manifest load FAILED: %S", manifest_error.c_str());
        return false;
    }
    if (!cxxime::validate_dictionary_manifest_files(
            manifest, runtime_dictionary_roles, &manifest_error)) {
        CXXIME_LOG(L"SharedResources: manifest validate FAILED: %S", manifest_error.c_str());
        return false;
    }

    std::string dict_path = manifest_role_path(manifest, "pinyin_dict");
    std::string dict_idx_path = manifest_role_path(manifest, "pinyin_idx");
    std::string topn_path = manifest_role_path(manifest, "pinyin_topn");
    std::string wubi_dict_path = manifest_role_path(manifest, "wubi_dict");
    std::string wubi_prefix_index_path =
        manifest_role_path(manifest, "wubi_prefix_index");

    auto loaded_dict = std::make_shared<cxxime::Dict>(cxxime::UserDictKind::PINYIN);
    std::string user_dict_path = user_dict_path_for(cxxime::UserDictKind::PINYIN);
    if (!loaded_dict->open_bundle(dict_path, user_dict_path, dict_idx_path, topn_path)) {
        CXXIME_LOG(L"SharedResources: dict.open FAILED");
        return false;
    }
    if (!loaded_dict->load_candidate_preferences(
            candidate_preference_path_for(cxxime::UserDictKind::PINYIN))) {
        CXXIME_LOG(L"SharedResources: pinyin candidate preferences load FAILED");
        return false;
    }
    if (!loaded_dict->load_manual_candidate_order(
            manual_candidate_order_path_for(cxxime::UserDictKind::PINYIN))) {
        CXXIME_LOG(L"SharedResources: pinyin manual candidate order load FAILED");
        return false;
    }
    if (!loaded_dict->load_disabled_system_entries(
            disabled_system_lexicon_path_for(cxxime::UserDictKind::PINYIN))) {
        CXXIME_LOG(L"SharedResources: disabled pinyin entries load FAILED");
        return false;
    }
    // The fuzzy pinyin picks per group (fuzzy_pinyin.h); an unreadable file starts with none.
    if (!loaded_dict->fuzzy_picks().load(cxxime::user_data_path(kFuzzyLearningFile))) {
        CXXIME_LOG(L"%s", L"SharedResources: fuzzy pinyin picks unreadable, starting with none");
    }
    // The inputs not to correct again (issue #64, typo_suppressions.h); unreadable: none.
    if (!loaded_dict->typo_suppressions().load(cxxime::user_data_path(kTypoLearningFile))) {
        CXXIME_LOG(L"%s", L"SharedResources: typo suppressions unreadable, starting with none");
    }

    std::shared_ptr<const cxxime::PinyinResourceSet> loaded_pinyin_resources;
    if (!load_spelling_resources(manifest, scheme, loaded_pinyin_resources)) {
        return false;
    }

    auto loaded_wubi_dict = std::make_shared<cxxime::Dict>(cxxime::UserDictKind::WUBI);
    if (!loaded_wubi_dict->open_wubi_bundle(
            wubi_dict_path, user_dict_path_for(cxxime::UserDictKind::WUBI),
            wubi_prefix_index_path)) {
        CXXIME_LOG(L"SharedResources: required Wubi resources load FAILED");
        return false;
    }
    if (!loaded_wubi_dict->load_candidate_preferences(
            candidate_preference_path_for(cxxime::UserDictKind::WUBI))) {
        CXXIME_LOG(L"SharedResources: Wubi candidate preferences load FAILED");
        return false;
    }
    if (!loaded_wubi_dict->load_manual_candidate_order(
            manual_candidate_order_path_for(cxxime::UserDictKind::WUBI))) {
        CXXIME_LOG(L"SharedResources: Wubi manual candidate order load FAILED");
        return false;
    }
    if (!loaded_wubi_dict->load_disabled_system_entries(
            disabled_system_lexicon_path_for(cxxime::UserDictKind::WUBI))) {
        CXXIME_LOG(L"SharedResources: disabled Wubi entries load FAILED");
        return false;
    }
    CXXIME_LOG(L"SharedResources: wubi dict loaded");
    // Wubi 86's own words (造词, table_words.h).
    {
        auto words = std::make_shared<cxxime::TableWords>(
            cxxime::user_data_path(cxxime::table_user_files(cxxime::Language::kHans, "wubi").words.c_str()),
            cxxime::table_words_encoder("wubi", nlohmann::json::object()));
        words->refresh(*loaded_wubi_dict);
        loaded_wubi_dict->set_table_words(std::move(words));
    }

    out.dict = std::move(loaded_dict);
    out.wubi_dict = std::move(loaded_wubi_dict);
    out.pinyin_resources = std::move(loaded_pinyin_resources);
    out.shuangpin_resources = load_shuangpin_resources(manifest, config.shuangpin_scheme);
    out.dict_path = dict_path;
    out.wubi_dict_path = std::move(wubi_dict_path);
    out.manifest_path = manifest_path;
    return true;
}

// Issue #62 P16: the Traditional pinyin dictionary (pinyin-hant.*) with its user files (_hant),
// sharing the fuzzy pinyin and typo learning of `simplified`; null when it cannot be opened.
// Its 字形 is set by the caller (Dict::set_hant_forms).
std::shared_ptr<cxxime::Dict> load_hant_pinyin_dict(const cxxime::DictionaryManifest& manifest,
                                                   const cxxime::Dict& simplified) {
    constexpr auto kHant = cxxime::Language::kHant;
    constexpr auto kPinyin = cxxime::UserDictKind::PINYIN;
    auto dict = std::make_shared<cxxime::Dict>(kPinyin);
    dict->share_fuzzy_and_typo_learning(simplified);
    if (!dict->open_bundle(manifest_role_path(manifest, "pinyin_hant_dict"), user_dict_path_for(kPinyin, kHant),
                           manifest_role_path(manifest, "pinyin_hant_idx"),
                           manifest_role_path(manifest, "pinyin_hant_topn")) ||
        !dict->load_candidate_preferences(candidate_preference_path_for(kPinyin, kHant)) ||
        !dict->load_manual_candidate_order(manual_candidate_order_path_for(kPinyin, kHant)) ||
        !dict->load_disabled_system_entries(disabled_system_lexicon_path_for(kPinyin, kHant))) {
        cxxime::log_problem("dictionary", "the Traditional pinyin dictionary cannot be opened");
        return nullptr;
    }
    CXXIME_LOG(L"%s", L"SharedResources: Traditional pinyin dictionary loaded");
    return dict;
}

// Issue #62 J4: 粵拼's dictionary (jyutping_dict / _idx / _topn) with its user files (_jyutping);
// null when it cannot be opened. Its fuzzy pinyin and typo learning are its own (none is learned:
// the lazy pairs cost jyutping.lazy_penalty). Its 字形 is set by the caller.
std::shared_ptr<cxxime::Dict> load_jyutping_dict(const cxxime::DictionaryManifest& manifest) {
    auto dict = std::make_shared<cxxime::Dict>(cxxime::UserDictKind::PINYIN);
    if (!dict->open_bundle(manifest_role_path(manifest, "jyutping_dict"), jyutping_file_path("user"),
                           manifest_role_path(manifest, "jyutping_idx"),
                           manifest_role_path(manifest, "jyutping_topn")) ||
        !dict->load_candidate_preferences(jyutping_file_path("learning")) ||
        !dict->load_manual_candidate_order(jyutping_file_path("candidate_order")) ||
        !dict->load_disabled_system_entries(jyutping_file_path("disabled"))) {
        cxxime::log_problem("dictionary", "the jyutping dictionary cannot be opened");
        return nullptr;
    }
    CXXIME_LOG(L"%s", L"SharedResources: jyutping dictionary loaded");
    return dict;
}

// The 字形 of `variant_id` (languages.zh_hant.variant) with the manifest's regional weights. The converter for 通用
// too: the language model knows words in Taiwan's forms only (HantForms::taiwan).
std::shared_ptr<const cxxime::HantForms> load_hant_forms(const cxxime::DictionaryManifest& manifest,
                                                         const std::string& variant_id) {
    const cxxime::Variant variant = cxxime::parse_variant(variant_id).value_or(cxxime::Variant::kGeneric);
    return cxxime::HantForms::load(variant, manifest_role_path(manifest, "pinyin_hant_regions"),
                                   cxxime::ScriptConverter::shared());
}

// The punctuation table with Settings' custom punctuation (issue #43); none without the table.
std::shared_ptr<const cxxime::PunctMapping> custom_punctuation(
    const std::shared_ptr<const cxxime::PunctMapping>& table, const cxxime::Config& config) {
    if (!table) return nullptr;
    return std::make_shared<cxxime::PunctMapping>(
        cxxime::apply_punctuation_config(*table, config.punctuation));
}

// Issue #62: Traditional's own table (「」『』 by default) with the user's Traditional keys.
std::shared_ptr<const cxxime::PunctMapping> custom_hant_punctuation(
    const std::shared_ptr<const cxxime::PunctMapping>& table, const cxxime::Config& config) {
    if (!table) return nullptr;
    return std::make_shared<cxxime::PunctMapping>(
        cxxime::language_punctuation(*table, config, cxxime::Language::kHant));
}

// English's own table (every key itself by default) with the user's English keys.
std::shared_ptr<const cxxime::PunctMapping> custom_english_punctuation(
    const std::shared_ptr<const cxxime::PunctMapping>& table, const cxxime::Config& config) {
    if (!table) return nullptr;
    return std::make_shared<cxxime::PunctMapping>(
        cxxime::language_punctuation(*table, config, cxxime::Language::kEnglish));
}

std::shared_ptr<const cxxime::SymbolTable> load_symbol_table(const std::string& path) {
    auto table = std::make_shared<cxxime::SymbolTable>();
    if (!table->load(path)) {
        CXXIME_LOG(L"SharedResources: symbol table not found or invalid: %S", path.c_str());
        return nullptr;
    }
    CXXIME_LOG(L"SharedResources: symbol table loaded");
    return table;
}

}  // anonymous namespace

bool SharedResources::load(const std::string& dict_path,
                           const std::shared_ptr<const cxxime::Config>& loaded_config) {
    if (!loaded_config) {
        return false;
    }
    std::string manifest_path = cxxime::dictionary_manifest_path_for_dict(dict_path);
    DictionaryResources dictionaries;
    if (!load_dictionary_resources(manifest_path, loaded_config->pinyin_scheme,
                                   *loaded_config, dictionaries))
        return false;

    // Load punctuation mapping (non-fatal)
    std::shared_ptr<const cxxime::PunctMapping> loaded_punct_table =
        cxxime::load_punctuation_file(cxxime::data_path("punctuation.json"));
    auto loaded_symbol_table = load_symbol_table(cxxime::data_path("symbols.json"));
    // English word mode learning (corrections picked, words kept as typed); process-wide.
    if (!cxxime::EnglishLearning::open_shared(cxxime::user_data_path("learning_english.json"))) {
        CXXIME_LOG(L"%s", L"SharedResources: English learning file unreadable, starting empty");
    }
    auto loaded_runtime = cxxime::EngineRuntimeState::create(
        *loaded_config, dictionaries.dict, dictionaries.wubi_dict,
        dictionaries.pinyin_resources, loaded_symbol_table, dictionaries.shuangpin_resources);
    if (!loaded_runtime) {
        return false;
    }
    auto loaded_manifest = std::make_shared<cxxime::DictionaryManifest>();
    cxxime::load_dictionary_manifest(dictionaries.manifest_path, *loaded_manifest);  // read just now

    {
        std::lock_guard<std::mutex> lock(mutex);
        manifest = std::move(loaded_manifest);
        tables.clear();
        hant_dict.reset();
        hant_failed = false;
        jyutping_dict.reset();
        jyutping_resources.reset();
        jyutping_failed = false;
        this->dict_path = std::move(dictionaries.dict_path);
        wubi_dict_path = std::move(dictionaries.wubi_dict_path);
        this->manifest_path = std::move(dictionaries.manifest_path);
        runtime = std::move(loaded_runtime);
        punct_mapping = custom_punctuation(loaded_punct_table, *loaded_config);
        punct_mapping_hant = custom_hant_punctuation(loaded_punct_table, *loaded_config);
        punct_mapping_en = custom_english_punctuation(loaded_punct_table, *loaded_config);
        punct_table = std::move(loaded_punct_table);
        pending_runtime.reset();
        method_runtimes.clear();
        ++generation;
    }

    return true;
}

SharedResourceSnapshot SharedResources::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex);
    SharedResourceSnapshot s;
    s.runtime = runtime;
    s.punct_mapping = punct_mapping;
    s.punct_mapping_en = punct_mapping_en;
    return s;
}

SharedResourceSnapshot SharedResources::snapshot_for(cxxime::Language chinese,
                                                     const std::string& method) {
    // A table method types with its own dictionary and the table's keys (opened before the lock).
    const std::shared_ptr<const cxxime::LoadedTable> table =
        opens_own_table(chinese, method) ? table_for(chinese, method) : nullptr;
    // Traditional pinyin (and zhuyin, Z7) types with the Traditional dictionary in that method's 字形,
    // 粵拼 with its own dictionary and spellings (J4); both opened before the lock too. A Traditional
    // table's temporary pinyin looks its characters up in the Traditional dictionary as well.
    const bool jyutping = chinese == cxxime::Language::kHant && method == "jyutping";
    const bool hant_pinyin = chinese == cxxime::Language::kHant && !opens_own_table(chinese, method) && !jyutping;
    const bool hant_table = chinese == cxxime::Language::kHant && table != nullptr;
    const std::shared_ptr<cxxime::Dict> hant = hant_pinyin || hant_table ? hant_pinyin_dict(method) : nullptr;
    const std::shared_ptr<cxxime::Dict> jyutping_words = jyutping ? jyutping_pinyin_dict() : nullptr;
    std::unique_lock<std::mutex> lock(mutex);
    SharedResourceSnapshot s;
    s.runtime = runtime;
    // Traditional's punctuation is its own table (issue #62).
    s.punct_mapping = chinese == cxxime::Language::kHant ? punct_mapping_hant : punct_mapping;
    s.punct_mapping_en = punct_mapping_en;
    // The loaded runtime is Simplified full pinyin's when its saved style is full pinyin too (else
    // its own style would end a composition kept across the switch).
    const bool loaded_is_full = runtime && runtime->config().input_mode == 0 &&
                                runtime->config().pinyin_style == cxxime::PinyinStyle::kFull;
    if (!runtime || (chinese == cxxime::Language::kHans && method == "full" && loaded_is_full)) return s;
    if (opens_own_table(chinese, method) && !table) return s;  // not usable: never switched to
    if (hant_pinyin && !hant) return s;  // Traditional not usable: never switched to
    if (jyutping && (!jyutping_words || !jyutping_resources)) return s;  // as above
    const std::shared_ptr<cxxime::Dict> words = jyutping ? jyutping_words : hant;
    const std::string key = std::string(cxxime::language_id(chinese)) + "/" + method;
    std::shared_ptr<const cxxime::EngineRuntimeState> made = method_runtimes[key];
    if (made && table && made->wubi_dict_ptr() != table->dict) made.reset();  // the table was opened again
    if (made && words && made->pinyin_dict_ptr() != words) made.reset();  // the dictionary was opened again
    if (!made) {
        const std::shared_ptr<const cxxime::EngineRuntimeState> loaded = runtime;
        const std::shared_ptr<const cxxime::PinyinResourceSet> spellings =
            jyutping ? jyutping_resources : loaded->pinyin_resources_ptr();
        const std::string current_manifest_path = manifest_path;
        lock.unlock();
        cxxime::Config config = table ? cxxime::table_method_config(loaded->config(), chinese, method, *table)
                                      : cxxime::method_config(loaded->config(), chinese, method);
        // The loaded spellings are those of Simplified's shuangpin scheme; Traditional can have its own.
        std::shared_ptr<const cxxime::PinyinResourceSet> shuangpin = loaded->shuangpin_resources_ptr();
        const std::string scheme = cxxime::normalize_shuangpin_scheme_ref(config.shuangpin_scheme);
        cxxime::DictionaryManifest manifest;
        if (chinese == cxxime::Language::kHant && method == "shuangpin" &&
            scheme != cxxime::normalize_shuangpin_scheme_ref(loaded->config().shuangpin_scheme) &&
            cxxime::load_dictionary_manifest(current_manifest_path, manifest, nullptr)) {
            shuangpin = load_shuangpin_resources(manifest, scheme);
        }
        made = cxxime::EngineRuntimeState::create(
            std::move(config), words ? words : loaded->pinyin_dict_ptr(),
            table ? table->dict : loaded->wubi_dict_ptr(), spellings, loaded->symbol_table_ptr(), std::move(shuangpin));
        lock.lock();
        // Other settings were loaded meanwhile: this one belongs to them no more, but the session that asked gets it (the
        // new settings are applied to every session).
        if (made && runtime == loaded) method_runtimes[key] = made;
    }
    if (made) s.runtime = made;  // else (never expected) the loaded settings
    return s;
}

std::shared_ptr<cxxime::Dict> SharedResources::dict_for_kind(cxxime::UserDictKind kind) const {
    std::lock_guard<std::mutex> lock(mutex);
    return dict_for_kind_locked(kind);
}

std::shared_ptr<cxxime::Dict> SharedResources::dict_for(cxxime::UserDictKind kind, cxxime::Language script) {
    if (script != cxxime::Language::kHant) return dict_for_kind(kind);
    if (kind == cxxime::UserDictKind::PINYIN) return hant_pinyin_dict();
    const auto table = table_for(script, "wubi");
    return table ? table->dict : nullptr;
}

std::shared_ptr<cxxime::Dict> SharedResources::hant_pinyin_dict(const std::string& method) {
    std::lock_guard<std::mutex> load_lock(hant_load_mutex);
    if (!method.empty()) hant_forms_method = method;
    std::shared_ptr<const cxxime::EngineRuntimeState> current;
    std::shared_ptr<const cxxime::DictionaryManifest> current_manifest;
    std::shared_ptr<cxxime::Dict> dict;
    std::string variant;
    {
        std::lock_guard<std::mutex> lock(mutex);
        current = runtime;
        current_manifest = manifest;
        dict = hant_dict;
        variant = hant_variant;
        if (!dict && hant_failed) return nullptr;
    }
    if (!current || !current_manifest) return nullptr;
    if (!cxxime::hant_wanted(current->config()) || !cxxime::hant_ready(*current_manifest)) return nullptr;
    if (!dict) {
        dict = load_hant_pinyin_dict(*current_manifest, current->pinyin_dict());
    }
    // Zhuyin's tone table (issue #62 Z2, optional role), read once per manifest and only while zhuyin is
    // ticked (impl_zhuyin_jyutping §5): without it tones filter nothing.
    const bool zhuyin = dict && cxxime::hant_method_wanted(current->config(), "zhuyin");
    if (!zhuyin) {
        zhuyin_tones_manifest.reset();
        cxxime::ZhuyinTones::set_shared(nullptr);
    } else if (zhuyin_tones_manifest != current_manifest) {
        zhuyin_tones_manifest = current_manifest;
        cxxime::ZhuyinTones::set_shared(
            cxxime::ZhuyinTones::load(manifest_role_path(*current_manifest, "zhuyin_tones")));
    }
    // The 字形 of the method typed with (zhuyin's "auto" is 台灣, the pinyin methods' the Windows one).
    const std::string wanted = cxxime::hant_variant_for(current->config().input_methods, hant_forms_method);
    if (dict && (!dict->hant_forms() || variant != wanted)) {
        dict->set_hant_forms(load_hant_forms(*current_manifest, wanted));
        variant = wanted;
    }
    std::lock_guard<std::mutex> lock(mutex);
    if (manifest != current_manifest) return nullptr;  // reloaded meanwhile: opened anew next time
    hant_dict = dict;
    hant_variant = variant;
    hant_failed = !dict;
    return dict;
}

std::shared_ptr<cxxime::Dict> SharedResources::open_language_dict(bool jyutping) const {
    std::lock_guard<std::mutex> lock(mutex);
    return jyutping ? jyutping_dict : hant_dict;
}

SharedResources::OpenTableFile SharedResources::open_table_file(const std::string& file_name) const {
    std::lock_guard<std::mutex> lock(mutex);
    for (const auto& [name, slot] : tables) {  // "<language>/<method>"
        const std::size_t slash = name.find('/');
        const auto language = cxxime::parse_language_id(name.substr(0, slash));
        if (!slot.table || !language) continue;
        const cxxime::TableUserFiles files = cxxime::table_user_files(*language, name.substr(slash + 1));
        const auto& dict = slot.table->dict;
        if (file_name == files.user) return {dict, cxxime::LexiconResource::kUserLexicon};
        if (file_name == files.learning) return {dict, cxxime::LexiconResource::kCandidatePreference};
        if (file_name == files.order) return {dict, cxxime::LexiconResource::kManualCandidateOrder};
        if (file_name == files.disabled) return {dict, cxxime::LexiconResource::kDisabledSystemLexicon};
    }
    return {};
}

std::vector<std::shared_ptr<cxxime::Dict>> SharedResources::open_table_dicts() const {
    std::lock_guard<std::mutex> lock(mutex);
    std::vector<std::shared_ptr<cxxime::Dict>> dicts;
    for (const auto& [name, slot] : tables) {
        if (slot.table) dicts.push_back(slot.table->dict);
    }
    return dicts;
}

std::shared_ptr<cxxime::Dict> SharedResources::jyutping_pinyin_dict() {
    std::lock_guard<std::mutex> load_lock(hant_load_mutex);
    std::shared_ptr<const cxxime::EngineRuntimeState> current;
    std::shared_ptr<const cxxime::DictionaryManifest> current_manifest;
    std::shared_ptr<cxxime::Dict> dict;
    std::shared_ptr<const cxxime::PinyinResourceSet> spellings;
    std::string variant;
    {
        std::lock_guard<std::mutex> lock(mutex);
        current = runtime;
        current_manifest = manifest;
        dict = jyutping_dict;
        spellings = jyutping_resources;
        variant = jyutping_variant;
        if (!dict && jyutping_failed) return nullptr;
    }
    if (!current || !current_manifest) return nullptr;
    // Ticked with Traditional (which needs its own data, as for hant_pinyin_dict) or typed in 混输, and in the bundle.
    const cxxime::InputMethodsConfig& methods = current->config().input_methods;
    if (!cxxime::hant_method_wanted(current->config(), "jyutping") || !cxxime::hant_ready(*current_manifest) ||
        !cxxime::jyutping_data_installed(*current_manifest)) {
        return nullptr;
    }
    if (!dict) {
        const cxxime::PinyinSchemeDescriptor* scheme = cxxime::find_pinyin_scheme("jyutping");
        spellings = scheme ? cxxime::PinyinResourceSet::create(
                                 scheme->id, scheme->kind, manifest_role_path(*current_manifest, scheme->manifest_role),
                                 cxxime::PinyinSpellingRequirement::kRequired)
                           : nullptr;
        dict = spellings ? load_jyutping_dict(*current_manifest) : nullptr;
        if (!spellings) cxxime::log_problem("dictionary", "the jyutping spellings cannot be loaded");
        // 粵語口語優先's table (none: nothing is boosted).
        if (dict) {
            cxxime::YueColloquial::set_shared(
                cxxime::YueColloquial::load(manifest_role_path(*current_manifest, "yue_colloquial")));
        }
    }
    const std::string wanted = cxxime::hant_variant_for(methods, "jyutping");
    if (dict && (!dict->hant_forms() || variant != wanted)) {
        dict->set_hant_forms(load_hant_forms(*current_manifest, wanted));
        variant = wanted;
    }
    std::lock_guard<std::mutex> lock(mutex);
    if (manifest != current_manifest) return nullptr;  // reloaded meanwhile: opened anew next time
    jyutping_dict = dict;
    jyutping_resources = dict ? spellings : nullptr;
    jyutping_variant = variant;
    jyutping_failed = !dict;
    return dict;
}

std::shared_ptr<const cxxime::LoadedTable> SharedResources::table_for(cxxime::Language chinese,
                                                                      const std::string& method) {
    if (!opens_own_table(chinese, method)) return nullptr;
    std::lock_guard<std::mutex> load_lock(table_load_mutex);
    const std::string name = std::string(cxxime::language_id(chinese)) + "/" + method;
    std::shared_ptr<const cxxime::EngineRuntimeState> current;
    std::shared_ptr<const cxxime::DictionaryManifest> current_manifest;
    std::shared_ptr<const cxxime::LoadedTable> old;
    std::string key;
    {
        std::lock_guard<std::mutex> lock(mutex);
        current = runtime;
        current_manifest = manifest ? manifest : std::make_shared<cxxime::DictionaryManifest>();
        if (!current) return nullptr;
        if (chinese == cxxime::Language::kHant && !cxxime::hant_wanted(current->config())) return nullptr;
        key = cxxime::table_source_key(current->config(), *current_manifest, chinese, method);
        const auto it = tables.find(name);
        if (it != tables.end() && it->second.source_key == key) return it->second.table;
        if (it != tables.end()) old = it->second.table;
    }
    // Opened from other files now (a table imported again, short_code_first changed): what the
    // old one learned is saved first, so the new one reads it.
    if (old && !save_dict_user_data(*old->dict)) {
        cxxime::log_problem("tables", "cannot save the user files of " + name);
    }
    std::shared_ptr<cxxime::LoadedTable> loaded;
    if (!key.empty()) {
        auto table = std::make_shared<cxxime::LoadedTable>();
        std::string error;
        if (cxxime::load_table(current->config(), *current_manifest, chinese, method, table.get(), &error)) {
            loaded = std::move(table);
            CXXIME_LOG(L"SharedResources: table %S opened", name.c_str());
        } else {
            cxxime::log_problem("tables", name + " cannot be used: " + error);
        }
    }
    std::lock_guard<std::mutex> lock(mutex);
    // The dictionaries were loaded again meanwhile (`tables` emptied): this one, opened from the
    // old manifest and user files, is not kept; the next ask opens the table anew.
    if (manifest == current_manifest) tables[name] = TableSlot{key, loaded};
    return loaded;
}

std::shared_ptr<cxxime::Dict>
SharedResources::dict_for_kind_locked(cxxime::UserDictKind kind) const {
    if (!runtime) {
        return nullptr;
    }
    return kind == cxxime::UserDictKind::WUBI ? runtime->wubi_dict_ptr()
                                              : runtime->pinyin_dict_ptr();
}

bool SharedResources::release_disabled_hant() {
    // Caller holds reload_mutex_. Finish any in-flight opens and keep the dictionaries
    // reachable until the last line has committed and the user's data is on disk.
    std::scoped_lock loaders(hant_load_mutex, table_load_mutex);
    const auto traditional = [](const std::string& key) { return key.rfind("zh_hant/", 0) == 0; };
    std::vector<std::shared_ptr<cxxime::Dict>> dicts;
    {
        std::lock_guard<std::mutex> lock(mutex);
        hant_release_pending = runtime && !cxxime::hant_wanted(runtime->config());
        if (!hant_release_pending) return true;
        if (hant_dict) dicts.push_back(hant_dict);
        if (jyutping_dict) dicts.push_back(jyutping_dict);
        for (const auto& [key, slot] : tables) {
            if (traditional(key) && slot.table) dicts.push_back(slot.table->dict);
        }
    }
    for (const auto& dict : dicts) {
        // Only the cache and this list may own it. An open mixed line keeps its
        // old runtime and can still teach the dictionary when committed.
        if (dict.use_count() > 2) return true;
        if (!save_dict_user_data(*dict)) return false;
    }
    hant_release_pending = false;

    // The marker is still present. Windows must let the installer rename the intact
    // directory before the dictionary monitor can see the removal and trigger a reload.
    std::lock_guard<std::mutex> lock(mutex);
    hant_dict.reset();
    jyutping_dict.reset();
    jyutping_resources.reset();
    hant_failed = jyutping_failed = false;
    zhuyin_tones_manifest.reset();
    cxxime::ZhuyinTones::set_shared(nullptr);
    cxxime::YueColloquial::set_shared(nullptr);
    for (auto it = tables.begin(); it != tables.end();) {
        if (traditional(it->first)) it = tables.erase(it);
        else ++it;
    }
    return true;
}

bool SharedResources::reload_dictionaries() {
    std::string current_manifest_path;
    std::shared_ptr<const cxxime::EngineRuntimeState> current_runtime;
    std::uint64_t base_generation = 0;
    std::shared_ptr<cxxime::Dict> old_dict;
    std::shared_ptr<cxxime::Dict> old_wubi_dict;
    std::vector<std::shared_ptr<const cxxime::LoadedTable>> old_tables;
    std::shared_ptr<cxxime::Dict> old_hant_dict;
    std::shared_ptr<cxxime::Dict> old_jyutping_dict;
    {
        std::lock_guard<std::mutex> lock(mutex);
        old_hant_dict = hant_dict;
        old_jyutping_dict = jyutping_dict;
        current_manifest_path = manifest_path;
        current_runtime = runtime;
        base_generation = generation;
        if (current_runtime) {
            old_dict = current_runtime->pinyin_dict_ptr();
            old_wubi_dict = current_runtime->wubi_dict_ptr();
        }
        for (const auto& [name, slot] : tables) {
            if (slot.table) old_tables.push_back(slot.table);
        }
    }
    if (current_manifest_path.empty() || !current_runtime)
        return false;
    // The tables are opened again when next asked for (their user files read anew).
    for (const auto& table : old_tables) {
        if (!save_dict_user_data(*table->dict)) {
            CXXIME_LOG(L"%s", L"SharedResources: table user data flush before reload FAILED");
            return false;
        }
    }

    // The Traditional dictionary is opened again when next asked for (its user files read anew).
    if (old_hant_dict && !save_dict_user_data(*old_hant_dict)) {
        CXXIME_LOG(L"%s", L"SharedResources: Traditional user data flush before reload FAILED");
        return false;
    }
    if (old_jyutping_dict && !save_dict_user_data(*old_jyutping_dict)) {
        CXXIME_LOG(L"%s", L"SharedResources: jyutping user data flush before reload FAILED");
        return false;
    }
    if ((old_dict && (!old_dict->save_user_dict() ||
                      !old_dict->save_candidate_preferences() ||
                      !old_dict->save_disabled_system_entries())) ||
        (old_wubi_dict && (!old_wubi_dict->save_user_dict() ||
                           !old_wubi_dict->save_candidate_preferences() ||
                           !old_wubi_dict->save_disabled_system_entries()))) {
        CXXIME_LOG(L"%s", L"SharedResources: user data flush before reload FAILED");
        return false;
    }

    DictionaryResources dictionaries;
    if (!load_dictionary_resources(current_manifest_path,
                                   current_runtime->config().pinyin_scheme,
                                   current_runtime->config(), dictionaries))
        return false;
    auto next_runtime = cxxime::EngineRuntimeState::create(
        current_runtime->config(), dictionaries.dict, dictionaries.wubi_dict,
        dictionaries.pinyin_resources, current_runtime->symbol_table_ptr(),
        dictionaries.shuangpin_resources);
    if (!next_runtime) {
        return false;
    }
    auto next_manifest = std::make_shared<cxxime::DictionaryManifest>();
    cxxime::load_dictionary_manifest(dictionaries.manifest_path, *next_manifest);

    {
        std::lock_guard<std::mutex> lock(mutex);
        if (generation != base_generation || runtime != current_runtime) {
            return false;
        }
        runtime = std::move(next_runtime);
        dict_path = std::move(dictionaries.dict_path);
        wubi_dict_path = std::move(dictionaries.wubi_dict_path);
        manifest_path = std::move(dictionaries.manifest_path);
        manifest = std::move(next_manifest);
        tables.clear();
        hant_dict.reset();
        hant_failed = false;
        jyutping_dict.reset();
        jyutping_resources.reset();
        jyutping_failed = false;
        pending_runtime.reset();
        method_runtimes.clear();
        ++generation;
    }

    CXXIME_LOG(L"SharedResources: dictionaries reloaded");
    return true;
}

bool SessionManager::initialize(const std::string& dict_path,
                                const std::shared_ptr<const cxxime::Config>& config) {
    if (!shared_.load(dict_path, config)) {
        return false;
    }
    apply_word_lists();
    cxxime::set_diagnostics_config(config->diagnostics);
    cxxime::QueryTrace::set_enabled(config->diagnostics.trace_mode !=
                                    cxxime::DiagnosticTraceMode::kOff);
    cxxime::ExperienceLog::instance().configure(*config);
    cxxime::ProfileStats::instance().configure(*config);
    MemoryStore::instance().configure(*config);
    MemoryWorker::instance().configure(*config);
    update_mixed_ready();
    reset_global_state(shared_.snapshot());
    configure_app_memory(config->input_methods.memory_scope == "app");
    return true;
}

namespace {

// Global input_state and the per-application rows use the same language fields. Before
// #150 last_chinese could itself be "mixed". Never let that put 混输 back into the round.
void read_languages(const nlohmann::json& row, RememberedInput& state, cxxime::Language language,
                    std::optional<cxxime::Language> last) {
    using Lang = cxxime::Language;
    state.language = language;
    if (language == Lang::kHans || language == Lang::kHant) state.last_chinese = language;
    else if (last == Lang::kHans || last == Lang::kHant) state.last_chinese = *last;
    else if (last == Lang::kMixed) state.last_chinese = Lang::kHans;
    state.mixed_return.reset();  // importing an older file also clears a previous return target
    if (language != Lang::kMixed || !row.contains("mixed_return")) return;
    const auto& back = row.at("mixed_return");
    if (!back.is_object() || !back.contains("language") || !back.at("language").is_string() ||
        !back.contains("full_shape") || !back.at("full_shape").is_boolean() ||
        !back.contains("chinese_punct") || !back.at("chinese_punct").is_boolean()) return;
    const auto to = cxxime::parse_language_id(back.at("language").get<std::string>());
    if (to && *to != Lang::kMixed) {
        state.mixed_return = RememberedInput::MixedReturn{
            *to, back.at("full_shape").get<bool>(), back.at("chinese_punct").get<bool>()};
    }
}

void write_languages(nlohmann::json& row, const RememberedInput& state) {
    row["language"] = std::string(cxxime::language_id(state.language));
    row["last_chinese"] = std::string(cxxime::language_id(state.last_chinese));
    if (state.language == cxxime::Language::kMixed && state.mixed_return) {
        const auto& back = *state.mixed_return;
        row["mixed_return"] = {{"language", std::string(cxxime::language_id(back.language))},
                               {"full_shape", back.full_shape}, {"chinese_punct", back.chinese_punct}};
    }
}

}  // namespace

void SessionManager::read_input_state(const nlohmann::json& j, GlobalVisibleState& state) {
    auto read = [&j](const char* key, bool& value) {
        if (j.contains(key) && j[key].is_boolean()) value = j[key].get<bool>();
    };
    auto read_language = [&j](const char* key) -> std::optional<cxxime::Language> {
        if (!j.contains(key) || !j[key].is_string()) return std::nullopt;
        return cxxime::parse_language_id(j[key].get<std::string>());
    };
    // Issue #62: "language"; a file from before it has only "chinese_mode" (Chinese was
    // Simplified then). A language no longer ticked: align_session_to_global.
    bool chinese_mode = true;
    read("chinese_mode", chinese_mode);
    read_languages(j, state, read_language("language").value_or(
        chinese_mode ? cxxime::Language::kHans : cxxime::Language::kEnglish), read_language("last_chinese"));
    read("chinese_punct", state.chinese_punct);
    read("full_shape", state.full_shape);
}

std::string SessionManager::write_input_state(const GlobalVisibleState& state) {
    nlohmann::json j;
    write_languages(j, state);
    j["chinese_mode"] = state.chinese();  // as older versions read it
    j["chinese_punct"] = state.chinese_punct;
    j["full_shape"] = state.full_shape;
    return j.dump(4);
}

void SessionManager::reset_global_state(const SharedResourceSnapshot& resources) {
    GlobalVisibleState state;
    if (resources.runtime) {
        state.input_mode =
            static_cast<cxxime::InputMode>(resources.runtime->config().input_mode);
        state.english_words = resources.runtime->config().english.word_mode;
        state.pinyin_style = resources.runtime->config().pinyin_style;
        state.hant_method = resources.runtime->config().input_methods.hant_input_style;
        state.hans_table = resources.runtime->config().input_methods.hans_table_style;
        state.mixed_script = saved_mixed_script(resources.runtime->config());
        // Not saved yet: what an older version's initial_state chose (else the defaults).
        state.full_shape = resources.runtime->config().initial_full_shape;
        state.chinese_punct = resources.runtime->config().initial_chinese_punct;
    }
    bool saved = false;
    std::ifstream file(utf8_path_to_wide(input_state_path()), std::ios::binary);
    if (file.is_open()) {
        try {
            const nlohmann::json j = nlohmann::json::parse(file);
            read_input_state(j, state);
            saved = true;
        } catch (const nlohmann::json::exception&) {
            cxxime::log_problem("input_state", "input_state.json is not valid JSON; defaults used");
        }
    }
    std::lock_guard<std::mutex> lock(state_mutex_);
    global_state_ = state;
    input_state_dirty_ = !saved;  // the first save writes the file
}

SessionManager::GlobalVisibleState SessionManager::snapshot_global_state() {
    std::lock_guard<std::mutex> lock(state_mutex_);
    return global_state_;
}

void SessionManager::commit_global_state(GlobalVisibleState next) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    if (next.language != global_state_.language ||
        next.last_chinese != global_state_.last_chinese ||
        next.mixed_return != global_state_.mixed_return ||
        next.chinese_punct != global_state_.chinese_punct ||
        next.full_shape != global_state_.full_shape) {
        input_state_dirty_ = true;
    }
    global_state_ = next;
}

namespace {

using LanguageRecords = std::map<std::string, RememberedInput>;

bool valid_app_key(std::string_view key) {
    return key.size() == 64 && key.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

std::wstring language_file() {
    return utf8_path_to_wide(cxxime::local_data_path("app_languages.json"));
}

// Ignore malformed entries, but don't overwrite a newer format after a downgrade.
bool read_language_records(LanguageRecords& records) {
    std::ifstream file(language_file(), std::ios::binary | std::ios::ate);
    if (!file) return GetFileAttributesW(language_file().c_str()) == INVALID_FILE_ATTRIBUTES;
    if (file.tellg() > std::streamoff(4 * 1024 * 1024)) return false;
    file.seekg(0);
    const auto root = nlohmann::json::parse(file, nullptr, false);
    if (!root.is_object()) return true;
    if (root.contains("version") && root["version"] != 1) return false;
    if (!root.contains("apps") || !root["apps"].is_object()) return true;
    for (const auto& [key, row] : root["apps"].items()) {
        if (!valid_app_key(key) || !row.is_object()) continue;
        try {
            using Lang = cxxime::Language;
            auto language = cxxime::parse_language_id(row.at("language").get<std::string>());
            auto back = cxxime::parse_language_id(row.at("last_chinese").get<std::string>());
            auto mixed = cxxime::parse_language_id(row.at("mixed_script").get<std::string>());
            if (!language || !back || *back == Lang::kEnglish || !mixed || *mixed == Lang::kMixed) continue;
            RememberedInput value;
            read_languages(row, value, *language, *back);
            value.mixed_script = *mixed;
            value.chinese_punct = row.at("chinese_punct").get<bool>();
            value.full_shape = row.at("full_shape").get<bool>();
            value.english_words = row.at("english_words").get<bool>();
            value.input_mode = row.at("table").get<bool>() ? cxxime::InputMode::WUBI : cxxime::InputMode::PINYIN;
            value.pinyin_style = row.at("shuangpin").get<bool>() ? cxxime::PinyinStyle::kShuangpin
                                                               : cxxime::PinyinStyle::kFull;
            value.hans_table = row.at("hans_table").get<std::string>();
            value.hant_method = row.at("hant_method").get<std::string>();
            if (!cxxime::is_table_method(value.hans_table) || value.hans_table.size() > 256 ||
                value.hant_method.size() > 256) continue;
            records[key] = std::move(value);
        } catch (const nlohmann::json::exception&) {
            continue;  // a broken record must not hide other applications
        }
    }
    return true;
}

std::string language_records_json(const LanguageRecords& records) {
    nlohmann::json apps = nlohmann::json::object();
    for (const auto& [key, choice] : records) {
        apps[key] = {{"mixed_script", std::string(cxxime::language_id(choice.mixed_script))},
                     {"chinese_punct", choice.chinese_punct}, {"full_shape", choice.full_shape},
                     {"english_words", choice.english_words}, {"table", choice.input_mode == cxxime::InputMode::WUBI},
                     {"shuangpin", choice.pinyin_style == cxxime::PinyinStyle::kShuangpin},
                     {"hans_table", choice.hans_table}, {"hant_method", choice.hant_method}};
        write_languages(apps[key], choice);
    }
    return nlohmann::json{{"version", 1}, {"apps", std::move(apps)}}.dump();
}

bool save_state_file(const std::wstring& path, const std::string& contents) {
    const std::wstring temporary = path + L".tmp";
    bool written = false;
    HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        DWORD size = 0;
        written = WriteFile(file, contents.data(), static_cast<DWORD>(contents.size()), &size,
                            nullptr) &&
                  size == contents.size() && FlushFileBuffers(file);
        CloseHandle(file);
        written = written && MoveFileExW(temporary.c_str(), path.c_str(),
                                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        if (!written) DeleteFileW(temporary.c_str());
    }
    return written;
}

}  // namespace

void SessionManager::configure_app_memory(bool enabled) {
    if (app_memory_ == enabled) return;
    std::lock_guard<std::mutex> save_lock(save_mutex_);
    LanguageRecords records;
    const bool load = enabled && !app_languages_loaded_;
    const bool writable = !load || read_language_records(records);
    std::lock_guard<std::mutex> lock(state_mutex_);
    if (load) {
        app_languages_ = std::move(records);
        app_languages_loaded_ = true;
        app_languages_writable_ = writable;
    }
    ++global_state_.generation;
    app_memory_ = enabled;
}

bool SessionManager::clear_app_languages() {
    {
        std::lock_guard<std::mutex> save_lock(save_mutex_);
        if (!save_state_file(language_file(), language_records_json({}))) return false;
        std::lock_guard<std::mutex> lock(state_mutex_);
        ++global_state_.generation;
        app_languages_.clear();
        app_languages_loaded_ = app_languages_writable_ = true;
        app_languages_dirty_ = false;
    }
    tell_input_switched();
    return true;
}

void SessionManager::bind_application(uint32_t id, const std::string& key) {
    auto entry = lookup_session(id);
    if (!entry) return;
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (!app_memory_ || entry->app_key == key) return;
    entry->app_key = valid_app_key(key) ? key : std::string();
    entry->temporary_input.reset();
}

namespace {

bool remember_switch(uint64_t flags) {
    return !(flags & cxxime::kAppLanguagePrivate);
}

}  // namespace

// A user switch starts in the visible conversion mode. Never carry a
// private field's temporary choice into a new field.
SessionManager::GlobalVisibleState SessionManager::begin_switch(SessionEntry& entry, bool remember) {
    if (remember && !entry.private_input && !entry.app_key.empty() &&
        entry.temporary_input && !entry.temporary_input->before_conversion) entry.temporary_input.reset();
    return session_state(entry);
}

// Only durable input state belongs to the application. A missing dictionary
// changes what can be typed now, never what goes into the user's next backup.
SessionManager::GlobalVisibleState SessionManager::session_state(const SessionEntry& entry) {
    GlobalVisibleState state;
    bool first = false;
    bool app = false;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        state = global_state_;
        app = app_memory_;
        if (app) {
            const auto found = app_languages_.find(entry.app_key);
            if (entry.temporary_input && entry.temporary_input->generation == state.generation) {
                static_cast<RememberedInput&>(state) = entry.temporary_input->visible;
            } else if (found != app_languages_.end()) {
                static_cast<RememberedInput&>(state) = found->second;
            } else {
                first = true;
            }
        }
    }
    using Lang = cxxime::Language;
    // Global state is aligned in align_session_to_global. Resolve missing Traditional
    // data only in the visible copy so the original choice can come back with the pack.
    if (!app && (state.chinese_is_mixed() ? !mixed_ready_ || state.mixed_script != Lang::kHant
                                          : state.language != Lang::kHant && state.last_chinese != Lang::kHant)) return state;
    const auto runtime = shared_.snapshot().runtime;
    apply_fallbacks(state, runtime.get(), first, app && runtime);
    return state;
}

SessionManager::InputFallbacks SessionManager::apply_fallbacks(GlobalVisibleState& state,
        const cxxime::EngineRuntimeState* runtime, bool first, bool align_styles) {
    InputFallbacks result;
    const auto languages = switch_languages(runtime);
    result.changed = align_language(state, languages, mixed_ready_, first);
    result.language_key = !state.chinese_is_mixed() && languages.size() > 1;
    // Mixed input cycles scripts without replacing the ordinary Chinese methods.
    if (state.chinese_is_mixed() && (runtime || align_styles)) {
        const auto scripts = usable_mixed_scripts(runtime);
        if (std::find(scripts.begin(), scripts.end(), state.mixed_script) == scripts.end()) {
            state.mixed_script = scripts.front();
            result.changed = true;
        }
        result.style_key = scripts.size() > 1;
    } else if (align_styles) {
        const auto methods = usable_methods(runtime, state.chinese_language());
        if (!methods.empty() &&
            std::find(methods.begin(), methods.end(), chinese_method(runtime, state)) == methods.end()) {
            set_chinese_method(state, methods.front());
            result.changed = true;
        }
        result.style_key = methods.size() > 1;
    }
    const auto* english = runtime ? &runtime->config().input_methods.en.methods : nullptr;
    if (align_styles && english && english->size() == 1 && state.english_words != (english->front() == "words")) {
        state.english_words = english->front() == "words";
        result.changed = true;
    }
    result.english_key = !english || english->size() > 1;
    return result;
}

// Callers hold entry.mutex. Merge only the fields changed by this action: a
// background refresh in one program must not restore another program's old values.
void SessionManager::commit_session_state(SessionEntry& entry, const GlobalVisibleState& before,
                                          const GlobalVisibleState& after, bool remember, Selection selected) {
    std::lock_guard<std::mutex> lock(state_mutex_);
    auto& global = global_state_;
    if (before.generation != global.generation) return;
    if (before.caps_lock != after.caps_lock) global.caps_lock = after.caps_lock;
    const bool language = before.language != after.language || before.last_chinese != after.last_chinese ||
                          before.mixed_return != after.mixed_return;
    const bool marks = before.full_shape != after.full_shape || before.chinese_punct != after.chinese_punct;
    const bool method = before.input_mode != after.input_mode || before.english_words != after.english_words ||
                        before.pinyin_style != after.pinyin_style || before.hant_method != after.hant_method ||
                        before.hans_table != after.hans_table || before.mixed_script != after.mixed_script;
    if (!language && !marks && !method && selected == Selection::kNone) return;

    RememberedInput* destination = &global;
    const RememberedInput* language_source = &after;
    if (app_memory_) {
        auto& temporary = entry.temporary_input;
        if (temporary && temporary->generation != global.generation) temporary.reset();
        if (remember && !entry.private_input && !entry.app_key.empty()) {
            const auto* baseline = temporary && temporary->before_conversion ? &*temporary->before_conversion : nullptr;
            // Reselecting the visible fallback is a choice even when nothing on
            // screen changes. Only replace the field the user explicitly picked.
            if (!language && !marks && !method && !app_languages_.count(entry.app_key) &&
                !(baseline && selected == Selection::kLanguage)) return;
            destination = &app_languages_.try_emplace(entry.app_key, baseline ? *baseline : before).first->second;
            if (baseline && !language && selected != Selection::kLanguage) {
                // Keep the conversion in this box and save only the user's edit.
                temporary->visible = after;
                language_source = baseline;
            } else {
                temporary.reset();
            }
            app_languages_dirty_ = app_languages_writable_;
        } else {
            if (!language && !marks && !method) return;
            const bool conversion = selected == Selection::kConversion && !entry.private_input && !entry.app_key.empty();
            if (!temporary) {
                temporary.emplace();
                if (conversion) temporary->before_conversion = before;
            }
            if (!conversion) temporary->before_conversion.reset();
            temporary->visible = after;
            temporary->generation = global.generation;
            return;
        }
    } else if (language || marks || (selected == Selection::kLanguage && global.language != after.language)) {
        input_state_dirty_ = true;
    }
    auto& saved = *destination;
    // A missing mixed model temporarily restores both return marks. Once
    // the user edits either mark, save that exit and the pair together.
    const bool left_mixed = marks && saved.language == cxxime::Language::kMixed &&
                            language_source->language != cxxime::Language::kMixed;
    if (left_mixed || language || selected == Selection::kLanguage) {
        saved.language = language_source->language;
        saved.last_chinese = language_source->last_chinese;
        saved.mixed_return = language_source->mixed_return;
    }
    if (left_mixed || before.full_shape != after.full_shape) saved.full_shape = after.full_shape;
    if (left_mixed || before.chinese_punct != after.chinese_punct) saved.chinese_punct = after.chinese_punct;
    // A method can be temporarily unavailable. Choosing another style also
    // replaces its parent mode, even if the fallback already used that mode.
    if (selected == Selection::kMode || selected == Selection::kPinyin ||
        before.input_mode != after.input_mode || before.pinyin_style != after.pinyin_style ||
        before.hans_table != after.hans_table) saved.input_mode = after.input_mode;
    if (selected == Selection::kEnglish || before.english_words != after.english_words)
        saved.english_words = after.english_words;
    if (selected == Selection::kPinyin || before.pinyin_style != after.pinyin_style)
        saved.pinyin_style = after.pinyin_style;
    if (selected == Selection::kTraditional || before.hant_method != after.hant_method)
        saved.hant_method = after.hant_method;
    if ((selected == Selection::kMode && after.input_mode == cxxime::InputMode::WUBI) ||
        before.hans_table != after.hans_table) saved.hans_table = after.hans_table;
    if (before.mixed_script != after.mixed_script) saved.mixed_script = after.mixed_script;
}

bool SessionManager::save_input_state() {
    std::lock_guard<std::mutex> save_lock(save_mutex_);
    GlobalVisibleState state;
    LanguageRecords apps;
    bool save_global, save_apps;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        save_global = input_state_dirty_;
        save_apps = app_languages_dirty_;
        if (save_global) state = global_state_;
        if (save_apps) apps = app_languages_;
        input_state_dirty_ = app_languages_dirty_ = false;
    }
    const bool global_ok = !save_global ||
        save_state_file(utf8_path_to_wide(input_state_path()), write_input_state(state));
    const bool apps_ok = !save_apps || save_state_file(language_file(), language_records_json(apps));
    if (!global_ok || !apps_ok) {
        std::lock_guard<std::mutex> lock(state_mutex_);
        input_state_dirty_ |= !global_ok;
        app_languages_dirty_ |= !apps_ok;
    }
    return global_ok && apps_ok;
}

std::string SessionManager::input_state_json() { return write_input_state(snapshot_global_state()); }

bool SessionManager::import_input_state(const std::string& contents, bool* changed) {
    *changed = false;
    const nlohmann::json j = nlohmann::json::parse(contents, nullptr, false);
    if (!j.is_object()) return false;
    const bool language = j.contains("language") && j["language"].is_string() &&
                          cxxime::parse_language_id(j["language"].get<std::string>());
    if (!language && !(j.contains("chinese_mode") && j["chinese_mode"].is_boolean())) return false;
    GlobalVisibleState state = snapshot_global_state();
    const std::string before = write_input_state(state);
    read_input_state(j, state);
    if (write_input_state(state) == before) return true;
    *changed = true;
    commit_global_state(state);  // the sessions follow at their next request (align_session_to_global)
    tell_input_switched();
    return true;
}

void SessionManager::drop_legacy_initial_state() {
    const auto resources = shared_.snapshot();
    if (config_patch_handler_ && resources.runtime &&
        resources.runtime->config().legacy_initial_state) {
        nlohmann::json patch;
        patch["initial_state"] = nullptr;
        config_patch_handler_(patch.dump());
    }
}

void SessionManager::align_session_to_global(SessionEntry& entry) {
    GlobalVisibleState state = session_state(entry);
    GlobalVisibleState before = state;
    const cxxime::ImeStatus previous = entry.ime_status;
    entry.ime_status.set_flag(cxxime::ImeStatusFlag::MIXED_READY, mixed_ready_);
    if (entry.mixed->composing()) {
        // An open line keeps its language, script, method and runtime until it ends, whatever was switched elsewhere.
        cxxime::AsciiComposer& ascii_composer = entry.engine->ascii_composer();
        if (entry.mixed_line()) ascii_composer.set_language_switch(false);
        if (!ascii_composer.is_temporary_ascii()) ascii_composer.set_ascii_mode(false);
        ascii_composer.sync_caps_lock(state.caps_lock, entry.engine->context());
        entry.ime_status.set_chinese_mode(!state.caps_lock);
        entry.ime_status.set_traditional(!state.caps_lock && entry.mixed->script() == cxxime::Language::kHant);
        entry.ime_status.set_caps_lock(state.caps_lock);
        entry.ime_status.set_full_shape(state.full_shape);
        entry.ime_status.set_chinese_punct(state.chinese_punct && entry.mixed->script() != cxxime::Language::kEnglish);
        if (!same_visible_status(previous, entry.ime_status)) ++entry.ime_status.revision;
        return;
    }
    const SharedResourceSnapshot loaded = shared_.snapshot();

    // Global fallbacks are durable. An application's saved choices can return
    // when a missing dictionary or model becomes available again.
    const auto fallback = apply_fallbacks(state, loaded.runtime.get(), false, true);
    entry.engine->ascii_composer().set_language_switch(fallback.language_key);
    const cxxime::Language chinese = state.chinese_language();
    if (fallback.changed) {
        if (!app_memory_) commit_session_state(entry, before, state);
        before = state;
    }
    entry.engine->set_style_key_targets(fallback.style_key, fallback.english_key);

    // The engine's mode and pinyin style of that method (Simplified's are the state's own).
    const std::string method = chinese_method(loaded.runtime.get(), state);
    const cxxime::InputMode mode =
        cxxime::is_table_method(method) ? cxxime::InputMode::WUBI : cxxime::InputMode::PINYIN;
    // Zhuyin and 粵拼 type on full pinyin's pipeline (issue #62 Z7 / J4).
    const bool pinyin_spelled = method == "full" || method == "zhuyin" || method == "jyutping";
    const cxxime::PinyinStyle pinyin_style =
        method == "shuangpin" ? cxxime::PinyinStyle::kShuangpin
        : pinyin_spelled      ? cxxime::PinyinStyle::kFull
                              : state.pinyin_style;  // kept while in Wubi

    // The style first: entering pinyin mode then builds the pinyin pipeline once.
    entry.engine->set_pinyin_style(pinyin_style);
    if (entry.ime_status.input_mode != mode) {
        entry.engine->switch_mode(mode);
    }
    // Then the method's runtime: a composition kept across it is typed again with its settings.
    // The runtime's own pinyin style (Wubi's is the loaded one's) does not change the state's.
    const SharedResourceSnapshot resources = shared_.snapshot_for(chinese, method);
    // Words of the table added or deleted in Settings meanwhile (造词, table_words.h).
    if (cxxime::is_table_method(method) && resources.runtime && resources.runtime->wubi_dict()) {
        if (const auto words = resources.runtime->wubi_dict()->table_words()) {
            words->refresh(*resources.runtime->wubi_dict());
        }
    }
    apply_resource_snapshot(entry, resources);
    entry.mixed->release_old(resources.runtime);
    entry.engine->set_pinyin_style(pinyin_style);
    auto& ascii_composer = entry.engine->ascii_composer();
    if (!ascii_composer.is_temporary_ascii() || !state.chinese()) {
        ascii_composer.set_ascii_mode(!state.chinese());
    }
    entry.engine->ascii_composer().sync_caps_lock(state.caps_lock,
                                                  entry.engine->context());
    entry.engine->set_english_word_mode(state.english_words);
    entry.ime_status.set_english_words(state.english_words);
    entry.ime_status.set_pinyin_style(pinyin_style);
    // The scheme actually loaded (F8 §4.4: an imported one that failed shows as Xiaohe).
    entry.ime_status.set_shuangpin_scheme(loaded_shuangpin_index(entry.resources.runtime.get()));
    entry.ime_status.set_chinese_mode(state.caps_lock ? false : state.chinese());
    entry.ime_status.set_traditional(!state.caps_lock && state.chinese() && chinese == cxxime::Language::kHant);
    entry.ime_status.set_flag(cxxime::ImeStatusFlag::MIXED_TYPING,
                              !state.caps_lock && state.language == cxxime::Language::kMixed);
    entry.ime_status.set_flag(cxxime::ImeStatusFlag::MIXED_ENGLISH, !state.caps_lock && state.mixed_english());
    entry.ime_status.set_hant_method(chinese == cxxime::Language::kHant && method == "zhuyin",
                                     chinese == cxxime::Language::kHant && method == "jyutping");
    entry.ime_status.set_table(cxxime::is_table_method(method) ? cxxime::status_table_number(method) : 0);
    entry.ime_status.set_caps_lock(state.caps_lock);
    entry.ime_status.set_full_shape(state.full_shape);
    entry.ime_status.set_chinese_punct(state.chinese_punct && !state.mixed_english());  // its marks are the keys
    entry.ime_status.input_mode = entry.engine->mode();
    entry.ime_status.revision = same_visible_status(previous, entry.ime_status)
        ? previous.revision
        : previous.revision + 1;
    // A mode the engine could not enter (Simplified's; Traditional's method stays as set).
    if (chinese == cxxime::Language::kHans && !state.chinese_is_mixed() &&
        entry.ime_status.input_mode != state.input_mode) {
        state.input_mode = entry.ime_status.input_mode;
        if (!app_memory_) commit_session_state(entry, before, state);
    }
}

uint32_t SessionManager::create_session(uint64_t client_capabilities, std::string app_key) {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    auto engine = std::make_unique<cxxime::Engine>();
    auto resources = shared_.snapshot();
    if (!resources.runtime)
        return 0;

    if (!engine->initialize(resources.runtime))
        return 0;

    std::lock_guard<std::mutex> lock(mutex_);
    uint32_t id = next_id_++;
    auto entry = std::make_shared<SessionEntry>();
    entry->id = id;
    if (app_memory_ && valid_app_key(app_key)) entry->app_key = std::move(app_key);
    entry->engine = std::move(engine);
    entry->last_activity = std::chrono::steady_clock::now();
    entry->resources = std::move(resources);
    entry->plugin_notices = plugin_notices_.get();
    entry->client_capabilities =
        client_capabilities & (cxxime::kClientCapabilitySegmentedSelection |
                               cxxime::kClientCapabilitySegmentedPreeditPresentation |
                               cxxime::kClientCapabilityCandidateRefresh |
                               cxxime::kClientCapabilityVoiceInput |
                               cxxime::kClientCapabilityVoiceKey |
                               cxxime::kClientCapabilityNextWords |
                               cxxime::kClientCapabilityAuxCode |
                               cxxime::kClientCapabilityLongContext |
                               cxxime::kClientCapabilityExpandedPanel |
                               cxxime::kClientCapabilityNextWordKeys |
                               cxxime::kClientCapabilityCompositionOnly |
                               cxxime::kClientCapabilityLongText |
                               cxxime::kClientCapabilityCorrection |
                               cxxime::kClientCapabilityWordEditing |
                               cxxime::kClientCapabilityMethodCommit |
                               cxxime::kClientCapabilityLongVoiceText |
                               cxxime::kClientCapabilityLocalView |
                               cxxime::kClientCapabilityMixedShortcut |
                               cxxime::kClientCapabilityLocalPopups);
    entry->engine->set_voice_key_from_client(
        (entry->client_capabilities & cxxime::kClientCapabilityVoiceKey) != 0);
    const bool segmented_selection =
        (entry->client_capabilities & cxxime::kClientCapabilitySegmentedSelection) != 0;
    entry->candidate_revision = segmented_selection ? 1 : 0;
    entry->engine->set_partial_selection_enabled(segmented_selection);
    align_session_to_global(*entry);  // a new program takes the current shared state
    update_plugin_access(*entry);     // before the client reports a box: plugins.in_private_boxes
    sessions_[id] = entry;
    return id;
}

void SessionManager::set_plugin_host(cxxime::plugin::Host* host) {
    plugin_host_ = host;
    plugin_notices_ = host ? std::make_unique<cxxime::plugin::Notices>(*host) : nullptr;
    next_words_plugin_ = std::make_unique<cxxime::PluginNextWords>(host);
    plugin_ranking_ = host ? std::make_unique<cxxime::plugin::Ranking>(*host) : nullptr;
    plugin_composing_ =
        host ? std::make_unique<cxxime::plugin::Ranking>(*host, cxxime::plugin::Capability::kCompose)
             : nullptr;
    choice_ranking_ =
        host ? std::make_unique<cxxime::plugin::Ranking>(*host, cxxime::plugin::Capability::kAdvancedRank)
             : nullptr;
}

namespace {
bool traditional_scheme(const std::string& scheme) { return scheme != "pinyin" && scheme != "wubi" && scheme != "english"; }
}  // namespace

SessionManager::NoteDict SessionManager::note_dict(const std::string& scheme) {
    NoteDict dict{shared_.snapshot().runtime, nullptr};
    if (scheme == "jyutping") {
        dict.own = shared_.jyutping_pinyin_dict();
        if (!dict.own) dict.runtime = nullptr;  // pinyin says nothing about Cantonese
    } else if (traditional_scheme(scheme)) {
        dict.own = shared_.hant_pinyin_dict();  // null while Traditional is not ticked: Simplified's reads it too
    }
    return dict;
}

namespace {
// A text is searched for by its Mandarin readings, whatever the way of typing.
std::string text_note_scheme(const std::string& scheme) { return traditional_scheme(scheme) ? "hant_pinyin" : "pinyin"; }
}  // namespace

void SessionManager::add_notes(cxxime::uni::Lora lora, const cxxime::PluginRankQuery& asked, cxxime::FoundMemories* notes) {
    // Next words have nothing typed, and the letters of an English word say too little: the text before the caret.
    const bool by_text = lora == cxxime::uni::Lora::kPredict || asked.scheme == "english";
    const NoteDict dict = note_dict(by_text ? text_note_scheme(asked.scheme) : asked.scheme);
    cxxime::MemoryQuery query;
    query.dict = dict.get();
    if (by_text) {
        if (dict.runtime) {  // else there is no dictionary either, and nothing is searched
            const auto& predict = dict.runtime->config().uni.predict;
            query.text = cxxime::last_characters(asked.context, static_cast<std::size_t>(predict.note_text_chars));
            query.text_min_score = predict.note_min_score;
        }
    } else {
        if (asked.scheme == "zhuyin") query.scheme = cxxime::MemoryScheme::kZhuyin;
        if (asked.scheme == "jyutping") query.scheme = cxxime::MemoryScheme::kJyutping;
        query.units = cxxime::typed_units(asked.pinyin);  // none for a table: only notes with a candidate word
        const bool hant = traditional_scheme(asked.scheme);
        for (const cxxime::PluginRankCandidate& one : asked.candidates) {
            query.containing.push_back(one.text);
            if (!hant) continue;  // the note may be in Simplified
            std::string hans = cxxime::ScriptConverter::shared()->convert(one.text, cxxime::ConvertDirection::kToSimplified);
            if (hans != one.text) query.containing.push_back(std::move(hans));
        }
    }
    *notes = MemoryStore::instance().find(query);
}

std::vector<std::string> SessionManager::words_of_notes(const cxxime::PluginRankQuery& asked,
                                                        const std::vector<std::string>& notes) {
    const NoteDict dict = note_dict(text_note_scheme(asked.scheme));
    if (!dict.get()) return {};
    return cxxime::note_words(notes, *dict.get(), static_cast<std::size_t>(dict.runtime->config().uni.predict.note_words));
}

void SessionManager::add_notes_for_text(const std::string& text, cxxime::uni::Prompt* prompt) {
    const NoteDict dict = note_dict(prompt->tag == cxxime::uni::kTagCorrectHant ? "hant_pinyin" : "pinyin");
    cxxime::MemoryQuery query;
    query.dict = dict.get();
    query.text = text;
    if (dict.runtime) query.text_min_score = dict.runtime->config().uni.correct.note_min_score;
    cxxime::FoundMemories found = MemoryStore::instance().find(query);
    prompt->pinned = std::move(found.pinned);
    prompt->recalled = std::move(found.recalled);
}

void SessionManager::add_words_for_text(const std::string& text, cxxime::uni::Prompt* prompt) {
    const bool hant = prompt->tag == cxxime::uni::kTagCorrectHant;
    const NoteDict dict = note_dict(hant ? "hant_pinyin" : "pinyin");
    if (!dict.get()) return;
    // Without Traditional's dictionary the Simplified one's words, in the script of the text.
    const bool convert = hant && !dict.own;
    const auto converter = cxxime::ScriptConverter::shared();
    const std::shared_ptr<const cxxime::CharReadings> readings =
        cxxime::CharReadings::of(*dict.get(), dict.runtime->pinyin_resources());
    const cxxime::Config& config = dict.runtime->config();
    cxxime::tell_own_words(
        *dict.get(),
        cxxime::places_of_text(convert ? converter->convert(text, cxxime::ConvertDirection::kToSimplified) : text, *readings),
        config.candidate_learning, static_cast<std::size_t>(config.uni.correct.user_words), &prompt->words);
    if (!convert) return;
    for (std::string& word : prompt->words) word = converter->convert(word, cxxime::ConvertDirection::kToTraditional);
}

void SessionManager::set_score_model(ScoreModel model, const std::shared_ptr<const cxxime::Config>& config) {
    if (!model.add_notes) {
        model.add_notes = [this](cxxime::uni::Lora lora, const cxxime::PluginRankQuery& query, cxxime::FoundMemories* notes) {
            add_notes(lora, query, notes);
        };
    }
    if (!model.notes_revision) model.notes_revision = [] { return MemoryStore::instance().revision(); };
    if (!model.note_words) {
        model.note_words = [this](const cxxime::PluginRankQuery& query, const std::vector<std::string>& notes) {
            return words_of_notes(query, notes);
        };
    }
    choice_scorer_.set_model(model);
    predict_scorer_.set_model(std::move(model));
    choice_scorer_.follow(config);
    predict_scorer_.follow(config);
}

bool SessionManager::external_provider_allowed(const SessionEntry& entry) const {
    const std::shared_ptr<const cxxime::EngineRuntimeState> runtime = shared_.snapshot().runtime;
    return runtime && entry.may_use_plugins(runtime->config()) &&
           (entry.client_capabilities & cxxime::kClientCapabilityCandidateRefresh) != 0;
}

bool SessionManager::advanced_model_allowed(const SessionEntry& entry) {
    return entry.may_use_model() &&
           (entry.client_capabilities & cxxime::kClientCapabilityCandidateRefresh) != 0;
}

cxxime::ModelProviderInfo SessionManager::provider_info(cxxime::ModelScenario scenario) const {
    const std::shared_ptr<const cxxime::EngineRuntimeState> runtime = shared_.snapshot().runtime;
    if (!runtime) return cxxime::builtin_provider_info(scenario);
    return cxxime::configured_provider(scenario, runtime->config());
}

void SessionManager::update_plugin_access(SessionEntry& entry) {
    const bool plugins = external_provider_allowed(entry);
    const bool allowed = plugin_ranking_ && plugins;
    entry.engine->set_plugin_ranker(allowed ? plugin_ranking_.get() : nullptr);
    entry.engine->set_plugin_composer(allowed ? plugin_composing_.get() : nullptr);
    const std::shared_ptr<const cxxime::EngineRuntimeState> runtime = shared_.snapshot().runtime;
    cxxime::PluginRanker* choice = runtime ? choice_ranker(runtime->config()) : nullptr;
    const bool choice_allowed = choice == &choice_scorer_ ? advanced_model_allowed(entry) : plugins;
    entry.engine->set_choice_scorer(choice_allowed ? choice : nullptr);
}

cxxime::PluginRanker* SessionManager::choice_ranker(const cxxime::Config& config) {
    using cxxime::AdvancedFunction;
    if (cxxime::own_model(config.plugins, AdvancedFunction::kRank).empty()) return &choice_scorer_;
    const bool on = config.uni.enable && config.uni.choice.enable;
    return on && !cxxime::asked_already(config.plugins, AdvancedFunction::kRank) ? choice_ranking_.get() : nullptr;
}

void SessionManager::destroy_session(uint32_t id) {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    std::shared_ptr<SessionEntry> entry;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto found = sessions_.find(id);
        if (found == sessions_.end()) {
            return;
        }
        entry = found->second;
    }
    {
        std::lock_guard<std::mutex> lock(entry->mutex);
        entry->engine->clear_composition();
        drop_mixed_line(*entry);
        entry->closing = true;
    }
    {
        std::lock_guard<std::mutex> lock(continuation_mutex_);
        if (plugin_worker_) plugin_worker_->cancel(id);
        if (plugin_compose_worker_) plugin_compose_worker_->cancel(id);
        if (choice_worker_) choice_worker_->cancel(id);
        if (read_ahead_worker_) read_ahead_worker_->cancel(id);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    sessions_.erase(id);
}

std::shared_ptr<SessionEntry> SessionManager::lookup_session(uint32_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = sessions_.find(id);
    if (it != sessions_.end()) {
        it->second->last_activity = std::chrono::steady_clock::now();
        return it->second;
    }
    return nullptr;
}

cxxime::Engine* SessionManager::get_engine(uint32_t id) {
    auto entry = lookup_session(id);
    return entry ? entry->engine.get() : nullptr;
}

size_t SessionManager::cleanup_idle_sessions(uint32_t timeout_ms) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto now = std::chrono::steady_clock::now();
    size_t count = 0;
    for (auto it = sessions_.begin(); it != sessions_.end(); ) {
        auto idle = std::chrono::duration_cast<std::chrono::milliseconds>(
            now - it->second->last_activity).count();
        if (static_cast<uint32_t>(idle) > timeout_ms) {
            std::lock_guard<std::mutex> entry_lock(it->second->mutex);
            it->second->engine->clear_composition();
            drop_mixed_line(*it->second);
            it->second->closing = true;
            it = sessions_.erase(it);
            ++count;
        } else {
            ++it;
        }
    }
    return count;
}

bool SharedResources::prepare_config(const std::shared_ptr<const cxxime::Config>& next_config) {
    if (!next_config) {
        return false;
    }

    std::string current_manifest_path;
    std::shared_ptr<const cxxime::EngineRuntimeState> current_runtime;
    std::uint64_t base_generation = 0;
    {
        std::lock_guard<std::mutex> lock(mutex);
        pending_runtime.reset();
        current_runtime = runtime;
        base_generation = generation;
        current_manifest_path = manifest_path;
    }
    if (!current_runtime) {
        cxxime::log_problem("config", "no dictionaries are loaded");
        return false;
    }

    const auto& scheme = cxxime::resolve_pinyin_scheme(next_config->pinyin_scheme);
    std::shared_ptr<const cxxime::PinyinResourceSet> next_pinyin_resources =
        current_runtime->pinyin_resources_ptr();
    if (current_runtime->pinyin_resources().scheme_id() != scheme.id) {
        cxxime::DictionaryManifest manifest;
        std::string error;
        if (!cxxime::load_dictionary_manifest(current_manifest_path, manifest, &error) ||
            !cxxime::validate_dictionary_manifest_files(manifest, {scheme.manifest_role},
                                                        &error)) {
            CXXIME_LOG(L"SharedResources: scheme switch manifest validation FAILED: %S",
                       error.c_str());
            cxxime::log_problem("config", std::string("dictionary files for ") + scheme.id +
                                              " are missing or damaged: " + error);
            return false;
        }
        if (!load_spelling_resources(manifest, scheme, next_pinyin_resources)) {
            cxxime::log_problem("config", std::string("cannot load the spellings of ") + scheme.id);
            return false;
        }
    }
    // Another shuangpin scheme: its spelling table (none when the bundle lacks it).
    // F8 §4.4 step 3: compiled again when the scheme or its file changed (an imported scheme
    // replaced under the same id), or when it fell back last time.
    const std::string shuangpin = cxxime::normalize_shuangpin_scheme_ref(next_config->shuangpin_scheme);
    std::shared_ptr<const cxxime::PinyinResourceSet> next_shuangpin_resources =
        current_runtime->shuangpin_resources_ptr();
    if (!next_shuangpin_resources || next_shuangpin_resources->scheme_id() != shuangpin ||
        (next_shuangpin_resources->pack_info() &&
         next_shuangpin_resources->pack_info()->key !=
             cxxime::shuangpin_pack_key(next_shuangpin_resources->pack_info()->ref,
                                        cxxime::default_shuangpin_roots()))) {
        cxxime::DictionaryManifest manifest;
        std::string error;
        next_shuangpin_resources =
            cxxime::load_dictionary_manifest(current_manifest_path, manifest, &error)
                ? load_shuangpin_resources(manifest, shuangpin)
                : nullptr;
    }

    auto next_runtime = cxxime::EngineRuntimeState::create(
        *next_config, current_runtime->pinyin_dict_ptr(), current_runtime->wubi_dict_ptr(),
        std::move(next_pinyin_resources), current_runtime->symbol_table_ptr(),
        std::move(next_shuangpin_resources));
    if (!next_runtime) {
        cxxime::log_problem("config", "the input engine cannot be set up with these settings");
        return false;
    }

    std::lock_guard<std::mutex> lock(mutex);
    if (generation != base_generation || runtime != current_runtime) {
        cxxime::log_problem("config", "the dictionaries were reloaded meanwhile (saving again works)");
        return false;
    }
    pending_runtime = PendingRuntime{std::move(next_runtime), next_config,
                                     custom_punctuation(punct_table, *next_config),
                                     custom_hant_punctuation(punct_table, *next_config),
                                     custom_english_punctuation(punct_table, *next_config),
                                     base_generation};
    return true;
}

bool SharedResources::commit_prepared_config(
    const std::shared_ptr<const cxxime::Config>& next_config) {
    std::lock_guard<std::mutex> lock(mutex);
    if (!next_config || !pending_runtime ||
        pending_runtime->requested_config.get() != next_config.get() ||
        pending_runtime->base_generation != generation) {
        return false;
    }
    runtime = std::move(pending_runtime->runtime);
    punct_mapping = std::move(pending_runtime->punct_mapping);
    punct_mapping_hant = std::move(pending_runtime->punct_mapping_hant);
    punct_mapping_en = std::move(pending_runtime->punct_mapping_en);
    pending_runtime.reset();
    method_runtimes.clear();
    ++generation;
    return true;
}

void SharedResources::cancel_prepared_config() {
    std::lock_guard<std::mutex> lock(mutex);
    pending_runtime.reset();
}

void apply_resource_snapshot(SessionEntry& entry, const SharedResourceSnapshot& resources) {
    if (resources.runtime && resources.runtime != entry.resources.runtime) {
        auto old_mode = entry.ime_status.input_mode;
        entry.engine->apply_runtime_state(resources.runtime);
        entry.resources.runtime = resources.runtime;
        entry.ime_status.input_mode = entry.engine->mode();
        if (old_mode != entry.ime_status.input_mode)
            entry.ime_status.revision++;
    }
    entry.resources.punct_mapping = resources.punct_mapping;
    entry.resources.punct_mapping_en = resources.punct_mapping_en;
}

cxxime::IPCStatus SharedResources::add_user_entry(cxxime::UserDictKind kind,
                                                  const std::string& text,
                                                  const std::string& code,
                                                  const std::string& syllables) {
    if (text.empty() || code.empty())
        return cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
    auto dict = dict_for_kind(kind);
    if (!dict || !dict->is_open())
        return cxxime::IPCStatus::ERR_ENGINE_NOT_INITIALIZED;
    if (!dict->add_user_entry_and_save(text, code, syllables))
        return cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
    return cxxime::IPCStatus::OK;
}

cxxime::IPCStatus SharedResources::import_user_dict(cxxime::UserDictKind kind,
                                                    const std::string& source_path) {
    if (source_path.empty()) {
        return cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
    }
    auto dict = dict_for_kind(kind);
    if (!dict || !dict->is_open()) {
        return cxxime::IPCStatus::ERR_ENGINE_NOT_INITIALIZED;
    }
    if (!dict->import_user_dict(source_path)) {
        return cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
    }
    return cxxime::IPCStatus::OK;
}

cxxime::UserDictQueryResult SharedResources::query_user_entries(
    const std::string& query, cxxime::UserDictKind kind, size_t offset, size_t limit) {
    return query_lexicon_entries(cxxime::LexiconResource::kUserLexicon, query, kind, offset,
                                 limit);
}

cxxime::UserDictQueryResult SharedResources::query_lexicon_entries(
    cxxime::LexiconResource resource, const std::string& query, cxxime::UserDictKind kind,
    size_t offset, size_t limit, bool exact_text) {
    auto dict = dict_for_kind(kind);
    cxxime::UserDictQueryResult result;
    result.offset = offset;
    if (dict && dict->is_open()) {
        if (resource == cxxime::LexiconResource::kCandidatePreference) {
            result.resource_total = dict->candidate_preference_count();
            result.entries =
                dict->query_candidate_preferences(query, offset, limit, &result.match_total);
        } else if (resource == cxxime::LexiconResource::kDisabledSystemLexicon) {
            result.resource_total = dict->disabled_system_entry_count();
            result.entries =
                dict->query_disabled_system_entries(query, offset, limit, &result.match_total);
        } else {
            result.resource_total = dict->user_entry_count();
            result.entries =
                dict->query_user_entries(query, offset, limit, &result.match_total, exact_text);
        }
        result.has_more = offset < result.match_total &&
                          result.entries.size() < result.match_total - offset;
    }
    return result;
}

cxxime::UserDictQueryResult SharedResources::query_disabled_system_entry_status(
    cxxime::UserDictKind kind, const std::vector<std::string>& texts) {
    std::lock_guard<std::mutex> lock(mutex);
    cxxime::UserDictQueryResult result;
    const auto dictionary = dict_for_kind_locked(kind);
    if (!dictionary) {
        return result;
    }
    result.resource_total = dictionary->disabled_system_entry_count();
    result.offset = 0;
    result.entries.reserve(texts.size());
    for (const auto& text : texts) {
        if (!dictionary->is_system_entry_disabled(text)) {
            continue;
        }
        cxxime::UserDictEntryInfo entry;
        entry.text = text;
        result.entries.push_back(std::move(entry));
    }
    result.match_total = result.entries.size();
    return result;
}

cxxime::IPCStatus SharedResources::disable_system_entry(cxxime::UserDictKind kind,
                                                       const std::string& text) {
    if (text.empty()) {
        return cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
    }
    auto dict = dict_for_kind(kind);
    if (!dict || !dict->is_open()) {
        return cxxime::IPCStatus::ERR_ENGINE_NOT_INITIALIZED;
    }
    if (!dict->disable_system_entry_and_save(text)) {
        return cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
    }
    return cxxime::IPCStatus::OK;
}

cxxime::IPCStatus SharedResources::restore_system_entry(cxxime::UserDictKind kind,
                                                       const std::string& text) {
    if (text.empty()) {
        return cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
    }
    auto dict = dict_for_kind(kind);
    if (!dict || !dict->is_open()) {
        return cxxime::IPCStatus::ERR_ENGINE_NOT_INITIALIZED;
    }
    if (!dict->restore_system_entry_and_save(text)) {
        return cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
    }
    return cxxime::IPCStatus::OK;
}

cxxime::IPCStatus SharedResources::delete_candidate_preferences(
    cxxime::UserDictKind kind, const std::vector<cxxime::LexiconEntryKey>& entries) {
    if (entries.empty())
        return cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
    auto dict = dict_for_kind(kind);
    if (!dict || !dict->is_open())
        return cxxime::IPCStatus::ERR_ENGINE_NOT_INITIALIZED;
    return dict->delete_candidate_preferences_and_save(entries)
        ? cxxime::IPCStatus::OK
        : cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
}

cxxime::IPCStatus SharedResources::clear_candidate_preferences(cxxime::UserDictKind kind) {
    auto dict = dict_for_kind(kind);
    if (!dict || !dict->is_open())
        return cxxime::IPCStatus::ERR_ENGINE_NOT_INITIALIZED;
    if (!dict->clear_candidate_preferences_and_save()) {
        return cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
    }
    if (kind == cxxime::UserDictKind::PINYIN) {
        // English word mode learning is cleared with it (one switch for all self-learning).
        auto english = cxxime::EnglishLearning::shared();
        if (english && !english->clear_and_save()) {
            return cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
        }
        // And the fuzzy pinyin picks: every fuzzy group costs the default again.
        if (!dict->fuzzy_picks().clear_and_save()) {
            return cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
        }
        // And the inputs not to correct again: every typo is corrected again.
        if (!dict->typo_suppressions().clear_and_save()) {
            return cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
        }
    }
    return cxxime::IPCStatus::OK;
}

cxxime::IPCStatus SharedResources::save_candidate_preferences(cxxime::UserDictKind kind) {
    auto dict = dict_for_kind(kind);
    if (!dict || !dict->is_open())
        return cxxime::IPCStatus::ERR_ENGINE_NOT_INITIALIZED;
    return dict->save_candidate_preferences()
        ? cxxime::IPCStatus::OK
        : cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
}

cxxime::CandidateOrderQueryResult SharedResources::query_candidate_order(
    cxxime::UserDictKind kind, const std::string& code, std::size_t limit) {
    cxxime::CandidateOrderQueryResult result;
    result.input_code = code;
    auto dictionary = dict_for_kind(kind);
    if (!dictionary || !dictionary->is_open() || limit == 0) {
        return result;
    }

    const auto resources = snapshot();
    const bool learning_enabled =
        resources.runtime && resources.runtime->config().candidate_learning;
    cxxime::TranslationRequest request;
    request.input = code;
    request.page_size = static_cast<int>(limit);
    request.policy.allow_partial_selection = false;
    cxxime::TranslationResult translation;
    if (kind == cxxime::UserDictKind::WUBI) {
        request.scheme = cxxime::CompositionScheme::kWubi;
        cxxime::WubiTranslator translator;
        translator.set_dict(dictionary.get());
        translator.set_candidate_learning_enabled(learning_enabled);
        translation = translator.translate(request);
    } else {
        request.scheme = cxxime::CompositionScheme::kPinyin;
        cxxime::PinyinTranslator translator;
        translator.set_dict(dictionary.get());
        translator.set_short_cache(&dictionary->short_cache());
        translator.set_candidate_learning_enabled(learning_enabled);
        translation = translator.translate(request);
    }

    result.version = dictionary->manual_candidate_order_version();
    result.manual_entries = dictionary->manual_candidate_order(code);
    result.has_more = cxxime::candidate_extent_may_continue(
        translation.extent,
        translation.page_offset + static_cast<int>(translation.entries.size()));
    result.entries.reserve(translation.entries.size());
    const auto source = kind == cxxime::UserDictKind::WUBI ? cxxime::CandidateSource::kWubi
                                                           : cxxime::CandidateSource::kPinyin;
    for (const auto& candidate_entry : translation.entries) {
        const cxxime::Candidate& candidate = candidate_entry.candidate;
        cxxime::CandidateOrderEntryInfo entry;
        entry.text = candidate.text;
        entry.code = candidate.code;
        entry.syllables = candidate.syllables;
        entry.available = dictionary->can_resolve_manual_candidate(
            {candidate.text, candidate.code, candidate.syllables}, source);
        if (dictionary->has_manual_candidate_order(code, candidate.text, candidate.code,
                                                   candidate.syllables)) {
            entry.reason = cxxime::CandidateOrderReason::kManual;
        } else if (learning_enabled &&
                   dictionary->has_candidate_preference(candidate.text, code)) {
            entry.reason = cxxime::CandidateOrderReason::kLearned;
        } else if (candidate.origin == cxxime::CandidateOrigin::kUser) {
            entry.reason = cxxime::CandidateOrderReason::kUserLexicon;
        }
        result.entries.push_back(std::move(entry));
    }
    for (const auto& manual : result.manual_entries) {
        const bool present =
            std::any_of(result.entries.begin(), result.entries.end(), [&](const auto& entry) {
                return entry.text == manual.text && entry.code == manual.code &&
                       entry.syllables == manual.syllables;
            });
        if (!present) {
            cxxime::CandidateOrderEntryInfo entry;
            entry.text = manual.text;
            entry.code = manual.code;
            entry.syllables = manual.syllables;
            entry.reason = cxxime::CandidateOrderReason::kManual;
            entry.available = dictionary->can_resolve_manual_candidate(manual, source);
            result.entries.push_back(std::move(entry));
        }
    }
    return result;
}

cxxime::IPCStatus SharedResources::replace_candidate_order(
    cxxime::UserDictKind kind, const std::string& code,
    const std::vector<cxxime::ManualCandidateOrderEntry>& entries, std::uint64_t expected_version,
    bool* version_conflict) {
    auto dictionary = dict_for_kind(kind);
    if (!dictionary || !dictionary->is_open()) {
        return cxxime::IPCStatus::ERR_ENGINE_NOT_INITIALIZED;
    }
    const auto source = kind == cxxime::UserDictKind::WUBI ? cxxime::CandidateSource::kWubi
                                                           : cxxime::CandidateSource::kPinyin;
    const auto previous_order = dictionary->manual_candidate_order(code);
    if (std::any_of(entries.begin(), entries.end(), [&](const auto& entry) {
            if (dictionary->can_resolve_manual_candidate(entry, source)) {
                return false;
            }
            return std::none_of(
                previous_order.begin(), previous_order.end(), [&](const auto& previous) {
                    return previous.text == entry.text && previous.code == entry.code &&
                           previous.syllables == entry.syllables;
                });
        })) {
        if (version_conflict) {
            *version_conflict = false;
        }
        return cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
    }
    return dictionary->replace_manual_candidate_order_if_version(code, entries, expected_version,
                                                                 version_conflict)
               ? cxxime::IPCStatus::OK
               : cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
}

cxxime::IPCStatus SharedResources::clear_candidate_order(cxxime::UserDictKind kind,
                                                         const std::string& code,
                                                         std::uint64_t expected_version,
                                                         bool* version_conflict) {
    auto dictionary = dict_for_kind(kind);
    if (!dictionary || !dictionary->is_open()) {
        return cxxime::IPCStatus::ERR_ENGINE_NOT_INITIALIZED;
    }
    const auto previous_order = dictionary->manual_candidate_order(code);
    if (!dictionary->replace_manual_candidate_order_if_version(code, {}, expected_version,
                                                               version_conflict)) {
        return cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
    }
    if (dictionary->clear_candidate_preferences_for_code_and_save(code)) {
        return cxxime::IPCStatus::OK;
    }
    dictionary->replace_manual_candidate_order_and_save(code, previous_order);
    return cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
}

cxxime::IPCStatus SharedResources::delete_user_entries(
    cxxime::UserDictKind kind, const std::vector<cxxime::LexiconEntryKey>& entries) {
    if (entries.empty())
        return cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
    auto dict = dict_for_kind(kind);
    if (!dict || !dict->is_open())
        return cxxime::IPCStatus::ERR_ENGINE_NOT_INITIALIZED;
    if (!dict->delete_user_entries_and_save(entries))
        return cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
    return cxxime::IPCStatus::OK;
}

cxxime::IPCStatus SharedResources::replace_user_entry(cxxime::UserDictKind kind,
                                                      const std::string& old_text,
                                                      const std::string& old_code,
                                                      const std::string& new_text,
                                                      const std::string& new_code,
                                                      const std::string& syllables) {
    if (old_text.empty() || new_text.empty() || new_code.empty())
        return cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
    auto dict = dict_for_kind(kind);
    if (!dict || !dict->is_open())
        return cxxime::IPCStatus::ERR_ENGINE_NOT_INITIALIZED;
    if (!dict->replace_user_entry_and_save(old_text, old_code, new_text, new_code, syllables))
        return cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
    return cxxime::IPCStatus::OK;
}

cxxime::IPCStatus SharedResources::save_user_dict(cxxime::UserDictKind kind) {
    auto dict = dict_for_kind(kind);
    if (!dict || !dict->is_open())
        return cxxime::IPCStatus::ERR_ENGINE_NOT_INITIALIZED;
    if (!dict->save_user_dict())
        return cxxime::IPCStatus::ERR_UNKNOWN_COMMAND;
    return cxxime::IPCStatus::OK;
}

bool SharedResources::save_candidate_preferences(bool force) {
    bool saved = !hant_release_pending || release_disabled_hant();
    std::vector<std::shared_ptr<cxxime::Dict>> dicts;  // pinyin, Wubi 86 and the opened tables
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (runtime) {
            dicts.push_back(runtime->pinyin_dict_ptr());
            dicts.push_back(runtime->wubi_dict_ptr());
        }
        for (const auto& [name, slot] : tables) {
            if (slot.table) dicts.push_back(slot.table->dict);
        }
        if (hant_dict) dicts.push_back(hant_dict);
        if (jyutping_dict) dicts.push_back(jyutping_dict);
    }
    constexpr auto kSaveDelay = std::chrono::milliseconds(1500);
    for (const auto& dict : dicts) {
        if (dict && !(force ? dict->save_candidate_preferences()
                            : dict->save_candidate_preferences_if_due(kSaveDelay))) {
            saved = false;
        }
    }
    return saved;
}

void SharedResources::freeze_candidate_preferences() {
    std::lock_guard<std::mutex> lock(mutex);
    if (runtime) {
        runtime->pinyin_dict().freeze_candidate_preferences();
        if (runtime->wubi_dict()) runtime->wubi_dict()->freeze_candidate_preferences();
    }
    for (const auto& [name, slot] : tables) {
        if (slot.table) slot.table->dict->freeze_candidate_preferences();
    }
    if (hant_dict) hant_dict->freeze_candidate_preferences();
    if (jyutping_dict) jyutping_dict->freeze_candidate_preferences();
}

bool SharedResources::close_english_learning() { return cxxime::EnglishLearning::close_shared(); }

bool SessionManager::prepare_config(const std::shared_ptr<const cxxime::Config>& config,
                                    unsigned long* error_code) {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    if (shared_.prepare_config(config)) {
        if (error_code) {
            *error_code = ERROR_SUCCESS;
        }
        return true;
    }
    if (error_code) {
        *error_code = ERROR_INVALID_DATA;
    }
    return false;
}

void SessionManager::cancel_prepared_config() {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    shared_.cancel_prepared_config();
}

bool SessionManager::apply_config(const std::shared_ptr<const cxxime::Config>& config) {
    if (!config) {
        return false;
    }
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    auto previous_resources = shared_.snapshot();
    bool input_mode_changed = !previous_resources.runtime ||
                              previous_resources.runtime->config().input_mode !=
                                  config->input_mode;
    const bool pinyin_style_changed = !previous_resources.runtime ||
                                      previous_resources.runtime->config().pinyin_style !=
                                          config->pinyin_style;
    // Next words of the old settings (shown, or still being computed) are not offered after the switch.
    const bool next_words_changed = !previous_resources.runtime ||
                                    next_words_settings_differ(previous_resources.runtime->config(), *config);
    // Settings' English input (english.word_mode), like the input style above.
    const bool english_words_changed = !previous_resources.runtime ||
                                       previous_resources.runtime->config().english.word_mode !=
                                           config->english.word_mode;
    // Traditional's method (languages.zh_hant.input_style), like the input style above.
    const bool hant_method_changed = !previous_resources.runtime ||
                                     previous_resources.runtime->config().input_methods.hant_input_style !=
                                         config->input_methods.hant_input_style;
    // Simplified's table (engine.input_style "wubi" / "table:<id>"), the same way.
    const bool hans_table_changed = !previous_resources.runtime ||
                                    previous_resources.runtime->config().input_methods.hans_table_style !=
                                        config->input_methods.hans_table_style;
    // 混输's script (languages.mixed.input_style), the same way.
    const bool mixed_script_changed = !previous_resources.runtime ||
                                      saved_mixed_script(previous_resources.runtime->config()) !=
                                          saved_mixed_script(*config);
    if (!shared_.commit_prepared_config(config) &&
        (!shared_.prepare_config(config) || !shared_.commit_prepared_config(config))) {
        CXXIME_LOG(L"%s", L"SessionManager: config apply rejected because scheme load failed");
        cxxime::log_problem("config", "the prepared settings could not be applied");
        return false;
    }
    cxxime::set_diagnostics_config(config->diagnostics);
    cxxime::QueryTrace::set_enabled(config->diagnostics.trace_mode !=
                                    cxxime::DiagnosticTraceMode::kOff);
    cxxime::ExperienceLog::instance().configure(*config);
    cxxime::ProfileStats::instance().configure(*config);
    MemoryStore::instance().configure(*config);
    MemoryWorker::instance().configure(*config);
    // The built-in model works only for the scenarios no plugin serves (cxxime::laya_needs): unloaded
    // when none needs it, loaded again (in the background) when one does. Before the sessions get the
    // new settings, so none of them asks for a model that is about to go.
    cxxime::LayaRerank::instance().configure(*config);
    // The plugins the settings choose: answers cached for another one are not shown any more.
    if (plugin_ranking_) plugin_ranking_->follow(config->plugins);
    if (plugin_composing_) plugin_composing_->follow(config->plugins);
    if (choice_ranking_) choice_ranking_->follow(config->plugins);
    choice_scorer_.follow(config);
    predict_scorer_.follow(config);
    auto resources = shared_.snapshot();
    update_mixed_ready();
    configure_app_memory(config->input_methods.memory_scope == "app");

    std::vector<std::shared_ptr<SessionEntry>> entries;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        entries.reserve(sessions_.size());
        for (auto& item : sessions_) {
            entries.push_back(item.second);
        }
    }

    // Sync input_mode from config to all active sessions
    if (resources.runtime) {
        if (input_mode_changed || pinyin_style_changed || english_words_changed ||
            hant_method_changed || hans_table_changed || mixed_script_changed) {
            GlobalVisibleState state = snapshot_global_state();
            if (input_mode_changed) {
                state.input_mode =
                    static_cast<cxxime::InputMode>(resources.runtime->config().input_mode);
            }
            if (pinyin_style_changed) {
                state.pinyin_style = resources.runtime->config().pinyin_style;
            }
            if (english_words_changed) {
                state.english_words = resources.runtime->config().english.word_mode;
            }
            if (hant_method_changed) {
                state.hant_method = resources.runtime->config().input_methods.hant_input_style;
            }
            if (hans_table_changed) {
                state.hans_table = resources.runtime->config().input_methods.hans_table_style;
            }
            if (mixed_script_changed) state.mixed_script = saved_mixed_script(resources.runtime->config());
            commit_global_state(state);
        }
        for (auto& entry : entries) {
            std::lock_guard<std::mutex> lock(entry->mutex);
            const CandidateStateToken candidate_state_before =
                candidate_state_token(*entry);
            align_session_to_global(*entry);  // the new runtime of the session's method
            update_plugin_access(*entry);     // 高级选词 may have another model
            if (next_words_changed) {
                // The generation moves on: an answer still on its way is for the old provider (next_words_done).
                ++entry->next_generation;
                if (!entry->next_words.empty()) {
                    entry->next_words.clear();
                    if (entry->candidate_revision != 0) ++entry->candidate_revision;
                }
            }
            advance_candidate_revision(*entry, candidate_state_before, true);
        }
    }
    if (previous_resources.runtime && cxxime::hant_wanted(previous_resources.runtime->config()) &&
        !cxxime::hant_wanted(*config) && !shared_.release_disabled_hant()) {
        cxxime::log_problem("dictionary", "Traditional user data could not be saved; dictionaries kept open");
    }
    CXXIME_LOG(L"SessionManager: config applied, %zu active sessions", entries.size());
    return true;
}

void SessionManager::set_config_patch_handler(ConfigPatchHandler handler) {
    config_patch_handler_ = std::move(handler);
}

void SessionManager::set_input_switch_handler(InputSwitchHandler handler) {
    input_switch_handler_ = std::move(handler);
}

void SessionManager::tell_input_switched() {
    if (input_switch_handler_) input_switch_handler_();
}

cxxime::IPCStatus SessionManager::reload_dictionaries(bool defer_composition) {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);

    std::vector<std::shared_ptr<SessionEntry>> entries;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        entries.reserve(sessions_.size());
        for (auto& item : sessions_) {
            entries.push_back(item.second);
        }
    }

    std::vector<std::unique_lock<std::mutex>> entry_locks;
    entry_locks.reserve(entries.size());
    for (auto& entry : entries) {
        entry_locks.emplace_back(entry->mutex);
        if (defer_composition && entry->composing()) return cxxime::IPCStatus::ERR_ENGINE_PROCESS_FAILED;
    }

    if (!shared_.reload_dictionaries())
        return cxxime::IPCStatus::ERR_ENGINE_NOT_INITIALIZED;
    // A damaged Traditional pack no longer resolves to its mapped n-gram.
    // Release that file before the installer needs to rename the pack directory.
    cxxime::LayaRerank::instance().configure(shared_.snapshot().runtime->config());
    apply_word_lists();

    for (auto& entry : entries) {
        const CandidateStateToken candidate_state_before = candidate_state_token(*entry);
        align_session_to_global(*entry);  // the new runtime of the session's method
        advance_candidate_revision(*entry, candidate_state_before, true);
    }

    CXXIME_LOG(L"SessionManager: dictionaries reloaded, %zu active sessions", entries.size());
    return cxxime::IPCStatus::OK;
}

std::pair<cxxime::IPCStatus, cxxime::ImeStatus> SessionManager::get_ime_status(uint32_t id) {
    auto entry = lookup_session(id);
    if (!entry) return {cxxime::IPCStatus::ERR_INVALID_SESSION, {}};
    std::lock_guard<std::mutex> lock(entry->mutex);
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry);
    align_session_to_global(*entry);
    advance_candidate_revision(*entry, candidate_state_before);
    return {cxxime::IPCStatus::OK, entry->ime_status};
}

SessionManager::SchemeNames SessionManager::get_scheme_names(uint32_t id) {
    SchemeNames names;
    auto [status, ime_status] = get_ime_status(id);
    names.status = status;
    names.ime_status = ime_status;
    if (status != cxxime::IPCStatus::OK) return names;
    const std::shared_ptr<const cxxime::EngineRuntimeState> runtime = shared_.snapshot().runtime;
    const cxxime::PinyinResourceSet* resources =
        runtime ? runtime->shuangpin_resources_ptr().get() : nullptr;
    if (resources && resources->pack_info()) {
        names.chinese = resources->pack_info()->menu_name;
        names.english = resources->pack_info()->menu_name_en;
    }
    return names;
}

std::pair<cxxime::IPCStatus, cxxime::ImeStatus> SessionManager::toggle_chinese(uint32_t id, uint64_t switch_flags) {
    const bool remember = remember_switch(switch_flags);
    auto entry = lookup_session(id);
    if (!entry) return {cxxime::IPCStatus::ERR_INVALID_SESSION, {}};
    std::lock_guard<std::mutex> lock(entry->mutex);
    // This legacy button is also an ordinary language switch. It has no text to give back.
    if (entry->mixed_line() || session_state(*entry).chinese_is_mixed()) {
        align_session_to_global(*entry);
        return {cxxime::IPCStatus::OK, entry->ime_status};
    }
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry);
    leave_word_editing(*entry, WordsBack::kSentence);
    const GlobalVisibleState original = begin_switch(*entry, remember);
    GlobalVisibleState state = original;
    const std::vector<cxxime::Language> languages = switch_languages(shared_.snapshot().runtime.get());
    const bool changed =
        switch_language(state, cxxime::next_language(languages, state.language), languages);
    commit_session_state(*entry, original, state, remember);
    align_session_to_global(*entry);
    if (changed) load_mixed_model(*entry);
    advance_candidate_revision(*entry, candidate_state_before);
    if (changed) tell_input_switched();
    return {cxxime::IPCStatus::OK, entry->ime_status};
}

ProcessKeyResult SessionManager::set_chinese_mode(uint32_t id, bool chinese_mode) {
    return change_language(id, cxxime::LanguageCommand::kEnglish, std::nullopt, chinese_mode);
}

ProcessKeyResult SessionManager::set_language(uint32_t id, cxxime::LanguageCommand language, uint64_t switch_flags) {
    return change_language(id, language, switch_flags);
}

void SessionManager::commit_as_typed(SessionEntry& s, ProcessKeyResult& result) {
    if (s.word_editing() || s.engine->context().composing_zhuyin()) {
        result.commit_text = commit_words(s, cxxime::OutputOptions::from(s.ime_status));
        result.result = cxxime::ProcessResult::COMMITTED;
    } else if (s.engine->context().is_composing()) {
        result.commit_text = s.engine->commit_raw_composition();
        result.result = cxxime::ProcessResult::COMMITTED;
        // Not counted in 个人主页: these are unfinished letters, not words the user typed.
    }
}

void SessionManager::commit_before_method(SessionEntry& s, const GlobalVisibleState& to, ProcessKeyResult* committed) {
    if (!committed) return;
    committed->status = cxxime::IPCStatus::OK;
    if ((s.client_capabilities & cxxime::kClientCapabilityMethodCommit) == 0 || s.mixed_line()) return;
    const std::shared_ptr<const cxxime::EngineRuntimeState> runtime = shared_.snapshot().runtime;
    const std::string method = chinese_method(runtime.get(), to);
    if (method == chinese_method(runtime.get(), session_state(s))) return;
    const std::vector<std::string> usable = usable_methods(runtime.get(), to.chinese_language());
    if (std::find(usable.begin(), usable.end(), method) != usable.end()) commit_as_typed(s, *committed);
}

std::optional<ProcessKeyResult> SessionManager::try_legacy_mixed_key(uint32_t id, const cxxime::KeyEvent& key,
                                                                    bool repeat, uint64_t switch_flags) {
    if (key.is_key_up) return std::nullopt;
    const auto runtime = shared_.snapshot().runtime;
    if (!runtime || !cxxime::active_mixed_shortcut(runtime->config()).matches(key)) return std::nullopt;
    return change_language(id, cxxime::LanguageCommand::kToggleMixed, switch_flags, false, repeat,
                           (switch_flags & cxxime::kLegacyShortcut) ? 0 : key.keycode);
}

ProcessKeyResult SessionManager::change_language(uint32_t id, cxxime::LanguageCommand command,
                                                std::optional<uint64_t> switch_flags, bool restore_chinese,
                                                bool repeat, uint32_t raw_key) {
    const bool remember = switch_flags && remember_switch(*switch_flags);
    auto entry = lookup_session(id);
    if (!entry) {
        ProcessKeyResult error;
        error.status = cxxime::IPCStatus::ERR_INVALID_SESSION;
        return error;
    }

    std::lock_guard<std::mutex> lock(entry->mutex);
    ProcessKeyResult result;
    result.status = cxxime::IPCStatus::OK;
    result.result = cxxime::ProcessResult::ACCEPTED;
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry);

    using Command = cxxime::LanguageCommand;
    using Lang = cxxime::Language;
    const auto runtime = shared_.snapshot().runtime;
    const bool line_open = entry->mixed_line();  // a line may outlast a switch in another window
    const bool toggle = command == Command::kToggleMixed;
    const bool next = command == Command::kNext;
    // A switch consumes the non-modifier key. Its release must not turn
    // Ctrl or Shift into a separate tap, even if the model disappeared since key-down.
    if (toggle || next) entry->engine->ascii_composer().end_tap();
    auto unchanged = [&] {
        align_session_to_global(*entry);
        advance_candidate_revision(*entry, candidate_state_before);
        fill_session_presentation(*entry, result);
        if (!entry->next_words.empty()) fill_next_words_presentation(*entry, result);
        return result;
    };
    if (next && (line_open || session_state(*entry).chinese_is_mixed())) return unchanged();
    if ((toggle || command == Command::kMixedTyping) && !mixed_ready_) return unchanged();
    if (raw_key) {
        repeat = entry->mixed_key_held == raw_key;
        entry->mixed_key_held = raw_key;
    }
    if (toggle && repeat) {
        result.key_handled = true;
        return unchanged();
    }
    const GlobalVisibleState original = begin_switch(*entry, remember);
    GlobalVisibleState state = original;
    const auto languages = switch_languages(runtime.get());
    Lang target;
    switch (command) {
    case Command::kSimplified: target = Lang::kHans; break;
    case Command::kEnglish:
        target = restore_chinese ? (state.chinese() ? state.language : state.last_chinese) : Lang::kEnglish;
        break;
    case Command::kTraditional: target = Lang::kHant; break;
    case Command::kMixedTyping: target = Lang::kMixed; break;
    case Command::kToggleMixed:
        target = state.chinese_is_mixed() ? return_language(state, languages)
               : line_open ? state.language : Lang::kMixed;
        break;
    case Command::kNext:
        if (state.chinese_is_mixed()) return unchanged();
        target = cxxime::next_language(languages, state.language);
        break;
    default: return unchanged();
    }
    if (target == Lang::kMixed) {
        if (state.chinese_is_mixed()) return unchanged();  // menu re-selection keeps the original return point
        state.mixed_return = RememberedInput::MixedReturn{state.language, state.full_shape, state.chinese_punct};
        state.language = Lang::kMixed;
    } else {
        switch_language(state, target, languages);
    }
    const bool changed = state.language != original.language;
    // A different window may already have changed the shared state. The client
    // cannot infer whether this shortcut ran by comparing its own cached status.
    result.key_handled = toggle || (next && changed);
    if (line_open && target != cxxime::Language::kMixed && state.language == target) {
        result.commit_text = end_mixed_line(*entry, cxxime::OutputOptions::from(entry->ime_status));
        result.result = cxxime::ProcessResult::COMMITTED;
    } else if (changed) {
        commit_as_typed(*entry, result);
    }
    // The answer carries no next words (the client hides the page): none may stay behind it.
    drop_next_words(*entry);

    const auto selected = !switch_flags ? Selection::kConversion
        : remember && !next && target == state.language ? Selection::kLanguage : Selection::kNone;
    commit_session_state(*entry, original, state, remember, selected);
    align_session_to_global(*entry);
    if (changed) load_mixed_model(*entry);
    advance_candidate_revision(*entry, candidate_state_before);
    fill_session_presentation(*entry, result);
    if (changed) tell_input_switched();
    return result;
}

std::pair<cxxime::IPCStatus, cxxime::ImeStatus> SessionManager::toggle_shape(uint32_t id, uint64_t switch_flags) {
    const bool remember = remember_switch(switch_flags);
    auto entry = lookup_session(id);
    if (!entry) return {cxxime::IPCStatus::ERR_INVALID_SESSION, {}};
    std::lock_guard<std::mutex> lock(entry->mutex);
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry);
    entry->engine->ascii_composer().note_shortcut();
    const GlobalVisibleState original = begin_switch(*entry, remember);
    GlobalVisibleState state = original;
    state.full_shape = !state.full_shape;
    commit_session_state(*entry, original, state, remember);
    align_session_to_global(*entry);
    advance_candidate_revision(*entry, candidate_state_before);
    return {cxxime::IPCStatus::OK, entry->ime_status};
}

std::pair<cxxime::IPCStatus, cxxime::ImeStatus> SessionManager::toggle_punct(uint32_t id, uint64_t switch_flags) {
    const bool remember = remember_switch(switch_flags);
    auto entry = lookup_session(id);
    if (!entry) return {cxxime::IPCStatus::ERR_INVALID_SESSION, {}};
    std::lock_guard<std::mutex> lock(entry->mutex);
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry);
    entry->engine->ascii_composer().note_shortcut();
    const GlobalVisibleState original = begin_switch(*entry, remember);
    GlobalVisibleState state = original;
    if (!state.mixed_english()) state.chinese_punct = !state.chinese_punct;
    // The next words may hold punctuation marks of the old setting (schedule_next_words), also those still being
    // computed: none stay.
    drop_next_words(*entry);
    commit_session_state(*entry, original, state, remember);
    align_session_to_global(*entry);
    advance_candidate_revision(*entry, candidate_state_before);
    return {cxxime::IPCStatus::OK, entry->ime_status};
}

std::pair<cxxime::IPCStatus, cxxime::ImeStatus>
SessionManager::switch_input_mode(uint32_t id, cxxime::InputMode mode, ProcessKeyResult* committed,
                                     uint64_t switch_flags) {
    const bool remember = remember_switch(switch_flags);
    // Simplified's mode: in Traditional nothing changes (its methods are set with
    // set_traditional_method, the menu's 五笔 too, issue #76 S11), nor in 混输 (an older client's menu).
    auto entry = lookup_session(id);
    if (!entry) return {cxxime::IPCStatus::ERR_INVALID_SESSION, {}};
    std::lock_guard<std::mutex> lock(entry->mutex);
    const GlobalVisibleState now = begin_switch(*entry, remember);
    if (now.language == cxxime::Language::kHant || now.chinese_is_mixed()) {
        return {cxxime::IPCStatus::OK, entry->ime_status};
    }
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry);
    GlobalVisibleState to = now;
    to.input_mode = mode;
    // The method last used in this mode may not be ticked: then the first one that is.
    const std::shared_ptr<const cxxime::EngineRuntimeState> runtime = shared_.snapshot().runtime;
    const std::vector<std::string> usable = usable_methods(runtime.get(), to.chinese_language());
    if (std::find(usable.begin(), usable.end(), chinese_method(runtime.get(), to)) == usable.end()) {
        const auto same_mode = std::find_if(usable.begin(), usable.end(), [&](const std::string& method) {
            return cxxime::is_table_method(method) == (mode == cxxime::InputMode::WUBI);
        });
        if (same_mode != usable.end()) set_chinese_method(to, *same_mode);
    }
    commit_before_method(*entry, to, committed);
    leave_word_editing(*entry, WordsBack::kSentence);
    align_session_to_global(*entry);
    entry->engine->switch_mode(mode);
    const GlobalVisibleState original = session_state(*entry);
    GlobalVisibleState state = original;
    state.input_mode = entry->engine->mode();
    state.pinyin_style = to.pinyin_style;
    state.hans_table = to.hans_table;
    commit_session_state(*entry, original, state, remember, Selection::kMode);
    align_session_to_global(*entry);
    advance_candidate_revision(*entry, candidate_state_before);
    if (committed) fill_session_presentation(*entry, *committed);
    persist_input_style();
    tell_input_switched();
    return {cxxime::IPCStatus::OK, entry->ime_status};
}

std::pair<cxxime::IPCStatus, cxxime::ImeStatus>
SessionManager::set_english_style(uint32_t id, bool value, uint64_t switch_flags) {
    const bool remember = remember_switch(switch_flags);
    auto entry = lookup_session(id);
    if (!entry) return {cxxime::IPCStatus::ERR_INVALID_SESSION, {}};
    std::lock_guard<std::mutex> lock(entry->mutex);
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry);
    const GlobalVisibleState original = begin_switch(*entry, remember);
    if (original.chinese_is_mixed()) return {cxxime::IPCStatus::OK, entry->ime_status};
    GlobalVisibleState state = original;
    const bool before = state.english_words;
    leave_word_editing(*entry, WordsBack::kSentence);
    state.english_words = value;
    commit_session_state(*entry, original, state, remember, Selection::kEnglish);
    align_session_to_global(*entry);  // an English method not ticked gives way (issue #62)
    advance_candidate_revision(*entry, candidate_state_before);
    if (entry->ime_status.english_words() != before) {
        persist_english_word_mode(entry->ime_status.english_words());
        tell_input_switched();
    }
    return {cxxime::IPCStatus::OK, entry->ime_status};
}

std::pair<cxxime::IPCStatus, cxxime::ImeStatus>
SessionManager::set_pinyin_style(uint32_t id, cxxime::PinyinStyle style, ProcessKeyResult* committed,
                                     uint64_t switch_flags) {
    const bool remember = remember_switch(switch_flags);
    // Older clients can still send the retired initials flag.
    if (style == cxxime::PinyinStyle::kInitials) style = cxxime::PinyinStyle::kFull;
    // In Traditional the menu's 全拼 / 雙拼 are Traditional's methods (issue #62 Z7).
    auto entry = lookup_session(id);
    if (!entry) return {cxxime::IPCStatus::ERR_INVALID_SESSION, {}};
    std::unique_lock<std::mutex> lock(entry->mutex);
    const GlobalVisibleState original = begin_switch(*entry, remember);
    if (original.language == cxxime::Language::kHant) {
        lock.unlock();
        return set_traditional_method(id, style == cxxime::PinyinStyle::kShuangpin ? "shuangpin" : "full", committed, switch_flags);
    }
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry);
    GlobalVisibleState state = original;
    if (state.chinese_is_mixed()) return {cxxime::IPCStatus::OK, entry->ime_status};  // as switch_input_mode
    const bool changed = state.pinyin_style != style;
    state.pinyin_style = style;
    commit_before_method(*entry, state, committed);
    leave_word_editing(*entry, WordsBack::kSentence);
    commit_session_state(*entry, original, state, remember, Selection::kPinyin);
    align_session_to_global(*entry);
    advance_candidate_revision(*entry, candidate_state_before);
    if (committed) fill_session_presentation(*entry, *committed);
    if (changed) {
        persist_input_style();
        tell_input_switched();
    }
    return {cxxime::IPCStatus::OK, entry->ime_status};
}

std::pair<cxxime::IPCStatus, cxxime::ImeStatus>
SessionManager::set_traditional_method(uint32_t id, const std::string& method, ProcessKeyResult* committed,
                                     uint64_t switch_flags) {
    const bool remember = remember_switch(switch_flags);
    auto entry = lookup_session(id);
    if (!entry) return {cxxime::IPCStatus::ERR_INVALID_SESSION, {}};
    std::lock_guard<std::mutex> lock(entry->mutex);
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry);
    const GlobalVisibleState original = begin_switch(*entry, remember);
    GlobalVisibleState state = original;
    if (state.chinese_is_mixed()) return {cxxime::IPCStatus::OK, entry->ime_status};  // as switch_input_mode
    const std::string before = state.hant_method;
    state.hant_method = method;
    commit_before_method(*entry, state, committed);
    leave_word_editing(*entry, WordsBack::kSentence);
    commit_session_state(*entry, original, state, remember, Selection::kTraditional);
    align_session_to_global(*entry);  // a method not ticked (or not usable) gives way
    advance_candidate_revision(*entry, candidate_state_before);
    if (committed) fill_session_presentation(*entry, *committed);
    if (session_state(*entry).hant_method != before) {
        persist_hant_input_style();
        tell_input_switched();
    }
    return {cxxime::IPCStatus::OK, entry->ime_status};
}

std::vector<cxxime::Language> SessionManager::switch_languages(
    const cxxime::EngineRuntimeState* runtime) {
    if (!runtime) return {cxxime::Language::kHans, cxxime::Language::kEnglish};
    // Traditional only when its dictionary can be used (ticked, data installed, opened).
    return cxxime::usable_cycle(runtime->config(), shared_.hant_pinyin_dict() != nullptr);
}

cxxime::Language SessionManager::return_language(const GlobalVisibleState& state,
                                                 const std::vector<cxxime::Language>& usable) {
    // An older save has no return language. Its first ordinary language is always usable.
    if (state.mixed_return && std::find(usable.begin(), usable.end(), state.mixed_return->language) != usable.end())
        return state.mixed_return->language;
    return usable.front();
}

bool SessionManager::align_language(GlobalVisibleState& state, const std::vector<cxxime::Language>& usable,
                                     bool allow_mixed, bool first) {
    using Lang = cxxime::Language;
    const auto before = state.language;
    const auto last = state.last_chinese;
    if (state.chinese_is_mixed()) {
        // An application's first use gets the ordinary defaults, never a global mixed session.
        if (!first && allow_mixed) return false;
        switch_language(state, first ? usable.front() : return_language(state, usable), usable);
    } else if (first || std::find(usable.begin(), usable.end(), state.language) == usable.end()) {
        state.language = usable.front();
    }
    if (state.chinese()) {
        state.last_chinese = state.language;
    } else if (first || std::find(usable.begin(), usable.end(), state.last_chinese) == usable.end()) {
        const auto back = std::find_if(usable.begin(), usable.end(), [](Lang l) { return l != Lang::kEnglish; });
        state.last_chinese = back == usable.end() ? Lang::kHans : *back;
    }
    return state.language != before || state.last_chinese != last;
}

std::vector<cxxime::Language> SessionManager::usable_mixed_scripts(const cxxime::EngineRuntimeState* runtime) {
    if (!runtime) return {cxxime::Language::kHans};
    return cxxime::mixed_scripts(runtime->config(), shared_.hant_pinyin_dict() != nullptr);
}

void SessionManager::update_mixed_ready() {
    const std::shared_ptr<const cxxime::EngineRuntimeState> runtime = shared_.snapshot().runtime;
    // This bit also controls the taskbar menu and restoring saved input state. Every
    // entry point must have a usable way back, including after importing conflicting keys.
    mixed_ready_ = runtime && cxxime::active_mixed_shortcut(runtime->config()).enabled() &&
                   mixed_model_.installed(runtime->config());
    mixed_reads_code_ = !runtime || !mixed_model_.reads_code || mixed_model_.reads_code(runtime->config());
}

bool SessionManager::switch_language(GlobalVisibleState& state, cxxime::Language to,
                                     const std::vector<cxxime::Language>& usable) {
    if (to == state.language || std::find(usable.begin(), usable.end(), to) == usable.end()) {
        return false;
    }
    if (state.mixed_return) {
        state.chinese_punct = state.mixed_return->chinese_punct;
        state.full_shape = state.mixed_return->full_shape;
        state.mixed_return.reset();
    }
    state.language = to;
    if (state.chinese()) state.last_chinese = to;
    return true;
}

std::string SessionManager::chinese_method(const cxxime::EngineRuntimeState* runtime,
                                           const GlobalVisibleState& state) {
    if (state.chinese_is_mixed()) {
        // One whose files are missing would get another method's runtime (snapshot_for).
        const std::string method = runtime ? cxxime::mixed_method(runtime->config(), state.mixed_script) : "full";
        const bool missing = (method == "shuangpin" && !runtime->shuangpin_resources_ptr()) ||
                             (method == "jyutping" && !shared_.jyutping_pinyin_dict());
        return missing ? "full" : method;
    }
    if (state.chinese_language() == cxxime::Language::kHant) return state.hant_method;
    if (state.input_mode == cxxime::InputMode::WUBI) return state.hans_table;
    return chinese_method_id(state.input_mode, state.pinyin_style);
}

void SessionManager::set_chinese_method(GlobalVisibleState& state, const std::string& method) {
    if (state.chinese_is_mixed()) return;  // else 混输 would change the method of 简体 or 繁體
    if (state.chinese_language() == cxxime::Language::kHant) {
        state.hant_method = method;
        return;
    }
    if (cxxime::is_table_method(method)) {
        state.input_mode = cxxime::InputMode::WUBI;  // the pinyin style stays for later
        state.hans_table = method;
        return;
    }
    state.input_mode = cxxime::InputMode::PINYIN;
    state.pinyin_style = method == "shuangpin" ? cxxime::PinyinStyle::kShuangpin
                                               : cxxime::PinyinStyle::kFull;
}

std::vector<std::string> SessionManager::usable_methods(const cxxime::EngineRuntimeState* runtime,
                                                        cxxime::Language chinese) {
    std::vector<std::string> usable;
    if (runtime) {
        const cxxime::InputMethodsConfig& methods = runtime->config().input_methods;
        for (const std::string& method :
             (chinese == cxxime::Language::kHant ? methods.hant : methods.hans).methods) {
            if (method == "wubi" && chinese == cxxime::Language::kHans && !runtime->wubi_dict()) continue;
            if (method == "shuangpin" && !runtime->shuangpin_resources_ptr()) continue;
            if (opens_own_table(chinese, method) && !shared_.table_for(chinese, method)) continue;
            // 粵拼 without its dictionary (an older bundle) is skipped like such a table (issue #62 J4).
            if (method == "jyutping" && !shared_.jyutping_pinyin_dict()) continue;
            usable.push_back(method);
        }
    }
    if (usable.empty()) usable.push_back("full");
    return usable;
}

void SessionManager::cycle_input_style(const cxxime::EngineRuntimeState* runtime,
                                       GlobalVisibleState& state) {
    if (state.chinese_is_mixed()) {
        state.mixed_script = cxxime::next_language(usable_mixed_scripts(runtime), state.mixed_script);
        return;
    }
    set_chinese_method(state, next_method(usable_methods(runtime, state.chinese_language()),
                                          chinese_method(runtime, state)));
}

std::pair<cxxime::IPCStatus, cxxime::ImeStatus> SessionManager::sync_caps_lock(uint32_t id,
                                                                               bool caps_lock) {
    auto entry = lookup_session(id);
    if (!entry) return {cxxime::IPCStatus::ERR_INVALID_SESSION, {}};
    std::lock_guard<std::mutex> lock(entry->mutex);
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry);
    const GlobalVisibleState original = session_state(*entry);
    GlobalVisibleState state = original;
    state.caps_lock = caps_lock;
    commit_session_state(*entry, original, state);
    align_session_to_global(*entry);
    advance_candidate_revision(*entry, candidate_state_before);
    return {cxxime::IPCStatus::OK, entry->ime_status};
}

namespace {

// A key the IME handled, for the input log: "n", "3", "SPACE", "Ctrl+Space" ...
std::string input_key_name(const cxxime::KeyEvent& event) {
    std::string name;
    if (event.is_ctrl()) name += "Ctrl+";
    if (event.is_alt()) name += "Alt+";
    const uint32_t vk = event.keycode;
    if ((vk >= 'A' && vk <= 'Z')) {
        const bool upper = event.is_shift() != event.is_caps_lock();
        name += static_cast<char>(upper ? vk : vk - 'A' + 'a');
        return name;
    }
    if (event.is_shift()) name += "Shift+";
    if (vk >= '0' && vk <= '9') return name + static_cast<char>(vk);
    switch (vk) {
    case VK_SPACE: return name + "SPACE";
    case VK_BACK: return name + "BACK";
    case VK_RETURN: return name + "ENTER";
    case VK_ESCAPE: return name + "ESC";
    case VK_TAB: return name + "TAB";
    case VK_DELETE: return name + "DEL";
    case VK_LEFT: return name + "LEFT";
    case VK_RIGHT: return name + "RIGHT";
    case VK_UP: return name + "UP";
    case VK_DOWN: return name + "DOWN";
    case VK_HOME: return name + "HOME";
    case VK_END: return name + "END";
    case VK_PRIOR: return name + "PGUP";
    case VK_NEXT: return name + "PGDN";
    default: {
        char hex[8] = {};
        std::snprintf(hex, sizeof(hex), "VK%02X", vk);
        return name + hex;
    }
    }
}

std::string composition_code(const cxxime::Context& context) {
    std::string code;
    for (const auto& segment : context.composition().converted_segments()) {
        code += segment.raw_input;
    }
    return code + context.composition().active().input;
}

const char* composition_mode(cxxime::CompositionScheme scheme) {
    switch (scheme) {
    case cxxime::CompositionScheme::kPinyin: return "pinyin";
    case cxxime::CompositionScheme::kWubi: return "wubi";
    case cxxime::CompositionScheme::kSymbol: return "symbol";
    case cxxime::CompositionScheme::kInlineAscii: return "english";
    case cxxime::CompositionScheme::kUvMode: return "uv";
    }
    return "other";
}

// Second tier of the experience program: one record per input, from its first handled key to
// its commit or cancel. Keys the IME does not handle are not part of any input.
void track_input(SessionEntry& s, const cxxime::KeyEvent* event, bool was_composing,
                 bool handled, const ProcessKeyResult& ret,
                 const std::optional<cxxime::CandidatePick>& pick) {
    cxxime::ExperienceLog* log = s.experience();
    if (!log || !log->collecting_input()) {
        s.input = {};
        s.input_open = false;
        return;
    }
    const bool committed = !ret.commit_text.empty();
    if (!handled || (!was_composing && !ret.composing && !committed)) return;
    const cxxime::Engine& engine = *s.engine;
    if (!s.input_open) {
        s.input = {};
        s.input_private = false;
        s.input.app = s.input_app;
        s.input.window_title = s.input_window_title;
        s.input_start = std::chrono::steady_clock::now();
        s.input_open = true;
    }
    if (event) s.input.keys.push_back(input_key_name(*event));
    if (pick) s.input.picked = pick->index;
    if (s.input_private || (committed && engine.last_commit_phrase()) || private_candidates(engine.context())) {
        s.input_private = true;
        s.input = {};
        s.input_open = ret.composing;
        return;
    }
    if (ret.composing) {
        s.input.code = composition_code(engine.context());
        s.input.mode = composition_mode(engine.context().composition().active().scheme);
        s.input.candidates.clear();
        for (const auto& item : ret.presentation.items) {
            s.input.candidates.emplace_back(item.text, item.recommended);
        }
        for (const auto& entry : engine.context().translation().entries) {
            if (entry.candidate.plugin_ranked) s.input.plugin_ranked = true;
        }
        // The context the built-in model read for this page; where it read none, the end of the text before the
        // caret read from the input box (or of the earlier commits where it cannot be read).
        // F4 (D4): what the log keeps stays as before F4, at most 128 / 192 characters (docs/privacy.md tier 2),
        // whatever larger number the word choice has.
        const auto* rt = s.resources.runtime.get();
        const int rank_chars = rt ? cxxime::role_chars(rt->config(), cxxime::ContextRole::kRank) : 128;
        const int context_chars = s.input.mode == "english" ? (std::min)(cxxime::english_chars(rank_chars), 192)
                                                            : (std::min)(rank_chars, 128);
        const std::size_t most = static_cast<std::size_t>(context_chars);
        s.input.laya_context = engine.context_read().empty() ? engine.laya_context(most)
                                                             : cxxime::last_characters(engine.context_read(), most);
        return;
    }
    if (s.input.mode.empty()) {
        s.input.mode = composition_mode(engine.context().composition().active().scheme);
    }
    s.input.committed = ret.commit_text;
    s.input.duration_ms = static_cast<uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                              s.input_start)
            .count());
    log->record_input(s.input);
    s.input_open = false;
}

}  // namespace

bool SessionManager::set_input_target(uint32_t id, const std::string& app,
                                      const std::string& window_title) {
    auto entry = lookup_session(id);
    if (!entry) return false;
    std::lock_guard<std::mutex> lock(entry->mutex);
    entry->input_app = app;
    entry->input_window_title = window_title;
    return true;
}

bool SessionManager::set_context(uint32_t id, const std::string& text, uint32_t flags) {
    auto entry = lookup_session(id);
    if (!entry) return false;
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (!entry->engine) return false;
    if (entry->temporary_input && !entry->temporary_input->before_conversion && (flags & cxxime::kContextNewInputBox) &&
        !(flags & cxxime::kContextPrivate) && !entry->app_key.empty()) {
        entry->temporary_input.reset();
    }
    // A private box stays private until the client reports another one.
    if (flags & cxxime::kContextPrivate) {
        entry->private_input = true;
    } else if (flags & (cxxime::kContextTextRead | cxxime::kContextNewInputBox)) {
        entry->private_input = false;
    }
    if (flags != 0) entry->context_reported = true;
    entry->engine->set_private_input(entry->private_input);
    if (flags & cxxime::kContextTextRead) {
        entry->engine->set_text_before_caret(text);
    } else if (flags & cxxime::kContextNewInputBox) {
        entry->engine->clear_laya_context();
    }
    entry->engine->set_text_after_caret({});  // of another place; SET_TEXT_AFTER_CARET follows
    update_plugin_access(*entry);
    // Next words are for the text of the box they were asked in.
    if (entry->private_input || (flags & cxxime::kContextNewInputBox)) drop_next_words(*entry);
    if (entry->private_input) {  // what waits was for another box: not asked for any more
        cancel_request(entry->mixed_ticket);
        cancel_request(entry->mixed_read_ahead);
        std::lock_guard<std::mutex> worker_lock(continuation_mutex_);
        if (plugin_worker_) plugin_worker_->cancel(id);
        if (plugin_compose_worker_) plugin_compose_worker_->cancel(id);
        if (choice_worker_) choice_worker_->cancel(id);
        if (read_ahead_worker_) read_ahead_worker_->cancel(id);
    }
    return true;
}

bool SessionManager::set_text_after_caret(uint32_t id, const std::string& text) {
    auto entry = lookup_session(id);
    if (!entry) return false;
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (!entry->engine) return false;
    entry->engine->set_text_after_caret(entry->may_use_model() ? text : std::string());
    return true;
}

void SessionManager::note_shortcut(uint32_t id) {
    auto entry = lookup_session(id);
    if (!entry) return;
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (entry->engine) entry->engine->ascii_composer().note_shortcut();
}

namespace {

// 混输 is written by the user's own model.
bool own_model_writes(const cxxime::Config& config) {
    return !cxxime::own_model(config.plugins, cxxime::AdvancedFunction::kConvert).empty();
}

}  // namespace

bool SessionManager::mixed_view(uint32_t id, cxxime::MixedView* view) {
    auto entry = lookup_session(id);
    if (!entry || !view) return false;
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (entry->closing) return false;
    *view = entry->mixed->composing() || !entry->engine ? entry->mixed->view(entry->candidate_revision)
                                                        : zhuyin_line(*entry, entry->candidate_revision);
    view->private_box = entry->private_input;
    // The settings of now, as ask_mixed_model: an open line keeps its runtime.
    const std::shared_ptr<const cxxime::EngineRuntimeState> loaded = shared_.snapshot().runtime;
    if (entry->mixed_line() && loaded && entry->may_use_plugins(loaded->config()) && loaded->config().uni.enable &&
        own_model_writes(loaded->config())) {
        view->trouble = cxxime::plugin::trouble_text(plugin_host_, cxxime::plugin::Capability::kConvert, loaded->config());
    }
    return true;
}

// ---- 混输 (mixed_session.h) ----

namespace {

// What every answer of 混输 to a key or a pick ends with.
ProcessKeyResult finish_mixed(SessionEntry& s, ProcessKeyResult ret, const CandidateStateToken& before) {
    advance_candidate_revision(s, before);
    fill_session_presentation(s, ret);
    if (!ret.composing && !s.next_words.empty()) fill_next_words_presentation(s, ret);
    return ret;
}

// The same in word editing; its keys belong to the record of the input too.
ProcessKeyResult finish_word_editing(SessionEntry& s, const cxxime::KeyEvent* event, ProcessKeyResult ret,
                                     const CandidateStateToken& before) {
    ret = finish_mixed(s, std::move(ret), before);
    if (!s.word_editing()) track_input(s, event, true, true, ret, std::nullopt);
    else if (event && s.input_open && s.experience()) s.input.keys.push_back(input_key_name(*event));
    return ret;
}

// The keys that switch something. The engine reads them with a line open too.
bool switch_shortcut(const SessionEntry& s, const cxxime::KeyEvent& event) {
    if (!s.resources.runtime) return false;
    const cxxime::Config& config = s.resources.runtime->config();
    return config.ascii_toggle_shortcut.matches(event) || config.punct_toggle_shortcut.matches(event) ||
           config.shape_toggle_shortcut.matches(event) || config.english_style_shortcut.matches(event) ||
           (config.voice_enable && config.voice_input_shortcut.matches(event));
}

}  // namespace

bool SessionManager::mixed_takes_key(const SessionEntry& s, const cxxime::KeyEvent& event) {
    if (event.is_key_up || modifier_key(event.keycode) || event.is_ctrl() || event.is_alt()) return false;
    // A function of the engine that a symbol key started, or a recording, has every key until it is done.
    if (s.engine->context().is_composing() || s.engine->voice_capture()) return false;
    if (!s.resources.runtime || switch_shortcut(s, event)) return false;
    if (s.mixed->composing()) return true;
    const GlobalVisibleState state = session_state(s);
    return state.language == cxxime::Language::kMixed && !state.caps_lock;
}

void SessionManager::cancel_request(UniQueue::Ticket& ticket) {
    if (OwnModel::is_own(ticket)) own_model_->cancel(ticket);
    else if (ticket != 0) mixed_model_.cancel(ticket);
    ticket = 0;
}

namespace {

// The settings let 混输 ask its model; the 0.5B needs a device too.
bool may_write(const cxxime::Config& config, UniQueue::Options* options) {
    return own_model_writes(config) ? config.uni.enable : uni_options(config, options);
}

// Why a box is closed to 高级模型, for the trace (model_trace.h).
const char* closed_box(const SessionEntry& s) {
    return s.private_input ? "private" : s.context_reported ? "old_client" : "unknown_box";
}

// And this box does.
bool may_write_in(const SessionEntry& s, const cxxime::Config& config, UniQueue::Options* options) {
    const bool allowed = own_model_writes(config) ? s.may_use_plugins(config) : s.may_use_model();
    return allowed && may_write(config, options);
}

}  // namespace

void SessionManager::prepare_mixed(SessionEntry& s, bool ordinary) {
    const GlobalVisibleState state = session_state(s);
    const std::shared_ptr<const cxxime::EngineRuntimeState> loaded = shared_.snapshot().runtime;
    MixedSession::Setup setup;
    setup.ordinary = ordinary;
    setup.script = ordinary ? state.chinese_language() : state.mixed_script;
    setup.method = chinese_method(loaded.get(), state);
    setup.engine = s.engine.get();
    setup.resources = s.resources;
    UniQueue::Options options;
    setup.use_model = loaded && may_write_in(s, loaded->config(), &options);
    if (loaded && may_write(loaded->config(), &options)) setup.no_model = closed_box(s);
    setup.session_id = s.id;
    setup.own_model = loaded && own_model_writes(loaded->config());
    setup.reads_code = mixed_reads_code_;
    setup.model_loaded = mixed_model_.ready();
    setup.can_refresh = (s.client_capabilities & cxxime::kClientCapabilityCandidateRefresh) != 0;
    setup.long_text = (s.client_capabilities & cxxime::kClientCapabilityLongText) != 0;
    s.mixed->prepare(setup);
}

void SessionManager::set_mixed_window(SessionEntry& s, bool expand_supported, uint32_t visible) {
    // The settings as they are now: the window follows a new layout at once, an open line keeps its runtime.
    const std::shared_ptr<const cxxime::EngineRuntimeState> loaded = shared_.snapshot().runtime;
    const bool side_by_side = loaded && loaded->config().layout == "horizontal";
    const bool allowed = expand_supported && expanded_panel_client(s) && side_by_side &&
                         (s.word_editing() ? loaded->config().expand_on_down
                                           : loaded->config().input_methods.mixed_settings.expand_on_down);
    s.mixed->set_window(allowed, static_cast<int>(visible), side_by_side);
}

std::string SessionManager::commit_mixed(SessionEntry& s, const MixedSession::Outcome& outcome,
                                         const cxxime::OutputOptions& opts, bool count) {
    std::string text = outcome.commit;
    if (!outcome.as_typed && s.mixed->spaced() &&
        cxxime::word_gap(s.mixed->left_edge(), cxxime::first_edge(text, true))) {
        text.insert(0, 1, ' ');
    }
    std::string committed = cxxime::OutputComposer::transform(
        text, opts,
        outcome.as_typed ? cxxime::CommitSource::kRawCodePreserveCase : cxxime::CommitSource::kCandidate);
    if (count) {
        GlobalVisibleState typed;  // the line's own: another program may have switched the language meanwhile
        typed.language = cxxime::Language::kMixed;
        typed.mixed_script = s.mixed->script();
        count_typing(s, typed, "mixed", committed);
    }
    s.engine->note_committed_text(text);
    s.engine->learn_mixed(s.mixed->learned(outcome));
    if (count) {  // else unfinished letters
        for (const auto& [letters, word] : s.mixed->learned_english(outcome)) s.engine->learn_mixed_english(letters, word);
    }
    return committed;
}

std::string SessionManager::end_mixed_line(SessionEntry& s, const cxxime::OutputOptions& opts) {
    const MixedSession::Outcome outcome = s.mixed->take_shown();
    cancel_request(s.mixed_ticket);
    // Letters are unfinished, not words the user typed (as in change_language).
    return commit_mixed(s, outcome, opts, !outcome.as_typed);
}

void SessionManager::drop_mixed_line(SessionEntry& s) {
    s.mixed->clear();
    cancel_request(s.mixed_ticket);
    cancel_request(s.mixed_read_ahead);
}

ProcessKeyResult SessionManager::mixed_answer(uint32_t id, SessionEntry& s, const MixedSession::Outcome& outcome,
                                              std::string committed_before, const cxxime::OutputOptions& opts) {
    ProcessKeyResult ret;
    ret.status = cxxime::IPCStatus::OK;
    ret.result = cxxime::ProcessResult::ACCEPTED;
    ret.key_handled = true;
    ret.commit_text = std::move(committed_before);
    bool sentence = !ret.commit_text.empty();  // only a sentence was waited for
    if (outcome.what == cxxime::MixedInput::Do::kCommit) {
        ret.commit_text += commit_mixed(s, outcome, opts, true);
        sentence = !outcome.as_typed;
    }
    if (!ret.commit_text.empty()) ret.result = cxxime::ProcessResult::COMMITTED;
    if (!s.mixed->composing()) align_session_to_global(s);  // what was switched elsewhere while the line was open
    ask_mixed_model(id, s);
    // English mode has next words behind the space after a word; a line has none at its end.
    if (sentence && !s.mixed->composing() && s.mixed->script() != cxxime::Language::kEnglish &&
        commit_brings_next_words(ret.commit_text, cxxime::CommitSource::kCandidate, true)) {
        schedule_next_words(id, s, "zh", ret.commit_text);
    }
    return ret;
}

// ---- Word editing in ordinary pinyin (issue #103) ----

bool SessionManager::begin_word_editing(SessionEntry& s, const cxxime::KeyEvent& event, uint32_t visible) {
    if (event.keycode != VK_UP || event.is_key_up || (event.modifiers & cxxime::kShortcutModifierMask) != 0 ||
        s.mixed->composing() || (s.client_capabilities & cxxime::kClientCapabilityWordEditing) == 0) {
        return false;
    }
    std::optional<cxxime::WordEditing> words = s.engine->begin_word_editing(static_cast<int>(visible));
    if (!words) return false;
    prepare_mixed(s, true);
    s.mixed->open(std::move(*words));
    return true;
}

void SessionManager::leave_word_editing(SessionEntry& s, WordsBack how) {
    if (!s.engine->editing_words()) return;
    if (how == WordsBack::kLetters) {
        // None: all of them were deleted.
        const auto letters = s.mixed->composing() ? s.mixed->take_letters() : MixedSession::Letters{};
        s.engine->end_word_editing(letters.line, letters.typed_bytes);
        return;
    }
    const MixedSession::Outcome shown = s.mixed->take_shown();
    if (shown.handled) s.engine->end_word_editing(shown.line, shown.sentence, how == WordsBack::kCaretBack, shown.typed_bytes);
    else s.engine->end_word_editing(std::string());
}

bool SessionManager::leave_word_editing_for(SessionEntry& s, const cxxime::KeyEvent& event) {
    const bool voice_key = event.keycode == cxxime::kVoiceKeyPress || event.keycode == cxxime::kVoiceKeyRelease ||
                           event.keycode == cxxime::kVoiceKeyCancel;
    if (!s.word_editing() || event.is_key_up || modifier_key(event.keycode) || voice_key || switch_shortcut(s, event) ||
        s.mixed->word_key(event) != MixedSession::WordKey::kOther) {
        return false;
    }
    const cxxime::Config::AdvancedConfig& advanced = s.resources.runtime->config().advanced;
    const bool plain = (event.modifiers & cxxime::kShortcutModifierMask) == 0;
    const bool jumps = event.is_ctrl() && (event.keycode == VK_LEFT || event.keycode == VK_RIGHT);
    const bool aux_lead = plain && advanced.aux_code && event.keycode == cxxime::aux_lead_vk(advanced.aux_code_key);
    const bool letters = event.keycode == VK_RETURN && event.is_shift() && !event.is_ctrl() && !event.is_alt();
    leave_word_editing(s, letters              ? WordsBack::kLetters
                          : jumps || aux_lead ? WordsBack::kCaretBack
                                              : WordsBack::kSentence);
    return true;
}

std::string SessionManager::commit_words(SessionEntry& s, const cxxime::OutputOptions& opts) {
    leave_word_editing(s, WordsBack::kSentence);
    const auto [raw, source] = s.engine->commit_composition_with_source();
    const std::string text = cxxime::OutputComposer::transform(raw, opts, source);
    count_typing(s, session_state(s), nullptr, text);
    return text;
}

ProcessKeyResult SessionManager::word_editing_answer(uint32_t id, SessionEntry& s, uint32_t key) {
    using State = cxxime::MixedInput::State;
    const cxxime::MixedInput& line = s.mixed->input();
    if (line.state() == State::kEmpty || line.state() == State::kLetters) {
        leave_word_editing(s, WordsBack::kLetters);
    } else if (line.state() == State::kConverted && line.focus() < 0 && (key == VK_RIGHT || key == VK_END)) {
        leave_word_editing(s, WordsBack::kSentence);
    }
    if (!s.word_editing()) {
        align_session_to_global(s);  // what was switched elsewhere meanwhile
        schedule_continuation(id, s);
        s.plugin_refreshes = 0;
        schedule_plugin_rank(id, s);
    }
    ProcessKeyResult ret;
    ret.status = cxxime::IPCStatus::OK;
    ret.result = cxxime::ProcessResult::ACCEPTED;
    ret.key_handled = true;
    return ret;
}

void SessionManager::ask_mixed_model(uint32_t id, SessionEntry& s) {
    if (!s.mixed->asking()) cancel_request(s.mixed_ticket);
    const std::shared_ptr<const cxxime::EngineRuntimeState> loaded = shared_.snapshot().runtime;
    UniQueue::Options options;
    const bool allowed = loaded && may_write_in(s, loaded->config(), &options);
    const bool own = allowed && own_model_writes(loaded->config());
    while (std::optional<MixedSession::Ask> ask = s.mixed->take_ask()) {
        cancel_request(s.mixed_ticket);
        auto done = [this, id, request = ask->request](cxxime::uni::Written written) { mixed_done(id, request, written); };
        const bool asks = allowed && ask->own == own;  // else another model was chosen since the question was made
        if (asks && !own) {
            s.mixed_ticket = mixed_model_.write(options, UniQueue::Priority::kAsked, cxxime::uni::Lora::kCompose,
                                                std::move(ask->prompt), ask->max_tokens, ask->timeout_ms, std::move(done));
        } else if (asks && own_model_) {
            s.mixed_ticket = own_model_->convert(loaded->config(), ask->prompt, std::move(done));
        }
        if (s.mixed_ticket != 0) break;
        cxxime::uni::Written none;  // refused: no answer will come
        none.status = cxxime::uni::Status::kUnavailable;
        s.mixed->answered(ask->request, none);
    }
    if (std::optional<cxxime::uni::Prompt> prompt = s.mixed->take_read_ahead(); prompt && allowed) {
        if (!own) read_ahead(s, options, std::move(*prompt), loaded->config().mixed.late_ms);
        else if (own_model_) own_model_->start(loaded->config(), cxxime::AdvancedFunction::kConvert);
    }
}

void SessionManager::read_ahead(SessionEntry& s, const UniQueue::Options& options, cxxime::uni::Prompt prompt,
                                int timeout_ms) {
    cancel_request(s.mixed_read_ahead);
    s.mixed_read_ahead =
        mixed_model_.write(options, UniQueue::Priority::kTyping, cxxime::uni::Lora::kCompose, std::move(prompt), 0,
                           timeout_ms, [](cxxime::uni::Written) {});
}

void SessionManager::load_mixed_model(SessionEntry& s) {
    if (!s.ime_status.mixed_typing() ||
        (s.client_capabilities & cxxime::kClientCapabilityCandidateRefresh) == 0) {
        return;
    }
    const std::shared_ptr<const cxxime::EngineRuntimeState> loaded = shared_.snapshot().runtime;
    UniQueue::Options options;
    if (!loaded || !may_write(loaded->config(), &options)) return;
    if (own_model_writes(loaded->config())) {
        if (own_model_) own_model_->start(loaded->config(), cxxime::AdvancedFunction::kConvert);
    } else if (!mixed_model_.ready()) {
        read_ahead(s, options, {}, loaded->config().mixed.late_ms);
    }
}

void SessionManager::mixed_done(uint32_t id, std::uint64_t request, const cxxime::uni::Written& written) {
    auto entry = lookup_session(id);
    if (!entry) return;
    {
        std::lock_guard<std::mutex> lock(entry->mutex);
        if (entry->closing) return;
        const CandidateStateToken before = candidate_state_token(*entry);
        entry->mixed->answered(request, written);
        if (entry->mixed->take_unfit() && own_model_) {
            own_model_->answer_unused(shared_.snapshot().runtime->config(), cxxime::AdvancedFunction::kConvert);
        }
        ask_mixed_model(id, *entry);
        if (same_candidate_state(before, candidate_state_token(*entry))) return;
        advance_candidate_revision(*entry, before);
    }
    // Without anyone to tell, the next key shows it.
    RefreshNotifier notifier;
    {
        std::lock_guard<std::mutex> lock(continuation_mutex_);
        notifier = refresh_notifier_;
    }
    if (const std::function<void()> notify = notifier ? notifier(id) : std::function<void()>()) notify();
}

bool SessionManager::correction_session(uint32_t id, bool* may_use_model, bool* traditional, std::string* after) {
    const std::shared_ptr<SessionEntry> entry = lookup_session(id);
    if (!entry) return false;
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (entry->closing) return false;
    *may_use_model = entry->may_use_model();
    *traditional = session_state(*entry).chinese_language() == cxxime::Language::kHant;
    if (entry->engine) *after = entry->engine->text_after_caret((std::numeric_limits<int>::max)());  // the service cuts it
    return true;
}

bool SessionManager::is_user_word(const std::string& text) {
    const std::shared_ptr<const cxxime::EngineRuntimeState> loaded = shared_.snapshot().runtime;
    if (loaded && loaded->pinyin_dict().added_by_user(text)) return true;
    if (loaded && loaded->wubi_dict() && loaded->wubi_dict()->added_by_user(text)) return true;
    const std::shared_ptr<const cxxime::EnglishLexicon> english = cxxime::EnglishLexicon::shared();
    if (english && english->added_by_user(text)) return true;
    const std::shared_ptr<cxxime::Dict> hant = shared_.hant_pinyin_dict();  // null while Traditional is not ticked
    return hant && hant->added_by_user(text);
}

ProcessKeyResult SessionManager::process_key(uint32_t id, const cxxime::KeyEvent& event,
                                             uint32_t visible_candidate_count,
                                             const cxxime::CaretText& caret,
                                             bool expand_supported,
                                             bool page_shown,
                                             bool typed_may_be_logged,
                                             bool estimated_visible_count,
                                             uint64_t switch_flags) {
    const bool remember_input = remember_switch(switch_flags);
    MemoryWorker::instance().key_pressed();
    // Two-phase lock: lookup session and copy shared_ptr, then lock session
    std::shared_ptr<SessionEntry> entry;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = sessions_.find(id);
        if (it == sessions_.end()) {
            ProcessKeyResult err;
            err.status = cxxime::IPCStatus::ERR_INVALID_SESSION;
            return err;
        }
        entry = it->second;
    }
    // 1.9.5 sends the bare chord. A current TSF DLL sends SET_LANGUAGE
    // itself and a current IMM client already got its decision in ServerApp.
    if (!(entry->client_capabilities & cxxime::kClientCapabilityMixedShortcut) &&
        !(switch_flags & cxxime::kLegacyShortcut) && !event.is_key_up) {
        if (auto mixed = try_legacy_mixed_key(id, event, false, switch_flags)) return *mixed;
    }
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (entry->closing) {
        ProcessKeyResult err;
        err.status = cxxime::IPCStatus::ERR_INVALID_SESSION;
        return err;
    }
    auto& s = *entry;
    auto& engine = *s.engine;
    if (event.is_key_up && event.keycode == s.mixed_key_held) s.mixed_key_held = 0;
    const CandidateStateToken candidate_state_before = candidate_state_token(s);
    // The loaded settings; the session's own runtime (its method's) is set by align_session_to_global.
    auto resources = shared_.snapshot();
    bool trace_enabled = false;
    if (resources.runtime) {
        trace_enabled =
            resources.runtime->config().diagnostics.trace_mode !=
            cxxime::DiagnosticTraceMode::kOff;
    }
    engine.set_trace_enabled(trace_enabled);

    // Word editing (issue #103): CapsLock, which ends or clears a composition, commits the sentence instead; a key that
    // is none of its own finds the composition in the engine again. There Enter commits the sentence, as Space does.
    const bool up_repeats = event.keycode == VK_UP && !event.is_key_up && s.up_held;
    if (!event.is_key_up || event.keycode == VK_UP) s.up_held = event.keycode == VK_UP && !event.is_key_up;
    std::string due_commit;  // it goes before what this key does
    bool words_ended = false;
    if (s.word_editing() && !event.is_key_up && caps_lock_ends_composition(s, event)) {
        due_commit = commit_words(s, cxxime::OutputOptions::from(s.ime_status));
        words_ended = true;
    }
    cxxime::KeyEvent engine_event = event;
    const bool ends_word_editing = leave_word_editing_for(s, event);
    if (ends_word_editing) {
        // The key came with the count of the sentence's window, not of the candidates it goes to.
        visible_candidate_count = static_cast<uint32_t>(engine.context().visible_candidate_count);
        if (event.keycode == VK_RETURN && (event.modifiers & cxxime::kShortcutModifierMask) == 0) {
            engine_event.keycode = VK_SPACE;
        }
    }

    align_session_to_global(s);

    // 1. Sync CapsLock before OutputOptions derivation. On first activation,
    // TSF may not deliver a VK_CAPITAL event because CapsLock was already on.
    // The physical modifier bit on the first real key is still authoritative.
    bool is_caps_lock_key = event.keycode == VK_CAPITAL;
    if (!is_caps_lock_key && s.ime_status.caps_lock() != event.is_caps_lock()) {
        const GlobalVisibleState original = session_state(s);
        GlobalVisibleState state = original;
        state.caps_lock = event.is_caps_lock();
        commit_session_state(s, original, state);
        align_session_to_global(s);
    }

    // 2. derive OutputOptions
    auto opts = cxxime::OutputOptions::from(s.ime_status);
    // The language's table (issue #62; align_session_to_global set them): English's in English, else
    // the Chinese language's, which Chinese punctuation (Ctrl+.) turns on and off.
    opts.english_punct = !s.mixed->composing() && !session_state(s).chinese();
    if (opts.english_punct) {
        opts.punct_mapping = s.resources.punct_mapping_en ? s.resources.punct_mapping_en.get()
                                                          : resources.punct_mapping_en.get();
    } else {
        opts.punct_mapping = s.resources.punct_mapping ? s.resources.punct_mapping.get() : resources.punct_mapping.get();
    }
    // Issue #63: symbols typed in pairs, where the client read the text around the caret.
    opts.auto_pair = resources.runtime && resources.runtime->config().punctuation_auto_pair;
    opts.caret = caret;
    opts.ends_word_editing = ends_word_editing;

    // 3. set trace
    engine.set_trace_session_id(id);

    // An ordinary switch bound to a combination (including Shift+Space) must not reach
    // the editor as text or move selection in a mixed line when language switching is off.
    if ((s.ime_status.mixed_typing() || s.mixed_line()) && !event.is_key_up &&
        resources.runtime && resources.runtime->config().ascii_toggle_shortcut.matches(event)) {
        engine.ascii_composer().end_tap();
        ProcessKeyResult kept;
        kept.status = cxxime::IPCStatus::OK;
        kept.result = cxxime::ProcessResult::ACCEPTED;
        kept.key_handled = true;
        advance_candidate_revision(s, candidate_state_before);
        fill_session_presentation(s, kept);
        if (!s.next_words.empty()) fill_next_words_presentation(s, kept);
        return kept;
    }

    // Next words: a digit picks a word of the page shown (in learning mode Ctrl+digit types its
    // translation; learning.digits_type_translation swaps the two), the arrow keys move a highlight
    // and Space then types the highlighted word. Before an arrow key Space is a space and Tab picks
    // the first word. Esc closes the page. Other keys close it and go on as usual. A modifier keeps it. Any
    // of these keys also drops a prediction still being computed.
    const bool shows_next_words = !s.next_words.empty() && !s.composing();
    // A repeat can outrun the redraw. Keep the latest real measurement for this
    // page, even when it arrives on key-up between navigation and selection.
    if (shows_next_words && page_shown && visible_candidate_count && !estimated_visible_count) {
        s.next_visible_count = visible_candidate_count;
    }
    if (event.is_key_up && shows_next_words && s.next_highlight >= 0 && arrow_key(event.keycode)) {
        // The key-up of an arrow key that moved the highlight: used up like its key-down.
        ProcessKeyResult kept;
        kept.status = cxxime::IPCStatus::OK;
        kept.result = cxxime::ProcessResult::ACCEPTED;
        kept.key_handled = true;
        fill_next_words_presentation(s, kept);
        return kept;
    }
    if (!event.is_key_up && !arrow_key(event.keycode)) s.next_edge_key = 0;
    if (!event.is_key_up && !modifier_key(event.keycode)) {
        if (shows_next_words) {
            // Only on a page the client shows: one that came in just before the key, or that the
            // client could not show (UI-less mode, no caret), leaves the arrow keys to the caret.
            const bool plain = !event.is_ctrl() && !event.is_alt() && !event.is_shift() && page_shown;
            const bool page_key = plain && next_word_keys_client(s);
            const bool pick = event.keycode == VK_TAB || (event.keycode == VK_SPACE && s.next_highlight >= 0);
            if (page_key && (arrow_key(event.keycode) || pick) && move_next_highlight(s, event.keycode)) {
                ProcessKeyResult moved;
                moved.status = cxxime::IPCStatus::OK;
                moved.result = cxxime::ProcessResult::ACCEPTED;
                moved.key_handled = true;
                fill_next_words_presentation(s, moved);
                return moved;
            }
            if (page_key && pick) {
                const auto index = static_cast<size_t>((std::max)(0, s.next_highlight));
                if (index < s.next_words.size()) return commit_next_word(id, s, index, false, opts);
            }
            const cxxime::Config* config = resources.runtime ? &resources.runtime->config() : nullptr;
            const bool learning = config && learning_mode_shown(*config);
            const bool swapped = learning && config->digits_type_translation;
            const int index = event.is_alt() || event.is_shift() || (event.is_ctrl() && !learning)
                                  ? -1
                                  : next_word_digit(event.keycode);
            if (index >= 0 && static_cast<size_t>(index) < s.next_words.size()) {
                return commit_next_word(id, s, static_cast<size_t>(index), learning && event.is_ctrl() != swapped,
                                        opts);
            }
            if (event.keycode == VK_ESCAPE && !event.is_ctrl() && !event.is_alt() && !event.is_shift()) {
                s.next_words.clear();
                ++s.next_generation;
                ++s.candidate_revision;
                ProcessKeyResult closed;
                closed.status = cxxime::IPCStatus::OK;
                closed.result = cxxime::ProcessResult::ACCEPTED;
                closed.key_handled = true;
                fill_next_words_presentation(s, closed);
                return closed;
            }
        }
        if (!s.next_words.empty()) {
            s.next_words.clear();
            ++s.candidate_revision;
        }
        ++s.next_generation;
    }

    // 混输: its line has the key, or it starts one.
    if (s.mixed->swallows(event)) return finish_mixed(s, mixed_answer(id, s, {}, {}, opts), candidate_state_before);
    if (!up_repeats && begin_word_editing(s, event, visible_candidate_count)) {
        return finish_word_editing(s, &event, word_editing_answer(id, s, event.keycode), candidate_state_before);
    }
    if (mixed_takes_key(s, event)) {
        prepare_mixed(s);
        // Space or Enter came before the sentence was made.
        if (MixedSession::Outcome due = s.mixed->take_due_commit(&event, opts); due.handled) {
            due_commit = commit_mixed(s, due, opts, true);
            align_session_to_global(s);
            // It stands before the caret now, where the line this key may start begins.
            opts.caret.before = cxxime::last_edge(due_commit, false).ch;
            if (!opts.caret.readable) opts.caret.before_only = true;
        }
    }
    // Issue #98: a tapped Shift or Ctrl does what 2 or 3 does in the word list of word editing too.
    const bool listing = s.word_editing() && s.mixed->input().state() == cxxime::MixedInput::State::kList;
    const std::optional<int> tapped = listing ? engine.tapped_candidate(event) : std::nullopt;
    cxxime::KeyEvent line_event = event;
    if (tapped) {
        engine.ascii_composer().end_tap();
        line_event = {};
        line_event.keycode = static_cast<uint32_t>('1' + (std::max)(0, *tapped));
    }
    if (mixed_takes_key(s, line_event)) {
        prepare_mixed(s);
        if (!tapped) set_mixed_window(s, expand_supported, visible_candidate_count);  // a key-up has no window
        const bool up_again =
            up_repeats && s.word_editing() && s.mixed->input().state() == cxxime::MixedInput::State::kConverted;
        const bool eaten = up_again || tapped == cxxime::Engine::kNoCandidate;
        const MixedSession::Outcome typed = eaten ? MixedSession::Outcome{} : s.mixed->key(line_event, opts);
        if (typed.handled || eaten) {
            // Shift held for a capital letter is no tapped Shift.
            engine.ascii_composer().process_key(line_event.keycode, false, engine.context(), event.is_caps_lock());
            if (s.mixed->ordinary()) {
                return finish_word_editing(s, &event, word_editing_answer(id, s, line_event.keycode),
                                           candidate_state_before);
            }
            return finish_mixed(s, mixed_answer(id, s, typed, std::move(due_commit), opts), candidate_state_before);
        }
    }
    // The program or the engine gets this key: a line cleared by Esc no longer belongs where the caret is.
    if (!event.is_key_up && !modifier_key(event.keycode)) s.mixed->forget_cleared();
    const bool line_open = s.mixed_line(), words_open = s.word_editing();

    // 4. call Engine
    const bool was_composing = engine.context().is_composing();
    const auto key_start = std::chrono::steady_clock::now();
    // A key-up comes without the window's context (expand_supported reads false): it keeps what
    // the key-down set, or the panel would close right after every key (issue #69).
    if (!event.is_key_up) engine.set_expand_supported(expand_supported && expanded_panel_client(s));
    auto result = engine.process_key(engine_event, opts, static_cast<int>(visible_candidate_count));
    // The program gets this key and may move the caret: the text after it is read again with the next word.
    if (result == cxxime::ProcessResult::REJECTED && !event.is_key_up && !modifier_key(event.keycode)) {
        engine.set_text_after_caret({});
    }
    const bool typed_translation = result == cxxime::ProcessResult::COMMIT_TRANSLATION;
    std::string translated_by;  // issue #78: the translation came from this model, not the language pack
    if (result == cxxime::ProcessResult::COMMIT_TRANSLATION) {
        // Ctrl+1..9 in learning mode: the first sense of the translation the window shows. The
        // candidate by its global index: the bar's, or a later one in the expanded panel's
        // highlighted row (issue #69), whose translation that row shows (add_expanded_glosses).
        std::string translation;
        bool spaced = false;
        const std::optional<int> index = engine.take_translation_request();
        const std::vector<cxxime::CandidateEntry> read =
            index && *index >= engine.context().page_offset() ? engine.peek_candidates(*index, 1)
                                                              : std::vector<cxxime::CandidateEntry>{};
        const cxxime::Candidate* candidate = read.empty() ? nullptr : &read.front().candidate;
        if (candidate && resources.runtime) {
            const cxxime::Config& config = resources.runtime->config();
            bool by_translator = false;
            translation = typed_gloss(gloss_rules(s, config), *candidate, &by_translator);
            if (by_translator) translated_by = translator_provider_key(config);
            const auto& languages = config.translation_space_languages;
            spaced = std::find(languages.begin(), languages.end(),
                               gloss_target(config, *candidate)) != languages.end();
        }
        result = engine.commit_translation(index.value_or(-1), translation, spaced);
    }
    std::optional<cxxime::CandidatePick> pick = engine.take_candidate_pick();
    if (cxxime::ExperienceLog* experience = event.is_key_up && !pick ? nullptr : s.experience()) {
        if (!event.is_key_up) {
            experience->record_key(static_cast<uint32_t>(
                std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - key_start)
                    .count()));
        }
        if (pick) experience->record_pick(*pick);
    }
    count_model_pick(s, pick);

    // 5. Publish shared mode changes, the language mode among them.
    const bool temporary_ascii = engine.ascii_composer().is_temporary_ascii();
    bool new_ascii = engine.ascii_composer().is_ascii_mode();
    const GlobalVisibleState original = session_state(s);
    GlobalVisibleState state = original;
    const GlobalVisibleState typed_state = state;  // what the key was typed in (issue #78)
    const cxxime::Language language_before = state.language;
    const cxxime::Language script_before = state.mixed_script;
    bool shared_state_changed = false;
    bool ends_line = false;  // of 混输 or word editing, by a switch of the language or by voice input
    std::optional<MixedSession::Letters> kept;  // a switch of the script: the line stays
    if (is_caps_lock_key && !event.is_key_up) {
        state.caps_lock = event.is_caps_lock();
        shared_state_changed = true;
    }
    // Issue #62: a switch key goes to the next ticked language (the engine only flipped Chinese
    // and English: align_session_to_global sets its mode for the language); Caps Lock and a held
    // Shift change no language. A language not ticked is not switched to.
    const std::vector<cxxime::Language> languages = switch_languages(resources.runtime.get());
    const bool language_step = engine.ascii_composer().take_language_step();
    // An ordinary language key cannot leave 混输, even if another session switched underneath the line.
    const bool ordinary = !line_open && !state.chinese_is_mixed();
    if (ordinary && words_open) {
        const cxxime::Language from = state.language;
        const cxxime::Language to = language_step ? cxxime::next_language(languages, from)
                                    : new_ascii && !state.caps_lock && !temporary_ascii ? cxxime::Language::kEnglish
                                                                                        : from;
        if (to != from) {
            shared_state_changed |= switch_language(state, to, languages);
            ends_line = state.language == to;
        }
    } else if (ordinary && !state.caps_lock && !temporary_ascii) {
        if (language_step) {
            shared_state_changed |= switch_language(
                state, cxxime::next_language(languages, state.language), languages);
        } else if (state.chinese() == new_ascii) {
            shared_state_changed |= switch_language(
                state, new_ascii ? cxxime::Language::kEnglish : state.last_chinese, languages);
        }
    }

    // 6. Populate the return value. A Wubi fifth-key commit can start the next
    //    composition in the same engine step, so consume the commit before
    //    publishing the remaining composition state.
    ProcessKeyResult ret;
    ret.status = cxxime::IPCStatus::OK;
    ret.result = result;
    ret.voice_request = engine.take_voice_request();
    // A pair typed or a closer stepped over: the key is the IME's even with nothing committed.
    ret.caret_shift = engine.take_caret_shift();
    if (ret.caret_shift != 0) ret.key_handled = true;
    const bool other_method =
        result == cxxime::ProcessResult::SWITCH_INPUT_MODE || result == cxxime::ProcessResult::CYCLE_INPUT_STYLE;
    // 注音's keys would go on as pinyin letters in another method.
    if ((words_open && (ends_line || other_method ||
                        ret.voice_request == cxxime::Engine::VoiceRequest::kToggle)) ||
        (other_method && engine.context().composing_zhuyin())) {
        due_commit = commit_words(s, opts);
        words_ended = true;
    }

    // Handle toggle results and return updated ImeStatus.
    if (result == cxxime::ProcessResult::TOGGLE_SHAPE) {
        state.full_shape = !state.full_shape;
        shared_state_changed = true;
    } else if (result == cxxime::ProcessResult::TOGGLE_PUNCT) {
        // In English mode, the punctuation switch also switches to Chinese mode
        if (!line_open && !words_open && !state.caps_lock && !state.chinese() &&
            switch_language(state, state.last_chinese, languages)) {
            engine.ascii_composer().set_ascii_mode(false);
        }
        if (!state.mixed_english()) state.chinese_punct = !state.chinese_punct;
        shared_state_changed = true;
    } else if (result == cxxime::ProcessResult::SWITCH_INPUT_MODE) {
        if (!line_open && !state.chinese_is_mixed()) {
            engine.switch_mode(next_input_mode(engine.mode()));
            state.input_mode = engine.mode();
            shared_state_changed = true;
        }
    } else if (result == cxxime::ProcessResult::TOGGLE_ENGLISH_STYLE && ordinary) {
        state.english_words = !state.english_words;
        shared_state_changed = true;
    } else if (result == cxxime::ProcessResult::CYCLE_INPUT_STYLE) {
        if (line_open) {
            state.mixed_script = cxxime::next_language(usable_mixed_scripts(resources.runtime.get()), s.mixed->script());
            if (state.mixed_script != s.mixed->script()) {
                // One whose commit was asked for, or that another program's switch left behind, ends as it stands.
                ends_line = s.mixed->input().commit_waits() || state.language != cxxime::Language::kMixed;
                if (!ends_line) kept = s.mixed->take_letters();
            }
        } else {
            cycle_input_style(resources.runtime.get(), state);
        }
        shared_state_changed = true;
    }
    if (line_open && (ends_line || ret.voice_request == cxxime::Engine::VoiceRequest::kToggle)) {
        due_commit = end_mixed_line(s, opts);
    }

    // Taken first: the runtime of another Chinese language resets the engine.
    std::pair<std::string, cxxime::CommitSource> committed;
    const bool did_commit = result == cxxime::ProcessResult::COMMITTED;
    if (did_commit) {
        committed = engine.take_commit_text_with_source();
    }
    const bool private_commit = did_commit && engine.last_commit_phrase();

    if (shared_state_changed) {
        commit_session_state(s, original, state, remember_input);
    }
    align_session_to_global(s);
    if (kept) {
        prepare_mixed(s);
        s.mixed->read_anew(std::move(*kept));
        ask_mixed_model(id, s);
    }
    if (state.language != language_before) load_mixed_model(s);
    ret.ime_status = s.ime_status;
    if (state.mixed_script != script_before) {
        persist_mixed_script();
    } else if (line_open || state.chinese_is_mixed()) {
        // SWITCH_INPUT_MODE and the style key change nothing else in 混输.
    } else if (result == cxxime::ProcessResult::CYCLE_INPUT_STYLE &&
               state.chinese_language() == cxxime::Language::kHant) {
        persist_hant_input_style();
    } else if (result == cxxime::ProcessResult::SWITCH_INPUT_MODE ||
               result == cxxime::ProcessResult::CYCLE_INPUT_STYLE) {
        persist_input_style();
    } else if (result == cxxime::ProcessResult::TOGGLE_ENGLISH_STYLE) {
        persist_english_word_mode(ret.ime_status.english_words());
    }
    if (state.language != language_before ||
        result == cxxime::ProcessResult::SWITCH_INPUT_MODE ||
        result == cxxime::ProcessResult::CYCLE_INPUT_STYLE ||
        result == cxxime::ProcessResult::TOGGLE_ENGLISH_STYLE) {
        tell_input_switched();
    }

    std::string next_lang;  // a word committed: next words in this language
    if (result == cxxime::ProcessResult::COMMITTED) {
        const auto& [raw, source] = committed;
        ret.commit_text = cxxime::OutputComposer::transform(raw, opts, source);
        count_typing(s, typed_state, typed_translation ? "translate" : nullptr, ret.commit_text);
        if (!translated_by.empty() && !ret.commit_text.empty()) {
            if (cxxime::ProfileStats* stats = s.profile()) stats->count_translation(translated_by);
        }
        ret.composing = engine.context().is_composing();
        const bool chinese = s.ime_status.chinese_mode();
        // No next words with the caret inside a pair just typed (they would follow its closing half).
        if (!private_commit && !ret.composing && ret.caret_shift == 0 && commit_brings_next_words(raw, source, chinese)) {
            next_lang = chinese ? "zh" : "en";
        }
    } else if (result == cxxime::ProcessResult::TOGGLE_PUNCT
            || result == cxxime::ProcessResult::TOGGLE_SHAPE
            || result == cxxime::ProcessResult::TOGGLE_ENGLISH_STYLE
            || result == cxxime::ProcessResult::CYCLE_INPUT_STYLE) {
        ret.composing = engine.context().is_composing();
    } else if (result == cxxime::ProcessResult::SWITCH_INPUT_MODE) {
        ret.composing = false;
    } else {
        ret.composing = engine.context().is_composing();
    }
    if (!due_commit.empty()) {
        ret.commit_text.insert(0, due_commit);
        ret.result = cxxime::ProcessResult::COMMITTED;
        ret.key_handled = true;  // a key the program would get after the text it was pressed for (Enter twice) is used up
    }
    // A mode switch (a tapped Shift, the style keys) ends the next words.
    if (!s.next_words.empty() && (shared_state_changed || result == cxxime::ProcessResult::SWITCH_INPUT_MODE)) {
        s.next_words.clear();
        ++s.next_generation;
        ++s.candidate_revision;
    }
    advance_candidate_revision(s, candidate_state_before);
    fill_session_presentation(s, ret);
    if (!ret.composing && !s.next_words.empty()) fill_next_words_presentation(s, ret);
    if (words_ended) {
        track_input(s, nullptr, true, true, ret, pick);
    } else if ((!event.is_key_up || pick) && !line_open && !words_open && due_commit.empty()) {  // no input records from 混输
        track_input(s, &event, was_composing, result != cxxime::ProcessResult::REJECTED, ret,
                    pick);
    }

    // trace log
    if (trace_enabled && engine.last_trace().should_log()) {
        const bool show_typed = typed_may_be_logged && !s.private_input && !private_commit &&
                                !private_candidates(engine.context());
        (show_typed ? engine.last_trace() : engine.last_trace().without_typed()).log_unchecked();
    }

    schedule_continuation(id, s);
    s.plugin_refreshes = 0;
    schedule_plugin_rank(id, s);
    if (!next_lang.empty()) schedule_next_words(id, s, next_lang, ret.commit_text);
    if (!was_composing && s.engine->context().is_composing()) {
        trace_choice_not_asked(s);
        read_ahead_for_next_words(id, s);
    }
    return ret;
}

bool SessionManager::set_voice_capture(uint32_t id, bool capturing) {
    std::shared_ptr<SessionEntry> entry = lookup_session(id);
    if (!entry) return false;
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (entry->closing || !entry->engine) return false;
    entry->engine->set_voice_capture(capturing);
    return true;
}

uint64_t SessionManager::client_capabilities(uint32_t id) {
    std::shared_ptr<SessionEntry> entry = lookup_session(id);
    if (!entry) return 0;
    std::lock_guard<std::mutex> lock(entry->mutex);
    return entry->closing ? 0 : entry->client_capabilities;
}

bool SessionManager::voice_plugin_allowed(uint32_t id) {
    std::shared_ptr<SessionEntry> entry = lookup_session(id);
    if (!entry) return false;
    std::lock_guard<std::mutex> lock(entry->mutex);
    const std::shared_ptr<const cxxime::EngineRuntimeState> runtime = shared_.snapshot().runtime;
    return !entry->closing && runtime && entry->may_use_plugins(runtime->config());
}

bool SessionManager::ordinary_box(uint32_t id) {
    std::shared_ptr<SessionEntry> entry = lookup_session(id);
    if (!entry) return false;
    std::lock_guard<std::mutex> lock(entry->mutex);
    return entry->may_use_model();
}

void SessionManager::count_typing(const SessionEntry& entry, const GlobalVisibleState& typed, const char* method,
                                  const std::string& text) {
    cxxime::ProfileStats* stats = entry.profile();
    if (!stats || text.empty() || !entry.engine) return;
    // A commit the engine just gave (no method named): a custom phrase is not counted.
    if (!method && entry.engine->last_commit_phrase()) return;
    const cxxime::Language language = typed.typed_language();
    std::string name;
    if (method) {
        name = method;
    } else if (!typed.chinese()) {
        name = "english";
    } else if (typed.chinese_is_mixed()) {
        name = "mixed";
    } else if (language == cxxime::Language::kHant) {
        name = typed.hant_method;  // full, shuangpin, zhuyin, jyutping, wubi or table:<id>
    } else {
        name = typed.input_mode == cxxime::InputMode::WUBI ? typed.hans_table  // wubi or table:<id>
                                                           : cxxime::input_style_name(0, typed.pinyin_style);
    }
    // 自动记忆 reads what is typed with 混输, nothing else.
    if (MemoryWorker* memory = name == "mixed" ? entry.memory() : nullptr) memory->add(&entry, text);
    stats->count_commit(language, name, text);
}

void SessionManager::count_voice_commit(uint32_t id, const std::string& text, const std::string& provider,
                                        const std::string& name, std::optional<std::uint32_t> model_ms) {
    std::shared_ptr<SessionEntry> entry = lookup_session(id);
    if (!entry) return;
    std::lock_guard<std::mutex> lock(entry->mutex);
    const GlobalVisibleState typed = session_state(*entry);
    if (entry->closing) return;
    count_typing(*entry, typed, "voice", text);
    cxxime::ProfileStats* stats = entry->profile();
    if (!stats || provider.empty() || text.empty()) return;
    stats->note_name(provider, name);
    stats->count_voice(provider, text);
    if (model_ms) stats->count_latency(provider, cxxime::ProfileStats::Scene::kVoice, *model_ms);
}

std::string SessionManager::model_provider_key(const cxxime::Config& config, cxxime::ModelScenario scenario) {
    cxxime::ProfileStats& stats = cxxime::ProfileStats::instance();
    const cxxime::ModelProviderInfo provider = cxxime::configured_provider(scenario, config);
    if (provider.builtin) {
        const std::string model = cxxime::LayaRerank::instance().stats().model_name;
        return model.empty() ? std::string() : cxxime::ProfileStats::provider_key(false, model);
    }
    const std::string key = cxxime::ProfileStats::provider_key(true, provider.id);
    if (plugin_host_) {
        const cxxime::plugin::Capability capability =
            scenario == cxxime::ModelScenario::kNext      ? cxxime::plugin::Capability::kNext
            : scenario == cxxime::ModelScenario::kCompose ? cxxime::plugin::Capability::kCompose
                                                          : cxxime::plugin::Capability::kRank;
        stats.note_name(key, plugin_host_->plugin_name(capability));
    }
    return key;
}

std::string SessionManager::translator_provider_key(const cxxime::Config& config) {
    if (!cxxime::translate_plugin_chosen(config)) return cxxime::ProfileStats::provider_key(false, "translator");
    const std::string key = cxxime::ProfileStats::provider_key(true, config.plugins.translate);
    if (plugin_host_) {
        cxxime::ProfileStats::instance().note_name(key,
                                                   plugin_host_->plugin_name(cxxime::plugin::Capability::kTranslate));
    }
    return key;
}

void SessionManager::count_model_pick(const SessionEntry& entry, const std::optional<cxxime::CandidatePick>& pick) {
    cxxime::ProfileStats* stats = entry.profile();
    if (!stats || !pick || !entry.resources.runtime) return;
    using cxxime::RecommendedBy;
    const RecommendedBy by = pick->query_by;
    if (by == RecommendedBy::kNone || by == RecommendedBy::kRule) return;
    const bool sentence = by == RecommendedBy::kLayaSentence || by == RecommendedBy::kPluginCompose;
    const bool plugin = by == RecommendedBy::kPluginRank || by == RecommendedBy::kPluginCompose;
    const cxxime::Config& config = entry.resources.runtime->config();
    std::string provider;
    if (plugin) {
        const cxxime::ModelScenario scenario = sentence ? cxxime::ModelScenario::kCompose : cxxime::ModelScenario::kRank;
        if (cxxime::plugin_chosen(config, scenario)) provider = model_provider_key(config, scenario);
    } else {
        const std::string model = cxxime::LayaRerank::instance().stats().model_name;
        if (!model.empty()) provider = cxxime::ProfileStats::provider_key(false, model);
    }
    if (provider.empty()) return;
    stats->count_pick(
        provider, sentence ? cxxime::ProfileStats::Scene::kSentence : cxxime::ProfileStats::Scene::kWord,
        pick->query_picked, pick->query_picked && pick->query_promoted);
}

bool SessionManager::typing_english(uint32_t id) {
    if (auto entry = lookup_session(id)) {
        std::lock_guard<std::mutex> lock(entry->mutex);
        return !session_state(*entry).chinese();
    }
    return !snapshot_global_state().chinese();
}

cxxime::Language SessionManager::typing_language() {
    return snapshot_global_state().typed_language();
}

std::shared_ptr<const cxxime::PunctMapping> SessionManager::punctuation_table(uint32_t id) {
    if (typing_english(id)) {
        const SharedResourceSnapshot loaded = shared_.snapshot();
        if (!loaded.runtime) return nullptr;
        return std::make_shared<cxxime::PunctMapping>(cxxime::voice_english_punctuation(loaded.runtime->config()));
    }
    if (std::shared_ptr<SessionEntry> entry = lookup_session(id)) {
        std::lock_guard<std::mutex> lock(entry->mutex);
        if (!entry->closing && entry->resources.punct_mapping) return entry->resources.punct_mapping;
    }
    return shared_.snapshot().punct_mapping;
}

cxxime::CandidatePage SessionManager::search_candidates(const std::string& input) {
    if (input.empty()) {
        return {};
    }

    const auto resources = shared_.snapshot();
    if (!resources.runtime) {
        return {};
    }

    const auto visible_state = snapshot_global_state();
    cxxime::Engine search_engine;
    if (!search_engine.initialize(resources.runtime)) {
        return {};
    }
    search_engine.set_pinyin_style(cxxime::PinyinStyle::kFull);  // the search box takes full pinyin
    search_engine.switch_mode(visible_state.input_mode);
    cxxime::CandidatePage page = search_engine.translate_for_search(input, 10);
    std::vector<cxxime::Candidate> filtered;
    filtered.reserve(page.candidates.size());
    for (auto& candidate : page.candidates) {
        if (candidate.origin == cxxime::CandidateOrigin::kComposed || candidate.text.empty()) {
            continue;
        }

        bool redundant = false;
        for (auto it = filtered.begin(); it != filtered.end();) {
            const bool existing_prefix = candidate.text.size() >= it->text.size() &&
                candidate.text.compare(0, it->text.size(), it->text) == 0;
            const bool candidate_prefix = it->text.size() >= candidate.text.size() &&
                it->text.compare(0, candidate.text.size(), candidate.text) == 0;
            if (!existing_prefix && !candidate_prefix) {
                ++it;
                continue;
            }
            if (it->text.size() <= candidate.text.size()) {
                redundant = true;
                break;
            }
            it = filtered.erase(it);
        }
        if (!redundant) {
            filtered.push_back(std::move(candidate));
        }
    }
    page.candidates = std::move(filtered);
    page.extent.known_count = static_cast<int>(page.candidates.size());
    page.extent.state = cxxime::CandidateExtentState::kExhausted;
    page.page_index = 0;
    page.page_offset = 0;
    page.page_size = 10;
    page.highlighted = page.candidates.empty() ? -1 : 0;
    return page;
}

bool SessionManager::record_search_result(const std::string& input,
                                          const std::string& result) {
    if (input.empty() || result.empty()) {
        return false;
    }
    const auto resources = shared_.snapshot();
    if (!resources.runtime) {
        return false;
    }

    const auto visible_state = snapshot_global_state();
    cxxime::Engine search_engine;
    if (!search_engine.initialize(resources.runtime)) {
        return false;
    }
    search_engine.switch_mode(visible_state.input_mode);
    return search_engine.record_search_result(input, result);
}

ProcessKeyResult SessionManager::select_candidate(uint32_t id, int index,
                                                  uint64_t candidate_revision, bool global) {
    std::shared_ptr<SessionEntry> entry;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = sessions_.find(id);
        if (it == sessions_.end()) {
            ProcessKeyResult err;
            err.status = cxxime::IPCStatus::ERR_INVALID_SESSION;
            return err;
        }
        entry = it->second;
    }
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (entry->closing) {
        ProcessKeyResult err;
        err.status = cxxime::IPCStatus::ERR_INVALID_SESSION;
        return err;
    }
    auto& s = *entry;
    const CandidateStateToken candidate_state_before_alignment = candidate_state_token(s);
    align_session_to_global(s);
    advance_candidate_revision(s, candidate_state_before_alignment);
    auto opts = cxxime::OutputOptions::from(s.ime_status);
    // A click on a next word types it.
    if (!global && !s.next_words.empty() && !s.composing() && index >= 0 &&
        static_cast<size_t>(index) < s.next_words.size()) {
        return commit_next_word(id, s, static_cast<size_t>(index), false, opts);
    }
    ProcessKeyResult ret;
    ret.status = cxxime::IPCStatus::OK;
    ret.ime_status = s.ime_status;

    const bool revision_required =
        (s.client_capabilities & cxxime::kClientCapabilitySegmentedSelection) != 0;
    if (revision_required && candidate_revision != s.candidate_revision) {
        ret.status = cxxime::IPCStatus::ERR_STALE_CANDIDATE;
        ret.result = cxxime::ProcessResult::REJECTED;
        fill_session_presentation(s, ret);
        return ret;
    }
    if (s.mixed->composing()) {
        const CandidateStateToken candidate_state_before = candidate_state_token(s);
        prepare_mixed(s);
        const MixedSession::Outcome picked = global ? s.mixed->pick_word(index) : s.mixed->pick(index);
        if (!picked.handled) {
            ret.status = cxxime::IPCStatus::ERR_ENGINE_PROCESS_FAILED;
            ret.result = cxxime::ProcessResult::REJECTED;
            fill_session_presentation(s, ret);
            return ret;
        }
        if (s.mixed->ordinary()) {
            return finish_word_editing(s, nullptr, word_editing_answer(id, s, 0), candidate_state_before);
        }
        return finish_mixed(s, mixed_answer(id, s, picked, {}, opts), candidate_state_before);
    }
    // Aux codes matching nothing: an older TSF DLL (no kClientCapabilityAuxCode) does not know the
    // list is greyed, and its Finalize or Space would pick the first candidate. Nothing happens;
    // Backspace fixes the codes, Enter commits the typed text.
    if (s.engine->context().aux_error() &&
        (s.client_capabilities & cxxime::kClientCapabilityAuxCode) == 0) {
        ret.result = cxxime::ProcessResult::REJECTED;
        fill_session_presentation(s, ret);
        return ret;
    }

    const CandidateStateToken candidate_state_before = candidate_state_token(s);
    const bool was_composing = s.engine->context().is_composing();
    std::optional<cxxime::CandidatePick> pick;
    if (global ? s.engine->select_global(index) : s.engine->select_candidate(index)) {
        pick = s.engine->take_candidate_pick();
        if (cxxime::ExperienceLog* experience = pick ? s.experience() : nullptr) experience->record_pick(*pick);
        count_model_pick(s, pick);
        if (s.engine->context().is_composing()) {
            ret.result = cxxime::ProcessResult::ACCEPTED;
        } else {
            auto [raw, source] = s.engine->take_commit_text_with_source();
            ret.commit_text = cxxime::OutputComposer::transform(raw, opts, source);
            ret.result = cxxime::ProcessResult::COMMITTED;
            count_typing(s, session_state(s), nullptr, ret.commit_text);
        }
    } else {
        ret.status = cxxime::IPCStatus::ERR_ENGINE_PROCESS_FAILED;
        ret.result = cxxime::ProcessResult::REJECTED;
    }
    advance_candidate_revision(s, candidate_state_before);
    fill_session_presentation(s, ret);
    // A mouse pick: part of the current input, without a key.
    track_input(s, nullptr, was_composing, pick.has_value(), ret, pick);
    schedule_continuation(id, s);
    s.plugin_refreshes = 0;
    schedule_plugin_rank(id, s);
    return ret;
}

SessionEntry::SessionEntry() : mixed(std::make_unique<MixedSession>()) {}
SessionEntry::~SessionEntry() = default;

bool SessionEntry::composing() const {
    return engine->context().is_composing() || mixed->composing();
}

bool SessionEntry::mixed_line() const { return mixed->composing() && !mixed->ordinary(); }

bool SessionEntry::word_editing() const { return mixed->composing() && mixed->ordinary(); }

SessionManager::SessionManager()
    : next_words_builtin_(std::make_unique<cxxime::BuiltinNextWords>()),
      next_words_plugin_(std::make_unique<cxxime::PluginNextWords>(nullptr)),
      mixed_model_{[](const cxxime::Config& config) { return cxxime::uni::mixed_ready(config); },
                   [] { return UniQueue::instance().ready(); },
                   [](const UniQueue::Options& options, UniQueue::Priority priority, cxxime::uni::Lora lora,
                      cxxime::uni::Prompt prompt, int max_tokens, int timeout_ms,
                      std::function<void(cxxime::uni::Written)> done) {
                       return UniQueue::instance().write(options, priority, lora, std::move(prompt), max_tokens,
                                                         timeout_ms, std::move(done));
                   },
                   [](UniQueue::Ticket ticket) { UniQueue::instance().cancel(ticket); },
                   [](const cxxime::Config& config) { return cxxime::uni::mixed_reads_code(config); }},
      word_lists_(std::make_unique<WordListApplier>([this] {
          const auto runtime = shared_.snapshot().runtime;
          return runtime ? WordListTarget{runtime->pinyin_dict_ptr(), runtime->wubi_dict_ptr(), runtime->config().uni.common_word}
                         : WordListTarget{};
      }, [this] { refresh_word_lists(); })) {}

void SessionManager::set_mixed_model(MixedModel model) {
    mixed_model_ = std::move(model);
    update_mixed_ready();
}

SessionManager::~SessionManager() {
    word_lists_.reset();
    stop_background_continuation();
}

void SessionManager::apply_word_lists(bool rebuild, bool refresh) { word_lists_->apply(rebuild, refresh); }

// A client might have sent a key for the old page already. Use the normal refresh
// path: only when the client requests its new page may the visible slots change.
void SessionManager::refresh_word_lists() {
    std::vector<std::pair<uint32_t, std::shared_ptr<SessionEntry>>> entries;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& item : sessions_) entries.emplace_back(item.first, item.second);
    }
    for (const auto& [id, entry] : entries) {
        std::string key;
        {
            std::lock_guard<std::mutex> lock(entry->mutex);
            if (entry->closing || !entry->engine) continue;
            entry->engine->clear_query_cache();
            if (!entry->engine->context().is_composing() || entry->mixed->composing()) continue;
            key = entry->engine->continuation_key();
        }
        continuation_done(id, key);
    }
}

void SessionManager::wait_for_word_lists() { word_lists_->wait(); }

void SessionManager::start_background_continuation(RefreshNotifier notifier) {
    std::lock_guard<std::mutex> lock(continuation_mutex_);
    if (continuation_worker_) return;
    refresh_notifier_ = std::move(notifier);
    continuation_worker_ = std::make_unique<ContinuationWorker>(
        [](const cxxime::ContinuationWork& work, const cxxime::EngineRuntimeState& runtime,
           const ContinuationWorker::Stale& stale, bool profile) {
            return cxxime::LayaRerank::instance().compute_continuation(runtime.config(), work, stale, profile);
        },
        [this](uint32_t id, const std::string& key) { continuation_done(id, key); });
    cxxime::LayaRerank::instance().set_continuation_in_background(true);
    if (plugin_ranking_) {
        plugin_worker_ = std::make_unique<cxxime::plugin::RankWorker>(
            [ranking = plugin_ranking_.get()](const cxxime::PluginRankQuery& query) {
                return ranking->ask(query);
            },
            [this](uint32_t id, const std::string& key) { continuation_done(id, key); });
    }
    if (plugin_composing_) {
        plugin_compose_worker_ = std::make_unique<cxxime::plugin::RankWorker>(
            [composing = plugin_composing_.get()](const cxxime::PluginRankQuery& query) {
                return composing->ask(query);
            },
            [this](uint32_t id, const std::string& key) { continuation_done(id, key); });
    }
    choice_worker_ = std::make_unique<cxxime::plugin::RankWorker>(
        [this](const cxxime::PluginRankQuery& query) {
            const std::shared_ptr<const cxxime::EngineRuntimeState> runtime = shared_.snapshot().runtime;
            if (!runtime) return false;
            const cxxime::PluginRanker* ranker = choice_ranker(runtime->config());
            if (!ranker) return false;
            if (ranker != &choice_scorer_) return choice_ranking_->ask(query);
            const std::chrono::milliseconds limit(runtime->config().uni.choice.timeout_ms);
            return choice_scorer_.ask(query, UniScorer::Clock::now() + limit).has_value();
        },
        [this](uint32_t id, const std::string& key) { continuation_done(id, key); });
    read_ahead_worker_ = std::make_unique<cxxime::plugin::RankWorker>(
        [this](const cxxime::PluginRankQuery& query) {
            predict_scorer_.read_ahead(query);
            return false;  // nothing to show
        },
        [](uint32_t, const std::string&) {});
    next_words_worker_ = std::make_unique<NextWordsWorker>(
        // The chain has ONE provider (model_providers.h): the plugin the settings choose, or the built-in
        // model. A plugin with no answer (not running yet, failed) gives an empty list, never the model's.
        [this, builtin = *next_words_builtin_, plugin = *next_words_plugin_](
            const NextWordsWorker::Request& request) mutable {
            if (request.late) return request.late->page();
            cxxime::NextWordsAsk ask{request.context, request.lang, request.count,
                                     &request.runtime->config(), request.chinese_punctuation};
            ask.profile = request.profile;
            std::vector<cxxime::NextWordsProvider*> chain;
            if (request.plugin) chain.push_back(&plugin);
            if (request.builtin) chain.push_back(&builtin);
            long long ms = 0;
            std::vector<std::string> words;
            if (request.own) {
                const auto two = std::make_shared<NextWordsOfTwo>(
                    std::shared_ptr<const cxxime::Config>(request.runtime, ask.config), ask,
                    [this, request](const std::shared_ptr<NextWordsOfTwo>& late) {
                        NextWordsWorker::Request again = request;
                        again.late = late;
                        again.profile_provider.clear();
                        std::lock_guard<std::mutex> lock(continuation_mutex_);
                        if (next_words_worker_) next_words_worker_->submit(request.session_id, std::move(again));
                    });
                two->start(*plugin_host_, *request.own, request.builtin ? &builtin : nullptr, &ms);
                words = two->wait(request.until);
            } else {
                words = scored_next_words(chain, ask, predict_scorer_, request.second.get(), request.until, &ms);
            }
            if (!words.empty() && !request.profile_provider.empty()) {  // issue #78: the model's time
                cxxime::ProfileStats::instance().count_latency(request.profile_provider,
                                                               cxxime::ProfileStats::Scene::kNext,
                                                               static_cast<std::uint32_t>(ms));
            }
            return words;
        },
        [this](uint32_t id, uint64_t generation, std::vector<std::string> words) {
            next_words_done(id, generation, std::move(words));
        });
}

void SessionManager::set_next_words_source(NextWordsSource source) {
    set_next_words_ask_source([source = std::move(source)](const cxxime::NextWordsAsk& ask) {
        return source(ask.context, ask.lang, ask.count);
    });
}

void SessionManager::set_next_words_ask_source(
    std::function<std::vector<std::string>(const cxxime::NextWordsAsk& ask)> source) {
    std::lock_guard<std::mutex> lock(continuation_mutex_);
    next_words_builtin_->set_source(std::move(source));
}

void SessionManager::stop_background_continuation() {
    std::unique_ptr<ContinuationWorker> worker;
    std::unique_ptr<NextWordsWorker> next_worker;
    std::unique_ptr<cxxime::plugin::RankWorker> plugin_worker;
    std::unique_ptr<cxxime::plugin::RankWorker> plugin_compose_worker;
    std::unique_ptr<cxxime::plugin::RankWorker> choice_worker;
    std::unique_ptr<cxxime::plugin::RankWorker> read_ahead_worker;
    {
        std::lock_guard<std::mutex> lock(continuation_mutex_);
        worker = std::move(continuation_worker_);
        next_worker = std::move(next_words_worker_);
        plugin_worker = std::move(plugin_worker_);
        plugin_compose_worker = std::move(plugin_compose_worker_);
        choice_worker = std::move(choice_worker_);
        read_ahead_worker = std::move(read_ahead_worker_);
    }
    if (plugin_worker) plugin_worker->stop();
    if (plugin_compose_worker) plugin_compose_worker->stop();
    if (choice_worker) choice_worker->stop();
    if (read_ahead_worker) read_ahead_worker->stop();
    if (next_worker) next_worker->stop();
    if (!worker) return;
    cxxime::LayaRerank::instance().set_continuation_in_background(false);
    worker->stop();
}

void SessionManager::schedule_continuation(uint32_t id, SessionEntry& entry) {
    std::string key;
    std::shared_ptr<const cxxime::ContinuationWork> work = entry.engine->take_continuation_work(&key);
    // A client that cannot fetch a page without a key would show one thing and commit another.
    if (!work || (entry.client_capabilities & cxxime::kClientCapabilityCandidateRefresh) == 0) {
        return;
    }
    std::shared_ptr<const cxxime::EngineRuntimeState> runtime = shared_.snapshot().runtime;
    if (!runtime) return;
    const std::chrono::milliseconds delay(runtime->config().laya.continuation_delay_ms);
    std::lock_guard<std::mutex> lock(continuation_mutex_);
    if (!continuation_worker_) return;
    continuation_worker_->submit(id, std::move(key), std::move(work), std::move(runtime), delay,
                                 entry.profile() != nullptr);
}

void SessionManager::trace_choice_not_asked(const SessionEntry& entry) {
    const bool paused = choice_scorer_.paused();
    if (!entry.ime_status.chinese_mode() || (!paused && !choice_scorer_.active())) return;
    if (!advanced_model_allowed(entry)) {
        trace_model_unused("choice", closed_box(entry), {}, entry.id);
    } else if (entry.engine->laya_context(1).find_first_not_of(" \t\r\n") == std::string::npos) {
        trace_model_unused("choice", "no_text", {}, entry.id);
    } else if (paused) {
        trace_model_unused("choice", "unavailable", {}, entry.id);
    }
}

bool SessionManager::schedule_choice(uint32_t id, SessionEntry& entry, bool refresh) {
    std::string key;
    std::shared_ptr<const cxxime::PluginRankQuery> work = entry.engine->take_choice_work(&key);
    if (work && refresh && choice_ranking_ && choice_ranking_->failed(*work)) work = nullptr;
    std::chrono::milliseconds delay(0);
    if (work) {
        const std::shared_ptr<const cxxime::EngineRuntimeState> runtime = shared_.snapshot().runtime;
        if (runtime) delay = std::chrono::milliseconds(runtime->config().laya.continuation_delay_ms);
    }
    std::lock_guard<std::mutex> lock(continuation_mutex_);
    if (!choice_worker_) return false;
    if (!work) {  // typed on: a question not yet asked is not asked
        choice_worker_->cancel(id, entry.engine->continuation_key());
        return false;
    }
    choice_worker_->submit(id, std::move(key), std::move(work), delay);
    return true;
}

bool SessionManager::schedule_plugin_rank(uint32_t id, SessionEntry& entry, bool refresh) {
    const bool choice_asked = schedule_choice(id, entry, refresh);
    std::string key;
    std::string compose_key;
    std::shared_ptr<const cxxime::PluginRankQuery> work = entry.engine->take_plugin_rank_work(&key);
    std::shared_ptr<const cxxime::PluginRankQuery> compose_work =
        entry.engine->take_plugin_compose_work(&compose_key);
    if (work && refresh && plugin_ranking_ && plugin_ranking_->failed(*work)) work = nullptr;
    if (compose_work && refresh && plugin_composing_ && plugin_composing_->failed(*compose_work)) compose_work = nullptr;
    std::chrono::milliseconds delay(0);
    if (work || compose_work) {
        const std::shared_ptr<const cxxime::EngineRuntimeState> runtime = shared_.snapshot().runtime;
        if (runtime) delay = std::chrono::milliseconds(runtime->config().laya.continuation_delay_ms);
    }
    std::lock_guard<std::mutex> lock(continuation_mutex_);
    if (!plugin_worker_ && !plugin_compose_worker_) return choice_asked;
    const std::string current = entry.engine->continuation_key();
    bool submitted = choice_asked;
    // Each question to its own worker: a slow compose plugin must not hold back word choice.
    if (plugin_worker_) {
        if (work) {
            plugin_worker_->submit(id, std::move(key), std::move(work), delay);
            submitted = true;
        } else {  // typed on: a question not yet asked is not asked
            plugin_worker_->cancel(id, current);
        }
    }
    if (plugin_compose_worker_) {
        if (compose_work) {
            plugin_compose_worker_->submit(id, std::move(compose_key), std::move(compose_work), delay);
            submitted = true;
        } else {
            plugin_compose_worker_->cancel(id, current);
        }
    }
    return submitted;
}

void SessionManager::continuation_done(uint32_t id, const std::string& key) {
    auto entry = lookup_session(id);
    if (!entry) return;
    RefreshNotifier notifier;
    {
        std::lock_guard<std::mutex> lock(continuation_mutex_);
        notifier = refresh_notifier_;
    }
    // Only a client that can be told fetches the page.
    std::function<void()> notify = notifier ? notifier(id) : std::function<void()>();
    if (!notify) return;
    {
        std::lock_guard<std::mutex> lock(entry->mutex);
        if (entry->closing || entry->engine->continuation_key() != key) return;
        entry->continuation_ready = key;
    }
    notify();
}

void SessionManager::plugins_reconfigured() {
    RefreshNotifier notifier;
    {
        std::lock_guard<std::mutex> lock(continuation_mutex_);
        notifier = refresh_notifier_;
    }
    // Nothing to ask (no host, or no rank or compose plugin chosen and running under the host's settings):
    // no session is told, so the pages of the built-in model stay exactly as they are.
    const std::shared_ptr<const cxxime::EngineRuntimeState> runtime = shared_.snapshot().runtime;
    const bool own_choice = choice_ranking_ && choice_ranking_->active() && runtime &&
                            choice_ranker(runtime->config()) == choice_ranking_.get();
    const bool asking = (plugin_ranking_ && plugin_ranking_->active()) ||
                        (plugin_composing_ && plugin_composing_->active()) || own_choice;
    if (!notifier || !asking) return;
    std::vector<std::pair<uint32_t, std::shared_ptr<SessionEntry>>> entries;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        entries.reserve(sessions_.size());
        for (auto& item : sessions_) entries.emplace_back(item.first, item.second);
    }
    for (auto& [id, entry] : entries) {
        {
            std::lock_guard<std::mutex> lock(entry->mutex);
            // A box plugins are not allowed in, or a client that cannot fetch a page without a key: none is asked.
            if (entry->closing || !entry->engine->context().is_composing() || !external_provider_allowed(*entry)) {
                continue;
            }
        }
        // Only a client that can be told fetches the page (as in continuation_done).
        std::function<void()> notify = notifier(id);
        if (!notify) continue;
        {
            std::lock_guard<std::mutex> lock(entry->mutex);
            if (entry->closing || !entry->engine->context().is_composing()) continue;
            // The page the refresh composes may ask the new plugin: a question count of its own.
            entry->continuation_ready = entry->engine->continuation_key();
            entry->plugin_refreshes = 0;
        }
        notify();
    }
}

void SessionManager::schedule_next_words(uint32_t id, SessionEntry& entry, const std::string& lang,
                                          const std::string& committed) {
    entry.next_words.clear();
    ++entry.next_generation;
    // Debug output only (no log file): why a commit brought no next words.
    auto note = [&](const char* why) {
        OutputDebugStringA((std::string("[ZhiyiIME] next words: ") + why + " (" + lang + ")\n").c_str());
    };
    if ((entry.client_capabilities & cxxime::kClientCapabilityNextWords) == 0) return note("client cannot show them");
    std::shared_ptr<const cxxime::EngineRuntimeState> runtime = entry.resources.runtime;
    if (!runtime) return note("no runtime");
    const cxxime::Config& config = runtime->config();
    // The one provider of the scenario (model_providers.h): the next-words plugin when the settings choose
    // one, else the built-in model. laya.next_words is the switch for both (issue #95: on its own, not under
    // laya.rank / laya.compose).
    const bool external_allowed = external_provider_allowed(entry);
    const bool plugin = next_words_plugin_->available(external_allowed, config);
    const bool builtin = next_words_builtin_->available(external_allowed, config);
    if (!config.laya.next_words) return note("off in the settings");
    if (!plugin && !builtin) {
        // A chosen plugin never hands over to the built-in model: no words (not allowed in this box, no host).
        return note(cxxime::plugin_chosen(config, cxxime::ModelScenario::kNext)
                        ? "a plugin is chosen but not allowed here"
                        : "off in the settings");
    }
    // 高级联想: Chinese only (English gained nothing).
    std::shared_ptr<const cxxime::plugin::NextRequest> own;
    if (lang == "zh") own = own_next_question(entry, config, committed);
    if (builtin && !own) {  // the user's own model has words without it
        bool has_source = false;
        {
            std::lock_guard<std::mutex> lock(continuation_mutex_);
            has_source = next_words_builtin_->has_source();
        }
        if (!has_source && !cxxime::LayaRerank::instance().has_next_words()) {
            return note("the model has no decoder");
        }
    }
    entry.next_lang = lang;
    entry.next_provider = model_provider_key(config, cxxime::ModelScenario::kNext);
    NextWordsWorker::Request request;
    request.generation = entry.next_generation;
    // F4: the "next words" number. A plugin gets at most that many characters (plugin_host.cc cuts them with
    // steady_text). The built-in model gets the word just committed whole, whatever the number (0 too: D5, user
    // 2026-12-07), and before it the text up to the number's last characters (at most its cap, 512; the decoder then
    // takes its last tokens): the last max(commit, N) characters. A private box: the committed word alone, never more.
    const int next_chars = cxxime::role_chars(config, cxxime::ContextRole::kNext);
    const std::size_t builtin_chars = static_cast<std::size_t>(
        (std::min)(next_chars, cxxime::approx_builtin_cap(cxxime::ContextRole::kNext)));
    std::string context;
    if (entry.private_input) {
        context = committed;
    } else if (plugin) {
        context = entry.engine->laya_context(static_cast<std::size_t>(next_chars));
    } else {
        context = builtin_next_context(entry.engine->laya_context((std::max)(builtin_chars, code_points(committed))),
                                       committed);
    }
    request.context = plain_line_breaks(context);
    if (lang == "zh") {
        request.second = next_words_question(entry, config, committed);
        const bool paused = predict_scorer_.paused();
        if ((paused || predict_scorer_.active()) && !advanced_model_allowed(entry)) {
            trace_model_unused("next", closed_box(entry), {}, entry.id);
        } else if (paused) {
            trace_model_unused("next", "unavailable", {}, entry.id);
        }
    }
    request.own = std::move(own);
    if (request.second || request.own) {
        request.until = std::chrono::steady_clock::now() + std::chrono::milliseconds(config.uni.predict.wait_ms);
    }
    request.lang = lang;
    request.plugin = plugin;
    request.builtin = builtin;
    request.profile = entry.profile() != nullptr;
    if (!plugin && request.profile) request.profile_provider = entry.next_provider;
    request.count = static_cast<size_t>((std::max)(1, (std::min)(config.page_size, 10)));
    // Punctuation marks in the list (user 2026-12-12) as the punctuation keys would type them: full-width with
    // Chinese punctuation, half-width with English punctuation or in English mode. Switching the punctuation closes
    // the page (process_key's shared state change, toggle_punct).
    request.chinese_punctuation = cxxime::OutputOptions::from(entry.ime_status).chinese_punct;
    request.runtime = std::move(runtime);
    std::lock_guard<std::mutex> lock(continuation_mutex_);
    if (next_words_worker_) next_words_worker_->submit(id, std::move(request));
}

std::shared_ptr<cxxime::PluginRankQuery> SessionManager::next_words_question(
    SessionEntry& entry, const cxxime::Config& config, const std::string& committed) {
    if (!advanced_model_allowed(entry) || !predict_scorer_.active()) return nullptr;
    const std::size_t chars = static_cast<std::size_t>(config.uni.predict.context_chars);
    auto question = std::make_shared<cxxime::PluginRankQuery>();
    question->scheme = next_scheme(config);
    question->context = plain_line_breaks(builtin_next_context(
        entry.engine->laya_context((std::max)(chars, code_points(committed))), committed));
    question->after = entry.engine->text_after_caret(config.uni.predict.after_chars);
    if (const NoteDict dict = note_dict(question->scheme); dict.get()) {
        question->user_words = cxxime::own_words_begun(*dict.get(), question->context, config.candidate_learning,
                                                       static_cast<std::size_t>(config.uni.predict.user_words));
    }
    return question;
}

std::shared_ptr<const cxxime::plugin::NextRequest> SessionManager::own_next_question(SessionEntry& entry,
                                                                                     const cxxime::Config& config,
                                                                                     const std::string& committed) {
    constexpr int kMostWords = 10;  // as many as the protocol has: the more, the more words both sides know
    const bool chosen = !cxxime::own_model(config.plugins, cxxime::AdvancedFunction::kNext).empty() &&
                        !cxxime::asked_already(config.plugins, cxxime::AdvancedFunction::kNext);
    if (!plugin_host_ || !chosen || !config.uni.enable || !config.uni.predict.enable || !external_provider_allowed(entry)) {
        return nullptr;
    }
    const cxxime::AroundCaret chars = cxxime::advanced_chars(config, cxxime::AdvancedFunction::kNext);
    // No smallest probability: the page's cut-off is for the merged one.
    // A private box: the committed word alone, as for the other models. The host cuts it to the number.
    const std::string context =
        entry.private_input ? committed : entry.engine->laya_context(static_cast<std::size_t>(chars.before));
    auto question = std::make_shared<cxxime::plugin::NextRequest>(
        cxxime::plugin::next_request(plain_line_breaks(context), "zh", kMostWords, 0.0, entry.profile() != nullptr));
    question->after = entry.engine->text_after_caret(chars.after);
    question->plugin = cxxime::plugin::identity_of(config.plugins, cxxime::plugin::Capability::kAdvancedNext);
    return question;
}

void SessionManager::read_ahead_for_next_words(uint32_t id, SessionEntry& entry) {
    const std::shared_ptr<const cxxime::EngineRuntimeState> runtime = entry.resources.runtime;
    if (!runtime || !runtime->config().laya.next_words || !entry.ime_status.chinese_mode() ||
        (entry.client_capabilities & cxxime::kClientCapabilityNextWords) == 0) {
        return;
    }
    std::shared_ptr<cxxime::PluginRankQuery> question = next_words_question(entry, runtime->config(), {});
    if (!question) return;
    // 高级选词's question about this key goes first: it is asked after continuation_delay_ms (schedule_choice).
    std::chrono::milliseconds delay(0);
    if (choice_scorer_.active()) delay = std::chrono::milliseconds(runtime->config().laya.continuation_delay_ms + 20);
    std::lock_guard<std::mutex> lock(continuation_mutex_);
    if (read_ahead_worker_) read_ahead_worker_->submit(id, {}, std::move(question), delay);
}

void SessionManager::next_words_done(uint32_t id, uint64_t generation, std::vector<std::string> words) {
    auto entry = lookup_session(id);
    if (!entry || words.empty()) return;
    RefreshNotifier notifier;
    {
        std::lock_guard<std::mutex> lock(continuation_mutex_);
        notifier = refresh_notifier_;
    }
    std::function<void()> notify = notifier ? notifier(id) : std::function<void()>();
    if (!notify) {
        OutputDebugStringA("[ZhiyiIME] next words: no client to tell\n");
        return;
    }
    {
        std::lock_guard<std::mutex> lock(entry->mutex);
        // A key or a commit since: the words were for an earlier place.
        if (entry->closing || generation != entry->next_generation || entry->composing()) {
            return;
        }
        if (entry->next_words.empty()) {
            entry->next_words = std::move(words);
            entry->next_highlight = -1;  // a new page: no highlight until an arrow key
            entry->next_visible_count = 0;
            entry->next_edge_key = 0;
            ++entry->candidate_revision;
            if (!entry->next_provider.empty()) {
                if (cxxime::ProfileStats* stats = entry->profile()) stats->count_next_shown(entry->next_provider);
            }
        } else {  // the page of this place made again: not under a highlight the user has moved
            if (entry->next_highlight >= 0 || words == entry->next_words) return;
            entry->next_words_again = std::move(words);
            entry->next_again_generation = generation;
        }
    }
    notify();
}

ProcessKeyResult SessionManager::commit_next_word(uint32_t id, SessionEntry& s, size_t index, bool translation,
                                                  const cxxime::OutputOptions& opts) {
    ProcessKeyResult ret;
    ret.status = cxxime::IPCStatus::OK;
    ret.ime_status = s.ime_status;
    const cxxime::Config* config = s.resources.runtime ? &s.resources.runtime->config() : nullptr;
    const std::string word = s.next_words[index];
    std::string text = word;
    bool by_translator = false;  // issue #78: the translation is the model's (not the language pack's)
    if (translation) {
        // Learning mode: the first sense of the translation the window shows.
        std::string gloss;
        bool spaced = false;
        if (config) {
            const cxxime::Candidate candidate = next_word_candidate(s, word);
            gloss = typed_gloss(gloss_rules(s, *config), candidate, &by_translator);
            const auto& languages = config->translation_space_languages;
            spaced = std::find(languages.begin(), languages.end(), gloss_target(*config, candidate)) !=
                     languages.end();
        }
        if (gloss.empty()) {  // no translation (yet): the key does nothing, the page stays
            ret.result = cxxime::ProcessResult::ACCEPTED;
            ret.key_handled = true;
            fill_next_words_presentation(s, ret);
            return ret;
        }
        text = gloss;
        if (spaced && config->auto_space) text += ' ';
    } else if (s.next_lang == "en") {
        // As a word committed with Space: the next pick must not run into it ("we" "are"). A punctuation mark (no
        // letter or digit) goes as it is: the model offers there only marks that follow a space ("(", '"'), and
        // what comes after one is the user's.
        if (std::any_of(word.begin(), word.end(), [](unsigned char c) { return std::isalnum(c) != 0; })) text += ' ';
    } else if (const cxxime::WordSpacing& spacing = s.engine->context().word_spacing();
               spacing.on && cxxime::word_gap(spacing.left, cxxime::first_edge(word, false))) {
        // engine.auto_space (word_gap.h): the word goes right after the commit that brought the page (any
        // key closes it), whose last character the engine keeps: python then 写 is " 写", as typing xie.
        text.insert(0, 1, ' ');
    }
    ret.commit_text = cxxime::OutputComposer::transform(text, opts, cxxime::CommitSource::kCandidate);
    ret.result = cxxime::ProcessResult::COMMITTED;
    ret.key_handled = true;
    count_typing(s, session_state(s), translation ? "translate" : "next", ret.commit_text);
    if (cxxime::ProfileStats* stats = s.profile()) {
        if (!s.next_provider.empty()) stats->count_next_taken(s.next_provider, index == 0);
        if (translation && by_translator && config) stats->count_translation(translator_provider_key(*config));
    }
    s.engine->note_committed_text(text);
    ++s.candidate_revision;
    schedule_next_words(id, s, s.next_lang, text);  // the next page follows, after the word or its translation
    fill_next_words_presentation(s, ret);
    return ret;
}

ProcessKeyResult SessionManager::expanded_panel_action(uint32_t id,
                                                       cxxime::ExpandedPanelAction action,
                                                       uint32_t visible_candidate_count,
                                                       bool expand_supported) {
    auto entry = lookup_session(id);
    ProcessKeyResult ret;
    if (!entry) return ret;  // ERR_INVALID_SESSION
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (entry->closing) return ret;
    auto& s = *entry;
    ret.ime_status = s.ime_status;
    // Nothing typed, or an action this server does not know (a newer client): nothing changes.
    const bool known_action = action >= cxxime::ExpandedPanelAction::kOpen &&
                              action <= cxxime::ExpandedPanelAction::kStepPrevious;
    if (s.mixed->composing() && known_action) {
        const CandidateStateToken candidate_state_before = candidate_state_token(s);
        prepare_mixed(s);
        set_mixed_window(s, expand_supported, visible_candidate_count);
        const MixedSession::Outcome moved = s.mixed->panel(action);
        if (s.mixed->ordinary()) {
            return finish_word_editing(s, nullptr, word_editing_answer(id, s, 0), candidate_state_before);
        }
        return finish_mixed(s, mixed_answer(id, s, moved, {}, cxxime::OutputOptions::from(s.ime_status)),
                            candidate_state_before);
    }
    if (!s.engine->context().is_composing() || !known_action) {
        ret.status = cxxime::IPCStatus::ERR_ENGINE_PROCESS_FAILED;
        fill_session_presentation(s, ret);
        return ret;
    }
    const CandidateStateToken candidate_state_before = candidate_state_token(s);
    s.engine->set_expand_supported(expand_supported && expanded_panel_client(s));
    s.engine->expanded_panel_action(action, static_cast<int>(visible_candidate_count));
    advance_candidate_revision(s, candidate_state_before);
    ret.status = cxxime::IPCStatus::OK;
    ret.result = cxxime::ProcessResult::ACCEPTED;
    ret.composing = true;
    fill_session_presentation(s, ret);
    return ret;
}

bool SessionManager::expanded_candidate_view(uint32_t id, cxxime::ExpandedCandidateView* view) {
    auto entry = lookup_session(id);
    if (!entry || !view) return false;
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (entry->closing) return false;
    const bool mixed = entry->mixed->composing();
    *view = mixed ? entry->mixed->panel_view() : entry->engine->expanded_candidate_view();
    view->candidate_revision = entry->candidate_revision;
    if (!mixed) add_expanded_glosses(*entry, *view);  // the words of 混输 have no translations
    return true;
}

ProcessKeyResult SessionManager::refresh_candidates(uint32_t id) {
    auto entry = lookup_session(id);
    ProcessKeyResult ret;
    if (!entry) return ret;  // ERR_INVALID_SESSION
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (entry->closing) return ret;
    auto& s = *entry;
    ret.ime_status = s.ime_status;
    if (s.mixed->composing()) {  // the model's sentence is in, perhaps with a Space or Enter that waited for it
        const CandidateStateToken candidate_state_before = candidate_state_token(s);
        const cxxime::OutputOptions opts = cxxime::OutputOptions::from(s.ime_status);
        return finish_mixed(s, mixed_answer(id, s, s.mixed->take_due_commit(), {}, opts), candidate_state_before);
    }
    // Next words came in (next_words_done): the page with no composition.
    if (!s.engine->context().is_composing() && !s.next_words.empty()) {
        if (!s.next_words_again.empty()) {
            if (s.next_again_generation == s.next_generation && s.next_highlight < 0) {
                s.next_words = std::move(s.next_words_again);
                ++s.candidate_revision;
            }
            s.next_words_again.clear();
        }
        ret.status = cxxime::IPCStatus::OK;
        ret.result = cxxime::ProcessResult::ACCEPTED;
        fill_next_words_presentation(s, ret);
        return ret;
    }
    if (!s.engine->context().is_composing()) {
        s.continuation_ready.clear();
        ret.status = cxxime::IPCStatus::ERR_ENGINE_PROCESS_FAILED;
        return ret;
    }
    if (!s.continuation_ready.empty()) {
        // Refused when the composition, the page or the highlight moved since.
        const std::string key = std::move(s.continuation_ready);
        s.continuation_ready.clear();
        const CandidateStateToken candidate_state_before = candidate_state_token(s);
        if (s.engine->refresh_continuation(key)) {
            advance_candidate_revision(s, candidate_state_before);
            // The page composed again may hold candidates the plugin has not seen (the model's
            // sentences): asked once more, a few times at most (a word choice and a composition
            // may each need one).
            if (s.plugin_refreshes < 4 && schedule_plugin_rank(id, s, true)) ++s.plugin_refreshes;
        }
    }
    ret.status = cxxime::IPCStatus::OK;
    ret.result = cxxime::ProcessResult::ACCEPTED;
    ret.composing = true;
    fill_session_presentation(s, ret);
    return ret;
}

ProcessKeyResult SessionManager::commit_composition(uint32_t id) {
    std::shared_ptr<SessionEntry> entry;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = sessions_.find(id);
        if (it == sessions_.end()) {
            ProcessKeyResult err;
            err.status = cxxime::IPCStatus::ERR_INVALID_SESSION;
            return err;
        }
        entry = it->second;
    }
    std::lock_guard<std::mutex> lock(entry->mutex);
    auto& s = *entry;
    const CandidateStateToken candidate_state_before_alignment = candidate_state_token(s);
    align_session_to_global(s);
    advance_candidate_revision(s, candidate_state_before_alignment);
    auto opts = cxxime::OutputOptions::from(s.ime_status);
    ProcessKeyResult ret;
    ret.status = cxxime::IPCStatus::OK;
    ret.ime_status = s.ime_status;

    s.next_words.clear();
    ++s.next_generation;
    const CandidateStateToken candidate_state_before = candidate_state_token(s);
    if (s.mixed_line()) {
        const MixedSession::Outcome shown = s.mixed->take_shown();
        cancel_request(s.mixed_ticket);
        ret.commit_text = commit_mixed(s, shown, opts, true);
        ret.result = cxxime::ProcessResult::COMMITTED;
        align_session_to_global(s);
        advance_candidate_revision(s, candidate_state_before);
        fill_session_presentation(s, ret);
        return ret;
    }
    leave_word_editing(s, WordsBack::kSentence);
    auto [raw, source] = s.engine->commit_composition_with_source();
    if (!raw.empty()) {
        ret.commit_text = cxxime::OutputComposer::transform(raw, opts, source);
        ret.result = cxxime::ProcessResult::COMMITTED;
        count_typing(s, session_state(s), nullptr, ret.commit_text);
    } else {
        ret.result = cxxime::ProcessResult::ACCEPTED;
    }
    advance_candidate_revision(s, candidate_state_before);
    fill_session_presentation(s, ret);
    return ret;
}

ProcessKeyResult SessionManager::clear_composition(uint32_t id) {
    auto entry = lookup_session(id);
    if (!entry) {
        ProcessKeyResult result;
        result.status = cxxime::IPCStatus::ERR_INVALID_SESSION;
        return result;
    }
    std::lock_guard<std::mutex> lock(entry->mutex);
    entry->next_words.clear();
    ++entry->next_generation;
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry);
    entry->engine->clear_composition();
    drop_mixed_line(*entry);
    advance_candidate_revision(*entry, candidate_state_before);
    ProcessKeyResult result;
    result.status = cxxime::IPCStatus::OK;
    result.result = cxxime::ProcessResult::ACCEPTED;
    fill_session_presentation(*entry, result);
    return result;
}

ProcessKeyResult SessionManager::focus_in(uint32_t id) {
    auto entry = lookup_session(id);
    if (!entry) {
        ProcessKeyResult result;
        result.status = cxxime::IPCStatus::ERR_INVALID_SESSION;
        return result;
    }
    std::lock_guard<std::mutex> lock(entry->mutex);
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry);
    update_mixed_ready();
    choice_scorer_.follow_installed();
    align_session_to_global(*entry);
    load_mixed_model(*entry);
    advance_candidate_revision(*entry, candidate_state_before);
    ProcessKeyResult result;
    result.status = cxxime::IPCStatus::OK;
    result.result = cxxime::ProcessResult::ACCEPTED;
    fill_session_presentation(*entry, result);
    return result;
}

ProcessKeyResult SessionManager::focus_out(uint32_t id) {
    auto entry = lookup_session(id);
    if (!entry) {
        ProcessKeyResult result;
        result.status = cxxime::IPCStatus::ERR_INVALID_SESSION;
        return result;
    }
    std::lock_guard<std::mutex> lock(entry->mutex);
    entry->temporary_input.reset();
    // A modifier pressed in the previous field and released here is not a tap.
    entry->mixed_key_held = 0;
    entry->engine->ascii_composer().end_tap();
    entry->next_words.clear();
    ++entry->next_generation;
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry);
    entry->engine->clear_composition();
    drop_mixed_line(*entry);
    advance_candidate_revision(*entry, candidate_state_before);
    ProcessKeyResult result;
    result.status = cxxime::IPCStatus::OK;
    result.result = cxxime::ProcessResult::ACCEPTED;
    fill_session_presentation(*entry, result);
    return result;
}

cxxime::IPCStatus SessionManager::add_user_entry(cxxime::UserDictKind kind,
                                                 const std::string& text,
                                                 const std::string& code,
                                                 const std::string& syllables) {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    return shared_.add_user_entry(kind, text, code, syllables);
}

cxxime::UserDictQueryResult SessionManager::query_user_entries(
    const std::string& query, cxxime::UserDictKind kind, size_t offset, size_t limit) {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    return shared_.query_user_entries(query, kind, offset, limit);
}

cxxime::UserDictQueryResult SessionManager::query_lexicon_entries(
    cxxime::LexiconResource resource, const std::string& query, cxxime::UserDictKind kind,
    size_t offset, size_t limit, bool exact_text) {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    return shared_.query_lexicon_entries(resource, query, kind, offset, limit, exact_text);
}

cxxime::UserDictQueryResult SessionManager::query_disabled_system_entry_status(
    cxxime::UserDictKind kind, const std::vector<std::string>& texts) {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    return shared_.query_disabled_system_entry_status(kind, texts);
}

cxxime::IPCStatus SessionManager::delete_user_entries(
    cxxime::UserDictKind kind, const std::vector<cxxime::LexiconEntryKey>& entries) {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    return shared_.delete_user_entries(kind, entries);
}

cxxime::IPCStatus SessionManager::replace_user_entry(cxxime::UserDictKind kind,
                                                     const std::string& old_text,
                                                     const std::string& old_code,
                                                     const std::string& new_text,
                                                     const std::string& new_code,
                                                     const std::string& syllables) {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    return shared_.replace_user_entry(kind, old_text, old_code, new_text, new_code, syllables);
}

cxxime::IPCStatus SessionManager::import_user_dict(cxxime::UserDictKind kind,
                                                   const std::string& source_path) {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    return shared_.import_user_dict(kind, source_path);
}

cxxime::IPCStatus SessionManager::save_user_dict(cxxime::UserDictKind kind) {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    return shared_.save_user_dict(kind);
}

cxxime::IPCStatus SessionManager::disable_system_entry(cxxime::UserDictKind kind,
                                                       const std::string& text) {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    return shared_.disable_system_entry(kind, text);
}

cxxime::IPCStatus SessionManager::restore_system_entry(cxxime::UserDictKind kind,
                                                       const std::string& text) {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    return shared_.restore_system_entry(kind, text);
}

cxxime::IPCStatus SessionManager::delete_candidate_preferences(
    cxxime::UserDictKind kind, const std::vector<cxxime::LexiconEntryKey>& entries) {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    return shared_.delete_candidate_preferences(kind, entries);
}

cxxime::IPCStatus SessionManager::clear_candidate_preferences(cxxime::UserDictKind kind) {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    return shared_.clear_candidate_preferences(kind);
}

cxxime::IPCStatus SessionManager::save_candidate_preferences(cxxime::UserDictKind kind) {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    return shared_.save_candidate_preferences(kind);
}

cxxime::CandidateOrderQueryResult SessionManager::query_candidate_order(
    cxxime::UserDictKind kind, const std::string& code, std::size_t limit) {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    return shared_.query_candidate_order(kind, code, limit);
}

cxxime::IPCStatus SessionManager::replace_candidate_order(
    cxxime::UserDictKind kind, const std::string& code,
    const std::vector<cxxime::ManualCandidateOrderEntry>& entries,
    std::uint64_t expected_version, bool* version_conflict) {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    return shared_.replace_candidate_order(kind, code, entries, expected_version,
                                           version_conflict);
}

cxxime::IPCStatus SessionManager::clear_candidate_order(cxxime::UserDictKind kind,
                                                        const std::string& code,
                                                        std::uint64_t expected_version,
                                                        bool* version_conflict) {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    return shared_.clear_candidate_order(kind, code, expected_version, version_conflict);
}

bool SessionManager::save_candidate_preferences(bool force) {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    return shared_.save_candidate_preferences(force);
}

bool SessionManager::snapshot_user_data(const std::vector<std::string>& file_names,
                                        std::map<std::string, std::string>* files) {
    if (!files || file_names.empty()) {
        return false;
    }
    const SharedResourceSnapshot resources = shared_.snapshot();
    std::map<std::string, std::string> snapshot;
    for (const std::string& name : file_names) {
        const LexiconDataFile* file = find_lexicon_data_file(name);
        const bool english = name == kEnglishLearningFile;
        const bool fuzzy = name == kFuzzyLearningFile;
        const bool typo = name == kTypoLearningFile;
        const auto dict = !resources.runtime ? nullptr
                          : file && file->jyutping ? shared_.jyutping_pinyin_dict()  // null: not in use
                          : file && file->script == cxxime::Language::kHant
                              ? shared_.dict_for(file->kind, file->script)  // null: not in use
                          : file && file->kind == cxxime::UserDictKind::WUBI
                              ? resources.runtime->wubi_dict_ptr()
                              : resources.runtime->pinyin_dict_ptr();
        bool ready = english || fuzzy || typo || file;
        if (ready && english) {
            const auto learning = cxxime::EnglishLearning::shared();
            ready = !learning || learning->flush();
        } else if (ready && fuzzy) {
            ready = dict && dict->fuzzy_picks().save();
        } else if (ready && typo) {
            ready = dict && dict->typo_suppressions().save();
        } else if (ready && (!file || !dict)) {
            ready = false;
        } else if (ready) {
            switch (file->resource) {
            case cxxime::LexiconResource::kUserLexicon:
                ready = dict->save_user_dict();
                break;
            case cxxime::LexiconResource::kCandidatePreference:
                ready = dict->save_candidate_preferences();
                break;
            case cxxime::LexiconResource::kDisabledSystemLexicon:
                ready = dict->save_disabled_system_entries();
                break;
            case cxxime::LexiconResource::kManualCandidateOrder:
                break;
            }
        }
        if (!ready || !read_user_data_file(name, &snapshot[name]) ||
            !valid_user_data_file_contents(name, snapshot[name])) {
            return false;
        }
    }
    *files = std::move(snapshot);
    return true;
}

bool SessionManager::validate_user_data(const std::map<std::string, std::string>& files) const {
    return std::all_of(files.begin(), files.end(), [](const auto& item) {
        return valid_user_data_file_contents(item.first, item.second);
    });
}

void SessionManager::merge_user_data(const std::map<std::string, std::string>& files,
                                     std::size_t* imported_count, std::size_t* skipped_count,
                                     std::vector<std::string>* failed) {
    const auto failed_file = [&](const std::string& name) {
        if (failed) failed->push_back(name);
    };
    std::size_t imported = 0;
    std::size_t skipped = 0;
    bool changed = false;
    for (const auto& item : files) {
        std::lock_guard<std::mutex> reload_lock(reload_mutex_);
        const SharedResourceSnapshot resources = shared_.snapshot();
        const LexiconDataFile* file = find_lexicon_data_file(item.first);
        const SharedResources::OpenTableFile table =
            file ? SharedResources::OpenTableFile{} : shared_.open_table_file(item.first);
        // Traditional pinyin's and 粵拼's files go into the dictionary still open (a method unticked
        // keeps it open until a reload, and it would write over the file then); null: not open.
        const bool language_pinyin =
            file && file->script == cxxime::Language::kHant && file->kind == cxxime::UserDictKind::PINYIN;
        const auto dict = !resources.runtime ? nullptr
                          : table.dict ? table.dict
                          : language_pinyin ? shared_.open_language_dict(file->jyutping)
                          : file && file->script == cxxime::Language::kHant
                              ? shared_.dict_for(file->kind, file->script)  // null: not in use
                          : file && file->kind == cxxime::UserDictKind::WUBI
                              ? resources.runtime->wubi_dict_ptr()
                              : resources.runtime->pinyin_dict_ptr();
        cxxime::UserDataMergeResult merged;
        if (item.first == kEnglishLearningFile) {
            // Not a dictionary resource: engines read the shared store, nothing to refresh.
            const auto learning = cxxime::EnglishLearning::shared();
            std::size_t count = 0;
            if (learning && learning->merge_contents_and_save(item.second, &count)) {
                imported += count;
            } else {
                failed_file(item.first);
            }
            continue;
        }
        if (item.first == kFuzzyLearningFile) {
            // Per group and count the larger is kept; sessions refresh below for the new costs.
            std::size_t count = 0;
            if (dict && dict->fuzzy_picks().merge_contents_and_save(item.second, &count)) {
                imported += count;
                changed = changed || count != 0;
            } else {
                failed_file(item.first);
            }
            continue;
        }
        if (item.first == kTypoLearningFile) {
            // The inputs not listed yet are added (importing twice changes nothing).
            std::size_t count = 0;
            if (dict && dict->typo_suppressions().merge_contents_and_save(item.second, &count)) {
                imported += count;
            } else {
                failed_file(item.first);
            }
            continue;
        }
        bool ready = (file || table.dict) && dict;
        if (ready) {
            switch (file ? file->resource : table.resource) {
            case cxxime::LexiconResource::kUserLexicon:
                ready = dict->merge_user_dict_contents(item.second, &merged);
                break;
            case cxxime::LexiconResource::kCandidatePreference:
                ready = dict->merge_candidate_preference_contents(item.second, &merged);
                break;
            case cxxime::LexiconResource::kManualCandidateOrder:
                ready = dict->merge_manual_candidate_order_contents(item.second, &merged);
                break;
            case cxxime::LexiconResource::kDisabledSystemLexicon:
                ready = dict->merge_disabled_system_contents(item.second, &merged);
                break;
            }
        }
        if (ready) {
            imported += merged.imported_count;
            skipped += merged.skipped_count;
            changed = changed || merged.imported_count != 0;
        } else {
            failed_file(item.first);
        }
    }

    if (changed) {
        std::vector<std::shared_ptr<SessionEntry>> entries;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (const auto& item : sessions_) {
                entries.push_back(item.second);
            }
        }
        for (const auto& entry : entries) {
            std::lock_guard<std::mutex> lock(entry->mutex);
            const CandidateStateToken before = candidate_state_token(*entry);
            align_session_to_global(*entry);
            entry->engine->clear_query_cache();
            advance_candidate_revision(*entry, before, true);
        }
    }
    if (imported_count) {
        *imported_count = imported;
    }
    if (skipped_count) {
        *skipped_count = skipped;
    }
}

bool SessionManager::freeze_and_save_candidate_preferences() {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    shared_.freeze_candidate_preferences();
    return shared_.save_candidate_preferences(true);
}

bool SessionManager::user_file_dictionary_open(const std::string& file_name) {
    const LexiconDataFile* file = find_lexicon_data_file(file_name);
    if (!file) return shared_.open_table_file(file_name).dict != nullptr;
    return file->script == cxxime::Language::kHant && file->kind == cxxime::UserDictKind::PINYIN &&
           shared_.open_language_dict(file->jyutping) != nullptr;
}

bool SessionManager::save_language_user_data() {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    bool saved = true;
    for (const bool jyutping : {false, true}) {
        if (const auto dict = shared_.open_language_dict(jyutping)) saved = save_dict_user_data(*dict) && saved;
    }
    for (const auto& dict : shared_.open_table_dicts()) saved = save_dict_user_data(*dict) && saved;
    return saved;
}

bool SessionManager::close_english_learning() {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    return shared_.close_english_learning();
}

void SessionManager::persist_english_word_mode(bool enabled) {
    if (app_memory_) return;
    if (config_patch_handler_) {
        nlohmann::json patch;
        patch["english"]["word_mode"] = enabled;
        config_patch_handler_(patch.dump());
    }
}

void SessionManager::persist_hant_input_style() {
    if (app_memory_) return;
    if (config_patch_handler_) {
        nlohmann::json patch;
        patch["languages"]["zh_hant"]["input_style"] = snapshot_global_state().hant_method;
        config_patch_handler_(patch.dump());
    }
}

void SessionManager::persist_mixed_script() {
    if (app_memory_) return;
    if (config_patch_handler_) {
        nlohmann::json patch;
        patch["languages"]["mixed"]["input_style"] =
            std::string(cxxime::language_id(snapshot_global_state().mixed_script));
        config_patch_handler_(patch.dump());
    }
}

void SessionManager::persist_input_style() {
    if (app_memory_) return;
    if (config_patch_handler_) {
        const GlobalVisibleState state = snapshot_global_state();
        nlohmann::json patch;
        patch["engine"]["input_style"] =
            state.input_mode == cxxime::InputMode::WUBI
                ? state.hans_table  // "wubi" or "table:<id>"
                : std::string(cxxime::input_style_name(0, state.pinyin_style));
        // A merge patch removes the keys older versions wrote.
        patch["engine"]["input_mode"] = nullptr;
        patch["engine"]["pinyin_initials"] = nullptr;
        config_patch_handler_(patch.dump());
    }
}
