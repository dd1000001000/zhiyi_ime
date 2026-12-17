// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.

#include "session_manager.h"

#include "continuation_worker.h"
#include "model_providers.h"
#include "next_words_worker.h"
#include "plugin_ranking.h"
#include <windows.h>
#include "machine_translator.h"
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

#include <cxxime/aux_code.h>
#include <cxxime/data_path.h>
#include <cxxime/candidate_preference.h>
#include <cxxime/candidate_presentation.h>
#include <cxxime/context_budget.h>
#include <cxxime/diagnostics_config.h>
#include <cxxime/disabled_system_lexicon.h>
#include <cxxime/english_learning.h>
#include <cxxime/experience_log.h>
#include <cxxime/fuzzy_pinyin.h>
#include <cxxime/typo_suppressions.h>
#include <cxxime/dictionary_manifest.h>
#include <cxxime/glossary.h>
#include <cxxime/input_limits.h>
#include <cxxime/laya_rerank.h>
#include <cxxime/logging.h>
#include <cxxime/manual_candidate_order.h>
#include <cxxime/ime_menu.h>
#include <cxxime/pinyin_resource.h>
#include <cxxime/pinyin_scheme.h>
#include <cxxime/problem_log.h>
#include <cxxime/punctuation.h>
#include <cxxime/query_trace.h>
#include <cxxime/shuangpin_pack.h>
#include <cxxime/translator.h>
#include <cxxime/user_data_merge.h>
#include <cxxime/user_lexicon.h>
#include <cxxime/word_gap.h>
#include <cxxime/wubi_translator.h>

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

// F4: the characters before the caret the translator reads: a translate plugin exactly context.translate
// (0-1024, as for the other roles' plugins), the built-in translator at most its cap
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

std::string user_dict_path_for(cxxime::UserDictKind kind) {
    return cxxime::user_data_path(kind == cxxime::UserDictKind::WUBI
                                  ? "user_wubi.tsv"
                                  : "user_pinyin.tsv");
}

std::string candidate_preference_path_for(cxxime::UserDictKind kind) {
    return cxxime::user_data_path(kind == cxxime::UserDictKind::WUBI
                                  ? "learning_wubi.tsv"
                                  : "learning_pinyin.tsv");
}

std::string manual_candidate_order_path_for(cxxime::UserDictKind kind) {
    return cxxime::user_data_path(kind == cxxime::UserDictKind::WUBI
                                      ? "candidate_order_wubi.tsv"
                                      : "candidate_order_pinyin.tsv");
}

std::string disabled_system_lexicon_path_for(cxxime::UserDictKind kind) {
    return cxxime::user_data_path(kind == cxxime::UserDictKind::WUBI
                                      ? "disabled_wubi.tsv"
                                      : "disabled_pinyin.tsv");
}

struct LexiconDataFile {
    const char* name;
    cxxime::LexiconResource resource;
    cxxime::UserDictKind kind;
};

