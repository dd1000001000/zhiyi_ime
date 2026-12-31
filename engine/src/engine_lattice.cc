// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The candidate page from the candidate search (lattice/lattice.h), instead of the translators
// (engine.candidate_order "lattice"). One way for every key press:
//
//   the search reads the keys -> the models score its first readings (engine_lattice_models.cc) -> one order by the
//   total score -> few sentences, words, then the parts to pick one by one -> what the user pinned -> the plugins
//   -> what has a fixed place (emoji, phrases, dates, English, an own long word) -> a page
//
// After an aux code the same twice: the candidates that have the code, then the others (translate_lattice_aux). The
// later pages are what the page held back and the search's whole list (lattice_list, continue_lattice_pages).
#include <cxxime/engine.h>

#include <algorithm>
#include <chrono>
#include <functional>
#include <iterator>
#include <unordered_set>
#include <utility>

#include <cxxime/typo_suppressions.h>
#include <cxxime/yue_colloquial.h>

#include "candidate_placement.h"
#include "composition_aux.h"
#include "english_sentence_lane.h"
#include "later_pages.h"
#include "lattice/lattice.h"
#include "lattice/page_order.h"
#include "lattice_page.h"
#include "lattice_session.h"
#include "method_traits.h"
#include "pinyin_path_filter.h"
#include "slot_aux.h"

namespace cxxime {

using lattice::Reading;

namespace {

// Of the sentences that wait for the next page, those a plugin may put on this one. It is asked about at most
// kPluginMaxSentences: the rest is room for the sentences it writes.
constexpr std::size_t kWaitingForPlugins = 8;
// Syllables of a sentence whose later pages lead with a part to pick (advanced.later_page_segments), as in the classic
// order. Not engine.long_input_syllables: that says how many sentences stand on the first page, and may be 0.
constexpr std::size_t kLongPinyin = 4;

void drop_corrected(std::vector<Reading>& readings) {
    readings.erase(std::remove_if(readings.begin(), readings.end(),
                                  [](const Reading& reading) { return !reading.corrected_keys.empty(); }),
                   readings.end());
}

// Whether the keys are Chinese as typed, by initials too (合理了哦 for "hello").
bool any_as_typed(const std::vector<Reading>& readings, std::size_t input_size) {
    return std::any_of(readings.begin(), readings.end(), [&](const Reading& reading) {
        return reading.consumed == input_size && reading.corrected_keys.empty();
    });
}

// The same where the keys of nearly any English word are syllables and initials in some order (shuangpin): as a word, or
// with no key alone before the last syllable. 佛人娃儿的 for "forward" is none.
bool any_likely(const std::vector<Reading>& readings, std::size_t input_size) {
    return std::any_of(readings.begin(), readings.end(), [&](const Reading& reading) {
        bool alone = false;
        for (std::size_t i = 0; i + 1 < reading.syllables.size(); ++i) {
            alone |= reading.syllables[i].end - (i > 0 ? reading.syllables[i - 1].end : 0) == 1;
        }
        return reading.consumed == input_size && reading.corrected_keys.empty() && reading.code_letters().empty() &&
               (!is_sentence(reading) || !alone);
    });
}

// No letter of an aux code typed after a syllable.
bool is_plain(const Reading& reading) { return reading.code_letters().empty(); }

bool reads_whole(const std::vector<Reading>& readings, const std::string& input) {
    return !readings.empty() && readings.front().consumed == input.size();
}

const Reading* first_of(const std::vector<Reading>& readings) { return readings.empty() ? nullptr : &readings.front(); }

// The best word to begin `whole` with: one that ends where a syllable of it ends (去 of 去学校, not 去学习). Null: none.
const Reading* best_beginning(const Reading& whole, const std::vector<Reading>& parts) {
    const auto found = std::find_if(parts.begin(), parts.end(), [&](const Reading& part) {
        return std::any_of(whole.syllables.begin(), whole.syllables.end(),
                           [&](const lattice::ReadSyllable& syllable) { return syllable.end == part.consumed; });
    });
    return found == parts.end() ? nullptr : &*found;
}

// One order the user made by hand: the letters it is kept under, and the syllables its words must have here, if only some
// readings of those letters are meant ("xian" is 先 and 西安).
struct PinnedOrder {
    std::string letters, syllables;
};

// The orders for the keys. They are kept under pinyin letters: the keys as typed, or for shuangpin the pinyin of every
// way the keys are whole syllables.
std::vector<PinnedOrder> pinned_orders(const LatticeWords& words, const std::string& input, const std::vector<Reading>& readings) {
    if (words.pinyin_keys) return {{without_separators(input), {}}};
    std::vector<PinnedOrder> orders;
    for (const Reading& reading : readings) {
        if (reading.consumed != input.size() || reading.longer || !reading.corrected_keys.empty() ||
            !std::all_of(reading.syllables.begin(), reading.syllables.end(),
                         [](const lattice::ReadSyllable& syllable) { return lattice::is_in_full(syllable.read_as); })) {
            continue;
        }
        PinnedOrder order;
        for (const lattice::ReadSyllable& syllable : reading.syllables) {
            order.letters += syllable.syllable;
            order.syllables += (order.syllables.empty() ? "" : ":") + syllable.syllable;
        }
        const auto same = [&](const PinnedOrder& other) { return other.syllables == order.syllables; };
        if (std::none_of(orders.begin(), orders.end(), same)) orders.push_back(std::move(order));
    }
    return orders;
}

bool any_pinned(const Dict& dict, const std::vector<PinnedOrder>& orders) {
    return std::any_of(orders.begin(), orders.end(), [&](const PinnedOrder& order) {
        const auto entries = dict.manual_candidate_order(order.letters);
        return std::any_of(entries.begin(), entries.end(), [&](const ManualCandidateOrderEntry& entry) {
            return (order.syllables.empty() || entry.syllables == order.syllables) &&
                   dict.can_resolve_manual_candidate(entry, CandidateSource::kPinyin);
        });
    });
}

// The words the user put in an order by hand, before the others. `coded`: read with letters of aux codes, which a word
// that is not listed does not have.
void put_order_first(const Dict& dict, const PinnedOrder& order, const std::string& input, bool coded,
                     std::vector<CandidateEntry>& entries) {
    if (dict.manual_candidate_order(order.letters).empty()) return;
    const auto is_whole = [&](const CandidateEntry& entry) {
        return std::get<TextSelectionAction>(entry.selection).consumed_input_bytes == input.size();
    };
    std::vector<Candidate> candidates;
    for (const CandidateEntry& entry : entries) {
        if (is_whole(entry)) candidates.push_back(entry.candidate);
    }
    dict.apply_manual_candidate_order(order.letters, CandidateSource::kPinyin, candidates, static_cast<int>(entries.size() + 1000));
    std::vector<CandidateEntry> pinned;
    for (Candidate& candidate : candidates) {
        if (!candidate.pinned) break;
        if (!order.syllables.empty() && candidate.syllables != order.syllables) continue;
        const auto listed = std::find_if(entries.begin(), entries.end(), [&](const CandidateEntry& entry) {
            return entry.candidate.text == candidate.text && is_whole(entry);
        });
        if (listed == entries.end()) {
            if (coded) continue;
            pinned.push_back(make_text_candidate_entry(std::move(candidate), input.size()));
            continue;
        }
        pinned.push_back(std::move(*listed));
        pinned.back().candidate.pinned = true;
        entries.erase(listed);
    }
    entries.insert(entries.begin(), std::make_move_iterator(pinned.begin()), std::make_move_iterator(pinned.end()));
}

void put_pinned_first(const Dict& dict, const std::vector<PinnedOrder>& orders, const std::string& input, bool coded,
                      std::vector<CandidateEntry>& entries) {
    for (auto order = orders.rbegin(); order != orders.rend(); ++order) put_order_first(dict, *order, input, coded, entries);
}

// A page of the entries. What it has no room for opens the next one, when `held_back` says so: the others come there in
// their places of the whole list. The emoji among them are laid out anew there.
template <typename HeldBack>
void cut_to_page(std::size_t page_size, const HeldBack& held_back, TranslationResult& result) {
    const std::size_t shown = (std::min)(result.entries.size(), page_size);
    const std::size_t known = (std::max)(result.entries.size(), static_cast<std::size_t>(result.extent.known_count));
    std::vector<CandidateEntry> later;
    for (std::size_t i = shown; i < result.entries.size(); ++i) {
        CandidateEntry& entry = result.entries[i];
        if (!is_follower(entry) && held_back(entry)) later.push_back(std::move(entry));
    }
    result.entries.resize(shown);
    result.set_aside.insert(result.set_aside.begin(), std::make_move_iterator(later.begin()),
                            std::make_move_iterator(later.end()));
    result.extent = make_candidate_extent(static_cast<int>(known), static_cast<int>(shown), false);
}

bool any_entry(const CandidateEntry&) { return true; }

std::string without_last_character(std::string text) {
    while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0) == 0x80) text.pop_back();
    if (!text.empty()) text.pop_back();
    return text;
}

