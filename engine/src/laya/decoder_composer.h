// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
// zhen-feather-1206's composition (组句) by its decoder, the port of the model card's example.py (UnitMasks,
// Composer.encode / compose / lm_score / compose_lm): the composition encoder reads
// <bos> [<zh-Hant>] 已输入的上文: context <eos> <mask> x syllables <eos> once (Reranker::compose_encode), then a
// beam over the 32k tokens writes the sentence, each step given the slot row of the syllable its token starts at
// (the final <eos>'s once every syllable is written). A token may come when each of its characters is one the
// coming syllables allow (unified_vocab.json); <eos> only after the last syllable. compose_lm re-ranks the
// sentences by log p + w x log P, P the same decoder as a language model (next-word mode, the context's last 128
// tokens), as all the card's numbers do.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "model_sentences.h"
#include "slots.h"

namespace laya {

class Reranker;

enum class ComposeLang { kSimplified, kTraditional };

// compose_lm's weight of the language model (example.py LM_WEIGHT; the IME writes Simplified only).
constexpr double kComposeLmWeightSimplified = 0.5;
constexpr double kComposeLmWeightTraditional = 0.3;
constexpr size_t kComposeContextTokens = 160;   // the composition encoder's context, its prefix included
constexpr size_t kComposeLmContextTokens = 128;  // the language model's (as next words)

// Composer.encode: the whole sequence, a <mask> per syllable at `slots`, the unit ids (no tone in the IME).
struct ComposeInput {
  std::vector<int64_t> ids, unit_ids;
  std::vector<int64_t> slots;
  std::vector<Unit> units;  // one per slot
  ComposeLang lang = ComposeLang::kSimplified;
  // The IME: bit i = slot i is a 儿 typed as r (slot_units' erhua) and may write 儿 only, as the dictionary's
  // candidates do (not 而 / 二). 0 in the reference.
  uint32_t erhua = 0;
  // The IME (issue #96, aux codes): per slot, the characters it may write besides what its syllable allows
  // (by UnifiedVocab::chars()); an empty row, or none: no limit.
  std::vector<std::vector<uint8_t>> slot_filter;
};

struct ComposeSearchOptions {
  size_t beam = 8;            // hypotheses kept, and the tokens each may take a step
  size_t count = 8;           // sentences returned (the search stops when no hypothesis can beat this many)
  size_t max_positions = 21;  // decoder positions a sentence may use: its tokens and the <eos>
};

// Every token's characters (Composer.tc / tl): its piece without "▁", when each of its characters is one of the
// vocabulary's; empty for the others (the <eos>, special tokens, bytes, Latin pieces).
struct ComposeTokens {
  std::vector<std::vector<int>> chars;  // per token id: indices into UnifiedVocab::chars()
  std::vector<std::string> text;        // per token id: the piece without "▁"
  int64_t eos = 1;
};
// From tokenizer.json's model.vocab (a Unigram list: id = index). Throws std::runtime_error.
ComposeTokens compose_tokens(const std::string& tokenizer_json, const UnifiedVocab& vocab, int64_t eos);

// The characters each slot may write, Simplified (UnitMasks.row(0, u): the readings of the first 6163
// characters), 儿 only in the slots of `erhua` (`traditional`: 儿 or 兒, issue #62), a set slot's
// (Unit::syllables) those of its syllables.
std::vector<std::vector<uint8_t>> slot_masks(const UnifiedVocab& vocab, const std::vector<Unit>& units,
                                             uint32_t erhua, bool traditional = false);

// Narrows each slot's characters to ComposeInput::slot_filter's.
void apply_slot_filter(std::vector<std::vector<uint8_t>>& allowed, const std::vector<std::vector<uint8_t>>& slot_filter);
// Whether some slot may write no character at all: no sentence can be written.
bool has_unwritable_slot(const std::vector<std::vector<uint8_t>>& allowed);

// ln softmax of a decoder step's logits over all n tokens, as numpy does in float32; `undo_push_down`: logits
// below -5e3 get 1e4 back first (next-word mode lowers the tokens it never writes by 1e4; as a language model
// every token counts).
void decoder_ln_softmax(const float* x, size_t n, bool undo_push_down, std::vector<float>& lp);

// One decoder step of the search for N hypotheses: prev[i] the token each wrote last (0 at step 0), slot_rows[i]
// its slot row (the slot of the next syllable it writes; the number of slots = the <eos> row), parents[i] the
// hypothesis of the previous step it extends (its keys and values). Writes N x tokens logits; false = failed.
using ComposeStep = std::function<bool(const std::vector<int64_t>& prev, int64_t step,
                                       const std::vector<int64_t>& slot_rows, const std::vector<size_t>& parents,
                                       std::vector<float>* logits)>;

// Composer.compose's search (model-free): sentences best first by log p, a text's tokenisations added up
// (logaddexp); empty when the step fails, there are no slots, or nothing ends within max_positions. Ties break
// as example.py's numpy (the lower token id first, then the earlier hypothesis).
std::vector<ScoredSentence> constrained_beam(const ComposeTokens& tokens,
                                             const std::vector<std::vector<uint8_t>>& allowed,
                                             const ComposeStep& step, const ComposeSearchOptions& o);

// Composer.compose's log p of given texts (DecoderComposer::score_texts; Composer has no such call): constrained_beam's
// search kept to each text (slot i may write the text's i-th character only, where `allowed` lets it), the texts in one
// batch, each with its own o.beam hypotheses, every tokenisation that ends added up (logaddexp) and the search run to
// its end (no stop at o.count). A sentence compose wrote gets its compose score, or more when compose's beam lost one
// of its tokenisations (never less; example.py's search kept to the text: 去公园散步 -0.042166 composed, -0.042158
// forced). texts[g]: indices into UnifiedVocab::chars(), -1 for a character it does not have. NaN for a text of
// another length than the slots, with a character its slot does not allow, or with no tokenisation that ends within
// o.max_positions; all NaN when the step fails.
std::vector<double> forced_beam(const ComposeTokens& tokens, const std::vector<std::vector<uint8_t>>& allowed,
                                const std::vector<std::vector<int>>& texts, const ComposeStep& step,
                                const ComposeSearchOptions& o);

// promote_model_sentence (laya_rerank.cc) with a decoder-composing model: a text's ln_p on one syllable path, on the
// scale of compose_lm's rows: its row's when the path wrote it, else its score_texts score (`others`); NaN when
// neither (the path cannot spell it, or it was not scored).
double path_ln_p(const std::vector<ScoredSentence>& rows, const std::unordered_map<std::string, double>& others,
                 const std::string& text);
// ... and the rule: the decoder's best sentence (best_score) replaces the page's lead only when the lead has a score
// on the same scale (finite) and loses by more than `margin`. A lead no path could score is kept.
bool replaces_lead(double best_score, double lead_score, double margin);

// The background's syllable paths (LayaRerank::compute_continuation): run(i) for each path in order, `stale` (may be
// empty: never) asked before each. False as soon as it says so or run(i) returns false (run found the work stale
// itself); the paths run so far stay done. True when every path ran.
bool run_until_stale(size_t paths, const std::function<bool()>& stale, const std::function<bool(size_t)>& run);

// compose_lm's order: log p + weight x lm, stable, best first. As composed when weight is 0, there are fewer than
// two rows, or lm does not have one score per row.
std::vector<ScoredSentence> rerank_by_lm(std::vector<ScoredSentence> rows, const std::vector<double>& lm,
                                         double weight);

// The model's side. Thread-safe (the model is; the tables are read-only after construction).
class DecoderComposer {
 public:
  // model_dir: tokenizer.json, unified_vocab.json. Throws when the model does not compose by its decoder or a
  // file cannot be read.
  DecoderComposer(const Reranker& model, const std::string& model_dir);

