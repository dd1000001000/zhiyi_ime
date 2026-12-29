// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
// A word trigram language model next to the word choice (laya_rerank.cc): ln P(candidate | the
// text before it), the candidate split into the model's words as the model likes best. The file
// (.ngram, written by bench/ngram_prune.py from an ARPA model) is mapped, not read onto the heap:
//
//   char[8] "ZYNGRAM1"; u32 n1, n2, n3, 0                  (little endian, arrays 8-byte aligned)
//   u32 word_off[n1 + 1]; u8 words[]       the words' UTF-8, sorted bytewise (id = rank)
//   i16 p1[n1]; i16 b1[n1]                 log10 P and backoff, * 1/2048
//   u32 bi_start[n1 + 1]; u32 bi_w[n2]; i16 bi_p[n2]; i16 bi_b[n2]     bigrams by (v, w)
//   u32 tri_start[n2 + 1]; u32 tri_w[n3]; i16 tri_p[n3]                trigrams by (bigram, w)
//
// Backoff as ARPA has it; no <s> (a text starts from no history).
#pragma once

#include <mutex>
#include <utility>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <cxxime/mapped_file.h>

namespace laya {

class Ngram {
 public:
  // The characters of the context read (its last line's), the longest word looked up, and the
  // states kept per position (bench ngram_lm.py: CTX, MAX_WORD, BEAM).
  static constexpr size_t kContextChars = 12;
  static constexpr size_t kMaxWordChars = 8;
  static constexpr size_t kBeam = 8;

  // False (nothing mapped) when the file is missing or not a .ngram file.
  bool open(const std::string& path);
  bool is_open() const { return words_ != nullptr; }
  size_t bytes() const { return file_.size(); }

  // ln P(text | context) per text: the best split of context + text less the best of the
  // context alone.
  std::vector<double> score(const std::string& context, const std::vector<std::string>& texts) const;

  // The k most likely next words after `context` (its last line's last kContextChars characters):
  // from its best kNextStates states, every word with a trigram (u, v, w) or bigram (v, w) entry
  // and the kNextUnigrams most likely words, each scored by P(w | u, v) summed over the states
  // (weighted by their probability against the best), best first, with ln P. Only words of 2-6
  // Han characters (U+4E00..U+9FFF): bench next_word/next_eval.py NgramNext.predict, the next-word
  // decoder's n-gram pool.
  static constexpr size_t kNextStates = 4;
  static constexpr size_t kNextUnigrams = 3000;
  std::vector<std::pair<std::string, double>> next_words(const std::string& context, size_t k) const;

  // The word's id, -1 for none.
  int64_t word(std::string_view text) const;
  // All words, by id.
  size_t word_count() const { return n1_; }
  std::string_view text(size_t word) const { return word_text(static_cast<int64_t>(word)); }
  // log10 P(w | v) and P(w | u v); u or v -1 for no history.
  double log10_p(int64_t v, int64_t w) const;
  double log10_p(int64_t u, int64_t v, int64_t w) const;
  // The same for many w after one history: history(u, v) is looked up once (-1: nothing of its own).
  int64_t history(int64_t u, int64_t v) const { return u < 0 || v < 0 ? -1 : bigram(u, v); }
  double log10_p_after(int64_t history, int64_t v, int64_t w) const;

  // The last two words of the text and its log10 P.
  struct State {
    int64_t u, v;
    double score;
  };
  // The best `count` ways to split the context (its last line's last kContextChars characters) into words, best
  // first; one without words for an empty context.
  std::vector<State> context_states(const std::string& context, size_t count) const;

 private:
  int64_t bigram(int64_t v, int64_t w) const;  // index, -1 for none
  // The states at the end of chars[0, n) run from `states` at position `start` (beam).
  std::vector<State> run(const std::vector<std::string>& chars, size_t start, std::vector<State> states) const;

  std::string_view word_text(int64_t w) const {
    return std::string_view(words_ + word_off_[w], word_off_[w + 1] - word_off_[w]);
  }
  bool next_word_text(int64_t w) const;  // 2-6 Han characters
  mutable std::once_flag unigrams_once_;
  mutable std::vector<int64_t> top_unigrams_;  // next_words: the kNextUnigrams most likely such words

  cxxime::MappedFile file_;
  uint32_t n1_ = 0, n2_ = 0, n3_ = 0;
  const uint32_t* word_off_ = nullptr;
  const char* words_ = nullptr;
  const int16_t *p1_ = nullptr, *b1_ = nullptr;
  const uint32_t *bi_start_ = nullptr, *bi_w_ = nullptr;
  const int16_t *bi_p_ = nullptr, *bi_b_ = nullptr;
  const uint32_t *tri_start_ = nullptr, *tri_w_ = nullptr;
  const int16_t* tri_p_ = nullptr;
  int64_t unk_ = -1;
};

}  // namespace laya