// Jyutping's 粵語口語優先: each colloquial word of a reading adds `boost` to its score.
void prefer_colloquial(std::vector<Reading>& readings, double boost) {
    const std::shared_ptr<const YueColloquial> table = YueColloquial::shared();
    if (!table) return;
    for (Reading& reading : readings) {
        const auto listed = std::count_if(reading.words.begin(), reading.words.end(),
                                          [&](const lattice::ReadWord& word) { return table->contains(word.text); });
        reading.bonus += boost * static_cast<double>(listed);
        reading.score += boost * static_cast<double>(listed);
    }
    std::stable_sort(readings.begin(), readings.end(),
                     [](const Reading& a, const Reading& b) { return a.place() > b.place(); });
}

// Codes typed inside the input, for the search.
std::vector<lattice::TypedCode> typed_codes(const SlotAuxConstraint& slots) {
    std::vector<lattice::TypedCode> codes;
    for (const SlotAux& mark : slots.marks) codes.push_back({mark.at, mark.code});
    return codes;
}

// Reads the input with the codes typed inside it; of the characters that should stay as they are, those that can.
LatticeFound read_with_codes(lattice::Lattice& search, const std::string& context, const std::string& input,
                             const SlotAuxConstraint& slots) {
    LatticeFound found;
    const auto read = [&](const SlotAuxConstraint& codes, std::size_t size) {
        const auto has_code = [codes](std::string_view character, const std::string& code) {
            return has_codes(codes, std::string(character), {code});
        };
        search.update(context, std::string_view(input).substr(0, size), nullptr, typed_codes(codes.within(size)), has_code);
        found.whole = search.sentences();
        return codes.marks.empty() || (!found.whole.empty() && found.whole.front().consumed >= codes.within(size).marks.back().at);
    };
    // The characters that stay as they are go when nothing can be read with them; of the corrected ones each stays that
    // can stand with those before it.
    SlotAuxConstraint used = slots;
    bool readable = read(used, input.size());
    if (!readable) readable = read(used = slots.without_kept(), input.size());
    if (!readable) {
        const SlotAuxConstraint corrected = used;
        used = corrected.codes_only();
        for (const SlotAux& mark : corrected.marks) {
            if (!mark.is_character()) continue;
            SlotAuxConstraint with = used;
            with.add(mark);
            if (read(with, input.size())) used = std::move(with);
        }
        readable = read(used, input.size());
    }
    if (!readable) {
        // The keys up to the first code that no character has: the parts before its syllable.
        found.code_error = true;
        SlotAuxConstraint before{used.table, used.scheme, {}};
        for (const SlotAux& mark : used.marks) {
            SlotAuxConstraint with = before;
            with.add(mark);
            if (!read(with, mark.at)) {
                read(before, mark.at);
                break;
            }
            before = std::move(with);
        }
        found.whole.clear();
    } else if (const SlotAuxConstraint for_parts = used.without_kept(); for_parts.marks.size() < used.marks.size()) {
        // What stays is for the whole sentence: a part may change it.
        std::vector<Reading> whole = std::move(found.whole);
        read(for_parts, input.size());
        found.whole = std::move(whole);
    }
    found.parts = search.first_words();
    found.slots = std::move(used);
    return found;
}

}  // namespace

