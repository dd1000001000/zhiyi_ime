// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
// Next words after the text before the caret, written by the next-word decoder of the one graph
// (ml-flash-next, bench next_word/export_flash_next.py; Reranker::has_next). The reference is
// dev/release_flashnext_tools/onnx_eval.py OnnxNext.generate / score_words (= next_flash.FlashDec):
//
//   context block  [CLS] (language tag) last context_tokens tokens of the context [SEP] (the mask
//                  token written as a space; spaced languages without trailing spaces): the word
//                  choice's own block, so its cache usually serves both
//   search         beam search over the decoder's rows (next_rows.json): Chinese, Traditional and
//                  Japanese any allowed row, then rows or the end, a word kept with 2+ characters;
//                  English, Korean (and Vietnamese) a word start, then pieces or the end; the end
//                  never first; at most max_word_tokens tokens; hypotheses writing the same text
//                  summed; stop once k words are found and no open hypothesis is above the k-th
//   n-gram         (Chinese) the n-gram's next words (Ngram::next_words) scored by the decoder
//                  (teacher forced, within the language's rows) and mixed with the decoder's own:
//                  ln P_decoder + weight * ln P_ngram (bench next_flash.evaluate "with ngram")
//   marks          (a model whose next_rows.json lists them) punctuation marks written by the decoder as a whole next
//                  unit, ranked with the words; at most MarkOptions::per_page of them on a page (place_marks)
//
// next_rows.json: each row's token id and piece, the languages' tags and masks (allow / first /
// cont row lists), the end row, max_word_tokens, context_tokens, the CJK languages.
//
// A Lite model's next_rows.json (zhen-feather, bench export_slim.py; reference
// dev/release_zhnext_tools/next_onnx.py OnnxNext.generate) has two modes instead: zh (the "zh" rows
// and the end at every step; at step 0 the end is in the softmax but never picked) and en
// ("en_start" rows first, then "en_cont" rows or the end); each row's text (text_zh / text_en, a
// word = its rows' texts joined, English trimmed) and characters (chars_zh / chars_en: a word needs
// predict_block's min_chars of them, 2 by default).
//
// zhen-feather-1206 (Reranker::has_dec_word; reference dev/hf_feather1206/example.py next_words): the decoder has a
// second start vector for Chinese word lists (dec_word, its "word mode", trained on the rows whose answer is a word of
// 2+ characters and on completions). The Chinese lists of 2+-character words (predict, score, predict_mixed) use it,
// and so do a completion and a Chinese mid-text completion (predict_block with word = true); English has none; a
// list that may hold single characters, or the decoder as a language model, goes without (word = false). Without it the scores are a language model's (about 1 nat lower, longer
// beams): the IME's cut-off by probability (predict_mixed's min_probability) is meant for the list it makes.
//
// zhen-feather-1212 (bench runs/next-nsfp2, next_word/punct_marks.py; reference the export's mark_next.py MarkNext):
// the decoder also writes punctuation marks, each one token as the whole next unit (step 0, then only the end).
// next_rows.json lists them apart from the word rows: marks_zh (full-width) and marks_en (half-width after a word, and
// the " X" forms after a space). A list with marks is searched as they were trained: Chinese every step's softmax over
// the word rows, the marks and the end, a mark picked only first; English step 0's over en_start and the marks, later
// steps as before. Without marks (MarkStyle::kNone, or a model without the lists) the search is the one before.
//
// Since 2026-12-08 the IME's Chinese list is ONE list in any mode (predict_mixed with min_chars 1, laya.next_min_chars):
// single characters, words and longer pieces ranked together by the decoder's probability; max_chars
// (laya.next_max_chars, 4) stops a hypothesis longer than that (any mode would otherwise fill the list with long
// strings), and the cut-off is tuned for any-mode scores (dev/next_any_ime). min_chars 2+ keeps the word-mode list.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace laya {

class Reranker;
class Ngram;

struct NextWord {
  std::string text;
  double ln_p = 0.0;  // the decoder's ln P of the word (then the end); the order may also use the n-gram
  bool mark = false;  // a punctuation mark (MarkStyle)
};