constexpr std::array<LexiconDataFile, 8> kLexiconDataFiles = {{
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
    bool composing = false;
};

CandidateStateToken candidate_state_token(const cxxime::Engine& engine) {
    const cxxime::Context& context = engine.context();
    CandidateStateToken token;
    token.composition_revision = context.preedit_revision();
    token.presentation = context.translation().presentation_page();
    token.composing = context.is_composing();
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

// Next words: the client lets the arrow keys and Space work on the page and draws it with no
// highlight (an older TSF DLL would close the page on an arrow key and always draw one).
bool next_word_keys_client(const SessionEntry& entry) {
    return (entry.client_capabilities & cxxime::kClientCapabilityNextWordKeys) != 0;
}

bool same_candidate_state(const CandidateStateToken& left, const CandidateStateToken& right) {
    return left.composition_revision == right.composition_revision &&
           same_candidate_page(left.presentation, right.presentation) &&
           left.composing == right.composing;
}

void advance_candidate_revision(SessionEntry& entry, const CandidateStateToken& previous,
                                bool force = false) {
    if (entry.candidate_revision == 0 ||
        (!(force && previous.composing) &&
         same_candidate_state(previous, candidate_state_token(*entry.engine)))) {
        return;
    }
    if (entry.candidate_revision != (std::numeric_limits<uint64_t>::max)()) {
        ++entry.candidate_revision;
    }
}

// Whether a settings change can change which next words are offered or by whom (the scenario's provider,
// its switches, how many words a page holds): words computed before it are for the old settings.
bool next_words_settings_differ(const cxxime::Config& before, const cxxime::Config& after) {
    return before.laya.enable != after.laya.enable || before.laya.next_words != after.laya.next_words ||
           before.plugins.enable != after.plugins.enable || before.plugins.next != after.plugins.next ||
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

MachineTranslator::Provider translator_provider(const cxxime::Config& config) {
    MachineTranslator::Provider provider;
    provider.device = config.mt_device;
    provider.idle_seconds = config.mt_idle_seconds;
    provider.plugin = translate_plugin(config);
    return provider;
}

// F3 (5.1): a plugin may get the page only from a box that reported its context and is not private (the
// offline model on this computer may).
bool may_ask_translator(const cxxime::Config& config, bool context_reported, bool private_input) {
    return !cxxime::translate_plugin_chosen(config) || (context_reported && !private_input);
}

cxxime::mt::PosLabels pos_labels(const cxxime::Config& config) {
    return {static_cast<float>(config.mt_pos_min_probability), config.mt_pos_max_labels};
}

const std::string& gloss_target(const cxxime::Config& config, const cxxime::Candidate& candidate) {
    return cxxime::candidate_reads_as_english(candidate) ? config.english_gloss_target
                                                         : config.chinese_gloss_target;
}

// The translation the candidate window shows for `candidate`: from the language pack, or else
// one the offline translation model (machine_translator.h) has made for it after `context`, with
// the part of speech its head found. `asked` tells whether the model was asked already (it may
// have found nothing).
std::string shown_gloss(const cxxime::Config& config, const cxxime::Candidate& candidate,
                        const std::string& context, bool* asked = nullptr) {
    if (asked) *asked = false;
    if (candidate.source == cxxime::CandidateSource::kSymbol ||
        candidate.source == cxxime::CandidateSource::kPhrase) {
        return {};
    }
    std::string gloss = cxxime::candidate_gloss(
        config.chinese_gloss_target, config.english_gloss_target, candidate.text,
        candidate.syllables, cxxime::candidate_reads_as_english(candidate));
    const std::string& target = gloss_target(config, candidate);
    if (gloss.empty() && translator_enabled(config) && !target.empty() &&
        MachineTranslator::instance().cached(target, context, candidate.text, pos_labels(config),
                                             translate_plugin(config), &gloss) &&
        asked) {
        *asked = true;
    }
    return gloss;
}

// Learning mode (docs/learning-mode.md): the translation of each candidate on the page, shown
// by the candidate window (vertical: on the right; horizontal: under the candidate).
void add_glosses(const SessionEntry& entry, cxxime::CandidatePresentationPage& page) {
    if (!entry.resources.runtime) return;
    const cxxime::Config& config = entry.resources.runtime->config();
    if (!learning_mode_shown(config)) return;
    const auto& entries = entry.engine->context().translation().entries;
    const std::string context =
        translator_enabled(config)
            ? entry.engine->laya_context(translation_context_chars(config))
            : std::string();
    std::vector<cxxime::mt::Item> missing;
    for (std::size_t i = 0; i < page.items.size() && i < entries.size(); ++i) {
        const cxxime::Candidate& candidate = entries[i].candidate;
        bool asked = false;
        page.items[i].gloss = shown_gloss(config, candidate, context, &asked);
        // Not in the language pack nor asked yet: to the model, when on.
        const std::string& target = gloss_target(config, candidate);
        if (page.items[i].gloss.empty() && !asked &&
            candidate.source != cxxime::CandidateSource::kSymbol &&
            candidate.source != cxxime::CandidateSource::kPhrase && translator_enabled(config) && !target.empty() &&
            cxxime::mt::translatable(candidate.text)) {
            missing.push_back({target, candidate.text, cxxime::candidate_reads_as_english(candidate) ? "en" : "zh"});
        }
    }
    // Issue #69: the open panel shows the highlighted row's translations only, and asks for
    // those (add_expanded_glosses): one page for the translator, the one shown.
    if (!missing.empty() && !entry.engine->expanded_panel_open() &&
        may_ask_translator(config, entry.context_reported, entry.private_input)) {
        MachineTranslator::instance().request(std::move(missing), context, translator_provider(config),
                                              pos_labels(config));
    }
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
    const std::string context =
        translator_enabled(config)
            ? entry.engine->laya_context(translation_context_chars(config))
            : std::string();
    std::vector<cxxime::mt::Item> missing;
    const std::size_t count = (std::min)(view.cells.size(), view.places.size());
    for (std::size_t i = 0; i < count; ++i) {
        if (view.places[i].row != row) continue;
        cxxime::Candidate& candidate = view.cells[i];
        bool asked = false;
        candidate.gloss = shown_gloss(config, candidate, context, &asked);
        const std::string& target = gloss_target(config, candidate);
        if (candidate.gloss.empty() && !asked &&
            candidate.source != cxxime::CandidateSource::kSymbol &&
            candidate.source != cxxime::CandidateSource::kPhrase && translator_enabled(config) &&
            !target.empty() && cxxime::mt::translatable(candidate.text)) {
            missing.push_back({target, candidate.text,
                               cxxime::candidate_reads_as_english(candidate) ? "en" : "zh"});
        }
    }
    if (missing.empty() || entry.expanded_gloss_revision == view.revision ||
        !may_ask_translator(config, entry.context_reported, entry.private_input)) {
        return;
    }
    entry.expanded_gloss_revision = view.revision;
    MachineTranslator::instance().request(std::move(missing), context, translator_provider(config),
                                          pos_labels(config));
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
    const std::string context =
        translator_enabled(*config)
            ? entry.engine->laya_context(translation_context_chars(*config))
            : std::string();
    std::vector<cxxime::mt::Item> missing;
    for (cxxime::CandidatePresentationItem& item : page.items) {
        const cxxime::Candidate candidate = next_word_candidate(entry, item.text);
        bool asked = false;
        item.gloss = shown_gloss(*config, candidate, context, &asked);
        const std::string& target = gloss_target(*config, candidate);
        if (item.gloss.empty() && !asked && translator_enabled(*config) && !target.empty() &&
            cxxime::mt::translatable(candidate.text)) {
            missing.push_back({target, candidate.text, cxxime::candidate_reads_as_english(candidate) ? "en" : "zh"});
        }
    }
    if (!missing.empty() && may_ask_translator(*config, entry.context_reported, entry.private_input)) {
        MachineTranslator::instance().request(std::move(missing), context, translator_provider(*config),
                                              pos_labels(*config));
    }
}

// A modifier key alone: it keeps the next words (Ctrl comes before Ctrl+digit).
bool modifier_key(uint32_t vk) {
    return vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || vk == VK_LSHIFT || vk == VK_RSHIFT ||
           vk == VK_LCONTROL || vk == VK_RCONTROL || vk == VK_LMENU || vk == VK_RMENU || vk == VK_LWIN ||
           vk == VK_RWIN || vk == VK_CAPITAL;
}

bool arrow_key(uint32_t vk) {
    return vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT;
}

// Next words: where an arrow key moves the highlight on a page of `count` words (user 2026-12-17). The
// first one highlights the first word; then Up / Left go back and Down / Right go on, in either layout. The
// page is the only one, so the highlight stays at its ends (the candidate bar turns the page there).
int next_highlight_after(uint32_t vk, int highlight, int count) {
    if (highlight < 0) return 0;
    const int step = vk == VK_UP || vk == VK_LEFT ? -1 : 1;
    return (std::max)(0, (std::min)(count - 1, highlight + step));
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
        const std::shared_ptr<const cxxime::AuxCodeTable> table = cxxime::AuxCodeTable::shared();
        if (table && table->failed() && table->scheme_ref() == config.advanced.aux_code_scheme) {
            key = "aux:" + table->scheme_ref();
            aux = true;
        }
    }
    if (key.empty() || key == entry.scheme_notice_done) return;
    entry.scheme_notice_shown = key;
    const std::string notice =
        cxxime::scheme_load_failed_notice(cxxime::ime_menu_uses_chinese(config.ui_language), aux);
    cxxime::CandidatePresentationItem& item = page.items.front();
    std::string merged = item.hint.empty() ? notice : notice + " · " + item.hint;
    item.hint = merged.size() < cxxime::kCandidateCommentCapacity ? std::move(merged) : notice;
}

void fill_session_presentation(const SessionEntry& entry, ProcessKeyResult& result) {
    const cxxime::Context& context = entry.engine->context();
    result.composing = context.is_composing();
    result.candidate_revision = entry.candidate_revision;
    result.ime_status = entry.ime_status;
    if (!result.composing) {
        if (!entry.scheme_notice_shown.empty()) {  // shown in a composition that ended: not again
            entry.scheme_notice_done = std::move(entry.scheme_notice_shown);
            entry.scheme_notice_shown.clear();
        }
        return;
    }
    std::size_t focused_input_bytes = context.active_input().size();
    std::string preferred_syllables;
    const std::vector<std::size_t>* word_boundaries = nullptr;  // F2: the candidate's own pieces
    const std::vector<std::size_t>* corrected_keys = nullptr;   // issue #64: keys read as others
    bool has_focused_selection = false;
    const bool supports_segmented_preedit =
        (entry.client_capabilities & cxxime::kClientCapabilitySegmentedPreeditPresentation) != 0;
    bool decorate_pinyin_preedit = supports_segmented_preedit &&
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
    const cxxime::PinyinResourceSet* pinyin_resources = entry.engine->active_pinyin_resources();
    const cxxime::CompositionPresentation composition = cxxime::derive_composition_presentation(
        context.composition(), pinyin_resources, focused_input_bytes, decorate_pinyin_preedit,
        preferred_syllables,
        pinyin_resources && pinyin_resources->kind() == cxxime::PinyinSchemeKind::kShuangpin,
        !entry.resources.runtime || entry.resources.runtime->pinyin_query_policy().enable_fuzzy,
        entry.resources.runtime ? entry.resources.runtime->pinyin_query_policy().fuzzy_groups
                                : cxxime::kAllFuzzyGroups,
        word_boundaries,
        // F1: uppercase aux letters (shiR) are the aux suffix like `r (user 2026-12-09).
        entry.engine->typed_aux_input_bytes(), corrected_keys, context.word_spacing().on);
    result.preedit = composition.display_preedit;
    result.preedit_cursor = composition.display_cursor_bytes;
    result.converted_prefix_bytes = composition.display_converted_prefix_bytes;
    result.focused_preedit_start_bytes = composition.focused_preedit_start_bytes;
    result.focused_preedit_end_bytes = composition.focused_preedit_end_bytes;
    result.corrected_preedit_start_bytes = composition.corrected_start_bytes;
    result.corrected_preedit_end_bytes = composition.corrected_end_bytes;
    result.preedit_presentation_flags = decorate_pinyin_preedit
            ? cxxime::preedit_presentation_flag(
                cxxime::PreeditPresentationFlag::SyllableBoundaries)
            : 0;
    if (context.translation().letter_labels) {
        result.preedit_presentation_flags |=
            cxxime::preedit_presentation_flag(cxxime::PreeditPresentationFlag::LetterLabels);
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
    result.presentation = context.translation().presentation_page();
    add_glosses(entry, result.presentation);
    add_aux_code_hints(entry, result.presentation);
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
                               const std::string& shuangpin_scheme, DictionaryResources& out) {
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
    // The user's enabled word lists (word_list_service.h).
    apply_word_lists(loaded_dict.get(), loaded_wubi_dict.get());

    out.dict = std::move(loaded_dict);
    out.wubi_dict = std::move(loaded_wubi_dict);
    out.pinyin_resources = std::move(loaded_pinyin_resources);
    out.shuangpin_resources = load_shuangpin_resources(manifest, shuangpin_scheme);
    out.dict_path = dict_path;
    out.wubi_dict_path = std::move(wubi_dict_path);
    out.manifest_path = manifest_path;
    return true;
}

// The punctuation table with Settings' custom punctuation (issue #43); none without the table.
std::shared_ptr<const cxxime::PunctMapping> custom_punctuation(
    const std::shared_ptr<const cxxime::PunctMapping>& table, const cxxime::Config& config) {
    if (!table) return nullptr;
    return std::make_shared<cxxime::PunctMapping>(
        cxxime::apply_punctuation_config(*table, config.punctuation));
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
                                   loaded_config->shuangpin_scheme, dictionaries))
        return false;

    // Load punctuation mapping (non-fatal)
    std::string loaded_punct_path = cxxime::data_path("punctuation.json");
    std::shared_ptr<const cxxime::PunctMapping> loaded_punct_table =
        cxxime::load_punctuation_file(loaded_punct_path);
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

    {
        std::lock_guard<std::mutex> lock(mutex);
        this->dict_path = std::move(dictionaries.dict_path);
        wubi_dict_path = std::move(dictionaries.wubi_dict_path);
        this->manifest_path = std::move(dictionaries.manifest_path);
        runtime = std::move(loaded_runtime);
        punct_mapping = custom_punctuation(loaded_punct_table, *loaded_config);
        punct_table = std::move(loaded_punct_table);
        punct_path = punct_table ? std::move(loaded_punct_path) : std::string{};
        pending_runtime.reset();
        ++generation;
    }

    return true;
}

SharedResourceSnapshot SharedResources::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex);
    SharedResourceSnapshot s;
    s.runtime = runtime;
    s.punct_mapping = punct_mapping;
    return s;
}