bool Engine::reads_by_lattice(CompositionScheme scheme) const {
    // The source reads the keys as the runtime's settings say; the box in Settings that looks words up takes full pinyin
    // with any.
    return runtime_ && runtime_->lattice_source() && method_traits_for(scheme).lattice &&
           &runtime_->lattice_source()->spellings() == active_pinyin_resources();
}

bool Engine::reads_by_lattice(const CompositionState& state) const {
    return reads_by_lattice(state.active().scheme) &&
           (!runtime_->lattice_source()->reads_zhuyin() || !zhuyin_typed_keys(state).empty());
}

lattice::Lattice& Engine::lattice_search() {
    std::shared_ptr<const LatticeWords> words = runtime_->lattice_source()->words();
    if (!lattice_) {
        lattice_ = std::make_shared<LatticeSession>(LatticeSession{words, lattice::Lattice(words->tables)});
    } else if (lattice_->words != words) {
        lattice_->search.set_tables(words->tables);
        lattice_->words = std::move(words);
    }
    return lattice_->search;
}

LatticeFound Engine::read_lattice(const std::string& context, const CompositionState& state, const SlotAuxConstraint& slots) {
    const std::string& input = state.active().input;
    lattice::Lattice& search = lattice_search();
    LatticeFound found;
    if (runtime_->lattice_source()->reads_zhuyin()) {
        found.zhuyin_keys = zhuyin_typed_keys(state);
        std::string keys;
        for (const std::string& syllable : found.zhuyin_keys) keys += syllable;
        search.update(context, keys);
        found.whole = search.sentences();
        found.parts = search.first_words();
        // One syllable with its tone: first the characters that take it.
        const std::vector<std::uint8_t> tones =
            zhuyin_span_tones_ ? *zhuyin_span_tones_ : zhuyin_active_tones(context_.zhuyin, state);
        if (tones.size() == 1 && tones[0] != kSpaceTone) {
            std::stable_partition(found.whole.begin(), found.whole.end(),
                                  [](const Reading& reading) { return reading.is_word_in_full(); });
        }
        place_in_pinyin(found.whole, found.zhuyin_keys, input);
        place_in_pinyin(found.parts, found.zhuyin_keys, input);
    } else if (slots.on()) {
        found = read_with_codes(search, context, input, slots);
    } else {
        search.update(context, input);
        found.whole = search.sentences();
        found.parts = search.first_words();
        // Keys at the end that spell nothing: the letter before them is no last one, which alone may be of an aux code.
        const auto coded = std::stable_partition(found.whole.begin(), found.whole.end(), is_plain);
        if (!reads_whole(found.whole, input) && coded != found.whole.begin()) found.whole.erase(coded, found.whole.end());
        std::stable_sort(found.whole.begin(), found.whole.end(), [](const Reading& a, const Reading& b) { return a.place() > b.place(); });
        if (runtime_->learning_dict().typo_suppressions().contains(input)) {  // the user took a correction back before
            drop_corrected(found.whole);
            drop_corrected(found.parts);
        }
    }
    if (jyutping_ && runtime_->config().input_methods.jyutping.colloquial_first) {
        prefer_colloquial(found.whole, runtime_->config().jyutping_colloquial_boost);
        prefer_colloquial(found.parts, runtime_->config().jyutping_colloquial_boost);
    }
    set_rare_apart(found, *lattice_->words);
    return found;
}

TranslationResult Engine::read_letters_by_lattice(const std::string& letters, const SlotAuxConstraint& slots) {
    TranslationResult result;
    const Dict& dict = runtime_->pinyin_dict();
    if (!dict.is_open()) return result;
    CompositionState state;
    if (!state.set_active_input(letters, letters.size())) return result;
    LatticeFound found = read_lattice({}, state, slots);
    drop_corrected(found.whole);  // nothing marks one here: the letters stay as typed
    const auto coded = std::stable_partition(found.whole.begin(), found.whole.end(), is_plain);
    if (coded != found.whole.begin()) found.whole.erase(coded, found.whole.end());
    if (found.code_error) result.set_aux_error();
    if (!reads_whole(found.whole, letters)) return result;
    LatticeListing listing(first_of(found.whole), *lattice_->words, dict, letters);
    listing.add(found.whole);
    result.entries = std::move(listing.entries);
    return result;
}