// Which punctuation marks a list may offer, as the punctuation keys would type them now (user 2026-12-12):
//   kFullWidth  Chinese punctuation: the model's full-width marks (marks_zh)
//   kHalfWidth  English punctuation or English: English the model's half-width marks (marks_en: after a space only
//               the ones written after a space, the " X" forms, as the IME's English words end with one); Chinese
//               the full-width marks the model writes, each as its half-width twin when the model writes that one in
//               English too (，-> , ？-> ? “-> "; 、《 and the like have none and are left out)
enum class MarkStyle { kNone, kFullWidth, kHalfWidth };

struct MarkOptions {
  MarkStyle style = MarkStyle::kNone;
  size_t per_page = 0;   // at most this many marks on a page (laya.next_marks_per_page; 0: none)
  size_t page_size = 0;  // the candidate page's size (0: the list is one page; place_marks)
};

// A word with the value its list is sorted by (predict_mixed: ln P_decoder + weight x ln P_ngram).
struct RankedWord {
  NextWord word;
  double value = 0.0;
};
// Where the marks go (user 2026-12-12; predict_mixed's last step, exposed for tests). The words (best first) and the
// marks are one list in the order of their values, at most k; every page of page_size entries (0 or more than k: the
// list is one page) holds at most min(per_page, page / 2) marks (a page of 1 none) and never marks alone. A mark
// that finds its page's share taken waits for the next page, where it comes first (it ranks above what is left), or
// falls off the list. The words keep their order; a mark only pushes words down.
std::vector<NextWord> place_marks(std::vector<RankedWord> words, std::vector<RankedWord> marks, size_t k,
                                  size_t page_size, size_t per_page);

class NextWords {
 public:
  // The model must have the decoder (has_next). Throws when next_rows.json is missing or invalid.
  NextWords(const Reranker& model, const std::string& rows_json);
  ~NextWords();

  bool has_language(const std::string& lang) const { return langs_.count(lang) != 0; }

  // The k most likely next words after `context` in `lang` (zh, en, hant, ja, ko, vi), best first:
  // the decoder's beam search alone. Empty when the model fails. Thread-safe. Chinese in word mode when the model
  // has it (word_mode).
  std::vector<NextWord> predict(const std::string& context, const std::string& lang, size_t k, size_t beam) const;
  // predict() after a block given as it is (a mid-text block with the mask token at the cursor, a completion's),
  // word mode as asked (Chinese only, a model with dec_word), words of at least min_chars characters (a Lite
  // model's rows' counts; others: Chinese characters, any word in a spaced language) and, in a CJK language, at
  // most max_chars (0: no cap): a hypothesis whose text would be longer is not extended.
  std::vector<NextWord> predict_block(const std::vector<int64_t>& block, const std::string& lang, size_t k, size_t beam,
                                      bool word, int min_chars = 2, int max_chars = 0) const;
  // The decoder's word mode for the lists of 2+-character words in `lang`: Chinese with a model that has it.
  bool word_mode(const std::string& lang) const;

  // ln P(word, then the end | context) of each word under the decoder, teacher forced, every step
  // within the language's rows; NaN for a word it cannot write (a token outside its rows, too
  // long). Thread-safe. In the mode predict() uses (word_mode), so the two are comparable.
  std::vector<double> score(const std::string& context, const std::string& lang,
                            const std::vector<std::string>& words) const;
  // The same in the mode given (word: Chinese word mode, a model with dec_word; false: any mode).
  std::vector<double> score(const std::string& context, const std::string& lang, const std::vector<std::string>& words,
                            bool word) const;

