// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
// zhen-feather-1206's composition encoder (Reranker::compose_encode, reranker.h): the one graph's is_compose branch
// over a whole composition sequence (decoder_composer.h DecoderComposer::sequence), no cache. The decoder steps
// that follow are next_step's (StepInputs::slot_x).
#include "reranker.h"

#include <onnxruntime_cxx_api.h>

namespace laya {

std::shared_ptr<const ComposeEncoded> Reranker::compose_encode(const std::vector<int64_t>& ids,
                                                               const std::vector<int64_t>& unit_ids) const {
  if (!compose_decoder_ || ids.empty() || ids.size() != unit_ids.size()) return nullptr;
  const int64_t n = static_cast<int64_t>(ids.size());
  std::vector<int64_t> in_ids = ids, in_units = unit_ids;
  // Both branch flags, always (a flag left out runs its default branch with the default inputs).
  bool is_step[1] = {false}, is_compose[1] = {true};
  const int64_t s_ids[2] = {1, n};
  std::vector<Ort::Value> in;
  in.push_back(Ort::Value::CreateTensor<bool>(*mem_, is_step, 1, nullptr, 0));
  in.push_back(Ort::Value::CreateTensor<bool>(*mem_, is_compose, 1, nullptr, 0));
  in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, in_ids.data(), in_ids.size(), s_ids, 2));
  in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, in_units.data(), in_units.size(), s_ids, 2));
  const char* in_names[4] = {"is_step", "is_compose", "input_ids", "unit_ids"};
  // cross k / v (decoder layers, 1, heads, n + the table's positions, head_dim), cross_mask (1, same),
  // slot_states (1, n, slot width).
  const char* out_names[4] = {"cross_k_out", "cross_v_out", "cross_mask_out", "slot_states"};
  try {
    auto out = session_->Run(Ort::RunOptions{nullptr}, in_names, in.data(), in.size(), out_names, 4);
    const auto ks = out[0].GetTensorTypeAndShapeInfo().GetShape();
    const auto vs = out[1].GetTensorTypeAndShapeInfo().GetShape();
    const auto ss = out[3].GetTensorTypeAndShapeInfo().GetShape();
    if (ks.size() != 5 || ks != vs || ks[0] != next_layers_ || ks[1] != 1 || ks[2] != next_heads_ || ks[3] < n ||
        ks[4] != next_head_dim_ || out[2].GetTensorTypeAndShapeInfo().GetElementCount() != static_cast<size_t>(ks[3]) ||
        ss.size() != 3 || ss[1] != n || ss[2] != slot_width_)
      return nullptr;
    auto e = std::make_shared<ComposeEncoded>();
    const size_t count = out[0].GetTensorTypeAndShapeInfo().GetElementCount();
    const float* k = out[0].GetTensorData<float>();
    const float* v = out[1].GetTensorData<float>();
    e->cross.cross_k.assign(k, k + count);
    e->cross.cross_v.assign(v, v + count);
    e->cross.cross_len = ks[3];
    const bool* m = out[2].GetTensorData<bool>();
    e->cross.cross_mask.assign(m, m + ks[3]);
    e->length = n;
    e->width = ss[2];
    const float* s = out[3].GetTensorData<float>();
    e->slot_states.assign(s, s + static_cast<size_t>(n * ss[2]));
    return e;
  } catch (const std::exception&) {
    return nullptr;
  }
}

}  // namespace laya