bool Engine::code_letters_lead(const std::string& input, const Reading& plain, const Reading& coded) const {
    const bool better = coded.place() > plain.place();
    if (!runtime_->config().advanced.aux_direct_first) return better && !plain.corrected_keys.empty();
    const TypoSuppressions& picked = runtime_->learning_dict().typo_suppressions();
    if (picked.contains(input, TypoSuppressions::Kind::kAuxFirst)) return true;
    if (picked.contains(input, TypoSuppressions::Kind::kUsualFirst)) return false;
    return better && !any_pinned(runtime_->pinyin_dict(), pinned_orders(*lattice_->words, input, {plain}));
}

TranslationResult Engine::translate_lattice(const CompositionState& state, int page_offset, int paging) {
    const Config& config = runtime_->config();
    const std::string& input = state.active().input;
    const Dict& dict = runtime_->pinyin_dict();
    if (!dict.is_open()) {
        TranslationResult unavailable;
        unavailable.status = TranslationStatus::kFailed;
        return unavailable;
    }
    const std::size_t page_size = static_cast<std::size_t>(config.page_size);
    const bool partial = translation_policy_.allow_partial_selection;
    const SlotAuxConstraint slots = make_slot_aux(config, state);
    const bool coded = slots.on();
    const auto start = std::chrono::steady_clock::now();
    const LatticeFound found = read_lattice(laya_context(state), state, slots);
    if (trace_enabled_) {
        trace_.composition_us += std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
        trace_.composed_candidate_count += static_cast<uint32_t>(std::count_if(found.whole.begin(), found.whole.end(), is_sentence));
    }
    const AuxConstraint aux = make_aux_constraint(config, state, direct_aux_pass_);
    if (aux.on() && !found.code_error) return translate_lattice_aux(state, aux, found, page_offset, paging);
    if (paging > 0 || page_offset > 0 || found.code_error) {
        TranslationResult list;
        list.entries = lattice_later_list(found, input);
        if (found.code_error) list.set_aux_error();
        return lattice_slice(std::move(list), page_offset, paging);
    }
    forget_page_work(state);

    std::vector<Reading> readings = found.whole;
    std::vector<Reading> parts = partial ? found.parts : std::vector<Reading>();
    const bool whole = reads_whole(readings, input);  // else keys at the end that spell nothing
    if (!whole && !partial) readings.clear();
    // Shuangpin's direct aux codes: the keys read with letters of codes among them, and without. The page is of one of
    // them, which the models are asked about; the best of the other stands right behind its first.
    std::vector<Reading> other_way;
    const auto coded_ones = std::stable_partition(readings.begin(), readings.end(), is_plain);
    if (coded_ones != readings.begin() && coded_ones != readings.end()) {
        other_way.assign(std::make_move_iterator(coded_ones), std::make_move_iterator(readings.end()));
        readings.erase(coded_ones, readings.end());
        if (code_letters_lead(input, readings.front(), other_way.front())) readings.swap(other_way);
    }
    const bool letters_lead = !readings.empty() && !readings.front().code_letters().empty();
    const std::vector<PinnedOrder> pinned = pinned_orders(*lattice_->words, input, readings);
    const std::string found_first = whole ? readings.front().text : std::string();

    const MethodTraits& method = method_traits_for(state.active().scheme);
    const std::size_t initials = method.initials_kept ? static_cast<std::size_t>(config.lattice.initials_on_page) : 0;
    if (initials > 0) {
        std::vector<Reading> found_order = std::move(readings);
        readings.clear();
        for (const std::size_t i : lattice::keep_initials(found_order, lattice::in_order(found_order),
                                                          static_cast<std::size_t>(config.lattice.model_list), initials)) {
            readings.push_back(std::move(found_order[i]));
        }
    }
    // One order by the total score.
    const bool piece = literal_letters_part_ || zhuyin_span_text_;  // of the input, read on its own: not the page
    SecondScores second_scores;
    std::size_t scored = 0;
    const bool judged = whole && rank_readings(state, !piece, readings, &scored, &second_scores);
    if (!judged) scored = 0;
    // What the next page finds in its place of the whole list. The others open that page: the readings the models put in
    // this order, what a plugin ordered or wrote, and the sentences a long input shows few of.
    std::unordered_set<std::string> in_place;
    for (std::size_t i = scored; i < readings.size(); ++i) in_place.insert(readings[i].text);
    for (const Reading& part : parts) in_place.insert(part.text);
    for (const Reading& reading : other_way) in_place.insert(reading.text);

    // The keys are an English word as they are: no correction of them stands under it.
    std::vector<Reading> corrected;
    std::vector<SlotRequest> requests;
    const auto chinese = method.english_words == EnglishWords::kWhereKeysReadNoPinyin ? any_likely : any_as_typed;
    if (!coded) {
        const bool own = any_pinned(dict, pinned_orders(*lattice_->words, input, found.whole));
        requests = fixed_requests(input, method, own || chinese(found.whole, input.size()));
    }
    const auto is_english = [](const SlotRequest& request) { return request.priority == PlacementPriority::kEnglish; };
    if (std::any_of(requests.begin(), requests.end(), is_english)) {
        std::copy_if(readings.begin(), readings.end(), std::back_inserter(corrected),
                     [](const Reading& reading) { return !reading.corrected_keys.empty(); });
        drop_corrected(readings);
        drop_corrected(parts);
        drop_corrected(other_way);
    }

    // Few sentences, the words, then the parts to pick one by one.
    TranslationResult result;
    // After a code the other sentences are what the user looks through: other characters that have it.
    const bool few = !readings.empty() && shows_few_sentences(readings.front(), config);
    std::optional<Reading> finished;
    if (few && whole && partial && config.unfinished_prefix_sentence && finished_part(readings.front())) {
        const auto sentence = std::find_if(readings.begin(), readings.end(), is_sentence);
        if (sentence != readings.end()) finished = finished_part(*sentence);
    }
    if (finished) {  // not as another sentence too, with the letters typed after it taken for a slip
        readings.erase(std::remove_if(readings.begin(), readings.end(),
                                      [&](const Reading& reading) { return reading.text == finished->text; }),
                       readings.end());
    }
    const std::vector<Reading> waiting = take_extra_sentences(readings, few && !coded, config);
    result.segment_pages = whole && partial && !coded && !readings.empty() && is_sentence(readings.front()) &&
                           readings.front().syllables.size() >= kLongPinyin;
    if (few && result.segment_pages) {
        for (const Reading& sentence : waiting) in_place.erase(sentence.text);  // the next page goes on with them
    }
    LatticeListing listing(first_of(readings.empty() ? corrected : readings), *lattice_->words, dict, input);
    std::vector<std::size_t> order =
        lattice::page_order(readings, page_size, static_cast<std::size_t>(config.lattice.page_by_score));
    if (initials > 0) order = lattice::keep_initials(readings, std::move(order), page_size, initials);
    const auto last_sentence =
        std::find_if(order.rbegin(), order.rend(), [&](std::size_t i) { return is_sentence(readings[i]); });
    const Reading* last_place = nullptr;  // the part that gets it (lattice.part_syllables)
    if (!few && !readings.empty() && config.lattice.part_syllables > 0 &&
        !readings.front().has(lattice::ReadAs::kInitial) &&
        readings.front().syllables.size() >= static_cast<std::size_t>(config.lattice.part_syllables)) {
        last_place = best_beginning(readings.front(), parts);
    }
    for (const std::size_t i : order) {
        if (last_place && listing.entries.size() + 1 == page_size) listing.add(*last_place);
        listing.add(readings[i]);
        if (finished && i == *last_sentence) listing.add(*finished);
    }
    listing.add(parts);
    for (std::size_t i = 0; i < waiting.size() && i < kWaitingForPlugins; ++i) listing.add(waiting[i]);
    result.entries = std::move(listing.entries);

    // Whose choice is first: the user's by hand, the models', a plugin's.
    put_pinned_first(dict, pinned, input, letters_lead, result.entries);
    TranslationRequest request;
    request.scheme = state.active().scheme;
    request.input = input;
    request.slots = found.slots;
    request.tones = zhuyin_span_tones_ ? *zhuyin_span_tones_ : zhuyin_active_tones(context_.zhuyin, state);
    if (whole) recommend_first(state, found_first, judged, second_scores, request, result);
    if (!other_way.empty() && !result.entries.empty()) {
        const std::size_t most = letters_lead ? 1 : static_cast<std::size_t>(config.advanced.aux_direct_slots);
        LatticeListing behind_first(first_of(readings), *lattice_->words, dict, input);
        behind_first.add(other_way);
        put_pinned_first(dict, pinned_orders(*lattice_->words, input, other_way), input, !letters_lead, behind_first.entries);
        behind_first.entries.resize((std::min)(behind_first.entries.size(), most));
        for (const CandidateEntry& entry : behind_first.entries) in_place.erase(entry.candidate.text);
        // Behind the first, and behind all that the user put first.
        const auto is_pinned = [](const CandidateEntry& entry) { return entry.candidate.pinned; };
        const auto place = std::find_if_not(result.entries.begin() + 1, result.entries.end(), is_pinned);
        result.entries.insert(place, std::make_move_iterator(behind_first.entries.begin()),
                              std::make_move_iterator(behind_first.entries.end()));
    }
    for (const PluginPageMemory* plugin : {&rank_plugin_, &compose_plugin_}) {
        for (const std::string& text : plugin->shown) in_place.erase(text);
    }
    drop_entries_breaking_marks(found.slots, input.size(), result);
    listing.go_on_behind(std::move(result.entries));
    listing.add(waiting);
    listing.add(corrected);
    if (listing.entries.size() < page_size) {
        for (CandidateEntry& entry : lattice_later_list(found, input)) {
            if (listing.entries.size() < page_size) listing.add(std::move(entry));
        }
    }
    result.entries = std::move(listing.entries);

    // What has a fixed place, on a page.
    cut_to_page(page_size, [&](const CandidateEntry& entry) {
        return in_place.count(entry.candidate.text) == 0;
    }, result);
    if (result.segment_pages && config.advanced.later_page_segments) {
        if (const std::optional<Reading> part = without_last_word(readings.front())) {
            result.set_aside.push_back(lattice_entry(*part, first_of(readings), *lattice_->words, dict, input));
        }
    }
    const auto picked_slot = [&](const CandidateEntry& word) {
        return picked_english_slot(input, word, result.entries, result.set_aside);
    };
    if (!piece && !coded) {
        for (SlotRequest& word : requests) {
            if (is_english(word)) word.learned_slot = picked_slot(word.entry);
        }
        if (std::optional<SlotRequest> own = own_word_request(request, result)) requests.push_back(std::move(*own));
    }
    if (!coded) {
        if (method.emoji_followers) add_followers(0, result, piece ? nullptr : &state, 0, &requests);
        std::optional<EnglishLaneCorrection> correction;  // 中英混输 knows only the keys as typed
        if (!readings.empty() && !readings.front().corrected_keys.empty() && readings.front().consumed == input.size()) {
            correction = EnglishLaneCorrection{keys_meant(readings.front(), input, *lattice_->words->tables), readings.front().price};
        }
        std::optional<EnglishLaneEntries> lane = english_lane_for_page(input, config, active_pinyin_resources(), dict,
                                                                       partial, result, requests, correction);
        const bool nothing = requests.empty() && method.typed_text && typed_text_due(state, input, result);
        if (nothing) result.entries.push_back(typed_text_entry(input));
        if (lane) {
            if (!piece) take_picked_word(*lane, picked_slot);
            place_with_english_lane(std::move(requests), std::move(*lane), 0, result);
        } else {
            place_slot_requests(std::move(requests), result.entries, 0);
        }
        cut_to_page(page_size, any_entry, result);
    }
    result.page_size = config.page_size;
    result.highlighted = result.entries.empty() ? -1 : 0;
    return result;
}

