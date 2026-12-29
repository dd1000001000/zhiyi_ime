// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
// Laya 候选重排: 构造与训练时完全一致的输入序列, 用 ONNX Runtime 推理。Feather 的编码器可选用 Intel NPU。
//
// Two generations of model file share this class. The deployed choice model reads
// input_ids / attention_mask / marker_pos / marker_mask / qtype and answers "logits". The
// unified model (bench export_unified.py) also reads unit_ids and slot_pos: the typed input as
// slots ([MASK] + a unit vector per syllable or letter) after the choice sequence, and a second
// output, "char_logits", the continuation head's score of every character at every slot. The
// graph's input names say which one was loaded (has_slots()). A decoder model (bench
// export_unified_dec.py) gives "memory" and "slot_vec" instead, what its decoder graph (a second
// file, unified_vocab.json names it) reads to write one character at a time (encode / decode).
// A unified model exported with the choice head only (export_unified.py --choice_only) has no
// slot_pos input and no char_logits output: it has no continuation (has_continuation()).
// A prefix-mask model (ML-Flash-1103) also comes as ONE graph with a KV cache (bench
// prefix_one.py, kOneGraphFiles): the sequence's leading block, [CLS] context [SEP], attends
// only to itself, so its keys and values are computed once per context (context mode) and each
// key runs only the rest of the sequence, the typed units and the candidates (key mode). On the
// CPU that graph replaces the whole one when it is beside it (RerankerOptions::context_cache).
// zhen-feather-1127 comes as one file (laya.feather.onnx) with all three: the one graph's context and key modes
// with the next-word step behind is_step, plus a ctx_tail input (the n-gram table's keys); its tokenizer is a 32k
// Unigram one.
// zhen-feather-1206 (laya.feather.onnx too) has no continuation head (no slot_pos input, no char_logits output): its
// decoder composes (composes_by_decoder): the composition encoder over the whole sequence (is_compose: the decoder's
// cross keys / values and slot_states, compose_encode), then decoder steps with dec_comp and each hypothesis' slot row
// (next_step's StepInputs::slot_x; decoder_composer.h runs the search). Its next-word step has a second start vector
// for Chinese word lists (dec_word, StepInputs::word).
// A Lite model (zhen-feather-preview-1121, bench export_slim.py) comes as three graphs: the one graph
// (laya.one.w4.onnx, word choice and composition, plus its encoder's "hidden" output), and the
// next-word decoder as laya.next.head.w4.onnx (hidden -> cross keys and values, with the memory
// table's positions after the context's) and laya.next.step.w4.onnx (one decoder step).
#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "slots.h"
#include "tokenizer.h"

namespace Ort {
struct Env;
struct Session;
struct MemoryInfo;
struct RunOptions;
struct Value;
}  // namespace Ort

