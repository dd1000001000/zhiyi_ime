// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "slots.h"

#include <fstream>
#include <stdexcept>

#include <json.hpp>

#include <cxxime/letter_units.h>

#include "text_util.h"

namespace laya {

namespace {

// An initial of `s` `k` letters long: one letter, or zh / ch / sh (jyutping: ng / gw / kw).
bool initial_prefix(const std::string& s, size_t k, bool jyutping) {
  if (k == 1) return true;
  if (k != 2) return false;
  if (jyutping) return s.compare(0, 2, "ng") == 0 || s.compare(0, 2, "gw") == 0 || s.compare(0, 2, "kw") == 0;
  return s[1] == 'h' && (s[0] == 'z' || s[0] == 'c' || s[0] == 's');
}

bool walk(const std::vector<std::string>& syl, const std::string& code, size_t i, size_t pos,
          std::vector<Unit>& out, uint32_t* erhua, char erhua_key, bool jyutping) {
  if (i == syl.size()) return pos == code.size();
  const std::string& s = syl[i];
  const bool last = i + 1 == syl.size();
  const char full = jyutping ? 'F' : 'f';
  // A letter unit of a letter word (u of U盘, cxxime/letter_units.h) has one reading, its letter:
  // the English letter slot. Jyutping has none (m is 唔).
  if (!jyutping && cxxime::is_letter_unit(s)) {
    if (pos >= code.size() || code[pos] != s[0]) return false;
    out.push_back({'l', s});
    if (walk(syl, code, i + 1, pos + 1, out, erhua, erhua_key, jyutping)) return true;
    out.pop_back();
    return false;
  }
  // The full syllable first, then the prefixes from the longest: the first reading that spells
  // the rest of the code wins (p2c_common.slot_units).
  if (code.compare(pos, s.size(), s) == 0) {
    out.push_back({full, s});
    if (walk(syl, code, i + 1, pos + s.size(), out, erhua, erhua_key, jyutping)) return true;
    out.pop_back();
  }
  // 儿 typed as r after a syllable typed in full (huar 花儿), or as the last letter after any
  // (yhr 一会儿): the syllabifier's erhua edge, the syllable er in full, one letter. The key is
  // the scheme's (F8 §6.5: a shuangpin scheme's r initial key; 0: no erhua).
  if (erhua_key != 0 && s == "er" && !out.empty() && (out.back().kind == 'f' || pos + 1 == code.size()) &&
      pos < code.size() && code[pos] == erhua_key) {
    out.push_back({'f', s});
    if (walk(syl, code, i + 1, pos + 1, out, erhua, erhua_key, jyutping)) {
      if (erhua && i < 32) *erhua |= 1u << i;
      return true;
    }
    out.pop_back();
  }
  for (size_t k = s.size() - 1; k >= 1; --k) {
    if (!last && !initial_prefix(s, k, jyutping)) continue;
    if (code.compare(pos, k, s, 0, k) != 0) continue;
    out.push_back({prefix_kind(full), s.substr(0, k)});
    if (walk(syl, code, i + 1, pos + k, out, erhua, erhua_key, jyutping)) return true;
    out.pop_back();
  }
  return false;
}

}  // namespace

std::vector<Unit> slot_units(const std::vector<std::string>& syllables, const std::string& code,
                             uint32_t* erhua, char erhua_key, bool jyutping) {
  std::vector<Unit> out;
  if (erhua) *erhua = 0;
  if (syllables.empty()) return out;
  for (const auto& s : syllables)
    if (s.empty()) return out;
  if (!walk(syllables, code, 0, 0, out, erhua, jyutping ? 0 : erhua_key, jyutping)) {
    out.clear();
    if (erhua) *erhua = 0;
  }
  return out;
}

void set_tones(std::vector<Unit>& units, const std::vector<uint8_t>& tones) {
  if (tones.size() != units.size()) return;
  for (size_t i = 0; i < units.size(); ++i) units[i].tone = tones[i];
}

std::vector<Unit> letter_units(const std::string& typed, size_t max_slots) {
  std::vector<Unit> out;
  for (char c : typed) {
    if (out.size() >= max_slots) break;
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    out.push_back({'l', std::string(1, c)});
  }
  return out;
}

std::vector<std::string> split_syllables(std::string_view syllables) {
  std::vector<std::string> out;
  std::string cur;
  for (char c : syllables) {
    if (c == ':' || c == '\'') {
      if (!cur.empty()) out.push_back(cur);
      cur.clear();
    } else {
      cur.push_back(c);
    }
  }
  if (!cur.empty()) out.push_back(cur);
  return out;
}

UnifiedVocab::UnifiedVocab(const std::string& json_path) {
  std::ifstream in(utf8_to_wide(json_path));
  if (!in) throw std::runtime_error("cannot read " + json_path);
  const auto j = nlohmann::json::parse(in);
  unit_names_ = j.at("units").get<std::vector<std::string>>();
  for (size_t i = 0; i < unit_names_.size(); ++i) units_[unit_names_[i]] = static_cast<int64_t>(i);
  letters_ = j.value("letters", std::string());
  letter_base_ = static_cast<int64_t>(unit_names_.size());
  chars_ = j.at("chars").get<std::vector<std::string>>();
  readings_.resize(chars_.size());
  jyutping_.resize(chars_.size());
  const auto& readings = j.at("readings");
  const nlohmann::json none = nlohmann::json::object();
  const auto& ml = j.contains("ml") ? j["ml"] : none;
  const auto& jyutping = ml.contains("jyutping") ? ml["jyutping"] : none;
  tone_stride_ = ml.value("tone_stride", int64_t{0});
  for (size_t i = 0; i < chars_.size(); ++i) {
    char_index_[chars_[i]] = static_cast<int>(i);
    const auto it = readings.find(chars_[i]);
    if (it != readings.end()) readings_[i] = it->get<std::vector<std::string>>();
    const auto jt = jyutping.find(chars_[i]);
    if (jt != jyutping.end()) jyutping_[i] = jt->get<std::vector<std::string>>();
  }
  max_slots_ = j.value("max_slots", max_slots_);
  max_context_tokens_ = j.value("max_context_tokens", max_context_tokens_);
  context_prefix_ = j.value("context_prefix", std::string(u8"已输入的上文: "));
  context_first_ = j.value("choice_format", std::string()) == "ctx-first";
  choice_context_tokens_ = j.value("choice_context_tokens", choice_context_tokens_);
  choice_candidate_tokens_ = j.value("choice_candidate_tokens", choice_candidate_tokens_);
  choice_compact_ = j.value("choice_compact", false);
  decoder_file_ = j.value("decoder", std::string());
  decoder_memory_file_ = j.value("decoder_memory", std::string());
  decoder_step_file_ = j.value("decoder_step", std::string());
}

int64_t UnifiedVocab::unit_id(const Unit& unit) const {
  if (unit.kind == 'l') {
    if (unit.text.size() != 1) return 0;
    const size_t at = letters_.find(unit.text[0]);
    return at == std::string::npos ? 0 : letter_base_ + static_cast<int64_t>(at);
  }
  const std::string kind = unit.kind == 'F' ? "jf" : unit.kind == 'P' ? "jp" : std::string(1, unit.kind);
  const auto it = units_.find(kind + ":" + unit.text);
  if (it == units_.end()) return 0;
  // Zhuyin (issue #62): the tone typed is packed into the row (the model card's "t x 3833").
  if (unit.tone >= 1 && unit.tone <= 5 && tone_stride_ > 0) return it->second + unit.tone * tone_stride_;
  return it->second;
}

int UnifiedVocab::char_index(std::string_view utf8_char) const {
  const auto it = char_index_.find(std::string(utf8_char));
  return it == char_index_.end() ? -1 : it->second;
}

const std::vector<uint8_t>& UnifiedVocab::allowed(int64_t unit_id) const {
  std::lock_guard<std::mutex> lk(mu_);
  auto it = allowed_.find(unit_id);
  if (it != allowed_.end()) return it->second;
  std::vector<uint8_t> mask(chars_.size(), 0);
  const int64_t row = tone_stride_ > 0 ? unit_id % tone_stride_ : unit_id;  // the tone does not change it
  if (row > 0 && row < static_cast<int64_t>(unit_names_.size())) {
    const std::string& name = unit_names_[static_cast<size_t>(row)];
    const size_t colon = name.find(':');
    const std::string kind = name.substr(0, colon == std::string::npos ? 0 : colon);
    const bool full = kind == "f" || kind == "jf";
    const std::string s = colon == std::string::npos ? std::string() : name.substr(colon + 1);
    const auto& table = kind == "jf" || kind == "jp" ? jyutping_ : readings_;
    for (size_t i = 0; i < chars_.size(); ++i) {
      for (const auto& r : table[i]) {
        if (full ? r == s : r.compare(0, s.size(), s) == 0) {
          mask[i] = 1;
          break;
        }
      }
    }
  }
  return allowed_.emplace(unit_id, std::move(mask)).first->second;
}

}  // namespace laya