TranslationResult Engine::translate_lattice_aux(const CompositionState& state, const AuxConstraint& aux,
                                                const LatticeFound& typed, int page_offset, int paging) {
    const Config& config = runtime_->config();
    const std::string& input = state.active().input;
    const Dict& dict = runtime_->pinyin_dict();
    const std::size_t page_size = static_cast<std::size_t>(config.page_size);
    const bool page = paging == 0 && page_offset == 0;
    const SlotAuxConstraint slots = make_slot_aux(config, state);
    if (page && !direct_aux_pass_) forget_page_work(state);

    // The code is of the last character: the search looks for those that have it, the rare ones too. For a code of any
    // character the list is looked through.
    SlotAuxConstraint with_code = slots;
    if (aux.mode == AuxMatchMode::kLast && !aux.aux.empty()) {
        with_code.table = aux.table;
        with_code.scheme = aux.scheme;
        with_code.add({letters_end(input, input.size()), aux.aux});
    }
    // Candidates for all the keys only, those that go on after them too: the code is of one of these.
    const auto drop_parts = [&](std::vector<Reading>& readings) {
        readings.erase(std::remove_if(readings.begin(), readings.end(),
                                      [&](const Reading& r) { return r.consumed != input.size(); }),
                       readings.end());
    };
    struct List {
        LatticeFound found;
        std::vector<CandidateEntry> rest;
    };
    const auto list_of = [&](LatticeFound found) {  // read last
        List list;
        list.found = std::move(found);
        list.found.parts.clear();
        drop_parts(list.found.whole);
        drop_parts(list.found.rare);
        std::vector<Reading> words;
        if (!list.found.code_error) words = lattice_->search.all_first_words();
        drop_parts(words);
        list.rest = lattice_list(list.found, std::move(words), *lattice_->words, dict, input);
        return list;
    };
    // More sentences than a page shows: the code is for the last character, so those that begin as one that is shown stand
    // at the end of their list. The others go to `behind`: a mistyped code finds many.
    const auto entries_of = [&](std::vector<Reading> readings, std::vector<CandidateEntry> rest, std::vector<Reading>* behind) {
        std::vector<Reading> waiting = take_extra_sentences(readings, /*few=*/false, config);
        std::unordered_set<std::string> later, beginnings;
        for (const Reading& sentence : waiting) later.insert(sentence.text);
        for (const Reading& reading : readings) beginnings.insert(without_last_character(reading.text));
        const auto others_begin = std::stable_partition(waiting.begin(), waiting.end(), [&](const Reading& sentence) {
            return beginnings.count(without_last_character(sentence.text)) > 0;
        });
        behind->insert(behind->end(), others_begin, waiting.end());
        waiting.erase(others_begin, waiting.end());
        LatticeListing listing(first_of(readings), *lattice_->words, dict, input);
        listing.add(readings);
        for (CandidateEntry& entry : rest) {
            if (later.count(entry.candidate.text) == 0) listing.add(std::move(entry));
        }
        listing.add(waiting);
        return std::move(listing.entries);
    };
    const auto has_code = [&](const Reading& reading) { return aux_matches(aux, reading.text); };
    const auto entry_has_code = [&](const CandidateEntry& entry) { return aux_matches(aux, entry.candidate.text); };
    const auto by_place = [](const Reading& a, const Reading& b) { return a.place() > b.place(); };

    // Read without the code. A search with the code reads no wrong key, and no word whose last character comes after the
    // keys: such ones that have it are found only here and join those below.
    List others;
    if (!aux.aux.empty()) others = list_of(typed);

    // The candidates that have the code: the models choose among them.
    TranslationRequest request;
    request.scheme = state.active().scheme;
    request.input = input;
    request.aux = aux;
    request.slots = typed.slots;
    TranslationResult block;
    List list = list_of(read_lattice(laya_context(state), state, with_code));
    std::vector<Reading>& readings = list.found.whole;
    readings.erase(std::remove_if(readings.begin(), readings.end(), std::not_fn(has_code)), readings.end());
    std::unordered_set<std::string> texts;
    for (const Reading& reading : readings) texts.insert(reading.text);
    std::vector<Reading>& without = others.found.whole;
    const auto coded = std::stable_partition(without.begin(), without.end(), std::not_fn(has_code));
    std::copy_if(coded, without.end(), std::back_inserter(readings), [&](const Reading& reading) {
        return !reading.corrected_keys.empty() && texts.count(reading.text) == 0;
    });
    without.erase(coded, without.end());
    std::stable_sort(readings.begin(), readings.end(), by_place);
    // Only words longer than the keys have the code: then it is a wrong one, as for the search with it. Not where the
    // letter is typed directly after the syllables: it may be of the next character (m of 想 in "wom").
    const bool any_whole = !readings.empty() || !list.rest.empty() || direct_aux_pass_;
    const auto coded_rest = any_whole ? std::stable_partition(others.rest.begin(), others.rest.end(), std::not_fn(entry_has_code))
                                      : others.rest.end();
    if (coded_rest != others.rest.end()) {  // then the rare ones wait: they are last in the list below
        readings.erase(std::remove_if(readings.begin(), readings.end(),
                                      [&](const Reading& reading) { return is_rare(reading, *lattice_->words); }),
                       readings.end());
    }
    list.rest.insert(list.rest.begin(), std::make_move_iterator(coded_rest), std::make_move_iterator(others.rest.end()));
    others.rest.erase(coded_rest, others.rest.end());
    const std::string found_first = readings.empty() ? std::string() : readings.front().text;
    const std::vector<PinnedOrder> pinned = pinned_orders(*lattice_->words, input, readings);
    SecondScores second_scores;
    std::size_t scored = 0;
    const bool judged = page && !readings.empty() && rank_readings(state, !direct_aux_pass_, readings, &scored, &second_scores);
    std::vector<Reading> behind_all;
    block.entries = entries_of(std::move(readings), std::move(list.rest), &behind_all);
    if (page && !block.entries.empty()) {
        put_pinned_first(dict, pinned, input, /*coded=*/false, block.entries);
        // The plugins choose among the first ones, with room for the sentences they write.
        std::vector<CandidateEntry> behind;
        if (const std::size_t first = (std::max)(page_size, kWaitingForPlugins); block.entries.size() > first) {
            const auto split = block.entries.begin() + static_cast<std::ptrdiff_t>(first);
            behind.assign(std::make_move_iterator(split), std::make_move_iterator(block.entries.end()));
            block.entries.erase(split, block.entries.end());
        }
        recommend_first(state, found_first, judged, second_scores, request, block);
        LatticeListing listing(nullptr, *lattice_->words, dict, input);
        listing.go_on_behind(std::move(block.entries));
        for (CandidateEntry& entry : behind) listing.add(std::move(entry));
        block.entries = std::move(listing.entries);
    }
    block.entries.erase(std::remove_if(block.entries.begin(), block.entries.end(), std::not_fn(entry_has_code)),
                        block.entries.end());
    drop_entries_breaking_marks(typed.slots, input.size(), block);

    // Then those without it.
    LatticeListing tail(nullptr, *lattice_->words, dict, input);
    tail.go_on_behind(entries_of(std::move(without), std::move(others.rest), &behind_all));
    tail.add(behind_all);
    const bool own = any_pinned(dict, pinned_orders(*lattice_->words, input, typed.whole));
    TranslationResult result = join_aux_lists(input, aux, slots.on(), page, own || any_as_typed(typed.whole, input.size()), std::move(block),
                                              std::move(tail.entries));
    if (result.aux_block_size == 0 && !(result.entries.empty() && aux.aux.empty())) result.set_aux_error();
    lead_with_gathered_phrases(state, page ? config.page_size : 0, result);
    if (!page) return lattice_slice(std::move(result), page_offset, paging);
    result.page_size = config.page_size;
    if (!result.aux_error) result.highlighted = result.entries.empty() ? -1 : 0;
    return result;
}