namespace laya {

enum class Task { kPinyin, kEnglish };  // 拼音同音词 / 英文单词补全
// 猜词提示词, 必须与训练时完全一致: 不给拼音 / 已打字母, 只凭上文从候选里猜下一个词, 中英文共用。
extern const char* const kInstructionsGuess;

struct Sequence {
  std::vector<int64_t> ids;
  std::vector<int64_t> markers;  // 每个候选的 [MASK] 位置
  std::vector<int64_t> units;    // the unit vector row of each token (0 = none); empty = no slots
  std::vector<int64_t> slots;    // the slot positions (continuation: where the head is read)
};

// A decoder model's reading of one continuation sequence (encode): what its decoder reads at
// every character it writes (decode). About length x width floats (160 x 384: 245 KB).
struct Encoded {
  int64_t length = 0;  // tokens of the sequence (the card's fixed length on DirectML)
  int64_t width = 0;
  int64_t slots = 0;
  std::vector<float> memory;      // (length, width)
  std::vector<int64_t> mask;      // (length): 1 = a token
  std::vector<float> slot_vec;    // (slots, width)
  std::vector<int64_t> unit_ids;  // (slots): the unit of each slot
  size_t bytes() const {
    return memory.size() * sizeof(float) + mask.size() * sizeof(int64_t) + slot_vec.size() * sizeof(float) +
           unit_ids.size() * sizeof(int64_t);
  }
};
inline size_t cache_bytes(const Encoded& e) { return e.bytes(); }

// The one graph's cache of one context (its leading block): every layer's keys and values,
// (layers, 1, heads, n, head_dim) for the encoder and the head. About 30 KB a token.
// A one graph with the next-word decoder (laya.one.next.*: has_next()) also gives the decoder's
// cross-attention keys and values of the block, (decoder layers, 1, heads, n, head_dim), when
// asked (next_context): empty until then.
struct ContextKV {
  std::vector<int64_t> ids;  // the block's tokens (the key)
  std::vector<float> enc_k, enc_v, choice_k, choice_v;
  std::vector<float> cross_k, cross_v;
  // The positions the decoder attends to (the block's, then a Lite head's memory positions) and
  // which of them it reads.
  int64_t cross_len = 0;
  std::vector<uint8_t> cross_mask;
  std::vector<float> hidden;  // a Lite one graph: the encoder's last layer over the block, (n, width)
  bool has_cross() const { return !cross_k.empty(); }
};

// next_step's copies of a context's cross keys and values for N hypotheses, (layers, N, heads, positions, head_dim),
// and its cross mask, (N, positions): built by a step whose context or N differs from the last one's, else used as
// they are (StepInputs::tiled). A search's (DecoderComposer, NextWords) for its steps: one thread; the context must
// stay alive and unchanged while it is used (it is known by its address).
struct TiledCross {
  const ContextKV* context = nullptr;
  int64_t n = 0;
  size_t size = 0, capacity = 0, mask_size = 0, mask_capacity = 0;  // floats in k / v; bools in mask
  std::unique_ptr<float[]> k, v;  // not zero-filled: every value is copied over
  std::unique_ptr<bool[]> mask;
  int builds = 0;  // how many times they were built (tests)
};

// zhen-feather-1206's decoder inputs for one step (next_step): the Chinese word-list start vector (dec_word),
// or a composition step (dec_comp) with each hypothesis' slot row.
struct StepInputs {
  bool word = false;                           // dec_word (a graph without it ignores this)
  const std::vector<float>* slot_x = nullptr;  // composition: (N, slot_width()), one row per hypothesis
  // Any model: the cross keys, values and mask tiled for N kept across a search's steps (nullptr: tiled for this
  // step only). The same values either way.
  TiledCross* tiled = nullptr;
};

// zhen-feather-1206's composition encoder (is_compose) over one whole composition sequence: the decoder's cross
// keys / values / mask in `cross` (ids empty) and slot_states, (sequence length, slot width).
struct ComposeEncoded {
  ContextKV cross;
  int64_t length = 0, width = 0;
  std::vector<float> slot_states;
  size_t bytes() const {
    return (cross.cross_k.size() + cross.cross_v.size() + slot_states.size()) * sizeof(float) + cross.cross_mask.size();
  }
};

// The KV cache of one reading (decode with the step graphs): the memory's cross-attention keys
// and values, computed on the first call, and the self-attention keys and values of every path
// the last call wrote, by its characters. The next call reads them instead of every earlier
// character again. One thread at a time.
struct DecoderCache {
  std::vector<int64_t> cross_shape;  // (layers, heads, length, head_dim); empty before the first call
  std::vector<float> cross_k, cross_v;
  int64_t positions = 0;  // slots each path below holds
  // a path's characters -> its keys, values (layers, heads, positions, head_dim)
  std::unordered_map<std::string, std::pair<std::vector<float>, std::vector<float>>> paths;
};

struct RerankerOptions {
  std::string model_dir;                  // 含 tokenizer.json, rl_agent_config.json
  std::string onnx_file = "laya.int8g.onnx";
  int intra_threads = 4;
  // Directory for the prepacked copy of the model (see Reranker); empty = load the model as is.
  std::string cache_dir;
  // >= 0: run on this graphics card (DirectML device_id, the DXGI adapter index) instead of the
  // CPU. The card gets one fixed input shape (kGpuSequenceLength tokens, kGpuMarkers
  // candidates): DirectML compiles the whole graph for a fixed shape, and runs it about ten
  // times slower when shapes vary.
  int gpu_device = -1;
  // On the CPU, the one graph with the context's KV cache (kOneGraphFiles, the first found in
  // model_dir) instead of onnx_file. The card keeps the whole graph: DirectML is fast only
  // with fixed shapes, and the one graph's fused attention is wrong there.
  bool context_cache = true;
  // Empty = CPU. The IME can request "NPU". The benchmark also tests specific OpenVINO GPUs.
  std::string encoder_device;
  bool stop_spinning = true;  // false only for the benchmark's original CPU baseline
};

// The one graph's files, in order of preference: the one graph with the next-word decoder
// (ml-flash-next: word choice as ML-Flash-1103's one graph, plus is_step / need_cross; slim = its
// token table 4 bits, then w8), then with ONNX Runtime's fused attention and rotary operators
// (about 22% faster a key on the CPU), then the plain one.
// laya.one.w4.onnx: a Lite model's one graph (its next-word decoder in kNextHeadFile / kNextStepFile).
// laya.feather.onnx: zhen-feather-1127 / -1206, word choice, composition and next words in one file (is_step), with
// ctx_tail.
constexpr size_t kOneGraphFileCount = 6;
extern const char* const kNextHeadFile;  // "laya.next.head.w4.onnx"
extern const char* const kNextStepFile;  // "laya.next.step.w4.onnx"
extern const char* const kOneGraphFiles[kOneGraphFileCount];
constexpr size_t kContextCacheEntries = 4;  // contexts kept (the choice's and the composition's blocks differ)

// The typed text's tokens a Traditional word choice reads at most (Reranker::build_hant; the model card).
constexpr size_t kHantTypedTokens = 24;

constexpr int kGpuSequenceLength = 256;
constexpr int kGpuMarkers = 32;
constexpr int kGpuSlots = 24;

// The model with every Reshape's allowzero cleared (DirectML fails on allowzero = 1; no shape in
// this model has a zero, so the result is the same). Patched in the serialized model: the
// attribute's int field is one byte either way. Returns how many were cleared.
size_t clear_reshape_allowzero(std::vector<char>& model);

class Reranker {
 public:
  explicit Reranker(const RerankerOptions& opt);  // 失败抛异常
  ~Reranker();