  // predict() with the n-gram's next words mixed in (when `ngram` is open and weight > 0; only
  // for the n-gram's language, Simplified Chinese): the decoder's `pool` words (beam `beam`) and
  // the n-gram's `ngram_pool` words, each word's score ln P_decoder + weight * ln P_ngram (a word
  // missing on one side: that side's lowest less 1), the k best. Words whose decoder probability
  // is below the cut-off are left out (also below k then, not filled from further down), but not the n-gram's own
  // words. The cut-off is min(min_probability, relative_probability x the best decoder probability of the list)
  // (user 2026-12-08, laya.next_relative_probability: a flat list keeps a full page; 0: min_probability alone);
  // the best is over the decoder's words and the n-gram's words it scored. A CJK list holds
  // min_chars..max_chars characters (max 0: no cap), the n-gram's words too; Chinese with min_chars 1 is in any mode
  // (single characters and words in one list, the n-gram's words scored in it), with 2+ in word mode (dec_word);
  // English as before (no cut by length). The cut-off is for the scores of the mode used.
  // marks (a model with marks; style not kNone, per_page > 0): the decoder's punctuation marks (MarkStyle) join the
  // list, ranked with the words by the decoder's probability (with the n-gram as a word both sides give it:
  // (1 + weight) x ln P), those below min_probability left out (not the relative cut-off), placed by place_marks.
  // The words are then searched and scored with the marks in the softmax, as the model was trained. No marks: the
  // list as before.
  // `gathered` (高级联想; null: not wanted) gets what the list was made from, whatever the cut-off for words: the
  // words of the search in its order (about `pool`), the n-gram's not among them, each with the decoder's ln p (NaN: it
  // cannot write the word), then the marks at or above min_probability.
  std::vector<NextWord> predict_mixed(const std::string& context, const std::string& lang, size_t k, size_t beam,
                                      const Ngram* ngram, double weight, size_t pool, size_t ngram_pool,
                                      double min_probability, int min_chars = 2, int max_chars = 0,
                                      double relative_probability = 0.0, const MarkOptions& marks = {},
                                      std::vector<NextWord>* gathered = nullptr) const;
  // The model writes punctuation marks in `lang` (next_rows.json marks_zh / marks_en).
  bool has_marks(const std::string& lang) const;

  // The block the decoder reads (exposed for tests).
  std::vector<int64_t> block(const std::string& context, const std::string& lang) const;

 private:
  struct Lang {
    bool cjk = false;
    std::vector<int32_t> chars;  // Lite: each row's characters (the word length counted with them)
    std::vector<std::string> texts;  // Lite: each row's text
    std::vector<int64_t> tag;                     // its tag's token ids (none for zh, en)
    std::vector<uint8_t> allow, first, cont;      // per row
    std::vector<int32_t> allow_rows, first_rows, cont_rows;  // the same as row lists
    std::vector<int32_t> marks;  // the punctuation marks' rows (marks_zh / marks_en; none: the model has none)
  };
  // The marks a list may write, row -> text as committed (MarkStyle); `after_space`: the context ends with white
  // space. Empty for kNone or a model without marks.
  using MarkTexts = std::unordered_map<int32_t, std::string>;
  MarkTexts mark_texts(const Lang& lang, const std::string& code, MarkStyle style, bool after_space) const;
  // predict_block with the marks given joining the search (the softmax over all the language's marks).
  std::vector<NextWord> search(const std::vector<int64_t>& block, const std::string& lang, size_t k, size_t beam,
                               bool word, int min_chars, int max_chars, const MarkTexts& marks) const;
  // score() with the language's marks in the softmax (as a list with marks is searched) when `marks`.
  std::vector<double> score_rows(const std::string& context, const std::string& lang,
                                 const std::vector<std::string>& words, bool word, bool marks) const;
  std::string text(const std::vector<int32_t>& rows, const Lang& lang, const std::string& code) const;
  // A whole word's rows as it follows the context (bench Enc.word); empty when it cannot be written.
  std::vector<int32_t> word_rows(const std::string& word, const Lang& lang, const std::string& code) const;

  const Reranker& model_;
  std::vector<int64_t> tokens_;       // row -> token id
  std::vector<std::string> pieces_;   // row -> the tokenizer's piece
  std::vector<std::string> body_;     // row -> the piece without a leading "▁" (CJK text)
  std::unordered_map<int64_t, int32_t> row_of_token_;
  std::unordered_map<std::string, Lang> langs_;
  bool lite_ = false;  // a Lite model's rows (two modes, row texts and character counts)
  int32_t end_ = 1;
  size_t max_word_tokens_ = 6;
  size_t context_tokens_ = 128;
};

}  // namespace laya
