// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The candidate search: every way to read the typed keys competes in one list. A session holds one Lattice and gives it
// the text before the caret and the keys after each key press; only the part that changed is computed.
//
//   Lattice lattice(tables);                      // lattice_tables.h: shared by all sessions
//   lattice.update("我们今天", "xiawu");
//   for (const Reading& r : lattice.sentences())  // 下午, ... best first
//
// The parts, from the bottom: syllables.h (their numbers), word_index.h (words by syllables), keyboard.h and
// spelling_table.h with spelling_rules.h (what keys spell), word_chart.h (words over the keys), sentence_search.h (words
// put together), readings.h (the results), page_order.h (which of them the first page shows).
#pragma once

#include <atomic>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "lattice/lattice_tables.h"
#include "lattice/readings.h"
#include "lattice/sentence_search.h"

namespace cxxime::lattice {

class Lattice {
public:
    explicit Lattice(std::shared_ptr<const LatticeTables> tables);

    // Other words, spellings or prices: the next update reads all keys anew.
    void set_tables(std::shared_ptr<const LatticeTables> tables);

    // Reads `input` after `context`. False when `cancel` became true meanwhile (checked once a key): the results are
    // empty then, and the next update goes on from the keys already read.
    // `codes`: typed in the input, binding for their characters; `has_code` knows which has one.
    bool update(const std::string& context, std::string_view input, const std::atomic<bool>* cancel = nullptr,
                const std::vector<TypedCode>& codes = {}, const HasCode& has_code = {});

    // The sentences and words for the whole input, each text once, best first, LatticeConfig::list at most. When not all
    // keys can be read, those for as many as can (Reading::consumed).
    std::vector<Reading> sentences() const;
    // The words from the first key that leave keys for later, slips included, best first (Reading::place). For the first
    // page.
    std::vector<Reading> first_words() const;
    // Every word and character the input can begin with, those for the whole input too, in the same order. No limit
    // leaves any out, but slips are not read. Behind them the best words that go on after the keys (Reading::longer).
    // For the later pages: it reads the keys again, so call it when they are asked for.
    std::vector<Reading> all_first_words() const;

private:
    std::shared_ptr<const LatticeTables> tables_;
    std::string context_;
    TypedKeys typed_;
    std::unique_ptr<SentenceSearch> search_;
    bool read_ = false;  // the last update was not cancelled
};

}  // namespace cxxime::lattice