  // laya.common.build_sequence 的移植 (choice 题, criteria = {候选: 候选})。pinyin 和 task 不进
  // 提示词 (猜词提示词只有上文)。With a unified model, task == kEnglish adds `pinyin`'s letters
  // as slots; kPinyin adds none (the overload below takes the pinyin units).
  Sequence build(const std::string& context, const std::string& pinyin,
                 const std::vector<std::string>& candidates, Task task = Task::kPinyin) const;
  // The choice sequence followed by the typed input as slots (ignored by a model without them).
  Sequence build(const std::string& context, const std::vector<std::string>& candidates,
                 const std::vector<Unit>& units) const;

  using Time = std::chrono::steady_clock::time_point;
  // 返回每个候选的概率 (softmax(logits), 温度为 1)。线程安全。 `until`: the model is stopped then, and the
  // answer is empty.
  std::vector<float> score(const std::string& context, const std::string& pinyin,
                           const std::vector<std::string>& candidates, Task task = Task::kPinyin) const;
  std::vector<float> score(const std::string& context, const std::vector<std::string>& candidates,
                           const std::vector<Unit>& units, Time until = Time::max()) const;
  std::vector<float> score(const Sequence& seq, Time until = Time::max()) const;

  // Issue #62: Traditional word choice (zhen-feather-1206 and later; the model card's "word choice, Traditional"):
  // [CLS] <zh-Hant> context tail [SEP] typed text (its first kHantTypedTokens tokens) [SEP] c ... [SEP], the tag and
  // the context each encoded on their own, the typed letters as text (no slots). A sequence without markers for a
  // model that does not read that format (has_hant_choice false).
  Sequence build_hant(const std::string& context, const std::string& typed,
                      const std::vector<std::string>& candidates) const;
  std::vector<float> score_hant(const std::string& context, const std::string& typed,
                                const std::vector<std::string>& candidates, Time until = Time::max()) const;
  // The compact context-first format with the composition decoder: the models trained with the <zh-Hant> tag.
  bool has_hant_choice() const { return vocab_ && vocab_->context_first() && vocab_->choice_compact() && compose_decoder_; }

  // The continuation head (unified model only): for each slot, ln P over the vocabulary's
  // characters (-1e4 for the characters the slot's unit cannot spell), the sequence being
  // [CLS] 已输入的上文: context [SEP] [MASK] x slots [SEP] (p2c_common.encode). Empty when the
  // model has no continuation head, there are no units, or more than the model's maximum.
  std::vector<std::vector<float>> continuation(const std::string& context,
                                               const std::vector<Unit>& units) const;