std::shared_ptr<cxxime::Dict> SharedResources::dict_for_kind(cxxime::UserDictKind kind) const {
    std::lock_guard<std::mutex> lock(mutex);
    return dict_for_kind_locked(kind);
}

std::shared_ptr<cxxime::Dict>
SharedResources::dict_for_kind_locked(cxxime::UserDictKind kind) const {
    if (!runtime) {
        return nullptr;
    }
    return kind == cxxime::UserDictKind::WUBI ? runtime->wubi_dict_ptr()
                                              : runtime->pinyin_dict_ptr();
}

bool SharedResources::load_punctuation(const std::string& path) {
    if (path.empty()) return true;

    std::shared_ptr<const cxxime::PunctMapping> table = cxxime::load_punctuation_file(path);
    if (!table)
        return false;

    {
        std::lock_guard<std::mutex> lock(mutex);
        punct_mapping = runtime ? custom_punctuation(table, runtime->config()) : table;
        punct_table = std::move(table);
        punct_path = path;
    }
    return true;
}

bool SharedResources::reload_dictionaries() {
    std::string current_manifest_path;
    std::shared_ptr<const cxxime::EngineRuntimeState> current_runtime;
    std::uint64_t base_generation = 0;
    std::shared_ptr<cxxime::Dict> old_dict;
    std::shared_ptr<cxxime::Dict> old_wubi_dict;
    {
        std::lock_guard<std::mutex> lock(mutex);
        current_manifest_path = manifest_path;
        current_runtime = runtime;
        base_generation = generation;
        if (current_runtime) {
            old_dict = current_runtime->pinyin_dict_ptr();
            old_wubi_dict = current_runtime->wubi_dict_ptr();
        }
    }
    if (current_manifest_path.empty() || !current_runtime)
        return false;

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
                                   current_runtime->config().shuangpin_scheme, dictionaries))
        return false;
    auto next_runtime = cxxime::EngineRuntimeState::create(
        current_runtime->config(), dictionaries.dict, dictionaries.wubi_dict,
        dictionaries.pinyin_resources, current_runtime->symbol_table_ptr(),
        dictionaries.shuangpin_resources);
    if (!next_runtime) {
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(mutex);
        if (generation != base_generation || runtime != current_runtime) {
            return false;
        }
        runtime = std::move(next_runtime);
        dict_path = std::move(dictionaries.dict_path);
        wubi_dict_path = std::move(dictionaries.wubi_dict_path);
        manifest_path = std::move(dictionaries.manifest_path);
        pending_runtime.reset();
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
    cxxime::set_diagnostics_config(config->diagnostics);
    cxxime::QueryTrace::set_enabled(config->diagnostics.trace_mode !=
                                    cxxime::DiagnosticTraceMode::kOff);
    cxxime::ExperienceLog::instance().configure(*config);
    reset_global_state(shared_.snapshot());
    return true;
}

void SessionManager::reset_global_state(const SharedResourceSnapshot& resources) {
    GlobalVisibleState state;
    if (resources.runtime) {
        state.input_mode =
            static_cast<cxxime::InputMode>(resources.runtime->config().input_mode);
        state.english_words = resources.runtime->config().english.word_mode;
        state.pinyin_style = resources.runtime->config().pinyin_style;
        // Not saved yet: what an older version's initial_state chose (else the defaults).
        state.full_shape = resources.runtime->config().initial_full_shape;
        state.chinese_punct = resources.runtime->config().initial_chinese_punct;
    }
    bool saved = false;
    std::ifstream file(utf8_path_to_wide(input_state_path()), std::ios::binary);
    if (file.is_open()) {
        try {
            const nlohmann::json j = nlohmann::json::parse(file);
            auto read = [&j](const char* key, bool& value) {
                if (j.contains(key) && j[key].is_boolean()) value = j[key].get<bool>();
            };
            read("chinese_mode", state.chinese_mode);
            read("chinese_punct", state.chinese_punct);
            read("full_shape", state.full_shape);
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
    if (next.chinese_mode != global_state_.chinese_mode ||
        next.chinese_punct != global_state_.chinese_punct ||
        next.full_shape != global_state_.full_shape) {
        input_state_dirty_ = true;
    }
    global_state_ = next;
}

bool SessionManager::save_input_state() {
    GlobalVisibleState state;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        if (!input_state_dirty_) return true;
        input_state_dirty_ = false;
        state = global_state_;
    }
    nlohmann::json j;
    j["chinese_mode"] = state.chinese_mode;
    j["chinese_punct"] = state.chinese_punct;
    j["full_shape"] = state.full_shape;
    const std::wstring path = utf8_path_to_wide(input_state_path());
    const std::wstring temporary = path + L".tmp";
    const std::string contents = j.dump(4);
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
    if (!written) {
        std::lock_guard<std::mutex> lock(state_mutex_);
        input_state_dirty_ = true;  // tried again next time
        return false;
    }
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
    GlobalVisibleState state = snapshot_global_state();
    const cxxime::ImeStatus previous = entry.ime_status;

    // The style first: entering pinyin mode then builds the pinyin pipeline once.
    entry.engine->set_pinyin_style(state.pinyin_style);
    if (entry.ime_status.input_mode != state.input_mode) {
        entry.engine->switch_mode(state.input_mode);
    }
    auto& ascii_composer = entry.engine->ascii_composer();
    if (!ascii_composer.is_temporary_ascii() || !state.chinese_mode) {
        ascii_composer.set_ascii_mode(!state.chinese_mode);
    }
    entry.engine->ascii_composer().sync_caps_lock(state.caps_lock,
                                                  entry.engine->context());
    entry.engine->set_english_word_mode(state.english_words);
    entry.ime_status.set_english_words(state.english_words);
    entry.ime_status.set_pinyin_style(state.pinyin_style);
    // The scheme actually loaded (F8 §4.4: an imported one that failed shows as Xiaohe).
    entry.ime_status.set_shuangpin_scheme(loaded_shuangpin_index(entry.resources.runtime.get()));
    entry.ime_status.set_chinese_mode(state.caps_lock ? false : state.chinese_mode);
    entry.ime_status.set_caps_lock(state.caps_lock);
    entry.ime_status.set_full_shape(state.full_shape);
    entry.ime_status.set_chinese_punct(state.chinese_punct);
    entry.ime_status.input_mode = entry.engine->mode();
    entry.ime_status.revision = same_visible_status(previous, entry.ime_status)
        ? previous.revision
        : previous.revision + 1;
    if (entry.ime_status.input_mode != state.input_mode) {
        state.input_mode = entry.ime_status.input_mode;
        commit_global_state(state);
    }
}

uint32_t SessionManager::create_session(uint64_t client_capabilities) {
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
    entry->engine = std::move(engine);
    entry->last_activity = std::chrono::steady_clock::now();
    entry->resources = std::move(resources);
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
                               cxxime::kClientCapabilityNextWordKeys);
    entry->engine->set_voice_key_from_client(
        (entry->client_capabilities & cxxime::kClientCapabilityVoiceKey) != 0);
    const bool segmented_selection =
        (entry->client_capabilities & cxxime::kClientCapabilitySegmentedSelection) != 0;
    entry->candidate_revision = segmented_selection ? 1 : 0;
    entry->engine->set_partial_selection_enabled(segmented_selection);
    align_session_to_global(*entry);  // a new program takes the current shared state
    sessions_[id] = entry;
    return id;
}