std::vector<SlotRequest> Engine::fixed_requests(const std::string& input, const MethodTraits& method, bool chinese) {
    std::vector<SlotRequest> requests = phrase_requests(input, method.builtin_dates);
    SlotRequest english;
    english.priority = PlacementPriority::kEnglish;
    if (method.english_words != EnglishWords::kNever &&
        english_candidate(input, chinese, &english.entry, &english.slot)) {
        requests.push_back(std::move(english));
    }
    return requests;
}

TranslationResult Engine::join_aux_lists(const std::string& input, const AuxConstraint& aux, bool coded, bool page,
                                         bool chinese, TranslationResult block, std::vector<CandidateEntry> tail) {
    TranslationResult result = std::move(block);
    result.aux_block_size = static_cast<int>(result.entries.size());
    result.entries.insert(result.entries.end(), std::make_move_iterator(tail.begin()), std::make_move_iterator(tail.end()));
    std::string lane_text;  // the first sentence of 中英混输
    if (!coded) {
        // The emoji of the words with the code stay behind them all: a code is of no emoji.
        const MethodTraits& method = pinyin_method();
        if (page && method.emoji_followers) add_followers(0, result, nullptr, aux.aux.empty() ? 0 : result.aux_block_size);
        if (aux.aux.empty()) result.aux_block_size = static_cast<int>(result.entries.size());

        std::vector<SlotRequest> requests = fixed_requests(input, method, chinese);
        std::optional<EnglishLaneEntries> lane;
        if (page) {
            lane = english_lane_for_page(input, runtime_->config(), active_pinyin_resources(), runtime_->pinyin_dict(),
                                         translation_policy_.allow_partial_selection, result, requests);
        }
        if (lane && lane->first) {
            lane_text = lane->first->candidate.text;
            requests.push_back(english_lane_request(*lane));
        }
        if (lane) result.set_aside = std::move(lane->later);

        // Each takes its place in the list its text belongs to.
        const auto split = result.entries.begin() + result.aux_block_size;
        std::vector<CandidateEntry> with_code(std::make_move_iterator(result.entries.begin()), std::make_move_iterator(split));
        std::vector<CandidateEntry> others(std::make_move_iterator(split), std::make_move_iterator(result.entries.end()));
        std::vector<SlotRequest> of_code, of_others;
        for (SlotRequest& request : requests) {
            (aux_matches(aux, request.entry.candidate.text) ? of_code : of_others).push_back(std::move(request));
        }
        place_slot_requests(std::move(of_code), with_code, 0);
        place_slot_requests(std::move(of_others), others, 0);
        keep_followers_with_their_word(with_code, lane_text);
        keep_followers_with_their_word(others, lane_text);
        result.entries = std::move(with_code);
        result.aux_block_size = static_cast<int>(result.entries.size());
        result.entries.insert(result.entries.end(), std::make_move_iterator(others.begin()), std::make_move_iterator(others.end()));
    }
    if (page) {
        cut_to_page(static_cast<std::size_t>(runtime_->config().page_size),
                    [&](const CandidateEntry& entry) { return entry.candidate.text == lane_text; }, result);
        result.aux_block_size = (std::min)(result.aux_block_size, static_cast<int>(result.entries.size()));
    }
    return result;
}