  // A decoder model (has_decoder): the sequence of continuation() read once; nullptr when the
  // model has no decoder, there are no units, more than its maximum, or the model fails.
  std::shared_ptr<const Encoded> encode(const std::string& context, const std::vector<Unit>& units) const;
  // ... then, for each prefix (the characters chosen at the slots before `slot`, as indices into
  // vocab()->chars(), -1 for one the model does not write), ln P over the characters at `slot`
  // (-1e4 for those its unit cannot spell). One decoder call for all the prefixes. Empty when
  // the model fails. With a cache (has_decoder_cache) and the slots written in order from 0,
  // only the new character is computed; otherwise every earlier one is read again.
  std::vector<std::vector<float>> decode(const Encoded& encoded, const std::vector<std::vector<int>>& prefixes,
                                         size_t slot, DecoderCache* cache = nullptr) const;
  bool has_decoder() const { return decoder_ != nullptr; }
  bool has_decoder_cache() const { return decoder_memory_ && decoder_step_; }

  bool has_slots() const { return vocab_ != nullptr; }  // a unified model
  // The model composes: a continuation head (char_logits), a decoder, or zhen-feather-1206's composition decoder.
  bool has_continuation() const { return char_logits_output_ || decoder_ != nullptr || compose_decoder_; }
  const UnifiedVocab* vocab() const { return vocab_.get(); }
  const BpeTokenizer& tokenizer() const { return *tok_; }
  const std::string& load_note() const { return load_note_; }  // how the model was loaded (log)
  // The graph's name in the ONNX file (zhiyi_feather_1222); empty when it has none.
  const std::string& graph_name() const { return graph_name_; }
  bool on_gpu() const { return gpu_; }
  bool encoder_active() const;
  uint64_t encoder_runs() const;  // completed OpenVINO runs (excludes CPU fallbacks)
  bool context_cached() const { return one_; }  // the one graph with the context's cache
  // The model has the next-word decoder: in the one graph (laya.one.next.*: inputs is_step,
  // need_cross), or beside a Lite one graph (kNextHeadFile, kNextStepFile).
  bool has_next() const { return next_graph_; }
  // Next words: the cache of a block [CLS] (language tag) context [SEP] with the decoder's
  // cross keys and values (context mode with need_cross; reused from the word choice's cache
  // when it is the same block). nullptr without the decoder or when the model fails. Thread-safe.
  std::shared_ptr<const ContextKV> next_context(const std::vector<int64_t>& block) const;
  // One decoder step for N hypotheses (is_step): prev[i] the row each wrote last (any at step 0),
  // `step` their position, past_k / past_v the self-attention keys and values of the earlier
  // steps, (decoder layers, N, heads, 1 + step, head_dim) with a masked placeholder first (at
  // step 0 just the placeholder). Writes logits (N x rows: every row of the token table) and the
  // keys and values with this step appended (same layout, 2 + step positions). Thread-safe.
  // `extra`: zhen-feather-1206's dec_word (feed the same at every step) or composition step (dec_comp, slot_x).
  bool next_step(const ContextKV& context, const std::vector<int64_t>& prev, int64_t step,
                 const std::vector<float>& past_k, const std::vector<float>& past_v, std::vector<float>* logits,
                 std::vector<float>* present_k, std::vector<float>* present_v, const StepInputs& extra = {}) const;
  int64_t next_layers() const { return next_layers_; }  // the decoder's layers, heads, head width
  int64_t next_heads() const { return next_heads_; }
  int64_t next_head_dim() const { return next_head_dim_; }

  // zhen-feather-1206: composition is the decoder's (is_compose + dec_comp / slot_x), no continuation head.
  bool composes_by_decoder() const { return compose_decoder_; }
  bool has_dec_word() const { return dec_word_input_; }
  int64_t slot_width() const { return slot_width_; }
  // The composition encoder over `ids` / `unit_ids` (DecoderComposer::sequence); nullptr when the model does not
  // compose by its decoder or fails. Thread-safe. Defined in reranker_compose.cpp.
  std::shared_ptr<const ComposeEncoded> compose_encode(const std::vector<int64_t>& ids,
                                                      const std::vector<int64_t>& unit_ids) const;