void SessionManager::set_plugin_host(cxxime::plugin::Host* host) {
    plugin_host_ = host;
    next_words_plugin_ = std::make_unique<cxxime::PluginNextWords>(host);
    plugin_ranking_ = host ? std::make_unique<cxxime::plugin::Ranking>(*host) : nullptr;
    plugin_composing_ =
        host ? std::make_unique<cxxime::plugin::Ranking>(*host, cxxime::plugin::Capability::kCompose)
             : nullptr;
}

bool SessionManager::external_provider_allowed(const SessionEntry& entry) {
    return entry.context_reported && !entry.private_input &&
           (entry.client_capabilities & cxxime::kClientCapabilityCandidateRefresh) != 0;
}

cxxime::ModelProviderInfo SessionManager::provider_info(cxxime::ModelScenario scenario) const {
    const std::shared_ptr<const cxxime::EngineRuntimeState> runtime = shared_.snapshot().runtime;
    if (!runtime) return cxxime::builtin_provider_info(scenario);
    return cxxime::configured_provider(scenario, runtime->config());
}

void SessionManager::update_plugin_access(SessionEntry& entry) {
    const bool allowed = plugin_ranking_ && external_provider_allowed(entry);
    entry.engine->set_plugin_ranker(allowed ? plugin_ranking_.get() : nullptr);
    entry.engine->set_plugin_composer(allowed ? plugin_composing_.get() : nullptr);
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
        entry->closing = true;
    }
    {
        std::lock_guard<std::mutex> lock(continuation_mutex_);
        if (plugin_worker_) plugin_worker_->cancel(id);
        if (plugin_compose_worker_) plugin_compose_worker_->cancel(id);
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
    pending_runtime.reset();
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
    std::shared_ptr<cxxime::Dict> pinyin;
    std::shared_ptr<cxxime::Dict> wubi;
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (runtime) {
            pinyin = runtime->pinyin_dict_ptr();
            wubi = runtime->wubi_dict_ptr();
        }
    }
    constexpr auto kSaveDelay = std::chrono::milliseconds(1500);
    const bool pinyin_saved = !pinyin || (force ? pinyin->save_candidate_preferences()
                                                : pinyin->save_candidate_preferences_if_due(
                                                      kSaveDelay));
    const bool wubi_saved = !wubi || (force ? wubi->save_candidate_preferences()
                                            : wubi->save_candidate_preferences_if_due(
                                                  kSaveDelay));
    return pinyin_saved && wubi_saved;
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
    // The built-in model works only for the scenarios no plugin serves (cxxime::laya_needs): unloaded
    // when none needs it, loaded again (in the background) when one does. Before the sessions get the
    // new settings, so none of them asks for a model that is about to go.
    cxxime::LayaRerank::instance().configure(*config);
    // The plugins the settings choose: answers cached for another one are not shown any more.
    if (plugin_ranking_) plugin_ranking_->follow(config->plugins);
    if (plugin_composing_) plugin_composing_->follow(config->plugins);
    auto resources = shared_.snapshot();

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
        if (input_mode_changed || pinyin_style_changed || english_words_changed) {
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
            commit_global_state(state);
        }
        for (auto& entry : entries) {
            std::lock_guard<std::mutex> lock(entry->mutex);
            const CandidateStateToken candidate_state_before =
                candidate_state_token(*entry->engine);
            apply_resource_snapshot(*entry, resources);
            align_session_to_global(*entry);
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
    CXXIME_LOG(L"SessionManager: config applied, %zu active sessions", entries.size());
    return true;
}

void SessionManager::set_config_patch_handler(ConfigPatchHandler handler) {
    config_patch_handler_ = std::move(handler);
}

cxxime::IPCStatus SessionManager::reload_dictionaries() {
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
    }

    if (!shared_.reload_dictionaries())
        return cxxime::IPCStatus::ERR_ENGINE_NOT_INITIALIZED;

    auto resources = shared_.snapshot();
    for (auto& entry : entries) {
        const CandidateStateToken candidate_state_before = candidate_state_token(*entry->engine);
        apply_resource_snapshot(*entry, resources);
        align_session_to_global(*entry);
        advance_candidate_revision(*entry, candidate_state_before, true);
    }

    CXXIME_LOG(L"SessionManager: dictionaries reloaded, %zu active sessions", entries.size());
    return cxxime::IPCStatus::OK;
}

bool SessionManager::reload_punctuation(const std::string& path) {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    return shared_.load_punctuation(path);
}

std::pair<cxxime::IPCStatus, cxxime::ImeStatus> SessionManager::get_ime_status(uint32_t id) {
    auto entry = lookup_session(id);
    if (!entry) return {cxxime::IPCStatus::ERR_INVALID_SESSION, {}};
    std::lock_guard<std::mutex> lock(entry->mutex);
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry->engine);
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

std::pair<cxxime::IPCStatus, cxxime::ImeStatus> SessionManager::toggle_chinese(uint32_t id) {
    auto entry = lookup_session(id);
    if (!entry) return {cxxime::IPCStatus::ERR_INVALID_SESSION, {}};
    std::lock_guard<std::mutex> lock(entry->mutex);
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry->engine);
    GlobalVisibleState state = snapshot_global_state();
    state.chinese_mode = !state.chinese_mode;
    commit_global_state(state);
    align_session_to_global(*entry);
    advance_candidate_revision(*entry, candidate_state_before);
    return {cxxime::IPCStatus::OK, entry->ime_status};
}

