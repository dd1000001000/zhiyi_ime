// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "decoder_composer.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <utility>

#include <json.hpp>

#include "reranker.h"
#include "text_util.h"

namespace laya {

namespace {

constexpr float kPushedDown = -5e3f;  // below this the graph does not write the token in this mode
const char* const kMetaspace = "\xE2\x96\x81";  // ▁

// np.logaddexp
double log_add(double a, double b) {
  const double m = (std::max)(a, b);
  return m + std::log1p(std::exp(-std::abs(a - b)));
}

}  // namespace

ComposeTokens compose_tokens(const std::string& tokenizer_json, const UnifiedVocab& vocab, int64_t eos) {
  std::ifstream in(utf8_to_wide(tokenizer_json));
  if (!in) throw std::runtime_error("cannot read " + tokenizer_json);
  const auto j = nlohmann::json::parse(in);
  const auto& list = j.at("model").at("vocab");
  if (!list.is_array()) throw std::runtime_error("not a Unigram tokenizer: " + tokenizer_json);
  ComposeTokens t;
  t.eos = eos;
  t.chars.resize(list.size());
  t.text.resize(list.size());
  // Special tokens decode to nothing (example.py: ctok.decode skips them).
  std::vector<uint8_t> special(list.size(), 0);
  if (j.contains("added_tokens")) {
    for (const auto& a : j["added_tokens"]) {
      const int64_t id = a.value("id", int64_t{-1});
      if (a.value("special", false) && id >= 0 && static_cast<size_t>(id) < special.size())
        special[static_cast<size_t>(id)] = 1;
    }
  }
  for (size_t id = 0; id < list.size(); ++id) {
    if (special[id] || static_cast<int64_t>(id) == eos) continue;
    std::string text = replace_all(list[id].at(0).get<std::string>(), kMetaspace, "");
    std::vector<int> chars;
    for (const std::string& c : utf8_chars(text)) {
      const int k = vocab.char_index(c);
      if (k < 0) {
        chars.clear();
        break;
      }
      chars.push_back(k);
    }
    if (chars.empty()) continue;
    t.chars[id] = std::move(chars);
    t.text[id] = std::move(text);
  }
  return t;
}

std::vector<std::vector<uint8_t>> slot_masks(const UnifiedVocab& vocab, const std::vector<Unit>& units,
                                             uint32_t erhua, bool traditional) {
  std::vector<std::vector<uint8_t>> out;
  const int er = vocab.char_index("儿");
  const int er_hant = traditional ? vocab.char_index("兒") : -1;  // issue #62: Traditional's 儿
  for (size_t i = 0; i < units.size(); ++i) {
    if (i < 32 && (erhua & (1u << i))) {
      out.emplace_back(vocab.char_count(), 0);
      if (er >= 0) out.back()[static_cast<size_t>(er)] = 1;
      if (er_hant >= 0) out.back()[static_cast<size_t>(er_hant)] = 1;
    } else if (!units[i].syllables.empty()) {  // a set slot: the characters of any of its syllables
      std::vector<uint8_t> m(vocab.char_count(), 0);
      for (const auto& syllable : units[i].syllables) {
        const int64_t id = vocab.unit_id({'f', syllable});
        if (!id) continue;
        const std::vector<uint8_t>& allowed = vocab.allowed(id);
        for (size_t k = 0; k < m.size() && k < allowed.size(); ++k) m[k] |= allowed[k];
      }
      out.push_back(std::move(m));
    } else {
      out.push_back(vocab.allowed(vocab.unit_id(units[i])));
    }
  }
  return out;
}

void apply_slot_filter(std::vector<std::vector<uint8_t>>& allowed,
                       const std::vector<std::vector<uint8_t>>& slot_filter) {
  for (size_t i = 0; i < allowed.size() && i < slot_filter.size(); ++i) {
    if (slot_filter[i].empty()) continue;
    for (size_t k = 0; k < allowed[i].size(); ++k) allowed[i][k] &= k < slot_filter[i].size() ? slot_filter[i][k] : 0;
  }
}

bool has_unwritable_slot(const std::vector<std::vector<uint8_t>>& allowed) {
  return std::any_of(allowed.begin(), allowed.end(), [](const std::vector<uint8_t>& slot) {
    return std::none_of(slot.begin(), slot.end(), [](uint8_t writable) { return writable != 0; });
  });
}

void decoder_ln_softmax(const float* x, size_t n, bool undo_push_down, std::vector<float>& lp) {
  lp.resize(n);
  float mx = -std::numeric_limits<float>::infinity();
  for (size_t k = 0; k < n; ++k) {
    lp[k] = undo_push_down && x[k] < kPushedDown ? x[k] + 1e4f : x[k];
    mx = (std::max)(mx, lp[k]);
  }
  double sum = 0.0;
  for (size_t k = 0; k < n; ++k) sum += std::exp(lp[k] - mx);
  const float lse = static_cast<float>(std::log(sum));
  for (size_t k = 0; k < n; ++k) lp[k] = (lp[k] - mx) - lse;
}

std::vector<ScoredSentence> constrained_beam(const ComposeTokens& tokens,
                                             const std::vector<std::vector<uint8_t>>& allowed,
                                             const ComposeStep& step, const ComposeSearchOptions& o) {
  const size_t S = allowed.size(), V = tokens.chars.size();
  if (S == 0 || V == 0 || o.beam == 0 || o.count == 0 || o.max_positions == 0) return {};
  // The tokens a hypothesis may take with `off` syllables written: each character allowed at its slot.
  std::vector<std::vector<int64_t>> starts(S);
  for (size_t id = 0; id < V; ++id) {
    const auto& chars = tokens.chars[id];
    if (chars.empty() || static_cast<int64_t>(id) == tokens.eos) continue;
    for (size_t off = 0; off + chars.size() <= S; ++off) {
      bool ok = true;
      for (size_t i = 0; i < chars.size() && ok; ++i) {
        const auto& m = allowed[off + i];
        ok = static_cast<size_t>(chars[i]) < m.size() && m[static_cast<size_t>(chars[i])];
      }
      if (ok) starts[off].push_back(static_cast<int64_t>(id));
    }
  }
  struct Hyp {
    double lp;
    std::vector<int64_t> seq;
    size_t off;     // syllables written
    size_t parent;  // the hypothesis of the previous step
  };
  std::vector<Hyp> beams{{0.0, {}, 0, 0}};
  std::vector<ScoredSentence> done;  // in the order first found (the ties' order, as a Python dict)
  std::unordered_map<std::string, size_t> done_at;
  std::vector<float> logits, lp;
  std::vector<std::pair<float, int64_t>> top;
  for (size_t t = 0; t < o.max_positions && !beams.empty(); ++t) {
    const size_t N = beams.size();
    std::vector<int64_t> prev, rows;
    std::vector<size_t> parents;
    for (const Hyp& h : beams) {
      prev.push_back(h.seq.empty() ? 0 : h.seq.back());
      rows.push_back(static_cast<int64_t>((std::min)(h.off, S)));
      parents.push_back(h.parent);
    }
    if (!step(prev, static_cast<int64_t>(t), rows, parents, &logits) || logits.size() != N * V) return {};
    std::vector<Hyp> next;
    for (size_t j = 0; j < N; ++j) {
      const Hyp& h = beams[j];
      const float* x = logits.data() + j * V;
      decoder_ln_softmax(x, V, false, lp);
      top.clear();
      if (h.off == S) {
        top.emplace_back(lp[static_cast<size_t>(tokens.eos)], tokens.eos);  // all written: only the end
      } else {
        for (int64_t id : starts[h.off])
          if (x[id] > kPushedDown) top.emplace_back(lp[static_cast<size_t>(id)], id);
      }
      // The best `beam` (numpy's stable argsort of -lp: the lower id first on a tie).
      const size_t keep = (std::min)(o.beam, top.size());
      std::partial_sort(top.begin(), top.begin() + static_cast<std::ptrdiff_t>(keep), top.end(),
                        [](const auto& a, const auto& b) { return a.first > b.first || (a.first == b.first && a.second < b.second); });
      for (size_t r = 0; r < keep; ++r) {
        const double v = static_cast<double>(top[r].first);
        const int64_t id = top[r].second;
        if (v < -1e8) continue;
        if (id == tokens.eos) {
          std::string text;
          for (int64_t s : h.seq) text += tokens.text[static_cast<size_t>(s)];
          auto it = done_at.find(text);
          if (it == done_at.end()) {
            done_at.emplace(text, done.size());
            done.push_back({std::move(text), h.lp + v});
          } else {
            done[it->second].ln_p = log_add(done[it->second].ln_p, h.lp + v);
          }
        } else if (t + 1 < o.max_positions) {
          Hyp c{h.lp + v, h.seq, h.off + tokens.chars[static_cast<size_t>(id)].size(), j};
          c.seq.push_back(id);
          next.push_back(std::move(c));
        }
      }
    }
    std::stable_sort(next.begin(), next.end(), [](const Hyp& a, const Hyp& b) { return a.lp > b.lp; });
    if (next.size() > o.beam) next.resize(o.beam);
    beams = std::move(next);
    if (done.size() >= o.count) {
      std::vector<double> best;
      for (const auto& d : done) best.push_back(d.ln_p);
      std::sort(best.begin(), best.end(), std::greater<double>());
      if (beams.empty() || beams.front().lp < best[o.count - 1]) break;
    }
  }
  std::stable_sort(done.begin(), done.end(),
                   [](const ScoredSentence& a, const ScoredSentence& b) { return a.ln_p > b.ln_p; });
  if (done.size() > o.count) done.resize(o.count);
  return done;
}

std::vector<double> forced_beam(const ComposeTokens& tokens, const std::vector<std::vector<uint8_t>>& allowed,
                                const std::vector<std::vector<int>>& texts, const ComposeStep& step,
                                const ComposeSearchOptions& o) {
  const double nan = std::numeric_limits<double>::quiet_NaN();
  std::vector<double> out(texts.size(), nan);
  const size_t S = allowed.size(), V = tokens.chars.size(), G = texts.size();
  if (S == 0 || V == 0 || G == 0 || o.beam == 0 || o.max_positions == 0) return out;
  // The tokens by their first character, then for each text the tokens it may take with `off` syllables written:
  // its next characters, every one allowed at its slot (checked once for the whole text).
  size_t C = 0;
  for (const auto& chars : tokens.chars)
    for (int c : chars) C = (std::max)(C, static_cast<size_t>(c) + 1);
  std::vector<std::vector<int64_t>> by_first(C);
  for (size_t id = 0; id < V; ++id) {
    const auto& chars = tokens.chars[id];
    if (!chars.empty() && static_cast<int64_t>(id) != tokens.eos) by_first[static_cast<size_t>(chars[0])].push_back(static_cast<int64_t>(id));
  }
  struct Hyp {
    double lp;
    std::vector<int64_t> seq;
    size_t off;     // syllables written
    size_t parent;  // the hypothesis of the previous step
    size_t text;
  };
  std::vector<std::vector<std::vector<int64_t>>> starts(G);
  std::vector<Hyp> beams;
  for (size_t g = 0; g < G; ++g) {
    const std::vector<int>& t = texts[g];
    bool ok = t.size() == S;
    for (size_t i = 0; i < S && ok; ++i)
      ok = t[i] >= 0 && static_cast<size_t>(t[i]) < allowed[i].size() && allowed[i][static_cast<size_t>(t[i])];
    if (!ok) continue;
    starts[g].resize(S);
    for (size_t off = 0; off < S; ++off) {
      if (static_cast<size_t>(t[off]) >= C) continue;
      for (int64_t id : by_first[static_cast<size_t>(t[off])]) {
        const auto& chars = tokens.chars[static_cast<size_t>(id)];
        if (off + chars.size() <= S && std::equal(chars.begin(), chars.end(), t.begin() + static_cast<std::ptrdiff_t>(off)))
          starts[g][off].push_back(id);
      }
    }
    beams.push_back({0.0, {}, 0, 0, g});
  }
  std::vector<double> done(G, -std::numeric_limits<double>::infinity());
  std::vector<uint8_t> ended(G, 0);
  std::vector<float> logits, lp;
  std::vector<std::pair<float, int64_t>> top;
  for (size_t t = 0; t < o.max_positions && !beams.empty(); ++t) {
    const size_t N = beams.size();
    std::vector<int64_t> prev, rows;
    std::vector<size_t> parents;
    for (const Hyp& h : beams) {
      prev.push_back(h.seq.empty() ? 0 : h.seq.back());
      rows.push_back(static_cast<int64_t>((std::min)(h.off, S)));
      parents.push_back(h.parent);
    }
    if (!step(prev, static_cast<int64_t>(t), rows, parents, &logits) || logits.size() != N * V)
      return std::vector<double>(G, nan);
    std::vector<Hyp> next;
    for (size_t j = 0; j < N; ++j) {
      const Hyp& h = beams[j];
      const float* x = logits.data() + j * V;
      decoder_ln_softmax(x, V, false, lp);  // over every token, as compose
      top.clear();
      if (h.off == S) {
        top.emplace_back(lp[static_cast<size_t>(tokens.eos)], tokens.eos);
      } else {
        for (int64_t id : starts[h.text][h.off])
          if (x[id] > kPushedDown) top.emplace_back(lp[static_cast<size_t>(id)], id);
      }
      const size_t keep = (std::min)(o.beam, top.size());
      std::partial_sort(top.begin(), top.begin() + static_cast<std::ptrdiff_t>(keep), top.end(),
                        [](const auto& a, const auto& b) { return a.first > b.first || (a.first == b.first && a.second < b.second); });
      for (size_t r = 0; r < keep; ++r) {
        const double v = static_cast<double>(top[r].first);
        const int64_t id = top[r].second;
        if (v < -1e8) continue;
        if (id == tokens.eos) {
          done[h.text] = ended[h.text] ? log_add(done[h.text], h.lp + v) : h.lp + v;
          ended[h.text] = 1;
        } else if (t + 1 < o.max_positions) {
          Hyp c{h.lp + v, h.seq, h.off + tokens.chars[static_cast<size_t>(id)].size(), j, h.text};
          c.seq.push_back(id);
          next.push_back(std::move(c));
        }
      }
    }
    // Each text's best o.beam, in the order of their log p.
    std::stable_sort(next.begin(), next.end(), [](const Hyp& a, const Hyp& b) { return a.lp > b.lp; });
    std::vector<size_t> kept(G, 0);
    beams.clear();
    for (Hyp& h : next)
      if (kept[h.text]++ < o.beam) beams.push_back(std::move(h));
  }
  for (size_t g = 0; g < G; ++g)
    if (ended[g]) out[g] = done[g];
  return out;
}

double path_ln_p(const std::vector<ScoredSentence>& rows, const std::unordered_map<std::string, double>& others,
                 const std::string& text) {
  for (const auto& r : rows)
    if (r.text == text) return r.ln_p;
  const auto it = others.find(text);
  return it != others.end() ? it->second : std::numeric_limits<double>::quiet_NaN();
}

bool replaces_lead(double best_score, double lead_score, double margin) {
  return std::isfinite(lead_score) && std::isfinite(best_score) && best_score > lead_score + margin;
}

bool run_until_stale(size_t paths, const std::function<bool()>& stale, const std::function<bool(size_t)>& run) {
  for (size_t i = 0; i < paths; ++i) {
    if (stale && stale()) return false;
    if (!run(i)) return false;
  }
  return true;
}

std::vector<ScoredSentence> rerank_by_lm(std::vector<ScoredSentence> rows, const std::vector<double>& lm,
                                         double weight) {
  if (rows.size() < 2 || weight == 0.0 || lm.size() != rows.size()) return rows;
  for (size_t i = 0; i < rows.size(); ++i) rows[i].ln_p += weight * lm[i];
  std::stable_sort(rows.begin(), rows.end(),
                   [](const ScoredSentence& a, const ScoredSentence& b) { return a.ln_p > b.ln_p; });
  return rows;
}

DecoderComposer::DecoderComposer(const Reranker& model, const std::string& model_dir) : model_(model) {
  if (!model.composes_by_decoder() || !model.vocab()) throw std::runtime_error("the model does not compose by its decoder");
  const UnifiedVocab& vocab = *model.vocab();
  const BpeTokenizer& tok = model.tokenizer();
  tokens_ = compose_tokens(model_dir + "/tokenizer.json", vocab, tok.sep_id());
  prefix_ids_ = tok.encode(vocab.context_prefix());
  hant_tag_ = tok.encode("<zh-Hant>");
  // Traditional: ml.pinyin's readings (ml.jyutping's for jyutping units), without the Simplified-only characters
  // and the continuation mark.
  std::ifstream in(utf8_to_wide(model_dir + "/unified_vocab.json"));
  if (!in) throw std::runtime_error("cannot read " + model_dir + "/unified_vocab.json");
  const auto j = nlohmann::json::parse(in);
  hant_ok_.assign(vocab.char_count(), 1);
  if (j.contains("ml")) {
    const auto& ml = j["ml"];
    for (const auto& [name, table] : {std::pair{"pinyin", &hant_readings_}, std::pair{"jyutping", &jyutping_readings_}}) {
      if (!ml.contains(name)) continue;
      for (const auto& [c, readings] : ml[name].items()) {
        const int k = vocab.char_index(c);
        if (k < 0) continue;
        for (const auto& r : readings) (*table)[r.get<std::string>()].push_back(k);
      }
    }
    if (ml.contains("simp_only")) {
      for (const auto& c : ml["simp_only"]) {
        const int k = vocab.char_index(c.get<std::string>());
        if (k >= 0) hant_ok_[static_cast<size_t>(k)] = 0;
      }
    }
    const int cont = vocab.char_index(ml.value("cont", std::string()));
    if (cont >= 0) hant_ok_[static_cast<size_t>(cont)] = 0;
  }
}

ComposeInput DecoderComposer::sequence(const std::string& context, const std::vector<Unit>& units,
                                       ComposeLang lang) const {
  const BpeTokenizer& tok = model_.tokenizer();
  const UnifiedVocab& vocab = *model_.vocab();
  // A long context keeps the prefix and the text nearest the caret (Composer.encode).
  // A <mask> typed in the text is text, not a slot (as Reranker::build, NextWords::block).
  std::vector<int64_t> ctx = tok.encode(vocab.context_prefix() + replace_all(context, tok.mask_token(), " "));
  if (ctx.size() > kComposeContextTokens) {
    const size_t keep = kComposeContextTokens - (std::min)(kComposeContextTokens, prefix_ids_.size());
    std::vector<int64_t> cut(prefix_ids_);
    cut.insert(cut.end(), ctx.end() - static_cast<std::ptrdiff_t>(keep), ctx.end());
    ctx = std::move(cut);
  }
  ComposeInput in;
  in.lang = lang;
  in.ids.push_back(tok.cls_id());
  if (lang == ComposeLang::kTraditional) in.ids.insert(in.ids.end(), hant_tag_.begin(), hant_tag_.end());
  in.ids.insert(in.ids.end(), ctx.begin(), ctx.end());
  in.ids.push_back(tok.sep_id());
  in.unit_ids.assign(in.ids.size(), 0);
  const size_t n = (std::min)(units.size(), static_cast<size_t>((std::max)(0, vocab.max_slots())));
  for (size_t i = 0; i < n; ++i) {
    in.slots.push_back(static_cast<int64_t>(in.ids.size()));
    in.ids.push_back(tok.mask_id());
    in.unit_ids.push_back(vocab.unit_id(units[i]));
    in.units.push_back(units[i]);
  }
  in.ids.push_back(tok.sep_id());
  in.unit_ids.push_back(0);
  return in;
}

const UnifiedVocab& DecoderComposer::vocab() const { return *model_.vocab(); }

std::vector<std::vector<uint8_t>> DecoderComposer::masks(const ComposeInput& in) const {
  std::vector<std::vector<uint8_t>> out = reading_masks(in);
  apply_slot_filter(out, in.slot_filter);
  return out;
}

std::vector<std::vector<uint8_t>> DecoderComposer::reading_masks(const ComposeInput& in) const {
  const UnifiedVocab& vocab = *model_.vocab();
  if (in.lang == ComposeLang::kSimplified) return slot_masks(vocab, in.units, in.erhua);
  // 儿化 rows kept as they are (儿 or 兒)
  std::vector<std::vector<uint8_t>> out = slot_masks(vocab, in.units, in.erhua, in.lang == ComposeLang::kTraditional);
  for (size_t i = 0; i < in.units.size(); ++i) {
    if (i < 32 && (in.erhua & (1u << i))) continue;
    const Unit& u = in.units[i];
    std::vector<uint8_t> m(vocab.char_count(), 0);
    const bool full = u.kind == 'f' || u.kind == 'F';
    const auto& table = is_jyutping_kind(u.kind) ? jyutping_readings_ : hant_readings_;
    auto allow = [&](const std::vector<int>& chars) {
      for (int k : chars) m[static_cast<size_t>(k)] = hant_ok_[static_cast<size_t>(k)];
    };
    if (!u.syllables.empty()) {  // a set slot (fuzzy readings): the characters of any of its syllables
      for (const auto& syllable : u.syllables) {
        const auto it = table.find(syllable);
        if (it != table.end()) allow(it->second);
      }
    } else if (vocab.unit_id(u) > 0 && (full || u.kind == 'p' || u.kind == 'P')) {
      for (const auto& [syl, chars] : table) {
        if (full ? syl != u.text : syl.compare(0, u.text.size(), u.text) != 0) continue;
        allow(chars);
      }
    }
    out[i] = std::move(m);
  }
  return out;
}

namespace {

// A composition search's buffers: the hypotheses' keys and values (dk, dv in; pk, pv out), their slot rows, the
// context's cross keys and values tiled for them.
struct StepBuffers {
  std::vector<float> dk, dv, pk, pv, slot_x;
  TiledCross tiled;
};

// The composition encoder over `in`, checked; nullptr when it failed.
std::shared_ptr<const ComposeEncoded> encode_checked(const Reranker& model, const ComposeInput& in) {
  if (in.slots.empty() || in.units.size() != in.slots.size()) return nullptr;
  std::shared_ptr<const ComposeEncoded> enc = model.compose_encode(in.ids, in.unit_ids);
  if (!enc || enc->width <= 0 || enc->length != static_cast<int64_t>(in.ids.size()) ||
      enc->slot_states.size() != static_cast<size_t>(enc->length * enc->width))
    return nullptr;
  return enc;
}

// The search's model step (Composer.compose): each hypothesis' keys and values gathered from its parent's, its slot
// row (its next syllable's <mask>, or the final <eos> once all are written). compose and score_texts both run it.
ComposeStep model_step(const Reranker& model, const ComposeInput& in, const ComposeEncoded& enc, StepBuffers& b) {
  return [&model, &in, &enc, &b](const std::vector<int64_t>& prev, int64_t t, const std::vector<int64_t>& rows,
                                 const std::vector<size_t>& parents, std::vector<float>* logits) {
    const size_t S = in.slots.size(), W = static_cast<size_t>(enc.width);
    const int64_t L = model.next_layers(), H = model.next_heads(), D = model.next_head_dim();
    const int64_t N = static_cast<int64_t>(prev.size());
    if (t == 0) {
      b.dk.assign(static_cast<size_t>(L * N * H * D), 0.0f);  // the masked placeholder
      b.dv.assign(b.dk.size(), 0.0f);
    } else {
      // present_* (L, previous N, H, t + 1, D): the rows of the hypotheses that go on, in their order.
      const size_t per = static_cast<size_t>(H * (t + 1) * D);
      const size_t before = per == 0 ? 0 : b.pk.size() / (static_cast<size_t>(L) * per);
      b.dk.resize(static_cast<size_t>(L * N) * per);  // every value is copied over
      b.dv.resize(b.dk.size());
      for (int64_t l = 0; l < L; ++l) {
        for (int64_t m = 0; m < N; ++m) {
          const size_t parent = parents[static_cast<size_t>(m)];
          if (parent >= before) return false;
          const size_t src = (static_cast<size_t>(l) * before + parent) * per;
          const size_t dst = static_cast<size_t>(l * N + m) * per;
          std::copy_n(b.pk.begin() + static_cast<std::ptrdiff_t>(src), per, b.dk.begin() + static_cast<std::ptrdiff_t>(dst));
          std::copy_n(b.pv.begin() + static_cast<std::ptrdiff_t>(src), per, b.dv.begin() + static_cast<std::ptrdiff_t>(dst));
        }
      }
    }
    b.slot_x.resize(static_cast<size_t>(N) * W);
    for (int64_t m = 0; m < N; ++m) {
      const size_t r = static_cast<size_t>(rows[static_cast<size_t>(m)]);
      const size_t at = r < S ? static_cast<size_t>(in.slots[r]) : in.ids.size() - 1;
      std::copy_n(enc.slot_states.begin() + static_cast<std::ptrdiff_t>(at * W), W,
                  b.slot_x.begin() + static_cast<std::ptrdiff_t>(static_cast<size_t>(m) * W));
    }
    StepInputs extra;
    extra.slot_x = &b.slot_x;
    extra.tiled = &b.tiled;
    return model.next_step(enc.cross, prev, t, b.dk, b.dv, logits, &b.pk, &b.pv, extra);
  };
}

}  // namespace

std::vector<ScoredSentence> DecoderComposer::compose(const ComposeInput& in, const ComposeSearchOptions& o) const {
  const std::vector<std::vector<uint8_t>> allowed = masks(in);
  // An aux code that only characters outside the vocabulary have: known without running the model.
  if (has_unwritable_slot(allowed)) return {};
  const std::shared_ptr<const ComposeEncoded> enc = encode_checked(model_, in);
  if (!enc) return {};
  StepBuffers b;
  return constrained_beam(tokens_, allowed, model_step(model_, in, *enc, b), o);
}

std::vector<double> DecoderComposer::score_texts(const std::string& context, const ComposeInput& in,
                                                 const std::vector<std::string>& texts, const ComposeSearchOptions& o,
                                                 double lm_weight) const {
  const double nan = std::numeric_limits<double>::quiet_NaN();
  std::vector<double> out(texts.size(), nan);
  if (texts.empty()) return out;
  const UnifiedVocab& vocab = *model_.vocab();
  std::vector<std::vector<int>> chars;
  for (const auto& text : texts) {
    chars.emplace_back();
    for (const std::string& c : utf8_chars(text)) chars.back().push_back(vocab.char_index(c));
  }
  // No text the slots can spell (forced_beam's check): all NaN without running the encoder. 2026-12-09: the page's
  // sentences of other readings (你按照 on nian:zhao) are asked on every path read, and each ask encoded the path
  // again; on 52-80 letter inputs that was about a tenth of the model's time.
  const std::vector<std::vector<uint8_t>> allowed = masks(in);
  const bool any = std::any_of(chars.begin(), chars.end(), [&](const std::vector<int>& t) {
    if (t.size() != allowed.size()) return false;
    for (size_t i = 0; i < t.size(); ++i)
      if (t[i] < 0 || static_cast<size_t>(t[i]) >= allowed[i].size() || !allowed[i][static_cast<size_t>(t[i])])
        return false;
    return true;
  });
  if (!any) return out;
  const std::shared_ptr<const ComposeEncoded> enc = encode_checked(model_, in);
  if (!enc) return out;
  StepBuffers b;
  out = forced_beam(tokens_, allowed, chars, model_step(model_, in, *enc, b), o);
  if (lm_weight == 0.0) return out;
  // The language model's term for the texts scored (compose_lm's).
  std::vector<size_t> which;
  std::vector<std::string> scored;
  for (size_t i = 0; i < out.size(); ++i) {
    if (std::isnan(out[i])) continue;
    which.push_back(i);
    scored.push_back(texts[i]);
  }
  if (which.empty()) return out;
  const std::vector<double> lm = lm_score(context, scored);
  for (size_t k = 0; k < which.size(); ++k)
    out[which[k]] = lm.size() == which.size() ? out[which[k]] + lm_weight * lm[k] : nan;
  return out;
}

double DecoderComposer::score_text(const std::string& context, const ComposeInput& in, const std::string& text,
                                   const ComposeSearchOptions& o, double lm_weight) const {
  return score_texts(context, in, {text}, o, lm_weight)[0];
}

std::vector<double> DecoderComposer::lm_score(const std::string& context,
                                              const std::vector<std::string>& sentences) const {
  if (sentences.empty()) return {};
  const BpeTokenizer& tok = model_.tokenizer();
  // A <mask> typed in the text is text (as Reranker::build, NextWords::block).
  const std::vector<int64_t> ctx = tok.encode(replace_all(context, tok.mask_token(), " "));
  std::vector<int64_t> block{tok.cls_id()};
  block.insert(block.end(), ctx.end() - static_cast<std::ptrdiff_t>((std::min)(ctx.size(), kComposeLmContextTokens)),
               ctx.end());
  block.push_back(tok.sep_id());
  const std::shared_ptr<const ContextKV> kv = model_.next_context(block);
  if (!kv) return {};
  // The sentences' tokens as next words write them (the candidate tokenizer: no "▁" in front), all at once.
  std::vector<std::vector<int64_t>> seqs;
  size_t T = 0;
  for (const auto& s : sentences) {
    seqs.push_back(tok.encode_no_prepend(s));
    T = (std::max)(T, seqs.back().size());
  }
  const int64_t N = static_cast<int64_t>(seqs.size());
  const int64_t L = model_.next_layers(), H = model_.next_heads(), D = model_.next_head_dim();
  std::vector<double> total(seqs.size(), 0.0);
  std::vector<float> dk(static_cast<size_t>(L * N * H * D), 0.0f), dv(dk.size(), 0.0f), logits, pk, pv, lp;
  std::vector<int64_t> prev(seqs.size(), 0);
  TiledCross tiled;  // the context's cross keys and values for the N sentences, once
  StepInputs extra;
  extra.tiled = &tiled;
  for (size_t t = 0; t < T; ++t) {
    if (!model_.next_step(*kv, prev, static_cast<int64_t>(t), dk, dv, &logits, &pk, &pv, extra)) return {};
    const size_t V = logits.size() / seqs.size();
    for (size_t i = 0; i < seqs.size(); ++i) {
      if (t >= seqs[i].size()) {
        prev[i] = 0;
        continue;
      }
      const int64_t cur = seqs[i][t];
      if (cur < 0 || static_cast<size_t>(cur) >= V) return {};
      decoder_ln_softmax(logits.data() + i * V, V, true, lp);
      total[i] += static_cast<double>(lp[static_cast<size_t>(cur)]);
      prev[i] = cur;
    }
    dk.swap(pk);
    dv.swap(pv);
  }
  return total;
}

std::vector<ScoredSentence> DecoderComposer::compose_lm(const std::string& context, const ComposeInput& in,
                                                        const ComposeSearchOptions& o, double lm_weight) const {
  std::vector<ScoredSentence> rows = compose(in, o);
  if (rows.size() < 2 || lm_weight == 0.0) return rows;
  std::vector<std::string> texts;
  for (const auto& r : rows) texts.push_back(r.text);
  return rerank_by_lm(std::move(rows), lm_score(context, texts), lm_weight);
}

std::optional<std::vector<ScoredSentence>> DecoderComposer::compose_scored(const std::string& context,
                                                                           const ComposeInput& in,
                                                                           const ComposeSearchOptions& o,
                                                                           double lm_weight,
                                                                           const std::function<bool()>& stop) const {
  std::vector<ScoredSentence> rows = compose(in, o);
  if (rows.empty() || lm_weight == 0.0) return rows;
  if (stop && stop()) return std::nullopt;
  std::vector<std::string> texts;
  for (const auto& r : rows) texts.push_back(r.text);
  const std::vector<double> lm = lm_score(context, texts);
  if (rows.size() == 1) {  // compose_lm leaves it as composed; on score_texts' scale it has the term too
    if (lm.size() == 1) rows[0].ln_p += lm_weight * lm[0];
    return rows;
  }
  return rerank_by_lm(std::move(rows), lm, lm_weight);
}

}  // namespace laya