 private:
  // The three encoder calls share the same CPU session and optional OpenVINO encoder.
  struct OpenVinoEncoder;
  void load_encoder(const RerankerOptions& opt);
  std::vector<Ort::Value> run_encoder(size_t tokens, size_t past, const Ort::RunOptions& options,
                                      const char* const* names, const std::vector<Ort::Value>& inputs,
                                      const char* const* outputs, size_t count) const;
  void append_slots(Sequence& seq, const std::vector<Unit>& units) const;
  // p2c_common.encode: [CLS] 已输入的上文: context [SEP] [MASK] x slots [SEP].
  Sequence continuation_sequence(const std::string& context, const std::vector<Unit>& units) const;
  // `stop` (these three): the run's options, for one that may be stopped (score's `until`); null: the usual ones.
  bool run(Sequence seq, std::vector<float>* logits, std::vector<float>* char_logits,
           size_t* chars, Encoded* encoded, const Ort::RunOptions* stop = nullptr) const;
  // run() with the one graph: the block's cache (from contexts_, or context mode), then key mode.
  bool run_one(const Sequence& seq, std::vector<float>* logits, std::vector<float>* char_logits,
               size_t* chars, const Ort::RunOptions* stop) const;
  // need_cross: the next-word decoder's cross keys and values too (a cached block without them is
  // computed again).
  std::shared_ptr<const ContextKV> context_kv(const std::vector<int64_t>& ids, const std::vector<int64_t>& units,
                                              bool need_cross = false,
                                              const Ort::RunOptions* stop = nullptr) const;
  // A Lite model: the next-word head over the block's hidden states -> kv's cross keys, values, mask.
  bool head_cross(ContextKV& kv) const;
  std::vector<std::vector<float>> decode_cached(const Encoded& encoded, const std::vector<std::vector<int>>& prefixes,
                                                size_t slot, DecoderCache& cache) const;

  std::unique_ptr<BpeTokenizer> tok_;
  std::unique_ptr<UnifiedVocab> vocab_;
  std::unique_ptr<Ort::Env> env_;
  std::unique_ptr<Ort::Session> session_;
  std::shared_ptr<OpenVinoEncoder> encoder_;
  std::unique_ptr<Ort::Session> decoder_;  // a decoder model's second graph (the CPU)
  std::unique_ptr<Ort::Session> decoder_memory_;  // ... and its KV cache graphs, when there
  std::unique_ptr<Ort::Session> decoder_step_;
  std::string load_note_;
  std::string graph_name_;
  std::unique_ptr<Ort::MemoryInfo> mem_;
  std::vector<int64_t> head_ids_;  // "choice question: <instructions>" 只编码一次
  std::vector<int64_t> context_prefix_ids_;  // the continuation sequence's "已输入的上文: "
  int max_len_ = 1024;
  int head_max_len_ = 256;
  bool gpu_ = false;
  // DirectML runs one call of a session at a time (the key path and the background
  // continuation share the model); the CPU takes them together.
  mutable std::mutex gpu_run_mutex_;
  bool slots_input_ = false;  // the graph reads unit_ids / slot_pos
  bool slot_pos_input_ = false;  // ... and slot_pos (not a choice-only unified model)
  bool char_logits_output_ = false;  // the graph gives char_logits (a continuation head)
  bool memory_output_ = false;  // the graph gives memory / slot_vec (a decoder model)
  bool one_ = false;  // the one graph (context / key mode)
  // Its past inputs' sizes: encoder and head layers, heads, head_dim.
  int64_t enc_layers_ = 0, head_layers_ = 0, heads_ = 0, head_dim_ = 0;
  // Its present outputs (present_enc_k ... present_choice_v; the next-word graph: present_0..3).
  const char* present_names_[4] = {"present_enc_k", "present_enc_v", "present_choice_k", "present_choice_v"};
  bool next_graph_ = false;  // the next-word decoder (in the one graph, or Lite's two graphs)
  // zhen-feather-1127 (laya.feather.onnx): the table's keys read the context block's last two tokens (ctx_tail, in
  // both modes); context mode takes an empty past and always gives the decoder's cross keys, values and mask.
  bool ctx_tail_ = false;
  // zhen-feather-1206 (laya.feather.onnx): no continuation head (slot_pos / char_logits); composition by the decoder
  // (is_compose, dec_comp, slot_x of slot_width_ floats) and the Chinese word-list start vector (dec_word).
  bool compose_decoder_ = false;
  bool dec_word_input_ = false;
  int64_t slot_width_ = 0;
  std::unique_ptr<Ort::Session> next_head_, next_step_;  // Lite's decoder graphs (else in the one graph)
  int64_t next_layers_ = 0, next_heads_ = 0, next_head_dim_ = 0;  // its decoder (dec_past_k's shape)
  mutable std::mutex contexts_mutex_;
  mutable std::vector<std::shared_ptr<const ContextKV>> contexts_;  // most recent first
};

}  // namespace laya