void Engine::forget_page_work(const CompositionState& state) {
    const CompositionScheme scheme = state.active().scheme;
    if (!stage_active(ModelScenario::kRank, /*plugin=*/true, scheme)) rank_plugin_.forget_shown();
    if (!stage_active(ModelScenario::kCompose, /*plugin=*/true, scheme)) compose_plugin_.forget_shown();
    rank_plugin_.forget_work();
    compose_plugin_.forget_work();
    if (!zhuyin_span_text_) choice_page_.forget_work();
}

std::vector<CandidateEntry> Engine::lattice_later_list(const LatticeFound& found, const std::string& input) const {
    LatticeFound kept = found;
    std::vector<Reading> first_words;
    if (!found.code_error) first_words = lattice_->search.all_first_words();
    if (!found.zhuyin_keys.empty()) place_in_pinyin(first_words, found.zhuyin_keys, input);
    if (!translation_policy_.allow_partial_selection) {
        kept.parts.clear();
        first_words.erase(std::remove_if(first_words.begin(), first_words.end(),
                                         [&](const Reading& reading) { return reading.consumed != input.size(); }),
                          first_words.end());
    }
    TranslationResult list;
    list.entries = lattice_list(kept, std::move(first_words), *lattice_->words, runtime_->pinyin_dict(), input);
    drop_entries_breaking_marks(found.slots, input.size(), list);
    return std::move(list.entries);
}

