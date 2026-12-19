// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
// The unified model's typed-input slots (bench unified_common.py / p2c_common.py): each pinyin
// syllable or English letter the user typed is a [MASK] token plus a unit vector. This file is
// the text side: which unit each typed syllable is, and the model's vocabulary of units and
// characters (unified_vocab.json beside the model).
#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace laya {

struct Unit {
  char kind = 'f';   // 'f' a syllable typed in full, 'p' a prefix of one (an initial, or the
                     // unfinished last syllable), 'l' an English letter; issue #62: 'F' / 'P' the same
                     // in jyutping (the model's jf: / jp: units)
  std::string text;  // the syllable, the prefix, or the letter
  // A set slot (fuzzy pinyin): the slot writes the characters of these syllables, not kind:text's
  // (still what the encoder reads). Empty: an ordinary slot.
  std::vector<std::string> syllables;
  // Issue #62 zhuyin: the tone typed, 1-5 (5 = 輕聲), 0 none; the unit's row + tone x tone_stride.
  uint8_t tone = 0;
  bool operator==(const Unit& o) const {
    return kind == o.kind && text == o.text && syllables == o.syllables && tone == o.tone;
  }
};

// The prefix kind of a full kind ('f' -> 'p', 'F' -> 'P'), and whether a kind is jyutping's.
inline char prefix_kind(char kind) { return kind == 'F' ? 'P' : 'p'; }
inline bool is_jyutping_kind(char kind) { return kind == 'F' || kind == 'P'; }

// p2c_common.slot_units: the unit of each syllable as it was typed in `code` (letters only, no
// separators). Empty when the code does not spell the syllables that way (a fuzzy reading, or a
// shuangpin key). A syllable before the last one may only be abbreviated to its initial (one
// letter, or zh / ch / sh); the last one to any prefix. A syllable er after one typed in full, or
// the last one after any, may be typed as r (儿化: huar f:hua f:er, yhr p:y p:h f:er); `erhua`,
// when given, gets bit i set for each such slot. `erhua_key`: the key that types that 儿, the
// scheme's (PinyinResourceSet::erhua_key: r in full pinyin, a shuangpin scheme's r initial key,
// F8 §6.5); 0: the scheme has no erhua. A letter unit of a letter word (U盘 u:pan) is its letter's
// slot ('l'). `jyutping` (issue #62): the syllables are jyutping's, units 'F' / 'P', its initials
// (one letter, or ng / gw / kw), no letter units (m is 唔), no erhua.
std::vector<Unit> slot_units(const std::vector<std::string>& syllables, const std::string& code,
                             uint32_t* erhua = nullptr, char erhua_key = 'r', bool jyutping = false);

// Issue #62 zhuyin: the tones typed, one per unit (0 = none); nothing changes when the counts differ.
void set_tones(std::vector<Unit>& units, const std::vector<uint8_t>& tones);

// English: one unit per typed letter (lowercased), at most max_slots.
std::vector<Unit> letter_units(const std::string& typed, size_t max_slots);

// The syllables of a candidate's reading ("zhong:guo" -> zhong, guo).
std::vector<std::string> split_syllables(std::string_view syllables);

// unified_vocab.json: the unit rows (Vocab's "none", f:..., p:... then one per letter), the
// characters the continuation head predicts and their readings.
class UnifiedVocab {
 public:
  explicit UnifiedVocab(const std::string& json_path);  // throws std::runtime_error

  // 0 when the vocabulary has no such unit; a tone adds tone x tone_stride (ml.tone_stride, issue #62).
  int64_t unit_id(const Unit& unit) const;
  int64_t tone_stride() const { return tone_stride_; }
  size_t char_count() const { return chars_.size(); }
  const std::vector<std::string>& chars() const { return chars_; }
  int char_index(std::string_view utf8_char) const;  // -1 when not a character of the head
  // The characters a unit can spell (one byte per character, 1 = can), cached per unit (its tone aside):
  // pinyin units by the Simplified readings, jyutping's by ml.jyutping.
  const std::vector<uint8_t>& allowed(int64_t unit_id) const;

  int max_slots() const { return max_slots_; }
  int max_context_tokens() const { return max_context_tokens_; }
  const std::string& context_prefix() const { return context_prefix_; }
  // The word-choice sequence: false = Laya's (instructions, candidates " c: c", then the context
  // and the slots); true = "ctx-first" (bench/qwen_teacher/student2.py): [CLS] the context's last
  // choice_context_tokens [SEP] slots [SEP] [MASK] " c" ... [SEP], each candidate at most
  // choice_candidate_tokens.
  bool context_first() const { return context_first_; }
  int choice_context_tokens() const { return choice_context_tokens_; }
  int choice_candidate_tokens() const { return choice_candidate_tokens_; }
  // "choice_compact" (Lite: zh-lite-preview, zhen-feather): no [MASK] before a candidate, its tokens without the
  // leading "▁" (BpeTokenizer::encode_no_prepend, the model's tokenizer.candidates.json), the marker at its first
  // token, [UNK] for an empty one (bench student2.Encoder2.choice).
  bool choice_compact() const { return choice_compact_; }
  // The decoder graph beside the model (export_unified_dec.py), "" for a continuation head.
  const std::string& decoder_file() const { return decoder_file_; }
  // The same decoder as two graphs that keep a KV cache (export_unified_dec_kv.py): the
  // memory's cross-attention keys / values, and one character given the earlier ones'. "" without.
  const std::string& decoder_memory_file() const { return decoder_memory_file_; }
  const std::string& decoder_step_file() const { return decoder_step_file_; }

 private:
  std::unordered_map<std::string, int64_t> units_;  // "f:zhong" -> row
  std::string letters_;
  int64_t letter_base_ = 0;
  std::vector<std::string> chars_;
  std::unordered_map<std::string, int> char_index_;
  std::vector<std::vector<std::string>> readings_;  // per character
  std::vector<std::vector<std::string>> jyutping_;  // per character (ml.jyutping)
  int64_t tone_stride_ = 0;                         // ml.tone_stride; 0: no tone units
  std::vector<std::string> unit_names_;              // row -> "f:zhong"
  int max_slots_ = 24;
  int max_context_tokens_ = 160;
  std::string context_prefix_;
  bool context_first_ = false;
  int choice_context_tokens_ = 128;
  int choice_candidate_tokens_ = 16;
  bool choice_compact_ = false;
  std::string decoder_file_;
  std::string decoder_memory_file_;
  std::string decoder_step_file_;
  mutable std::mutex mu_;
  mutable std::unordered_map<int64_t, std::vector<uint8_t>> allowed_;
};

}  // namespace laya