ProcessKeyResult SessionManager::set_chinese_mode(uint32_t id, bool chinese_mode) {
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
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry->engine);

    GlobalVisibleState state = snapshot_global_state();
    const bool mode_changed = state.chinese_mode != chinese_mode;
    if (mode_changed && entry->engine->context().is_composing()) {
        result.commit_text = entry->engine->commit_raw_composition();
        result.result = cxxime::ProcessResult::COMMITTED;
    }
    // The answer carries no next words (the client hides the page): none may stay behind it.
    drop_next_words(*entry);

    state.chinese_mode = chinese_mode;
    commit_global_state(state);
    align_session_to_global(*entry);
    advance_candidate_revision(*entry, candidate_state_before);
    fill_session_presentation(*entry, result);
    return result;
}

std::pair<cxxime::IPCStatus, cxxime::ImeStatus> SessionManager::toggle_shape(uint32_t id) {
    auto entry = lookup_session(id);
    if (!entry) return {cxxime::IPCStatus::ERR_INVALID_SESSION, {}};
    std::lock_guard<std::mutex> lock(entry->mutex);
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry->engine);
    GlobalVisibleState state = snapshot_global_state();
    state.full_shape = !state.full_shape;
    commit_global_state(state);
    align_session_to_global(*entry);
    advance_candidate_revision(*entry, candidate_state_before);
    return {cxxime::IPCStatus::OK, entry->ime_status};
}

std::pair<cxxime::IPCStatus, cxxime::ImeStatus> SessionManager::toggle_punct(uint32_t id) {
    auto entry = lookup_session(id);
    if (!entry) return {cxxime::IPCStatus::ERR_INVALID_SESSION, {}};
    std::lock_guard<std::mutex> lock(entry->mutex);
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry->engine);
    GlobalVisibleState state = snapshot_global_state();
    state.chinese_punct = !state.chinese_punct;
    // The next words may hold punctuation marks of the old setting (schedule_next_words), also those still being
    // computed: none stay.
    drop_next_words(*entry);
    commit_global_state(state);
    align_session_to_global(*entry);
    advance_candidate_revision(*entry, candidate_state_before);
    return {cxxime::IPCStatus::OK, entry->ime_status};
}

std::pair<cxxime::IPCStatus, cxxime::ImeStatus>
SessionManager::switch_input_mode(uint32_t id, cxxime::InputMode mode) {
    auto entry = lookup_session(id);
    if (!entry) return {cxxime::IPCStatus::ERR_INVALID_SESSION, {}};
    std::lock_guard<std::mutex> lock(entry->mutex);
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry->engine);
    align_session_to_global(*entry);
    entry->engine->switch_mode(mode);
    GlobalVisibleState state = snapshot_global_state();
    state.input_mode = entry->engine->mode();
    commit_global_state(state);
    align_session_to_global(*entry);
    advance_candidate_revision(*entry, candidate_state_before);
    persist_input_style();
    return {cxxime::IPCStatus::OK, entry->ime_status};
}

std::pair<cxxime::IPCStatus, cxxime::ImeStatus>
SessionManager::set_english_style(uint32_t id, bool value) {
    auto entry = lookup_session(id);
    if (!entry) return {cxxime::IPCStatus::ERR_INVALID_SESSION, {}};
    std::lock_guard<std::mutex> lock(entry->mutex);
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry->engine);
    GlobalVisibleState state = snapshot_global_state();
    const bool changed = state.english_words != value;
    state.english_words = value;
    commit_global_state(state);
    align_session_to_global(*entry);
    advance_candidate_revision(*entry, candidate_state_before);
    if (changed) {
        persist_english_word_mode(value);
    }
    return {cxxime::IPCStatus::OK, entry->ime_status};
}

std::pair<cxxime::IPCStatus, cxxime::ImeStatus>
SessionManager::set_pinyin_style(uint32_t id, cxxime::PinyinStyle style) {
    // Older clients can still send the retired initials flag.
    if (style == cxxime::PinyinStyle::kInitials) style = cxxime::PinyinStyle::kFull;
    auto entry = lookup_session(id);
    if (!entry) return {cxxime::IPCStatus::ERR_INVALID_SESSION, {}};
    std::lock_guard<std::mutex> lock(entry->mutex);
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry->engine);
    GlobalVisibleState state = snapshot_global_state();
    const bool changed = state.pinyin_style != style;
    state.pinyin_style = style;
    commit_global_state(state);
    align_session_to_global(*entry);
    advance_candidate_revision(*entry, candidate_state_before);
    if (changed) {
        persist_input_style();
    }
    return {cxxime::IPCStatus::OK, entry->ime_status};
}

void SessionManager::cycle_input_style(const cxxime::EngineRuntimeState* runtime,
                                       GlobalVisibleState& state) {
    enum Step { kFull, kWubi, kShuangpin, kSteps };
    int step = state.input_mode == cxxime::InputMode::WUBI         ? kWubi
               : state.pinyin_style == cxxime::PinyinStyle::kShuangpin ? kShuangpin
                                                                      : kFull;
    for (int tries = 0; tries < kSteps; ++tries) {
        step = (step + 1) % kSteps;
        if (step == kWubi && !(runtime && runtime->wubi_dict())) continue;
        if (step == kShuangpin && !(runtime && runtime->shuangpin_resources_ptr())) continue;
        break;
    }
    if (step == kWubi) {
        state.input_mode = cxxime::InputMode::WUBI;  // the pinyin style stays for later
        return;
    }
    state.input_mode = cxxime::InputMode::PINYIN;
    state.pinyin_style = step == kShuangpin ? cxxime::PinyinStyle::kShuangpin
                                              : cxxime::PinyinStyle::kFull;
}

cxxime::IPCStatus SessionManager::sync_ascii_mode(uint32_t id, bool ascii_mode) {
    auto entry = lookup_session(id);
    if (!entry) return cxxime::IPCStatus::ERR_INVALID_SESSION;
    std::lock_guard<std::mutex> lock(entry->mutex);
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry->engine);
    GlobalVisibleState state = snapshot_global_state();
    if (state.chinese_mode != !ascii_mode) drop_next_words(*entry);
    state.chinese_mode = !ascii_mode;
    commit_global_state(state);
    align_session_to_global(*entry);
    advance_candidate_revision(*entry, candidate_state_before);
    return cxxime::IPCStatus::OK;
}

std::pair<cxxime::IPCStatus, cxxime::ImeStatus> SessionManager::sync_caps_lock(uint32_t id,
                                                                               bool caps_lock) {
    auto entry = lookup_session(id);
    if (!entry) return {cxxime::IPCStatus::ERR_INVALID_SESSION, {}};
    std::lock_guard<std::mutex> lock(entry->mutex);
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry->engine);
    GlobalVisibleState state = snapshot_global_state();
    state.caps_lock = caps_lock;
    commit_global_state(state);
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
    cxxime::ExperienceLog& log = cxxime::ExperienceLog::instance();
    if (!log.collecting_input() || s.private_input) {  // a private box is not collected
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
    for (const auto& entry : engine.context().translation().entries) {
        if (entry.candidate.source == cxxime::CandidateSource::kPhrase) s.input_private = true;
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
        // The context of this input, as the recommendation model gets it: the text before the
        // caret read from the input box (or the earlier commits where it cannot be read).
        // F4 (D4): what the log keeps stays as before F4, at most 128 / 192 characters (docs/privacy.md tier 2),
        // whatever larger number the word choice has.
        const auto* rt = s.resources.runtime.get();
        const int rank_chars = rt ? cxxime::role_chars(rt->config(), cxxime::ContextRole::kRank) : 128;
        const int context_chars = s.input.mode == "english" ? (std::min)(cxxime::english_chars(rank_chars), 192)
                                                            : (std::min)(rank_chars, 128);
        s.input.laya_context = engine.laya_context(static_cast<std::size_t>(context_chars));
        return;
    }
    if (s.input.mode.empty()) {
        s.input.mode = composition_mode(engine.context().composition().active().scheme);
    }
    if (s.input_private) {  // custom phrases are nobody's data
        s.input = {};
        s.input_open = false;
        return;
    }
    s.input.committed = ret.commit_text;
    s.input.duration_ms = static_cast<uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                              s.input_start)
            .count());
    log.record_input(s.input);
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
    update_plugin_access(*entry);
    if (entry->private_input) {  // what waits was for another box: not asked for any more
        ++entry->next_generation;
        std::lock_guard<std::mutex> worker_lock(continuation_mutex_);
        if (plugin_worker_) plugin_worker_->cancel(id);
        if (plugin_compose_worker_) plugin_compose_worker_->cancel(id);
    }
    return true;
}