TranslationResult Engine::lattice_slice(TranslationResult list, int page_offset, int paging) const {
    const int size = static_cast<int>(list.entries.size());
    list.page_size = paging > 0 ? paging : runtime_->config().page_size;
    list.page_offset = page_offset;
    const int begin = (std::min)(page_offset, size);
    const int end = (std::min)(begin + list.page_size, size);
    list.entries.erase(list.entries.begin() + end, list.entries.end());
    list.entries.erase(list.entries.begin(), list.entries.begin() + begin);
    list.aux_block_size = (std::clamp)(list.aux_block_size - begin, 0, end - begin);
    list.extent = make_candidate_extent(size, end, false);
    if (!list.aux_error) list.highlighted = list.entries.empty() ? -1 : 0;
    return list;
}

void Engine::list_lattice_pages(const TranslationResult& first_page, std::size_t shown, PagingAdmission& admission,
                                TranslationResult list) {
    PagingState& state = context_.paging_state();
    LatticePages pages;
    pages.left.assign(first_page.entries.begin() + static_cast<std::ptrdiff_t>(shown), first_page.entries.end());
    pages.left.insert(pages.left.end(), first_page.set_aside.begin(), first_page.set_aside.end());
    pages.list = std::move(list.entries);
    if (state.key.aux) {
        pages.list_block = list.aux_block_size;
        const auto block = std::stable_partition(pages.left.begin(), pages.left.end(), [&](const CandidateEntry& entry) {
            return std::any_of(pages.list.begin(), pages.list.begin() + pages.list_block,
                               [&](const CandidateEntry& other) { return other.candidate.text == entry.candidate.text; });
        });
        pages.left_block = static_cast<int>(block - pages.left.begin());
    } else if (state.key.arranged) {
        put_parts_first(pages, admission, state.caret, static_cast<std::size_t>(runtime_->config().page_size));
    } else if (first_page.plugin_ordered && !page_plugin_applied()) {
        // The plugin that ordered the first page went away: its order goes with it, nothing it wrote.
        std::vector<CandidateEntry> left = std::move(pages.left);
        pages.left = {};
        pages.list.insert(pages.list.end(), std::make_move_iterator(left.begin()), std::make_move_iterator(left.end()));
    }
    continue_lattice_pages(std::move(pages), admission, state);
}

}  // namespace cxxime