  // A <mask> typed in `context` is read as a space (here and in lm_score), as the word choice and next words do.
  ComposeInput sequence(const std::string& context, const std::vector<Unit>& units,
                        ComposeLang lang = ComposeLang::kSimplified) const;
  // Composer.compose: the best o.count sentences by log p.
  std::vector<ScoredSentence> compose(const ComposeInput& in, const ComposeSearchOptions& o) const;
  // Composer.lm_score: log P(each sentence's tokens | the context) by the decoder in next-word mode; empty when
  // the model fails.
  std::vector<double> lm_score(const std::string& context, const std::vector<std::string>& sentences) const;
  // Composer.compose_lm: compose's o.count sentences re-ranked, ln_p = log p + lm_weight x lm_score.
  std::vector<ScoredSentence> compose_lm(const std::string& context, const ComposeInput& in,
                                         const ComposeSearchOptions& o, double lm_weight) const;
  // compose_lm for the IME (laya_rerank.cc): the same rows, but a single sentence gets lm_weight x lm_score too
  // (compose_lm leaves one row as composed), so every row is on score_texts' scale; `stop` (may be empty) is asked
  // between the search and the language model: nullopt when it says stop (the work went stale).
  std::optional<std::vector<ScoredSentence>> compose_scored(const std::string& context, const ComposeInput& in,
                                                            const ComposeSearchOptions& o, double lm_weight,
                                                            const std::function<bool()>& stop) const;
  // A text's score on compose_lm's scale (the IME's lead when compose did not write it): its log p as compose would
  // give it (forced_beam: every tokenisation the beam keeps, through the same steps as compose) + lm_weight x
  // lm_score; NaN when the slots cannot spell it (another length, a character a slot does not allow) or the model
  // fails. score_texts: several texts, one search and one language-model call.
  std::vector<double> score_texts(const std::string& context, const ComposeInput& in,
                                  const std::vector<std::string>& texts, const ComposeSearchOptions& o,
                                  double lm_weight) const;
  double score_text(const std::string& context, const ComposeInput& in, const std::string& text,
                    const ComposeSearchOptions& o, double lm_weight) const;

  const ComposeTokens& tokens() const { return tokens_; }
  const UnifiedVocab& vocab() const;
  // The characters each slot of `in` may write (Traditional: unified_vocab.json's ml.pinyin, ml.jyutping for the
  // jyutping units 'F' / 'P', a set slot's syllables; no Simplified-only character; a zhuyin tone does not narrow it), within its slot_filter.
  std::vector<std::vector<uint8_t>> masks(const ComposeInput& in) const;

 private:
  std::vector<std::vector<uint8_t>> reading_masks(const ComposeInput& in) const;  // masks without the slot_filter

  const Reranker& model_;
  ComposeTokens tokens_;
  std::vector<int64_t> prefix_ids_;  // "已输入的上文: "
  std::vector<int64_t> hant_tag_;    // "<zh-Hant>"
  // Traditional (UnitMasks py / hant_ok): syllable -> characters, and the characters Traditional may write.
  std::unordered_map<std::string, std::vector<int>> hant_readings_;
  std::unordered_map<std::string, std::vector<int>> jyutping_readings_;  // ml.jyutping (issue #62 M)
  std::vector<uint8_t> hant_ok_;
};

}  // namespace laya
