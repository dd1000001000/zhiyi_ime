// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "lattice/lattice.h"

#include <algorithm>
#include <utility>

namespace cxxime::lattice {

Lattice::Lattice(std::shared_ptr<const LatticeTables> tables) { set_tables(std::move(tables)); }

void Lattice::set_tables(std::shared_ptr<const LatticeTables> tables) {
    tables_ = std::move(tables);
    context_.clear();
    typed_ = {};
    read_ = false;
    search_ = std::make_unique<SentenceSearch>(tables_);
}

bool Lattice::update(const std::string& context, std::string_view input, const std::atomic<bool>* cancel,
                     const std::vector<TypedCode>& codes, const HasCode& has_code) {
    if (context != context_) {
        context_ = context;
        search_->set_context(context);
    }
    typed_ = typed_keys(input, tables_->separator, codes);
    read_ = search_->read(typed_.keys, typed_.closed, codes.empty() ? HasCode() : has_code, cancel);
    return read_;
}

std::vector<Reading> Lattice::sentences() const {
    if (!read_) return {};
    std::vector<Reading> readings = readings_of(search_->sentences(), *search_, search_->chart(), typed_);
    if (!search_->initials_inside()) {
        readings.erase(std::remove_if(readings.begin(), readings.end(), [](const Reading& reading) {
            return reading.words.size() > 1 && reading.has(ReadAs::kInitial);
        }), readings.end());
    }
    // Keys that are one syllable as typed are no sentence: 皮饿 for "pie" would stand before 皮.
    const bool one_syllable = std::any_of(readings.begin(), readings.end(), [](const Reading& reading) {
        return reading.syllables.size() == 1 && reading.is_word_in_full() && reading.code_letters().empty();
    });
    if (one_syllable) {
        readings.erase(std::remove_if(readings.begin(), readings.end(),
                                      [](const Reading& reading) { return reading.words.size() > 1; }),
                       readings.end());
    }
    return readings;
}

std::vector<Reading> Lattice::first_words() const {
    if (!read_) return {};
    return readings_of(search_->first_words(), *search_, search_->chart(), typed_);
}

std::vector<Reading> Lattice::all_first_words() const {
    if (!read_) return {};
    WordChart chart(tables_, true);
    const std::vector<Sentence> words = search_->all_first_words(&chart);
    return readings_of(words, *search_, chart, typed_);
}

}  // namespace cxxime::lattice