ProcessKeyResult SessionManager::process_key(uint32_t id, const cxxime::KeyEvent& event,
                                             uint32_t visible_candidate_count,
                                             const cxxime::CaretText& caret,
                                             bool expand_supported,
                                             bool page_shown) {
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
    std::lock_guard<std::mutex> lock(entry->mutex);
    if (entry->closing) {
        ProcessKeyResult err;
        err.status = cxxime::IPCStatus::ERR_INVALID_SESSION;
        return err;
    }
    auto& s = *entry;
    auto& engine = *s.engine;
    const CandidateStateToken candidate_state_before = candidate_state_token(engine);
    auto resources = shared_.snapshot();
    apply_resource_snapshot(s, resources);
    bool trace_enabled = false;
    if (resources.runtime) {
        trace_enabled =
            resources.runtime->config().diagnostics.trace_mode !=
            cxxime::DiagnosticTraceMode::kOff;
    }
    engine.set_trace_enabled(trace_enabled);

    align_session_to_global(s);

    // 1. Sync CapsLock before OutputOptions derivation. On first activation,
    // TSF may not deliver a VK_CAPITAL event because CapsLock was already on.
    // The physical modifier bit on the first real key is still authoritative.
    bool is_caps_lock_key = event.keycode == VK_CAPITAL;
    if (!is_caps_lock_key && s.ime_status.caps_lock() != event.is_caps_lock()) {
        GlobalVisibleState state = snapshot_global_state();
        state.caps_lock = event.is_caps_lock();
        commit_global_state(state);
        align_session_to_global(s);
    }

    // 2. derive OutputOptions
    auto opts = cxxime::OutputOptions::from(s.ime_status);
    opts.punct_mapping = resources.punct_mapping.get();
    // Issue #63: symbols typed in pairs, where the client read the text around the caret.
    opts.auto_pair = resources.runtime && resources.runtime->config().punctuation_auto_pair;
    opts.caret = caret;

    // 3. set trace
    engine.set_trace_session_id(id);

    // Next words: a digit picks a word of the page shown (in learning mode Ctrl+digit types its
    // translation; learning.digits_type_translation swaps the two), the arrow keys move a highlight
    // and Space then types the highlighted word (before an arrow key Space is a space), Esc closes the
    // page, any other key (Enter too) closes it and goes on as usual. A modifier alone keeps it. Any
    // of these keys also drops a prediction still being computed.
    const bool shows_next_words = !s.next_words.empty() && !engine.context().is_composing();
    if (event.is_key_up && shows_next_words && s.next_highlight >= 0 && arrow_key(event.keycode)) {
        // The key-up of an arrow key that moved the highlight: used up like its key-down.
        ProcessKeyResult kept;
        kept.status = cxxime::IPCStatus::OK;
        kept.result = cxxime::ProcessResult::ACCEPTED;
        kept.key_handled = true;
        fill_next_words_presentation(s, kept);
        return kept;
    }
    if (!event.is_key_up && !modifier_key(event.keycode)) {
        if (shows_next_words) {
            // Only on a page the client shows: one that came in just before the key, or that the
            // client could not show (UI-less mode, no caret), leaves the arrow keys to the caret.
            const bool plain = !event.is_ctrl() && !event.is_alt() && !event.is_shift() && page_shown;
            if (plain && next_word_keys_client(s) && arrow_key(event.keycode)) {
                // The arrow keys belong to the page (not the caret, not the expanded panel).
                s.next_highlight = next_highlight_after(event.keycode, s.next_highlight,
                                                        static_cast<int>(s.next_words.size()));
                ++s.candidate_revision;
                ProcessKeyResult moved;
                moved.status = cxxime::IPCStatus::OK;
                moved.result = cxxime::ProcessResult::ACCEPTED;
                moved.key_handled = true;
                fill_next_words_presentation(s, moved);
                return moved;
            }
            if (plain && event.keycode == VK_SPACE && s.next_highlight >= 0 &&
                static_cast<size_t>(s.next_highlight) < s.next_words.size()) {
                return commit_next_word(id, s, static_cast<size_t>(s.next_highlight), false, opts);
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

    // 4. call Engine
    const bool was_composing = engine.context().is_composing();
    const auto key_start = std::chrono::steady_clock::now();
    // A key-up comes without the window's context (expand_supported reads false): it keeps what
    // the key-down set, or the panel would close right after every key (issue #69).
    if (!event.is_key_up) engine.set_expand_supported(expand_supported && expanded_panel_client(s));
    auto result = engine.process_key(event, opts, static_cast<int>(visible_candidate_count));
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
            const std::string context =
                translator_enabled(config)
                    ? engine.laya_context(translation_context_chars(config))
                    : std::string();
            const auto senses = cxxime::decode_candidate_gloss(shown_gloss(config, *candidate, context));
            if (!senses.empty()) translation = senses.front().text;
            const auto& languages = config.translation_space_languages;
            spaced = std::find(languages.begin(), languages.end(),
                               gloss_target(config, *candidate)) != languages.end();
        }
        result = engine.commit_translation(index.value_or(-1), translation, spaced);
    }
    std::optional<cxxime::CandidatePick> pick = engine.take_candidate_pick();
    if (!event.is_key_up) {
        cxxime::ExperienceLog& experience = cxxime::ExperienceLog::instance();
        experience.record_key(static_cast<uint32_t>(
            std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - key_start)
                .count()));
        if (pick) experience.record_pick(*pick);
    }

    // 5. Publish shared mode changes, the language mode among them.
    const bool temporary_ascii = engine.ascii_composer().is_temporary_ascii();
    bool new_ascii = engine.ascii_composer().is_ascii_mode();
    GlobalVisibleState state = snapshot_global_state();
    bool shared_state_changed = false;
    if (is_caps_lock_key && !event.is_key_up) {
        state.caps_lock = event.is_caps_lock();
        shared_state_changed = true;
    }
    if (!state.caps_lock && !temporary_ascii && state.chinese_mode == new_ascii) {
        state.chinese_mode = !new_ascii;
        shared_state_changed = true;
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

    // Handle toggle results and return updated ImeStatus.
    if (result == cxxime::ProcessResult::TOGGLE_SHAPE) {
        state.full_shape = !state.full_shape;
        shared_state_changed = true;
    } else if (result == cxxime::ProcessResult::TOGGLE_PUNCT) {
        // In English mode, the punctuation switch also switches to Chinese mode
        if (!state.caps_lock && !state.chinese_mode) {
            state.chinese_mode = true;
            engine.ascii_composer().set_ascii_mode(false);
        }
        state.chinese_punct = !state.chinese_punct;
        shared_state_changed = true;
    } else if (result == cxxime::ProcessResult::SWITCH_INPUT_MODE) {
        engine.switch_mode(next_input_mode(engine.mode()));
        state.input_mode = engine.mode();
        shared_state_changed = true;
    } else if (result == cxxime::ProcessResult::TOGGLE_ENGLISH_STYLE) {
        state.english_words = !state.english_words;
        shared_state_changed = true;
    } else if (result == cxxime::ProcessResult::CYCLE_INPUT_STYLE) {
        cycle_input_style(resources.runtime.get(), state);
        shared_state_changed = true;
    }

    if (shared_state_changed) {
        commit_global_state(state);
    }
    align_session_to_global(s);
    ret.ime_status = s.ime_status;
    if (result == cxxime::ProcessResult::SWITCH_INPUT_MODE ||
        result == cxxime::ProcessResult::CYCLE_INPUT_STYLE) {
        persist_input_style();
    } else if (result == cxxime::ProcessResult::TOGGLE_ENGLISH_STYLE) {
        persist_english_word_mode(ret.ime_status.english_words());
    }

    std::string next_lang;  // a word committed: next words in this language
    if (result == cxxime::ProcessResult::COMMITTED) {
        auto [raw, source] = engine.take_commit_text_with_source();
        ret.commit_text = cxxime::OutputComposer::transform(raw, opts, source);
        ret.composing = engine.context().is_composing();
        const bool chinese = s.ime_status.chinese_mode();
        // No next words with the caret inside a pair just typed (they would follow its closing half).
        if (!ret.composing && ret.caret_shift == 0 && commit_brings_next_words(raw, source, chinese)) {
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
    // A mode switch (a tapped Shift, the style keys) ends the next words.
    if (!s.next_words.empty() && (shared_state_changed || result == cxxime::ProcessResult::SWITCH_INPUT_MODE)) {
        s.next_words.clear();
        ++s.next_generation;
        ++s.candidate_revision;
    }
    advance_candidate_revision(s, candidate_state_before);
    fill_session_presentation(s, ret);
    if (!ret.composing && !s.next_words.empty()) fill_next_words_presentation(s, ret);
    if (!event.is_key_up) {
        track_input(s, &event, was_composing, result != cxxime::ProcessResult::REJECTED, ret,
                    pick);
    }

    // trace log
    if (trace_enabled && engine.last_trace().should_log()) {
        engine.last_trace().log_unchecked();
    }

    schedule_continuation(id, s);
    s.plugin_refreshes = 0;
    schedule_plugin_rank(id, s);
    if (!next_lang.empty()) schedule_next_words(id, s, next_lang, ret.commit_text);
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
    return !entry->closing && entry->context_reported && !entry->private_input;
}

std::shared_ptr<const cxxime::PunctMapping> SessionManager::punctuation_table() const {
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
    const CandidateStateToken candidate_state_before_alignment = candidate_state_token(*s.engine);
    align_session_to_global(s);
    advance_candidate_revision(s, candidate_state_before_alignment);
    auto opts = cxxime::OutputOptions::from(s.ime_status);
    // A click on a next word types it.
    if (!global && !s.next_words.empty() && !s.engine->context().is_composing() && index >= 0 &&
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
    // Aux codes matching nothing: an older TSF DLL (no kClientCapabilityAuxCode) does not know the
    // list is greyed, and its Finalize or Space would pick the first candidate. Nothing happens;
    // Backspace fixes the codes, Enter commits the typed text.
    if (s.engine->context().aux_error() &&
        (s.client_capabilities & cxxime::kClientCapabilityAuxCode) == 0) {
        ret.result = cxxime::ProcessResult::REJECTED;
        fill_session_presentation(s, ret);
        return ret;
    }

    const CandidateStateToken candidate_state_before = candidate_state_token(*s.engine);
    const bool was_composing = s.engine->context().is_composing();
    std::optional<cxxime::CandidatePick> pick;
    if (global ? s.engine->select_global(index) : s.engine->select_candidate(index)) {
        pick = s.engine->take_candidate_pick();
        if (pick) cxxime::ExperienceLog::instance().record_pick(*pick);
        if (s.engine->context().is_composing()) {
            ret.result = cxxime::ProcessResult::ACCEPTED;
        } else {
            auto [raw, source] = s.engine->take_commit_text_with_source();
            ret.commit_text = cxxime::OutputComposer::transform(raw, opts, source);
            ret.result = cxxime::ProcessResult::COMMITTED;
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

SessionManager::SessionManager()
    : next_words_builtin_(std::make_unique<cxxime::BuiltinNextWords>()),
      next_words_plugin_(std::make_unique<cxxime::PluginNextWords>(nullptr)) {}

SessionManager::~SessionManager() { stop_background_continuation(); }

void SessionManager::start_background_continuation(RefreshNotifier notifier) {
    std::lock_guard<std::mutex> lock(continuation_mutex_);
    if (continuation_worker_) return;
    refresh_notifier_ = std::move(notifier);
    continuation_worker_ = std::make_unique<ContinuationWorker>(
        [](const cxxime::ContinuationWork& work, const cxxime::EngineRuntimeState& runtime,
           const ContinuationWorker::Stale& stale) {
            return cxxime::LayaRerank::instance().compute_continuation(runtime.config(), work, stale);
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
    next_words_worker_ = std::make_unique<NextWordsWorker>(
        // The chain has ONE provider (model_providers.h): the plugin the settings choose, or the built-in
        // model. A plugin with no answer (not running yet, failed) gives an empty list, never the model's.
        [builtin = *next_words_builtin_, plugin = *next_words_plugin_](
            const NextWordsWorker::Request& request) mutable {
            const cxxime::NextWordsAsk ask{request.context, request.lang, request.count,
                                           &request.runtime->config(), request.chinese_punctuation};
            std::vector<cxxime::NextWordsProvider*> chain;
            if (request.plugin) chain.push_back(&plugin);
            if (request.builtin) chain.push_back(&builtin);
            auto words = cxxime::next_words_from_chain(chain, ask);
            return words ? std::move(*words) : std::vector<std::string>();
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
    {
        std::lock_guard<std::mutex> lock(continuation_mutex_);
        worker = std::move(continuation_worker_);
        next_worker = std::move(next_words_worker_);
        plugin_worker = std::move(plugin_worker_);
        plugin_compose_worker = std::move(plugin_compose_worker_);
    }
    if (plugin_worker) plugin_worker->stop();
    if (plugin_compose_worker) plugin_compose_worker->stop();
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
    continuation_worker_->submit(id, std::move(key), std::move(work), std::move(runtime), delay);
}

bool SessionManager::schedule_plugin_rank(uint32_t id, SessionEntry& entry) {
    std::string key;
    std::string compose_key;
    std::shared_ptr<const cxxime::PluginRankQuery> work = entry.engine->take_plugin_rank_work(&key);
    std::shared_ptr<const cxxime::PluginRankQuery> compose_work =
        entry.engine->take_plugin_compose_work(&compose_key);
    std::chrono::milliseconds delay(0);
    if (work || compose_work) {
        const std::shared_ptr<const cxxime::EngineRuntimeState> runtime = shared_.snapshot().runtime;
        if (runtime) delay = std::chrono::milliseconds(runtime->config().laya.continuation_delay_ms);
    }
    std::lock_guard<std::mutex> lock(continuation_mutex_);
    if (!plugin_worker_ && !plugin_compose_worker_) return false;
    const std::string current = entry.engine->continuation_key();
    bool submitted = false;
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
    const bool asking = (plugin_ranking_ && plugin_ranking_->active()) ||
                        (plugin_composing_ && plugin_composing_->active());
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
            // A private box, or a client that cannot fetch a page without a key: no plugin is asked.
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
    // one, else the built-in model (laya.enable). laya.next_words is the switch for both.
    const bool external_allowed = external_provider_allowed(entry);
    const bool plugin = next_words_plugin_->available(external_allowed, config);
    const bool builtin = next_words_builtin_->available(external_allowed, config);
    if (!config.laya.next_words) return note("off in the settings");
    if (!plugin && !builtin) {
        // A chosen plugin never hands over to the built-in model: no words (private box, no host).
        return note(cxxime::plugin_chosen(config, cxxime::ModelScenario::kNext)
                        ? "a plugin is chosen but not allowed here"
                        : "off in the settings");
    }
    if (builtin) {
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
    NextWordsWorker::Request request;
    request.generation = entry.next_generation;
    // F4: the "next words" number. A plugin gets exactly that many characters. The built-in model gets the
    // word just committed whole, whatever the number (0 too: D5, user 2026-12-07), and before it the text up
    // to the number's last characters (at most its cap, 512; the decoder then takes its last tokens): the
    // last max(commit, N) characters. A private box: the committed word alone, never more (no plugin there).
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
    // Line breaks as the model learned them: Notepad and others give "\r" or "\r\n".
    for (std::size_t i = 0; i < context.size(); ++i) {
        if (context[i] != '\r') {
            request.context += context[i];
        } else if (i + 1 >= context.size() || context[i + 1] != '\n') {
            request.context += '\n';
        }
    }
    request.lang = lang;
    request.plugin = plugin;
    request.builtin = builtin;
    request.count = static_cast<size_t>((std::max)(1, (std::min)(config.page_size, 10)));
    // Punctuation marks in the list (user 2026-12-12) as the punctuation keys would type them: full-width with
    // Chinese punctuation, half-width with English punctuation or in English mode. Switching the punctuation closes
    // the page (process_key's shared state change, toggle_punct).
    request.chinese_punctuation = cxxime::OutputOptions::from(entry.ime_status).chinese_punct;
    request.runtime = std::move(runtime);
    std::lock_guard<std::mutex> lock(continuation_mutex_);
    if (next_words_worker_) next_words_worker_->submit(id, std::move(request));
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
        if (entry->closing || generation != entry->next_generation || entry->engine->context().is_composing()) {
            return;
        }
        entry->next_words = std::move(words);
        entry->next_highlight = -1;  // a new page: no highlight until an arrow key
        ++entry->candidate_revision;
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
    if (translation) {
        // Learning mode: the first sense of the translation the window shows.
        std::string gloss;
        bool spaced = false;
        if (config) {
            const cxxime::Candidate candidate = next_word_candidate(s, word);
            const std::string context =
                translator_enabled(*config)
                    ? s.engine->laya_context(translation_context_chars(*config))
                    : std::string();
            const auto senses = cxxime::decode_candidate_gloss(shown_gloss(*config, candidate, context));
            if (!senses.empty()) gloss = senses.front().text;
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
    if (!s.engine->context().is_composing() || !known_action) {
        ret.status = cxxime::IPCStatus::ERR_ENGINE_PROCESS_FAILED;
        fill_session_presentation(s, ret);
        return ret;
    }
    const CandidateStateToken candidate_state_before = candidate_state_token(*s.engine);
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
    *view = entry->engine->expanded_candidate_view();
    view->candidate_revision = entry->candidate_revision;
    add_expanded_glosses(*entry, *view);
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
    // Next words came in (next_words_done): the page with no composition.
    if (!s.engine->context().is_composing() && !s.next_words.empty()) {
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
        const CandidateStateToken candidate_state_before = candidate_state_token(*s.engine);
        if (s.engine->refresh_continuation(key)) {
            advance_candidate_revision(s, candidate_state_before);
            // The page composed again may hold candidates the plugin has not seen (the model's
            // sentences): asked once more, a few times at most (a word choice and a composition
            // may each need one).
            if (s.plugin_refreshes < 4 && schedule_plugin_rank(id, s)) ++s.plugin_refreshes;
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
    const CandidateStateToken candidate_state_before_alignment = candidate_state_token(*s.engine);
    align_session_to_global(s);
    advance_candidate_revision(s, candidate_state_before_alignment);
    auto opts = cxxime::OutputOptions::from(s.ime_status);
    ProcessKeyResult ret;
    ret.status = cxxime::IPCStatus::OK;
    ret.ime_status = s.ime_status;

    s.next_words.clear();
    ++s.next_generation;
    const CandidateStateToken candidate_state_before = candidate_state_token(*s.engine);
    auto [raw, source] = s.engine->commit_composition_with_source();
    if (!raw.empty()) {
        ret.commit_text = cxxime::OutputComposer::transform(raw, opts, source);
        ret.result = cxxime::ProcessResult::COMMITTED;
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
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry->engine);
    entry->engine->clear_composition();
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
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry->engine);
    align_session_to_global(*entry);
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
    entry->next_words.clear();
    ++entry->next_generation;
    const CandidateStateToken candidate_state_before = candidate_state_token(*entry->engine);
    entry->engine->clear_composition();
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
        const auto dict = !resources.runtime
                              ? nullptr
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
                                     std::size_t* imported_count, std::size_t* skipped_count) {
    std::size_t imported = 0;
    std::size_t skipped = 0;
    bool changed = false;
    for (const auto& item : files) {
        std::lock_guard<std::mutex> reload_lock(reload_mutex_);
        const SharedResourceSnapshot resources = shared_.snapshot();
        const LexiconDataFile* file = find_lexicon_data_file(item.first);
        const auto dict = !resources.runtime
                              ? nullptr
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
                ++skipped;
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
                ++skipped;
            }
            continue;
        }
        if (item.first == kTypoLearningFile) {
            // The inputs not listed yet are added (importing twice changes nothing).
            std::size_t count = 0;
            if (dict && dict->typo_suppressions().merge_contents_and_save(item.second, &count)) {
                imported += count;
            } else {
                ++skipped;
            }
            continue;
        }
        bool ready = file && dict;
        if (ready) {
            switch (file->resource) {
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
            skipped += merged.imported_count + merged.skipped_count + 1;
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
        const SharedResourceSnapshot refreshed = shared_.snapshot();
        for (const auto& entry : entries) {
            std::lock_guard<std::mutex> lock(entry->mutex);
            const CandidateStateToken before = candidate_state_token(*entry->engine);
            apply_resource_snapshot(*entry, refreshed);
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
    auto resources = shared_.snapshot();
    if (resources.runtime) {
        resources.runtime->pinyin_dict().freeze_candidate_preferences();
    }
    if (resources.runtime && resources.runtime->wubi_dict()) {
        resources.runtime->wubi_dict()->freeze_candidate_preferences();
    }
    return shared_.save_candidate_preferences(true);
}

bool SessionManager::close_english_learning() {
    std::lock_guard<std::mutex> reload_lock(reload_mutex_);
    return shared_.close_english_learning();
}

void SessionManager::persist_english_word_mode(bool enabled) {
    if (config_patch_handler_) {
        nlohmann::json patch;
        patch["english"]["word_mode"] = enabled;
        config_patch_handler_(patch.dump());
    }
}

void SessionManager::persist_input_style() {
    if (config_patch_handler_) {
        const GlobalVisibleState state = snapshot_global_state();
        nlohmann::json patch;
        patch["engine"]["input_style"] = cxxime::input_style_name(
            state.input_mode == cxxime::InputMode::WUBI ? 1 : 0, state.pinyin_style);
        // A merge patch removes the keys older versions wrote.
        patch["engine"]["input_mode"] = nullptr;
        patch["engine"]["pinyin_initials"] = nullptr;
        config_patch_handler_(patch.dump());
    }
}
