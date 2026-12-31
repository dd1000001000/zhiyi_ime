// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "lattice_source.h"

#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>

#include <cxxime/aux_code.h>
#include <cxxime/extension_lexicon.h>
#include <cxxime/hant_forms.h>
#include <cxxime/laya_rerank.h>
#include <cxxime/pinyin_scheme.h>
#include <cxxime/pinyin_user_code.h>
#include <cxxime/word_gap.h>

#include "candidate_tiers.h"
#include "laya/ngram.h"
#include "lattice/lattice_tables.h"
#include "lattice/readings.h"
#include "lattice/spelling_rules.h"
#include "lattice/zhuyin_spellings.h"
#include "method_traits.h"
#include "slot_aux.h"
#include "zhuyin_processor.h"

namespace cxxime {

using lattice::LatticeTables;
using lattice::UserWord;
using lattice::WordIndex;

// A dictionary indexed with a language model and the prices that are part of its words' scores.
struct IndexedDictionary {
    CandidateStoreView store;
    std::string ngram_file;
    std::shared_ptr<const HantForms> forms;  // Traditional: the region's; else null
    LatticeConfig prices;
    std::shared_ptr<const laya::Ngram> ngram;  // null: no such file
    std::shared_ptr<const WordIndex> words;
};

namespace {

// Those the runtimes hold.
std::mutex g_indexed_mutex;
std::vector<std::weak_ptr<const IndexedDictionary>> g_indexed;

// The index of `dictionary` for these settings: the one a runtime still holds, or a new one.
std::shared_ptr<const IndexedDictionary> indexed(const Config& config, const Dict& dictionary) {
    const CandidateStoreView store = dictionary.candidate_store();
    const std::string file = LayaRerank::ngram_file(config);
    const LatticeConfig& prices = config.lattice;

    std::lock_guard<std::mutex> lock(g_indexed_mutex);
    g_indexed.erase(std::remove_if(g_indexed.begin(), g_indexed.end(), [](const auto& one) { return one.expired(); }),
                    g_indexed.end());
    for (const auto& one : g_indexed) {
        const std::shared_ptr<const IndexedDictionary> made = one.lock();
        if (made && made->store.entries == store.entries && made->ngram_file == file &&
            made->forms == dictionary.hant_forms() &&
            made->prices.unknown_word == prices.unknown_word && made->prices.unknown_word_use == prices.unknown_word_use &&
            made->prices.unknown_word_most == prices.unknown_word_most) {
            return made;
        }
    }
    auto made = std::make_shared<IndexedDictionary>();
    made->store = store;
    made->ngram_file = file;
    made->forms = dictionary.hant_forms();
    made->prices = prices;
    auto ngram = std::make_shared<laya::Ngram>();
    if (!file.empty() && ngram->open(file)) made->ngram = std::move(ngram);
    made->words = WordIndex::of_dictionary(store, made->ngram.get(), made->forms.get(), prices);
    g_indexed.push_back(made);
    return made;
}

// The words of `lists` beside this dictionary: indexed already (index_listed_words), or now for a dictionary that was
// indexed since.
std::shared_ptr<const WordIndex> indexed(const ExtensionLexicon& lists, const IndexedDictionary& dictionary) {
    ExtensionLexicon::SearchIndexes& indexes = lists.search_indexes();
    std::lock_guard<std::mutex> lock(indexes.mutex);
    indexes.made.erase(std::remove_if(indexes.made.begin(), indexes.made.end(),
                                      [](const auto& one) { return one.first.expired(); }),
                       indexes.made.end());
    for (const auto& [beside, words] : indexes.made) {
        if (beside.lock() == dictionary.words) return words;
    }
    std::vector<UserWord> words;
    words.reserve(lists.words().size());
    for (const ExtensionLexicon::Word& word : lists.words()) words.push_back({word.text, word.code, word.frequency, 0.0});
    indexes.made.emplace_back(dictionary.words, WordIndex::of_user_words(std::move(words), *dictionary.words,
                                                                         dictionary.ngram.get(), dictionary.forms.get(), dictionary.prices));
    return indexes.made.back().second;
}

// The method a runtime with these settings types with.
const MethodTraits& method_of(const Config& config, const PinyinResourceSet& pinyin) {
    return method_traits(input_method(config.input_mode == 0 ? CompositionScheme::kPinyin : CompositionScheme::kWubi,
                                      pinyin.kind() == PinyinSchemeKind::kShuangpin, config.method == "zhuyin",
                                      config.method == "jyutping", config.script == Language::kHant));
}

// The syllables of a user's word. It may be saved with its letters only: then one syllable per character, else (a text
// that is not all characters) as few as they make.
std::vector<std::string> syllables_of_user_word(std::string_view text, std::string_view reading) {
    const std::size_t characters = utf8_characters(std::string(text)).size();
    if (characters == 1 || reading.find(':') != std::string_view::npos) return {std::string(reading)};
    std::vector<std::string> readings = pinyin_readings_of(reading, characters);
    for (std::size_t count = 1; readings.empty() && count <= reading.size(); ++count) {
        readings = pinyin_readings_of(reading, count);
    }
    return readings;
}

}  // namespace

void index_listed_words(const Dict& dictionary, const ExtensionLexicon& lists) {
    std::vector<std::shared_ptr<const IndexedDictionary>> all;
    {
        std::lock_guard<std::mutex> lock(g_indexed_mutex);
        for (const auto& one : g_indexed) all.push_back(one.lock());
    }
    for (const auto& one : all) {
        if (one && one->store.entries == dictionary.candidate_store().entries) indexed(lists, *one);
    }
}

int LatticeWords::frequency(const lattice::ReadWord& word) const {
    return word.dictionary_entry < dictionary.entry_count ? dictionary.entries[word.dictionary_entry].frequency : 0;
}

bool LatticeWords::is_sentence(const lattice::ReadWord& word) const {
    return word.layer == kLearnedLayer && (*sentences)[word.entry];
}

bool LatticeWords::is_rare_character(const lattice::ReadWord& word) const {
    return word.layer <= kListedLayer && frequency(word) <= candidate_tiers::kRareCharacterFrequency &&
           utf8_characters(word.text).size() == 1 && !is_common_character(word.text, tables->forms != nullptr);
}

static bool types_zhuyin(const Config& config) {
    return config.input_mode == 0 && config.script == Language::kHant && config.method == "zhuyin" &&
           config.pinyin_style != PinyinStyle::kShuangpin;
}

// What a character costs that does not take the tone typed. One the table does not know takes any.
static std::function<double(std::string_view, std::string_view, std::uint16_t)> tone_prices(
    std::shared_ptr<const ZhuyinTones> tones, const LatticeConfig& config) {
    if (!tones) return {};
    return [tones = std::move(tones), key = config.mark, space = config.space_tone](
               std::string_view character, std::string_view syllable, std::uint16_t tone) {
        const std::uint8_t taken = tones->tones(character, syllable);
        const int wanted = tone == kSpaceTone ? 1 : tone;
        if (taken == 0 || (taken & (1u << (wanted - 1))) != 0) return 0.0;
        return tone == kSpaceTone ? space : key;
    };
}

// The numbers of the method and script in use, under their common names.
static LatticeConfig numbers_of(const Config& config, const MethodTraits& method) {
    LatticeConfig numbers = config.lattice;
    if (method.initials_kept) numbers.initial = numbers.initial_shuangpin;
    if (types_zhuyin(config)) numbers.initial = numbers.initial_zhuyin;
    numbers.initial_next = method.initials_kept ? numbers.initial_next_shuangpin : numbers.initial;
    if (config.advanced.aux_direct_first) numbers.aux_letter = numbers.aux_letter_first;
    if (config.script == Language::kHant) numbers.sentence_lead = numbers.sentence_lead_hant;
    if (config.method == "jyutping") {
        numbers.fuzzy = config.jyutping_lazy_penalty;
        numbers.word_model = numbers.word_model_jyutping;
        numbers.language = numbers.language_jyutping;
    }
    return numbers;
}

LatticeSource::LatticeSource(const Config& config, std::shared_ptr<Dict> dictionary,
                             std::shared_ptr<const IndexedDictionary> index, const PinyinResourceSet& pinyin, bool zhuyin)
    : learns_(config.candidate_learning),
      dictionary_(std::move(dictionary)),
      index_(std::move(index)),
      pinyin_(pinyin),
      zhuyin_(zhuyin) {}

std::shared_ptr<LatticeSource> LatticeSource::make(const Config& config, std::shared_ptr<Dict> dictionary,
                                                   const PinyinResourceSet& pinyin, const PinyinQueryPolicy& policy) {
    const MethodTraits& method = method_of(config, pinyin);
    if (config.candidate_order != "lattice" || !method.lattice || !pinyin.has_spellings()) {
        return nullptr;
    }
    const ZhuyinSettings& zhuyin = config.input_methods.zhuyin;
    const ZhuyinLayout* layout = types_zhuyin(config) ? shipped_zhuyin_layout(zhuyin.layout) : nullptr;
    if (types_zhuyin(config) && !layout) return nullptr;
    const std::shared_ptr<const IndexedDictionary> index = indexed(config, *dictionary);
    const bool jyutping = config.method == "jyutping";
    if (jyutping && !index->ngram) return nullptr;  // its dictionary's own numbers say too little: the classic order
    auto tables = std::make_shared<LatticeTables>();
    tables->config = numbers_of(config, method);
    tables->words.assign(kLatticeLayers, WordIndex::of_user_words({}, *index->words, nullptr, nullptr, tables->config));
    tables->words[kDictionaryLayer] = index->words;  // the others follow in words()
    tables->dictionaries = kListedLayer + 1;
    if (layout) {
        lattice::ZhuyinSpellingOptions options;
        options.tones_required = zhuyin.tone == "required";
        options.initials = zhuyin.initials_only;
        tables->spellings = lattice::zhuyin_spelling_table(*layout, pinyin.spellings(), index->words->syllables(), options,
                                                           tables->config);
        tables->separator = 0;
    } else {
        lattice::SpellingOptions options;
        options.fuzzy_groups = policy.enable_fuzzy ? policy.fuzzy_groups : std::uint16_t{0};
        options.initials = policy.abbreviations;
        if (!jyutping) options.sound_slips = lattice::kMandarinSoundSlips;
        if (method.erhua) options.erhua_key = pinyin.erhua_key();
        tables->spellings = lattice::spelling_table_of(pinyin.spellings(), index->words->syllables(), options, tables->config);
    }
    tables->initials_apart = method.initials_kept;
    tables->letters_before_initials = config.advanced.aux_direct_first;
    tables->ngram = index->ngram;
    tables->forms = index->forms;
    // The file the index points into, and the index itself for the next runtime (indexed).
    tables->dictionary = std::make_shared<std::pair<std::shared_ptr<Dict>, std::shared_ptr<const void>>>(dictionary, index);

    std::shared_ptr<LatticeSource> source(new LatticeSource(config, dictionary, index, pinyin, layout != nullptr));
    if (method.mixed_aux_gather && config.advanced.aux_code && config.advanced.aux_direct && config.advanced.aux_direct_slots > 0) {
        source->aux_scheme_ = config.advanced.aux_code_scheme;
        source->letters_inside_ = config.advanced.aux_direct_sentence || config.advanced.aux_direct_first;
        source->spellings_ = tables->spellings;
    }
    auto words = std::make_shared<LatticeWords>();
    words->tables = std::move(tables);
    words->dictionary = index->store;
    words->pinyin_keys = method.keys_spell_pinyin && !layout;
    words->shows_fuzzy = !layout;
    source->words_ = std::move(words);
    source->added_version_ = source->learned_version_ = source->disabled_version_ = UINT64_MAX;  // none made yet
    source->words();
    return source;
}

std::shared_ptr<const LatticeWords> LatticeSource::words() {
    std::lock_guard<std::mutex> lock(mutex_);
    // Read before the words: a change meanwhile makes them again the next time.
    const std::uint64_t added = dictionary_->user_dict_version();
    const std::uint64_t learned = dictionary_->candidate_preference_version();
    const std::uint64_t disabled = dictionary_->disabled_system_entry_version();
    const std::shared_ptr<const ZhuyinTones> tones = zhuyin_ ? ZhuyinTones::shared() : nullptr;
    std::shared_ptr<const AuxCodeTable> codes = aux_scheme_.empty() ? nullptr : AuxCodeTable::shared(aux_scheme_);
    if (codes && !codes->ready_for(aux_scheme_)) codes = nullptr;
    if (added == added_version_ && disabled == disabled_version_ && learned == learned_version_ && tones == tones_ &&
        codes == codes_) {
        return words_;
    }

    auto tables = std::make_shared<LatticeTables>(*words_->tables);
    auto words = std::make_shared<LatticeWords>(*words_);
    if (disabled != disabled_version_) {
        auto hidden = std::make_shared<std::set<std::string, std::less<>>>();
        for (const UserDictEntryInfo& entry : dictionary_->query_disabled_system_entries("", 0, SIZE_MAX)) {
            hidden->insert(entry.text);
        }
        tables->hidden = std::move(hidden);
    }
    if (tones != tones_) tables->mark_price = tone_prices(tones, tables->config);
    if (codes != codes_) set_code_letters(codes.get(), *tables);
    // Another list is another object. It may be long, so it is not made again for a deleted word: `hidden` has that one.
    if (std::shared_ptr<const ExtensionLexicon> lists = dictionary_->extension(); lists != words_->lists) {
        tables->words[kListedLayer] =
            lists ? indexed(*lists, *index_)
                  : WordIndex::of_user_words({}, *index_->words, nullptr, nullptr, tables->config);
        words->lists = std::move(lists);
    }
    if (added != added_version_) tables->words[kAddedLayer] = added_words();
    // The learned words after any change: which of them are hidden may be others now.
    auto sentences = std::make_shared<std::vector<bool>>();
    tables->words[kLearnedLayer] = learned_words(sentences.get());
    words->sentences = std::move(sentences);
    words->tables = std::move(tables);
    words_ = std::move(words);
    added_version_ = added;
    learned_version_ = learned;
    disabled_version_ = disabled;
    tones_ = tones;
    codes_ = std::move(codes);
    return words_;
}

void LatticeSource::set_code_letters(const AuxCodeTable* codes, LatticeTables& tables) const {
    tables.spellings = spellings_;
    tables.mark_price = {};
    AuxScheme scheme = AuxScheme::kComponents;
    if (codes == nullptr || !parse_aux_scheme(aux_scheme_, &scheme)) return;
    // The first letters of the codes, bit 0 = a: of each character, and of all characters of a syllable.
    const WordIndex& dictionary = *tables.words[kDictionaryLayer];
    std::unordered_map<std::string, std::uint32_t> of_character;
    std::vector<std::uint32_t> of_syllable(dictionary.syllables().size());
    for (std::size_t id = 0; id < of_syllable.size(); ++id) {
        const WordIndex::Node node = dictionary.next(WordIndex::kRoot, static_cast<lattice::SyllableId>(id));
        if (node == WordIndex::kRoot) continue;
        for (const lattice::IndexedWord& character : dictionary.words(node)) {
            const std::string text(dictionary.text(character));
            const auto [known, added] = of_character.emplace(text, 0);
            if (added) {
                std::size_t at = 0;
                for (const std::string_view code : codes->codes(utf8_code_point_at(text, &at), scheme)) {
                    if (code.front() >= 'a' && code.front() <= 'z') known->second |= 1u << (code.front() - 'a');
                }
            }
            of_syllable[id] |= known->second;
        }
    }
    auto spellings = std::make_shared<lattice::SpellingTable>(*spellings_);
    spellings->add_code_letters([&](lattice::SyllableId id) { return of_syllable[id]; }, tables.config.aux_letter, !letters_inside_);
    tables.spellings = std::move(spellings);
    tables.mark_price = [of_character = std::move(of_character)](std::string_view character, std::string_view, std::uint16_t mark) {
        const char letter = lattice::code_letter(mark);
        if (letter == 0) return 0.0;
        const auto known = of_character.find(std::string(character));
        const bool has_it = known != of_character.end() && (known->second >> (letter - 'a') & 1u) != 0;
        return has_it ? 0.0 : std::numeric_limits<double>::infinity();
    };
}

std::shared_ptr<const WordIndex> LatticeSource::added_words() const {
    const LatticeTables& tables = *words_->tables;
    std::vector<UserWord> words;
    dictionary_->visit_user_words(false, [&](std::string_view text, std::string_view reading) {
        for (std::string& syllables : syllables_of_user_word(text, reading)) {
            words.push_back({std::string(text), std::move(syllables), 0, tables.config.learn_twice});
        }
    });
    return WordIndex::of_user_words(std::move(words), *tables.words[kDictionaryLayer], tables.ngram.get(), tables.forms.get(),
                                    tables.config);
}

std::shared_ptr<const WordIndex> LatticeSource::learned_words(std::vector<bool>* sentences) const {
    const LatticeTables& tables = *words_->tables;
    struct Use {
        double weight = 0.0;
        bool sentence = true;
    };
    // The same word typed in several ways is one word, picked as often as all of them.
    std::map<std::pair<std::string, std::string>, Use> uses;
    if (learns_) {
        dictionary_->visit_learned([&](const std::string& text, const std::string& syllables, double weight, bool sentence) {
            if (weight <= 0.0) return;  // forgotten
            for (const std::string& read : syllables_of_user_word(text, syllables)) {
                Use& use = uses[{text, read}];
                use.weight += weight;
                use.sentence = use.sentence && sentence;
            }
        });
    }
    std::vector<UserWord> words;
    for (const auto& [word, use] : uses) {
        const auto& [text, syllables] = word;
        const bool deleted = dictionary_->is_system_entry_disabled(text) && !dictionary_->has_user_entry(text);
        if (deleted || dictionary_->is_withheld(text)) continue;
        words.push_back({text, syllables, 0, learning_bonus(tables.config, use.weight)});
        sentences->push_back(use.sentence);
    }
    return WordIndex::of_user_words(std::move(words), *tables.words[kDictionaryLayer], tables.ngram.get(), tables.forms.get(),
                                    tables.config);
}

}  // namespace cxxime
