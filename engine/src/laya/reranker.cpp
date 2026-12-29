// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include "reranker.h"

#include <windows.h>
#include <intrin.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <cstring>
#include <stdexcept>
#include <system_error>

#include <json.hpp>  // cxx-ime vendors nlohmann/json as third_party/nlohmann/json.hpp
#include <onnxruntime_cxx_api.h>
#include <dml_provider_factory.h>

#include "text_util.h"

namespace laya {

const char* const kInstructionsGuess = "Which candidate word most likely comes next after the text so far?";
const char* const kOneGraphFiles[kOneGraphFileCount] = {"laya.feather.onnx", "laya.one.next.slim.onnx",
                                                        "laya.one.next.w8.onnx",
                                                        "laya.one.w4.onnx", "laya.one.fused.int8g.onnx",
                                                        "laya.one.int8g.onnx"};
const char* const kNextHeadFile = "laya.next.head.w4.onnx";
const char* const kNextStepFile = "laya.next.step.w4.onnx";

namespace {

// The options of a run that may not be stopped.
const Ort::RunOptions& usual_options() {
  static const Ort::RunOptions options{nullptr};
  return options;
}

// Stops the runs made with options() at a given time: ONNX Runtime reads the flag before each node of the graph,
// and such a run throws.
class StopAt {
 public:
  explicit StopAt(std::chrono::steady_clock::time_point until) {
    // Being stopped is no error here, and writing it down as one takes about 1 ms; a real failure still throws.
    options_.SetRunLogSeverityLevel(ORT_LOGGING_LEVEL_FATAL);
    // A high resolution timer: the others only tick every 15.6 ms, more than the whole time asked for here.
    timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!timer_) timer_ = CreateWaitableTimerW(nullptr, FALSE, nullptr);  // Windows before 10 1803
    if (!timer_) return;
    const auto left = std::chrono::duration_cast<std::chrono::nanoseconds>(until - std::chrono::steady_clock::now());
    LARGE_INTEGER due;
    due.QuadPart = -(std::max)(left.count() / 100, 1LL);  // from now, in 100 ns
    if (SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE)) {
      RegisterWaitForSingleObject(&wait_, timer_, &StopAt::stop, &options_, INFINITE, WT_EXECUTEONLYONCE);
    }
  }
  ~StopAt() {
    if (wait_) UnregisterWaitEx(wait_, INVALID_HANDLE_VALUE);  // waits for a stop() already begun
    if (timer_) CloseHandle(timer_);
  }
  StopAt(const StopAt&) = delete;
  StopAt& operator=(const StopAt&) = delete;
  const Ort::RunOptions& options() const { return options_; }

 private:
  static void CALLBACK stop(void* options, BOOLEAN) { static_cast<Ort::RunOptions*>(options)->SetTerminate(); }

  Ort::RunOptions options_;
  HANDLE timer_ = nullptr;
  HANDLE wait_ = nullptr;
};

std::string guess_state(const std::string& context) { return "已输入的上文: " + context; }

// The load note is UTF-8, but MSVC builds filesystem_error / system_error messages in the ANSI code
// page (paths included), so a cache folder with Chinese characters turned into mojibake (issue #55,
// B3). Such errors are told by their code and our own UTF-8 path; other messages (ONNX Runtime's,
// UTF-8 already) go in as they are, decoded from the ANSI code page only when they are not UTF-8.
std::string load_error_note(const std::exception& e) {
  if (const auto* fs_error = dynamic_cast<const std::filesystem::filesystem_error*>(&e)) {
    std::string note = "filesystem error " + std::to_string(fs_error->code().value());
    if (!fs_error->path1().empty()) note += " at " + wide_to_utf8(fs_error->path1().wstring());
    if (!fs_error->path2().empty()) note += " -> " + wide_to_utf8(fs_error->path2().wstring());
    return note;
  }
  if (const auto* sys_error = dynamic_cast<const std::system_error*>(&e)) {
    return "system error " + std::to_string(sys_error->code().value());
  }
  const char* what = e.what();
  const int size = what ? static_cast<int>(std::strlen(what)) : 0;
  if (size == 0) return "unknown error";
  if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, what, size, nullptr, 0) > 0) return what;
  const int wide_size = MultiByteToWideChar(CP_ACP, 0, what, size, nullptr, 0);
  if (wide_size <= 0) return "unreadable error message";
  std::wstring wide(static_cast<size_t>(wide_size), L'\0');
  MultiByteToWideChar(CP_ACP, 0, what, size, &wide[0], wide_size);
  return wide_to_utf8(wide);
}

// ---- Prepacked model cache ----
//
// ONNX Runtime packs every MatMulInteger weight into the layout its kernels want (MLAS, per
// instruction set) when a session is created, and keeps the packed copies on the heap: about
// 200 MB of private memory for this model. With session.save_external_prepacked_constant_initializers
// it can instead write the optimized model with the packed weights into an external data file,
// which later sessions map read-only. The layout depends on the CPU and the ORT version, so the
// copy is built on the user's machine on first start and keyed by model file, ORT version and CPU.

Ort::SessionOptions session_options(const RerankerOptions& opt) {
  Ort::SessionOptions so;
  so.SetIntraOpNumThreads(opt.intra_threads);
  so.SetInterOpNumThreads(1);
  // Stop idle workers between keystrokes and while the encoder runs on the NPU.
  if (opt.stop_spinning) so.AddConfigEntry("session.force_spinning_stop", "1");
  so.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
  // Errors only: laya.feather.onnx's inputs are overridable initializers (each with a small default), which
  // ONNX Runtime would otherwise warn about one line each at every load.
  so.SetLogSeverityLevel(3);
  return so;
}

std::string cache_key(const std::filesystem::path& model, const std::filesystem::path& tokenizer) {
  std::error_code ec;
  std::string id;
  for (const auto& file : {model, tokenizer}) {
    id += wide_to_utf8(file.filename().wstring());
    id += '|' + std::to_string(std::filesystem::file_size(file, ec));
    id += '|' + std::to_string(std::filesystem::last_write_time(file, ec).time_since_epoch().count()) + '|';
  }
  id += Ort::GetVersionString();
  int r[4];
  for (int leaf : {static_cast<int>(0x80000002), static_cast<int>(0x80000003), static_cast<int>(0x80000004)}) {
    __cpuid(r, leaf);  // brand string
    id.append(reinterpret_cast<const char*>(r), sizeof(r));
  }
  __cpuidex(r, 7, 0);  // AVX2 / AVX-512 / VNNI / AMX feature bits
  id.append(reinterpret_cast<const char*>(r), sizeof(r));
  __cpuid(r, 1);  // ecx, edx feature bits (ebx holds the APIC id, which differs per core)
  id.append(reinterpret_cast<const char*>(r + 2), 2 * sizeof(int));
  uint64_t h = 1469598103934665603ull;  // FNV-1a
  for (unsigned char c : id) {
    h ^= c;
    h *= 1099511628211ull;
  }
  char buf[17];
  std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(h));
  return buf;
}

// Writes <dir>/laya.onnx + laya.data (the prepacked weights) by creating a throw-away session
// that saves its optimized model. Built in a temporary directory and moved into place (laya.onnx
// last: its presence means the cache is complete), so a crash or a full disk never leaves a
// half-written cache behind.
void build_prepacked_model(Ort::Env& env, const RerankerOptions& opt, const std::wstring& model_path,
                           const std::filesystem::path& dir) {
  const std::filesystem::path tmp = dir.wstring() + L".tmp";
  std::error_code ec;
  std::filesystem::remove_all(tmp, ec);
  std::filesystem::create_directories(tmp);
  {
    Ort::SessionOptions so = session_options(opt);
    so.SetOptimizedModelFilePath((tmp / L"laya.onnx").c_str());
    so.AddConfigEntry("session.optimized_model_external_initializers_file_name", "laya.data");
    so.AddConfigEntry("session.optimized_model_external_initializers_min_size_in_bytes", "4096");
    so.AddConfigEntry("session.save_external_prepacked_constant_initializers", "1");
    Ort::Session saver(env, model_path.c_str(), so);  // the files are written during construction
  }
  std::filesystem::create_directories(dir);
  std::filesystem::rename(tmp / L"laya.data", dir / L"laya.data");
  std::filesystem::rename(tmp / L"laya.onnx", dir / L"laya.onnx");
  std::filesystem::remove_all(tmp, ec);
}

// DirectML (laya.device): one fixed shape (see RerankerOptions::gpu_device). The DirectML
// provider wants no memory pattern and sequential execution.
Ort::SessionOptions gpu_session_options(int device) {
  Ort::SessionOptions so;
  so.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
  so.DisableMemPattern();
  so.SetExecutionMode(ExecutionMode::ORT_SEQUENTIAL);
  so.AddFreeDimensionOverrideByName("batch_size", 1);
  so.AddFreeDimensionOverrideByName("seq_len", kGpuSequenceLength);
  so.AddFreeDimensionOverrideByName("num_markers", kGpuMarkers);
  so.AddFreeDimensionOverrideByName("num_slots", kGpuSlots);
  const OrtDmlApi* dml = nullptr;
  Ort::ThrowOnError(Ort::GetApi().GetExecutionProviderApi("DML", ORT_API_VERSION,
                                                          reinterpret_cast<const void**>(&dml)));
  if (!dml) throw std::runtime_error("ONNX Runtime has no DirectML provider");
  Ort::ThrowOnError(dml->SessionOptionsAppendExecutionProvider_DML(so, device));
  return so;
}

std::vector<char> read_file(const std::wstring& path) {
  std::ifstream in(std::filesystem::path(path), std::ios::binary);
  if (!in) throw std::runtime_error("cannot read the model file");
  return std::vector<char>(std::istreambuf_iterator<char>(in), {});
}

// Deletes caches for other keys (an older model, ORT version or CPU) under root.
void remove_stale_caches(const std::filesystem::path& root, const std::string& keep) {
  std::error_code ec;
  for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
    if (!entry.is_directory(ec)) continue;
    if (entry.path().filename().wstring() == utf8_to_wide(keep)) continue;
    std::filesystem::remove_all(entry.path(), ec);
  }
}

// An input, or an overridable initializer: the next-word one graph gives every input a small
// default, so ONNX Runtime lists them there and not among the inputs (fed by name the same way).
bool has_input(const Ort::Session& session, const char* name) {
  Ort::AllocatorWithDefaultOptions alloc;
  for (size_t i = 0, n = session.GetInputCount(); i < n; ++i) {
    if (std::string(session.GetInputNameAllocated(i, alloc).get()) == name) return true;
  }
  for (size_t i = 0, n = session.GetOverridableInitializerCount(); i < n; ++i) {
    if (std::string(session.GetOverridableInitializerNameAllocated(i, alloc).get()) == name) return true;
  }
  return false;
}

// An input's shape (free dimensions as -1; an overridable initializer's: its default's); empty
// when the graph has no such input.
std::vector<int64_t> input_shape(const Ort::Session& session, const char* name) {
  Ort::AllocatorWithDefaultOptions alloc;
  for (size_t i = 0, n = session.GetInputCount(); i < n; ++i) {
    if (std::string(session.GetInputNameAllocated(i, alloc).get()) == name)
      return session.GetInputTypeInfo(i).GetTensorTypeAndShapeInfo().GetShape();
  }
  for (size_t i = 0, n = session.GetOverridableInitializerCount(); i < n; ++i) {
    if (std::string(session.GetOverridableInitializerNameAllocated(i, alloc).get()) == name)
      return session.GetOverridableInitializerTypeInfo(i).GetTensorTypeAndShapeInfo().GetShape();
  }
  return {};
}

// zhen-feather-1127's ctx_tail: the context block's tokens at n - 3 and n - 2 (the last two before its
// <eos>), -1 for one the block does not have.
std::vector<int64_t> context_tail(const std::vector<int64_t>& block) {
  const size_t n = block.size();
  return {n >= 3 ? block[n - 3] : -1, n >= 2 ? block[n - 2] : -1};
}

bool has_output(const Ort::Session& session, const char* name) {
  Ort::AllocatorWithDefaultOptions alloc;
  for (size_t i = 0, n = session.GetOutputCount(); i < n; ++i) {
    if (std::string(session.GetOutputNameAllocated(i, alloc).get()) == name) return true;
  }
  return false;
}

// ln softmax of x over the characters `ok` allows (-1e4 for the others).
void masked_ln_softmax(const float* x, size_t C, const std::vector<uint8_t>& ok, std::vector<float>& lp) {
  const size_t n = std::min(C, ok.size());
  float mx = -1e30f;
  for (size_t k = 0; k < n; ++k)
    if (ok[k] && x[k] > mx) mx = x[k];
  double sum = 0.0;
  for (size_t k = 0; k < n; ++k)
    if (ok[k]) sum += std::exp(static_cast<double>(x[k] - mx));
  const float lse = mx + static_cast<float>(std::log((std::max)(sum, 1e-30)));
  lp.assign(C, -1e4f);
  for (size_t k = 0; k < n; ++k)
    if (ok[k]) lp[k] = x[k] - lse;
}

}  // namespace

size_t clear_reshape_allowzero(std::vector<char>& model) {
  // AttributeProto: name (field 1) = "allowzero", then i (field 3, varint) = 1.
  static const char kPattern[] = {0x0a, 0x09, 'a', 'l', 'l', 'o', 'w', 'z', 'e', 'r', 'o', 0x18, 0x01};
  const size_t n = sizeof(kPattern);
  size_t cleared = 0;
  for (auto it = model.begin();
       (it = std::search(it, model.end(), kPattern, kPattern + n)) != model.end(); it += n) {
    *(it + n - 1) = 0;
    ++cleared;
  }
  return cleared;
}

Reranker::Reranker(const RerankerOptions& opt) {
  const std::string tokenizer_path = opt.model_dir + "/tokenizer.json";
  const std::wstring model_path = utf8_to_wide(opt.model_dir + "/" + opt.onnx_file);
  std::filesystem::path root, dir;  // the cache: <cache_dir>/<key>/
  std::string key;
  if (!opt.cache_dir.empty()) {
    root = utf8_to_wide(opt.cache_dir);
    key = cache_key(model_path, utf8_to_wide(tokenizer_path));
    dir = root / utf8_to_wide(key);
  }

  // The tokenizer's compact image: mapped from the cache when present, else built from the JSON
  // (and written there for the next start).
  tok_ = std::make_unique<BpeTokenizer>(tokenizer_path,
                                        dir.empty() ? std::string() : wide_to_utf8((dir / L"tokenizer.bin").wstring()));
  load_note_ = tok_->mapped() ? "tokenizer mapped; " : "tokenizer built from json; ";

  std::ifstream cf(utf8_to_wide(opt.model_dir + "/rl_agent_config.json"));
  if (cf) {
    auto cfg = nlohmann::json::parse(cf);
    max_len_ = cfg.value("max_len", max_len_);
    head_max_len_ = cfg.value("head_max_len", head_max_len_);
  }

  env_ = std::make_unique<Ort::Env>(ORT_LOGGING_LEVEL_WARNING, "laya");
  env_->DisableTelemetryEvents();
  // A unified model (unified_vocab.json beside it) is not served from the prepacked cache:
  // ONNX Runtime (1.23 / 1.24) saves its prepacked weights but the saved graph then crashes on
  // its first run (bench export_unified.py: the continuation head's layers with an int8
  // embedding Gather). Its weights are packed on the heap instead (~100 MB of private memory).
  std::error_code vocab_ec;
  const bool unified_files = std::filesystem::exists(
      std::filesystem::path(utf8_to_wide(opt.model_dir)) / L"unified_vocab.json", vocab_ec);
  std::string one_file;  // the one graph on the CPU
  for (const char* f : kOneGraphFiles) {
    if (opt.gpu_device >= 0 || !opt.context_cache || !unified_files || !one_file.empty()) break;
    if (std::filesystem::exists(std::filesystem::path(utf8_to_wide(opt.model_dir)) / utf8_to_wide(f), vocab_ec))
      one_file = f;
  }
  if (!one_file.empty()) {
    // Only a graph with both heads and the ctx-first format (the block is the context alone);
    // any other (a choice-only one graph) leaves the whole graph to run.
    try {
      std::ifstream vf(std::filesystem::path(utf8_to_wide(opt.model_dir)) / L"unified_vocab.json");
      if (nlohmann::json::parse(vf).value("choice_format", std::string()) != "ctx-first")
        throw std::runtime_error("not the ctx-first format");
      session_ = std::make_unique<Ort::Session>(*env_, utf8_to_wide(opt.model_dir + "/" + one_file).c_str(),
                                                session_options(opt));
      // past_enc_k (encoder layers, 1, heads, past, head_dim), past_choice_k (head layers, ...).
      const auto enc = input_shape(*session_, "past_enc_k");
      const auto head = input_shape(*session_, "past_choice_k");
      // Composition by a continuation head (slot_pos in, char_logits out), or zhen-feather-1206's by the decoder: the
      // composition encoder (is_compose; slot_states out) and the decoder's composition step (dec_comp, slot_x).
      const auto slot_x = input_shape(*session_, "slot_x");
      const bool compose_decoder = has_input(*session_, "is_compose") && has_input(*session_, "dec_comp") &&
                                   slot_x.size() == 2 && slot_x[1] > 0 && has_output(*session_, "slot_states");
      if (enc.size() != 5 || head.size() != 5 || enc[0] <= 0 || head[0] <= 0 || enc[2] <= 0 || enc[4] <= 0 ||
          head[2] != enc[2] || head[4] != enc[4] || !has_input(*session_, "past_mask") ||
          !has_input(*session_, "unit_ids") ||
          !((has_input(*session_, "slot_pos") && has_output(*session_, "char_logits")) || compose_decoder))
        throw std::runtime_error("not a one graph with both heads");
      enc_layers_ = enc[0];
      head_layers_ = head[0];
      heads_ = enc[2];
      head_dim_ = enc[4];
      if (!has_output(*session_, "present_enc_k")) {
        if (!has_output(*session_, "present_3")) throw std::runtime_error("no present outputs");
        static const char* const numbered[4] = {"present_0", "present_1", "present_2", "present_3"};
        for (int i = 0; i < 4; ++i) present_names_[i] = numbered[i];
      }
      // The next-word decoder (export_flash_next.py): dec_past_k (layers, N, heads, past, head_dim).
      // zhen-feather-1127: no need_cross (context mode always gives the cross keys, values and mask).
      ctx_tail_ = has_input(*session_, "ctx_tail");
      const auto dec = input_shape(*session_, "dec_past_k");
      if (has_input(*session_, "is_step") &&
          (has_input(*session_, "need_cross") || (ctx_tail_ && has_output(*session_, "cross_mask_out"))) &&
          dec.size() == 5 && dec[0] > 0 && dec[2] > 0 && dec[4] > 0 && has_output(*session_, "cross_k_out")) {
        next_graph_ = true;
        next_layers_ = dec[0];
        next_heads_ = dec[2];
        next_head_dim_ = dec[4];
      }
      // A Lite one graph (its encoder's hidden states out): the decoder as two graphs beside it.
      const std::filesystem::path model_root(utf8_to_wide(opt.model_dir));
      if (!next_graph_ && has_output(*session_, "hidden") &&
          std::filesystem::exists(model_root / utf8_to_wide(kNextHeadFile), vocab_ec) &&
          std::filesystem::exists(model_root / utf8_to_wide(kNextStepFile), vocab_ec)) {
        auto head = std::make_unique<Ort::Session>(*env_, (model_root / utf8_to_wide(kNextHeadFile)).c_str(),
                                                   session_options(opt));
        auto step = std::make_unique<Ort::Session>(*env_, (model_root / utf8_to_wide(kNextStepFile)).c_str(),
                                                   session_options(opt));
        const auto past = input_shape(*step, "past_k");  // (layers, N, heads, past, head_dim)
        if (past.size() == 5 && past[0] > 0 && past[2] > 0 && past[4] > 0 && has_input(*head, "hidden") &&
            has_input(*head, "input_ids") && has_output(*head, "cross_mask") && has_input(*step, "cross_mask") &&
            has_output(*step, "present_k")) {
          next_head_ = std::move(head);
          next_step_ = std::move(step);
          next_graph_ = true;
          next_layers_ = past[0];
          next_heads_ = past[2];
          next_head_dim_ = past[4];
        } else {
          load_note_ += std::string(kNextHeadFile) + " / " + kNextStepFile + " not used (inputs); ";
        }
      }
      // zhen-feather-1206: its decoder (the one graph's step) composes, and has the Chinese word-list start (dec_word).
      compose_decoder_ = compose_decoder && next_graph_ && !next_head_;
      slot_width_ = compose_decoder_ ? slot_x[1] : 0;
      dec_word_input_ = next_graph_ && !next_head_ && has_input(*session_, "dec_word");
      one_ = true;
      load_note_ += one_file + " with the context's cache" +
                    std::string(next_head_ ? " and the next-word decoder graphs"
                                : next_graph_ ? " and the next-word decoder" : "") +
                    std::string(compose_decoder_ ? " and the composition decoder" : "") +
                    ", weights packed on the heap";
    } catch (const std::exception& e) {
      session_.reset();
      load_note_ += one_file + " not used (" + load_error_note(e) + "); ";
    }
  }
  if (one_) {
    // the one graph, loaded above
  } else if (opt.gpu_device >= 0) {
    // The prepacked cache is a CPU layout; the card gets the model as it is, patched in memory.
    std::vector<char> model = read_file(model_path);
    clear_reshape_allowzero(model);
    session_ = std::make_unique<Ort::Session>(*env_, model.data(), model.size(),
                                              gpu_session_options(opt.gpu_device));
    gpu_ = true;
    max_len_ = (std::min)(max_len_, kGpuSequenceLength);
    load_note_ += "DirectML device " + std::to_string(opt.gpu_device);
  } else if (!dir.empty() && unified_files) {
    load_note_ += "prepacked cache not used (unified model); ";
  } else if (!dir.empty()) {
    const std::filesystem::path cached = dir / L"laya.onnx";
    std::error_code ec;
    try {
      if (!std::filesystem::exists(cached, ec)) {
        const auto t0 = std::chrono::steady_clock::now();
        build_prepacked_model(*env_, opt, model_path, dir);
        load_note_ += "prepacked cache built in " +
                     std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                                        std::chrono::steady_clock::now() - t0).count()) +
                     " ms; ";
      }
      remove_stale_caches(root, key);
      session_ = std::make_unique<Ort::Session>(*env_, cached.c_str(), session_options(opt));
      load_note_ += "prepacked weights mapped from " + wide_to_utf8(cached.wstring());
    } catch (const std::exception& e) {
      // Unwritable cache directory, full disk, or a cache ORT rejects: use the model as it is.
      session_.reset();
      std::filesystem::remove(cached, ec);
      std::filesystem::remove(dir / L"laya.data", ec);
      load_note_ += std::string("prepacked cache unusable (") + load_error_note(e) + "); ";
    }
  }
  if (!session_) {
    session_ = std::make_unique<Ort::Session>(*env_, model_path.c_str(), session_options(opt));
    load_note_ += "weights packed on the heap";
  }
  mem_ = std::make_unique<Ort::MemoryInfo>(Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault));
  try {
    Ort::AllocatorWithDefaultOptions allocator;
    graph_name_ = session_->GetModelMetadata().GetGraphNameAllocated(allocator).get();
  } catch (const Ort::Exception&) {
    graph_name_.clear();
  }
  if (!opt.encoder_device.empty()) {
    if (one_ && one_file == "laya.feather.onnx" && compose_decoder_ && ctx_tail_)
      load_encoder(opt);
    else
      load_note_ += "; CPU (unsupported encoder)";
  }

  // A unified model reads the typed input as slots; its vocabulary (units, characters) comes
  // with it. A model without that input is the plain choice model.
  slots_input_ = has_input(*session_, "unit_ids");
  slot_pos_input_ = has_input(*session_, "slot_pos");
  char_logits_output_ = has_output(*session_, "char_logits");
  if (slots_input_) {
    vocab_ = std::make_unique<UnifiedVocab>(opt.model_dir + "/unified_vocab.json");
    context_prefix_ids_ = tok_->encode(vocab_->context_prefix());
    load_note_ += "; unified model (" + std::to_string(vocab_->char_count()) + " characters)";
    if (!char_logits_output_ && !has_output(*session_, "memory")) load_note_ += "; choice head only";
    // A decoder model: its decoder graph beside it, on the CPU (a few small calls per character).
    memory_output_ = has_output(*session_, "memory");
    if (memory_output_ && !vocab_->decoder_file().empty()) {
      const std::wstring decoder_path = utf8_to_wide(opt.model_dir + "/" + vocab_->decoder_file());
      std::error_code dec_ec;
      if (std::filesystem::exists(std::filesystem::path(decoder_path), dec_ec)) {
        decoder_ = std::make_unique<Ort::Session>(*env_, decoder_path.c_str(), session_options(opt));
        load_note_ += "; decoder " + vocab_->decoder_file();
        const std::string& memory_file = vocab_->decoder_memory_file();
        const std::string& step_file = vocab_->decoder_step_file();
        const std::wstring memory_path = utf8_to_wide(opt.model_dir + "/" + memory_file);
        const std::wstring step_path = utf8_to_wide(opt.model_dir + "/" + step_file);
        if (!memory_file.empty() && !step_file.empty() &&
            std::filesystem::exists(std::filesystem::path(memory_path), dec_ec) &&
            std::filesystem::exists(std::filesystem::path(step_path), dec_ec)) {
          decoder_memory_ = std::make_unique<Ort::Session>(*env_, memory_path.c_str(), session_options(opt));
          decoder_step_ = std::make_unique<Ort::Session>(*env_, step_path.c_str(), session_options(opt));
          load_note_ += " (KV cache: " + memory_file + ", " + step_file + ")";
        }
      } else {
        load_note_ += "; decoder file missing: " + vocab_->decoder_file();
      }
    }
  }

  head_ids_ = tok_->encode(std::string("choice question: ") +
                           replace_all(kInstructionsGuess, tok_->mask_token(), " "));
  // A card that loads the model can still fail to run it (driver, unsupported operator): find
  // out now, while the caller can still fall back to the CPU. Also compiles the graph.
  if (gpu_ && score("", "", {"a", "b"}).size() != 2) throw std::runtime_error("DirectML run failed");
}

Reranker::~Reranker() = default;

Sequence Reranker::build(const std::string& context, const std::string& pinyin,
                         const std::vector<std::string>& candidates, Task task) const {
  std::vector<Unit> units;
  if (task == Task::kEnglish && vocab_) units = letter_units(pinyin, static_cast<size_t>(vocab_->max_slots()));
  return build(context, candidates, units);
}

Sequence Reranker::build(const std::string& context, const std::vector<std::string>& candidates,
                         const std::vector<Unit>& units) const {
  const std::vector<int64_t>& head_ids = head_ids_;
  const auto& tok = *tok_;
  const std::string& mask = tok.mask_token();
  if (vocab_ && vocab_->context_first()) {
    // student2.Encoder2.choice: [CLS] context tail [SEP] slots [SEP] [MASK] " c" ... [SEP]; the compact
    // format (UnifiedVocab::choice_compact): [CLS] context tail [SEP] slots [SEP] c ... [SEP], each
    // candidate without the leading "▁" and marked at its first token.
    const bool compact = vocab_->choice_compact();
    Sequence seq;
    seq.ids.push_back(tok.cls_id());
    const auto ctx = tok.encode(replace_all(context, mask, " "));
    const size_t keep = (std::min)(ctx.size(), static_cast<size_t>(vocab_->choice_context_tokens()));
    seq.ids.insert(seq.ids.end(), ctx.end() - static_cast<std::ptrdiff_t>(keep), ctx.end());
    seq.ids.push_back(tok.sep_id());
    append_slots(seq, units);
    for (const auto& c : candidates) {
      auto t = compact ? tok.encode_no_prepend(replace_all(c, mask, " ")) : tok.encode(replace_all(" " + c, mask, " "));
      if (t.size() > static_cast<size_t>(vocab_->choice_candidate_tokens()))
        t.resize(static_cast<size_t>(vocab_->choice_candidate_tokens()));
      if (compact && t.empty()) t.push_back(tok.unk_id());
      seq.markers.push_back(static_cast<int64_t>(seq.ids.size()));
      if (!compact) seq.ids.push_back(tok.mask_id());
      seq.ids.insert(seq.ids.end(), t.begin(), t.end());
    }
    seq.ids.push_back(tok.sep_id());
    seq.units.resize(seq.ids.size(), 0);
    return seq;
  }
  // build_head: 每个选项 = [MASK] + encode(" " + "key: value")[:48], 这里 value 就是候选本身。
  std::vector<std::vector<int64_t>> opt_ids;
  size_t opt_total = 0;
  for (const auto& c : candidates) {
    std::string text = replace_all(" " + c + ": " + c, mask, " ");
    auto t = tok.encode(text);
    if (t.size() > 48) t.resize(48);
    std::vector<int64_t> o{tok.mask_id()};
    o.insert(o.end(), t.begin(), t.end());
    opt_total += o.size();
    opt_ids.push_back(std::move(o));
  }
  long opt_budget = static_cast<long>(head_max_len_) - static_cast<long>(opt_total);
  if (opt_budget < 16) {  // 选项太长时每个选项截断到同样长度
    const long n_opts = static_cast<long>(std::max<size_t>(1, opt_ids.size()));
    const size_t per = static_cast<size_t>(std::max<long>(4, (head_max_len_ - 16) / n_opts));
    opt_total = 0;
    for (auto& o : opt_ids) {
      if (o.size() > per) o.resize(per);
      opt_total += o.size();
    }
    opt_budget = static_cast<long>(head_max_len_) - static_cast<long>(opt_total);
  }
  size_t head_keep = static_cast<size_t>(std::max<long>(8, opt_budget));

  Sequence seq;
  seq.ids.push_back(tok.cls_id());
  seq.ids.insert(seq.ids.end(), head_ids.begin(), head_ids.begin() + std::min(head_keep, head_ids.size()));
  seq.ids.push_back(tok.sep_id());
  for (const auto& o : opt_ids) {
    seq.markers.push_back(static_cast<int64_t>(seq.ids.size()));
    seq.ids.insert(seq.ids.end(), o.begin(), o.end());
  }
  seq.ids.push_back(tok.sep_id());

  // build_sequence: 状态放在选项之后, 按剩余空间截断, 最后补 [SEP]。The slots that follow
  // (unified_common.Encoder.choice) take their own room: the state is cut to leave it.
  const size_t slot_room = vocab_ && !units.empty()
                               ? std::min(units.size(), static_cast<size_t>(vocab_->max_slots())) + 1
                               : 0;
  auto state_ids = tok.encode(replace_all(guess_state(context), mask, " "));
  long room = std::max<long>(0, static_cast<long>(max_len_) - static_cast<long>(seq.ids.size()) - 1 -
                                    static_cast<long>(slot_room));
  if (static_cast<long>(state_ids.size()) > room) state_ids.resize(static_cast<size_t>(room));
  seq.ids.insert(seq.ids.end(), state_ids.begin(), state_ids.end());
  seq.ids.push_back(tok.sep_id());
  if (seq.ids.size() > static_cast<size_t>(max_len_)) seq.ids.resize(max_len_);
  seq.markers.erase(std::remove_if(seq.markers.begin(), seq.markers.end(),
                                   [&](int64_t m) { return m >= max_len_; }),
                    seq.markers.end());
  if (slot_room) append_slots(seq, units);
  return seq;
}

void Reranker::append_slots(Sequence& seq, const std::vector<Unit>& units) const {
  seq.units.assign(seq.ids.size(), 0);
  const size_t n = std::min(units.size(), static_cast<size_t>(vocab_->max_slots()));
  for (size_t i = 0; i < n; ++i) {
    seq.slots.push_back(static_cast<int64_t>(seq.ids.size()));
    seq.ids.push_back(tok_->mask_id());
    seq.units.push_back(vocab_->unit_id(units[i]));
  }
  seq.ids.push_back(tok_->sep_id());
  seq.units.push_back(0);
}

std::vector<float> Reranker::score(const std::string& context, const std::string& pinyin,
                                   const std::vector<std::string>& candidates, Task task) const {
  std::vector<Unit> units;
  if (task == Task::kEnglish && vocab_) units = letter_units(pinyin, static_cast<size_t>(vocab_->max_slots()));
  return score(context, candidates, units);
}

std::vector<float> Reranker::score(const std::string& context, const std::vector<std::string>& candidates,
                                   const std::vector<Unit>& units, Time until) const {
  if (candidates.empty()) return {};
  Sequence seq = build(context, candidates, units);
  // The card's fixed length: drop the oldest context until the sequence fits (build() would cut
  // the newest text, right before the caret, instead).
  for (size_t chars = utf8_length(context); gpu_ && seq.ids.size() >= static_cast<size_t>(max_len_) && chars > 0;) {
    chars -= (std::min)(chars, (std::max)(size_t{8}, chars / 4));
    seq = build(utf8_tail(context, chars), candidates, units);
  }
  return score(seq, until);
}

Sequence Reranker::build_hant(const std::string& context, const std::string& typed,
                              const std::vector<std::string>& candidates) const {
  Sequence seq;
  if (!has_hant_choice()) return seq;
  const auto& tok = *tok_;
  const std::string& mask = tok.mask_token();
  seq.ids.push_back(tok.cls_id());
  const auto tag = tok.encode("<zh-Hant>");
  seq.ids.insert(seq.ids.end(), tag.begin(), tag.end());
  const auto ctx = tok.encode(replace_all(context, mask, " "));
  const size_t keep = (std::min)(ctx.size(), static_cast<size_t>(vocab_->choice_context_tokens()));
  seq.ids.insert(seq.ids.end(), ctx.end() - static_cast<std::ptrdiff_t>(keep), ctx.end());
  seq.ids.push_back(tok.sep_id());
  auto typed_ids = tok.encode(replace_all(typed, mask, " "));
  if (typed_ids.size() > kHantTypedTokens) typed_ids.resize(kHantTypedTokens);
  seq.ids.insert(seq.ids.end(), typed_ids.begin(), typed_ids.end());
  seq.ids.push_back(tok.sep_id());
  for (const auto& c : candidates) {  // as build's compact format
    auto t = tok.encode_no_prepend(replace_all(c, mask, " "));
    if (t.size() > static_cast<size_t>(vocab_->choice_candidate_tokens()))
      t.resize(static_cast<size_t>(vocab_->choice_candidate_tokens()));
    if (t.empty()) t.push_back(tok.unk_id());
    seq.markers.push_back(static_cast<int64_t>(seq.ids.size()));
    seq.ids.insert(seq.ids.end(), t.begin(), t.end());
  }
  seq.ids.push_back(tok.sep_id());
  seq.units.assign(seq.ids.size(), 0);
  return seq;
}

std::vector<float> Reranker::score_hant(const std::string& context, const std::string& typed,
                                        const std::vector<std::string>& candidates, Time until) const {
  if (candidates.empty()) return {};
  return score(build_hant(context, typed, candidates), until);
}

bool Reranker::run(Sequence seq, std::vector<float>* logits, std::vector<float>* char_logits,
                   size_t* chars, Encoded* encoded, const Ort::RunOptions* stop) const {
  if (one_) return run_one(seq, logits, char_logits, chars, stop);
  const int64_t used = static_cast<int64_t>(seq.ids.size());
  const int64_t K = static_cast<int64_t>(seq.markers.size());
  const int64_t S = static_cast<int64_t>(seq.slots.size());
  if (gpu_ && (used > kGpuSequenceLength || K > kGpuMarkers || S > kGpuSlots)) return false;
  // The card's fixed shape: tokens padded with id 0 and attention 0, extra candidates masked
  // (their logits are not read), extra slots at position 0 (not read either).
  const int64_t L = gpu_ ? kGpuSequenceLength : used;
  const int64_t markers = gpu_ ? kGpuMarkers : (std::max)(K, int64_t{1});
  const int64_t slots = gpu_ ? kGpuSlots : (std::max)(S, int64_t{1});
  std::vector<int64_t> ids = seq.ids, att(used, 1), pos = seq.markers, qtype{0};  // 0 = choice
  std::vector<int64_t> units = seq.units, slot_pos = seq.slots;
  ids.resize(L, 0);
  att.resize(L, 0);
  units.resize(L, 0);
  pos.resize(markers, 0);
  slot_pos.resize(slots, 0);
  std::unique_ptr<bool[]> mmask(new bool[markers]);
  std::fill(mmask.get(), mmask.get() + markers, false);
  std::fill(mmask.get(), mmask.get() + K, true);

  const int64_t s_ids[2] = {1, L}, s_mark[2] = {1, markers}, s_slot[2] = {1, slots}, s_q[1] = {1};
  std::vector<Ort::Value> in;
  std::vector<const char*> in_names;
  in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, ids.data(), ids.size(), s_ids, 2));
  in_names.push_back("input_ids");
  in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, att.data(), att.size(), s_ids, 2));
  in_names.push_back("attention_mask");
  if (slots_input_) {
    in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, units.data(), units.size(), s_ids, 2));
    in_names.push_back("unit_ids");
  }
  in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, pos.data(), pos.size(), s_mark, 2));
  in_names.push_back("marker_pos");
  in.push_back(Ort::Value::CreateTensor<bool>(*mem_, mmask.get(), markers, s_mark, 2));
  in_names.push_back("marker_mask");
  if (slots_input_) {
    if (slot_pos_input_) {
      in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, slot_pos.data(), slot_pos.size(), s_slot, 2));
      in_names.push_back("slot_pos");
    }
  } else {
    in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, qtype.data(), 1, s_q, 1));
    in_names.push_back("qtype");
  }
  std::vector<const char*> out_names;
  if (logits) out_names.push_back("logits");
  if (char_logits && char_logits_output_) out_names.push_back("char_logits");
  if (encoded && memory_output_) {
    out_names.push_back("memory");
    out_names.push_back("slot_vec");
  }
  if (out_names.empty()) return false;
  std::unique_lock<std::mutex> gpu_lock;
  if (gpu_) gpu_lock = std::unique_lock<std::mutex>(gpu_run_mutex_);
  auto out = session_->Run(stop ? *stop : usual_options(), in_names.data(), in.data(), in.size(), out_names.data(),
                           out_names.size());
  size_t next = 0;
  if (logits) {
    const float* l = out[next++].GetTensorData<float>();
    logits->assign(l, l + K);
  }
  if (char_logits && char_logits_output_) {
    const Ort::Value& v = out[next++];
    const auto shape = v.GetTensorTypeAndShapeInfo().GetShape();  // (1, slots, chars)
    const size_t C = shape.size() == 3 ? static_cast<size_t>(shape[2]) : 0;
    const float* c = v.GetTensorData<float>();
    char_logits->assign(c, c + static_cast<size_t>(S) * C);
    if (chars) *chars = C;
  }
  if (encoded && memory_output_) {
    const Ort::Value& m = out[next++];
    const auto mshape = m.GetTensorTypeAndShapeInfo().GetShape();  // (1, L, width)
    const Ort::Value& sv = out[next++];
    const auto sshape = sv.GetTensorTypeAndShapeInfo().GetShape();  // (1, slots, width)
    if (mshape.size() != 3 || sshape.size() != 3 || mshape[1] != L || sshape[1] < S) return false;
    encoded->length = L;
    encoded->width = mshape[2];
    encoded->slots = S;
    const float* md = m.GetTensorData<float>();
    encoded->memory.assign(md, md + static_cast<size_t>(L * mshape[2]));
    encoded->mask = att;
    const float* sd = sv.GetTensorData<float>();
    encoded->slot_vec.assign(sd, sd + static_cast<size_t>(S * sshape[2]));
    encoded->unit_ids.clear();
    for (int64_t j = 0; j < S; ++j)
      encoded->unit_ids.push_back(seq.units[static_cast<size_t>(seq.slots[static_cast<size_t>(j)])]);
  }
  return true;
}

std::shared_ptr<const ContextKV> Reranker::context_kv(const std::vector<int64_t>& ids,
                                                       const std::vector<int64_t>& units, bool need_cross,
                                                       const Ort::RunOptions* stop) const {
  need_cross = need_cross && next_graph_;
  {
    std::lock_guard<std::mutex> lk(contexts_mutex_);
    for (size_t i = 0; i < contexts_.size(); ++i) {
      if (contexts_[i]->ids != ids) continue;
      if (need_cross && !contexts_[i]->has_cross()) {
        if (next_head_ && !contexts_[i]->hidden.empty()) {  // Lite: the head over the kept hidden states
          auto kv = std::make_shared<ContextKV>(*contexts_[i]);
          if (!head_cross(*kv)) return nullptr;
          contexts_.erase(contexts_.begin() + static_cast<std::ptrdiff_t>(i));
          contexts_.insert(contexts_.begin(), kv);
          return kv;
        }
        contexts_.erase(contexts_.begin() + static_cast<std::ptrdiff_t>(i));  // computed again below, with them
        break;
      }
      std::rotate(contexts_.begin(), contexts_.begin() + static_cast<std::ptrdiff_t>(i),
                  contexts_.begin() + static_cast<std::ptrdiff_t>(i) + 1);
      return contexts_.front();
    }
  }
  // Context mode: the block as the new tokens, no markers or slots read. The past: empty for
  // zhen-feather-1127 (as its release runs it), else a placeholder of one position that past_mask
  // leaves out (those graphs take no zero-length past).
  const int64_t n = static_cast<int64_t>(ids.size());
  const int64_t P0 = ctx_tail_ ? 0 : 1;
  std::vector<float> enc_past(static_cast<size_t>(enc_layers_ * heads_ * head_dim_ * P0) + 1, 0.0f);
  std::vector<float> head_past(static_cast<size_t>(head_layers_ * heads_ * head_dim_ * P0) + 1, 0.0f);
  std::vector<int64_t> in_ids = ids, in_units = units, zero{0};
  bool no_past[1] = {false};
  const int64_t s_ids[2] = {1, n}, s_one[2] = {1, 1}, s_past[2] = {1, P0};
  const int64_t s_enc[5] = {enc_layers_, 1, heads_, P0, head_dim_}, s_head[5] = {head_layers_, 1, heads_, P0, head_dim_};
  std::vector<Ort::Value> in;
  in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, in_ids.data(), in_ids.size(), s_ids, 2));
  in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, in_units.data(), in_units.size(), s_ids, 2));
  for (int i = 0; i < 2; ++i)
    in.push_back(Ort::Value::CreateTensor<float>(*mem_, enc_past.data(), enc_past.size() - 1, s_enc, 5));
  for (int i = 0; i < 2; ++i)
    in.push_back(Ort::Value::CreateTensor<float>(*mem_, head_past.data(), head_past.size() - 1, s_head, 5));
  in.push_back(Ort::Value::CreateTensor<bool>(*mem_, no_past, static_cast<size_t>(P0), s_past, 2));
  in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, zero.data(), 1, s_one, 2));
  std::vector<const char*> in_names = {"input_ids", "unit_ids", "past_enc_k", "past_enc_v", "past_choice_k",
                                       "past_choice_v", "past_mask", "marker_pos"};
  if (slot_pos_input_) {  // zhen-feather-1206 has none
    in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, zero.data(), 1, s_one, 2));
    in_names.push_back("slot_pos");
  }
  bool no_compose[1] = {false};
  if (compose_decoder_) {  // the word choice's branch, not the composition encoder (a bool scalar)
    in.push_back(Ort::Value::CreateTensor<bool>(*mem_, no_compose, 1, nullptr, 0));
    in_names.push_back("is_compose");
  }
  std::vector<int64_t> tail = context_tail(ids);
  const int64_t s_tail[2] = {1, 2};
  if (ctx_tail_) {
    in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, tail.data(), tail.size(), s_tail, 2));
    in_names.push_back("ctx_tail");
  }
  std::vector<const char*> out_names(present_names_, present_names_ + 4);
  bool cross_flag[1] = {true};
  // zhen-feather-1127 gives the cross keys and values in every context mode run: kept for the next words.
  const bool cross_out = next_graph_ && !next_head_ && (need_cross || ctx_tail_);
  if (cross_out) {
    if (!ctx_tail_) {  // a bool scalar
      in.push_back(Ort::Value::CreateTensor<bool>(*mem_, cross_flag, 1, nullptr, 0));
      in_names.push_back("need_cross");
    }
    out_names.push_back("cross_k_out");
    out_names.push_back("cross_v_out");
  }
  const size_t kv_outputs = out_names.size();
  if (cross_out && ctx_tail_) out_names.push_back("cross_mask_out");  // (1, block + the table's positions)
  if (next_head_) out_names.push_back("hidden");  // Lite: kept for the next-word head
  auto out = run_encoder(ids.size(), P0, stop ? *stop : usual_options(), in_names.data(), in, out_names.data(),
                         out_names.size());
  auto kv = std::make_shared<ContextKV>();
  kv->ids = ids;
  std::vector<float>* dst[6] = {&kv->enc_k, &kv->enc_v, &kv->choice_k, &kv->choice_v, &kv->cross_k, &kv->cross_v};
  for (size_t i = 0; i < kv_outputs; ++i) {
    const auto info = out[i].GetTensorTypeAndShapeInfo();
    const auto shape = info.GetShape();
    // The presents hold the block's n positions; the cross keys the block's and the table's.
    if (shape.size() != 5 || (i < 4 && shape[3] != n) || (i >= 4 && shape[3] < n)) return nullptr;
    if (i == 4) kv->cross_len = shape[3];
    const float* d = out[i].GetTensorData<float>();
    dst[i]->assign(d, d + info.GetElementCount());
  }
  if (kv->has_cross() && ctx_tail_) {
    const auto info = out[kv_outputs].GetTensorTypeAndShapeInfo();
    if (info.GetElementCount() != static_cast<size_t>(kv->cross_len)) return nullptr;
    const bool* m = out[kv_outputs].GetTensorData<bool>();
    kv->cross_mask.assign(m, m + kv->cross_len);
  } else if (kv->has_cross()) {  // the one graph's decoder reads the block's positions, all of them
    kv->cross_len = n;
    kv->cross_mask.assign(static_cast<size_t>(n), 1);
  }
  if (next_head_) {  // (cross_out is false with Lite's head graph, so "hidden" follows the presents)
    const auto info = out[kv_outputs].GetTensorTypeAndShapeInfo();
    const auto shape = info.GetShape();  // (1, n, width)
    if (shape.size() != 3 || shape[1] != n) return nullptr;
    const float* d = out[kv_outputs].GetTensorData<float>();
    kv->hidden.assign(d, d + info.GetElementCount());
    if (need_cross && !head_cross(*kv)) return nullptr;
  }
  std::lock_guard<std::mutex> lk(contexts_mutex_);
  contexts_.insert(contexts_.begin(), kv);
  if (contexts_.size() > kContextCacheEntries) contexts_.resize(kContextCacheEntries);
  return kv;
}

bool Reranker::head_cross(ContextKV& kv) const {
  // export_slim.py's head: hidden (1, n, width), input_ids (the memory table hashes the raw ids),
  // attention_mask (int64) -> cross_k / cross_v (layers, 1, heads, n + memory positions, head_dim),
  // cross_mask (1, n + memory positions).
  const int64_t n = static_cast<int64_t>(kv.ids.size());
  if (n == 0 || kv.hidden.empty() || kv.hidden.size() % static_cast<size_t>(n) != 0) return false;
  const int64_t width = static_cast<int64_t>(kv.hidden.size()) / n;
  std::vector<int64_t> ids = kv.ids, att(static_cast<size_t>(n), 1);
  const int64_t s_hidden[3] = {1, n, width}, s_ids[2] = {1, n};
  std::vector<Ort::Value> in;
  in.push_back(Ort::Value::CreateTensor<float>(*mem_, kv.hidden.data(), kv.hidden.size(), s_hidden, 3));
  in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, ids.data(), ids.size(), s_ids, 2));
  in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, att.data(), att.size(), s_ids, 2));
  const char* in_names[3] = {"hidden", "input_ids", "attention_mask"};
  const char* out_names[3] = {"cross_k", "cross_v", "cross_mask"};
  try {
    auto out = next_head_->Run(Ort::RunOptions{nullptr}, in_names, in.data(), in.size(), out_names, 3);
    const auto ks = out[0].GetTensorTypeAndShapeInfo().GetShape();
    const auto ms = out[2].GetTensorTypeAndShapeInfo().GetShape();
    if (ks.size() != 5 || ks[1] != 1 || ms.size() != 2 || ms[1] != ks[3]) return false;
    const size_t count = out[0].GetTensorTypeAndShapeInfo().GetElementCount();
    const float* k = out[0].GetTensorData<float>();
    const float* v = out[1].GetTensorData<float>();
    kv.cross_k.assign(k, k + count);
    kv.cross_v.assign(v, v + count);
    kv.cross_len = ks[3];
    const bool* m = out[2].GetTensorData<bool>();
    kv.cross_mask.assign(m, m + ks[3]);
  } catch (const std::exception&) {
    return false;
  }
  return true;
}

std::shared_ptr<const ContextKV> Reranker::next_context(const std::vector<int64_t>& block) const {
  if (!next_graph_ || block.empty()) return nullptr;
  try {
    return context_kv(block, std::vector<int64_t>(block.size(), 0), true);
  } catch (const std::exception&) {
    return nullptr;
  }
}

bool Reranker::next_step(const ContextKV& context, const std::vector<int64_t>& prev, int64_t step,
                         const std::vector<float>& past_k, const std::vector<float>& past_v, std::vector<float>* logits,
                         std::vector<float>* present_k, std::vector<float>* present_v, const StepInputs& extra) const {
  if (!next_graph_ || !context.has_cross() || prev.empty() || step < 0) return false;
  const int64_t N = static_cast<int64_t>(prev.size());
  // A composition step: one slot row per hypothesis (the composition decoder only).
  if (extra.slot_x && (!compose_decoder_ || extra.slot_x->size() != static_cast<size_t>(N * slot_width_)))
    return false;
  const int64_t L = next_layers_, H = next_heads_, D = next_head_dim_;
  const int64_t T = context.cross_len;
  const int64_t P = step + 1;  // the masked placeholder + the earlier steps
  if (T <= 0 || context.cross_mask.size() != static_cast<size_t>(T)) return false;
  const size_t per_layer = static_cast<size_t>(H * T * D);
  if (context.cross_k.size() != static_cast<size_t>(L) * per_layer ||
      past_k.size() != static_cast<size_t>(L * N * H * P * D) || past_v.size() != past_k.size())
    return false;
  // The context's cross keys and values, one copy per hypothesis: (L, N, H, T, D), and the mask (N, T); kept for
  // the search's next steps while the context and N stay (extra.tiled).
  TiledCross local;
  TiledCross& tc = extra.tiled ? *extra.tiled : local;
  if (tc.context != &context || tc.n != N || !tc.k || tc.size != static_cast<size_t>(L * N) * per_layer ||
      tc.mask_size != static_cast<size_t>(N * T)) {
    tc.size = static_cast<size_t>(L * N) * per_layer;
    if (tc.capacity < tc.size) {
      tc.k.reset(new float[tc.size]);
      tc.v.reset(new float[tc.size]);
      tc.capacity = tc.size;
    }
    for (int64_t l = 0; l < L; ++l) {
      for (int64_t n = 0; n < N; ++n) {
        const size_t src = static_cast<size_t>(l) * per_layer, dst = static_cast<size_t>(l * N + n) * per_layer;
        std::copy_n(context.cross_k.data() + src, per_layer, tc.k.get() + dst);
        std::copy_n(context.cross_v.data() + src, per_layer, tc.v.get() + dst);
      }
    }
    tc.mask_size = static_cast<size_t>(N * T);
    if (tc.mask_capacity < tc.mask_size) {
      tc.mask.reset(new bool[tc.mask_size]);
      tc.mask_capacity = tc.mask_size;
    }
    for (int64_t n = 0; n < N; ++n)
      for (int64_t t = 0; t < T; ++t)
        tc.mask[static_cast<size_t>(n * T + t)] = context.cross_mask[static_cast<size_t>(t)] != 0;
    tc.context = &context;
    tc.n = N;
    ++tc.builds;
  }
  std::vector<int64_t> prev_rows = prev, pos(static_cast<size_t>(N), step);
  std::unique_ptr<bool[]> past_mask(new bool[static_cast<size_t>(N * P)]);
  for (int64_t n = 0; n < N; ++n)
    for (int64_t p = 0; p < P; ++p) past_mask[static_cast<size_t>(n * P + p)] = p > 0;
  bool is_step[1] = {true};
  const int64_t s_n[1] = {N}, s_past[5] = {L, N, H, P, D}, s_pmask[2] = {N, P}, s_cross[5] = {L, N, H, T, D},
                s_cmask[2] = {N, T};
  std::vector<Ort::Value> in;
  if (!next_step_) in.push_back(Ort::Value::CreateTensor<bool>(*mem_, is_step, 1, nullptr, 0));
  in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, prev_rows.data(), prev_rows.size(), s_n, 1));
  in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, pos.data(), pos.size(), s_n, 1));
  in.push_back(Ort::Value::CreateTensor<float>(*mem_, const_cast<float*>(past_k.data()), past_k.size(), s_past, 5));
  in.push_back(Ort::Value::CreateTensor<float>(*mem_, const_cast<float*>(past_v.data()), past_v.size(), s_past, 5));
  in.push_back(Ort::Value::CreateTensor<bool>(*mem_, past_mask.get(), static_cast<size_t>(N * P), s_pmask, 2));
  in.push_back(Ort::Value::CreateTensor<float>(*mem_, tc.k.get(), tc.size, s_cross, 5));
  in.push_back(Ort::Value::CreateTensor<float>(*mem_, tc.v.get(), tc.size, s_cross, 5));
  in.push_back(Ort::Value::CreateTensor<bool>(*mem_, tc.mask.get(), tc.mask_size, s_cmask, 2));
  // The one graph's decoder (is_step) or Lite's step graph: the same inputs under other names.
  static const char* const one_in[9] = {"is_step", "prev", "pos", "dec_past_k", "dec_past_v", "dec_past_mask",
                                        "cross_k", "cross_v", "cross_mask"};
  static const char* const step_in[8] = {"prev", "pos", "past_k", "past_v", "past_mask", "cross_k", "cross_v",
                                         "cross_mask"};
  static const char* const one_out[3] = {"logits", "present_0", "present_1"};
  static const char* const step_out[3] = {"logits", "present_k", "present_v"};
  std::vector<const char*> in_names(next_step_ ? step_in : one_in, next_step_ ? step_in + 8 : one_in + 9);
  // zhen-feather-1206 (bool scalars, fed every step): the word-list start vector (read at position 0), or a
  // composition step with each hypothesis' slot row.
  bool word[1] = {extra.word}, comp[1] = {extra.slot_x != nullptr};
  const int64_t s_slot_x[2] = {N, slot_width_};
  if (!next_step_ && dec_word_input_) {
    in.push_back(Ort::Value::CreateTensor<bool>(*mem_, word, 1, nullptr, 0));
    in_names.push_back("dec_word");
  }
  if (!next_step_ && compose_decoder_) {
    in.push_back(Ort::Value::CreateTensor<bool>(*mem_, comp, 1, nullptr, 0));
    in_names.push_back("dec_comp");
    if (extra.slot_x) {
      in.push_back(Ort::Value::CreateTensor<float>(*mem_, const_cast<float*>(extra.slot_x->data()),
                                                   extra.slot_x->size(), s_slot_x, 2));
      in_names.push_back("slot_x");
    }
  }
  Ort::Session& session = next_step_ ? *next_step_ : *session_;
  try {
    auto out = session.Run(Ort::RunOptions{nullptr}, in_names.data(), in.data(), in.size(),
                           next_step_ ? step_out : one_out, 3);
    std::vector<float>* dst[3] = {logits, present_k, present_v};
    for (size_t i = 0; i < 3; ++i) {
      const auto info = out[i].GetTensorTypeAndShapeInfo();
      const float* d = out[i].GetTensorData<float>();
      dst[i]->assign(d, d + info.GetElementCount());
    }
  } catch (const std::exception&) {
    return false;
  }
  return present_k->size() == static_cast<size_t>(L * N * H * (P + 1) * D) && !logits->empty() &&
         logits->size() % static_cast<size_t>(N) == 0;
}

bool Reranker::run_one(const Sequence& seq, std::vector<float>* logits, std::vector<float>* char_logits,
                       size_t* chars, const Ort::RunOptions* stop) const {
  // The leading block: up to and including the first [SEP]. Markers and slots come after it.
  const auto sep = std::find(seq.ids.begin(), seq.ids.end(), tok_->sep_id());
  if (sep == seq.ids.end()) return false;
  const size_t n = static_cast<size_t>(sep - seq.ids.begin()) + 1;
  const size_t R = seq.ids.size() - n;
  if (R == 0 || seq.units.size() != seq.ids.size()) return false;
  for (int64_t p : seq.markers)
    if (p < static_cast<int64_t>(n)) return false;
  for (int64_t p : seq.slots)
    if (p < static_cast<int64_t>(n)) return false;
  const std::shared_ptr<const ContextKV> kv =
      context_kv(std::vector<int64_t>(seq.ids.begin(), seq.ids.begin() + static_cast<std::ptrdiff_t>(n)),
                 std::vector<int64_t>(seq.units.begin(), seq.units.begin() + static_cast<std::ptrdiff_t>(n)),
                 /*need_cross=*/false, stop);
  if (!kv) return false;

  // Key mode: the rest of the sequence, positions continuing after the block; markers and slots
  // counted from its start (at least one each: unread placeholders at 0).
  const int64_t K = static_cast<int64_t>(seq.markers.size());
  const int64_t S = static_cast<int64_t>(seq.slots.size());
  const int64_t P = static_cast<int64_t>(n);
  std::vector<int64_t> ids(seq.ids.begin() + static_cast<std::ptrdiff_t>(n), seq.ids.end());
  std::vector<int64_t> units(seq.units.begin() + static_cast<std::ptrdiff_t>(n), seq.units.end());
  std::vector<int64_t> pos, slot_pos;
  for (int64_t p : seq.markers) pos.push_back(p - P);
  for (int64_t p : seq.slots) slot_pos.push_back(p - P);
  // No markers (composition): a compact graph adds a candidate embedding at every marker in key mode,
  // so it gets none (marker_pos (1, 0)); the others take an unread placeholder.
  const bool no_markers = pos.empty() && vocab_ && vocab_->choice_compact();
  if (pos.empty() && !no_markers) pos.push_back(0);
  if (slot_pos.empty()) slot_pos.push_back(0);
  std::unique_ptr<bool[]> past_mask(new bool[n]);
  std::fill(past_mask.get(), past_mask.get() + n, true);
  const int64_t s_ids[2] = {1, static_cast<int64_t>(R)}, s_past[2] = {1, P};
  const int64_t s_mark[2] = {1, static_cast<int64_t>(pos.size())}, s_slot[2] = {1, static_cast<int64_t>(slot_pos.size())};
  const int64_t s_enc[5] = {enc_layers_, 1, heads_, P, head_dim_}, s_head[5] = {head_layers_, 1, heads_, P, head_dim_};
  auto past = [&](const std::vector<float>& v, const int64_t* shape) {
    return Ort::Value::CreateTensor<float>(*mem_, const_cast<float*>(v.data()), v.size(), shape, 5);
  };
  std::vector<Ort::Value> in;
  in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, ids.data(), ids.size(), s_ids, 2));
  in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, units.data(), units.size(), s_ids, 2));
  in.push_back(past(kv->enc_k, s_enc));
  in.push_back(past(kv->enc_v, s_enc));
  in.push_back(past(kv->choice_k, s_head));
  in.push_back(past(kv->choice_v, s_head));
  in.push_back(Ort::Value::CreateTensor<bool>(*mem_, past_mask.get(), n, s_past, 2));
  int64_t no_marker = 0;
  in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, no_markers ? &no_marker : pos.data(), pos.size(), s_mark, 2));
  std::vector<const char*> in_names = {"input_ids", "unit_ids", "past_enc_k", "past_enc_v", "past_choice_k",
                                       "past_choice_v", "past_mask", "marker_pos"};
  if (slot_pos_input_) {  // zhen-feather-1206 has none
    in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, slot_pos.data(), slot_pos.size(), s_slot, 2));
    in_names.push_back("slot_pos");
  }
  bool no_compose[1] = {false};
  if (compose_decoder_) {
    in.push_back(Ort::Value::CreateTensor<bool>(*mem_, no_compose, 1, nullptr, 0));
    in_names.push_back("is_compose");
  }
  std::vector<int64_t> tail = context_tail(kv->ids);
  const int64_t s_tail[2] = {1, 2};
  if (ctx_tail_) {  // the same as in context mode: a candidate's first tokens and the first slots are keyed on it
    in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, tail.data(), tail.size(), s_tail, 2));
    in_names.push_back("ctx_tail");
  }
  if (!char_logits_output_) char_logits = nullptr;  // no continuation head (zhen-feather-1206)
  std::vector<const char*> out_names;
  if (logits) out_names.push_back("logits");
  if (char_logits) out_names.push_back("char_logits");
  if (out_names.empty()) return false;
  auto out = run_encoder(R, n, stop ? *stop : usual_options(), in_names.data(), in, out_names.data(),
                         out_names.size());
  size_t next = 0;
  if (logits) {
    const float* l = out[next++].GetTensorData<float>();
    logits->assign(l, l + K);
  }
  if (char_logits) {
    const Ort::Value& v = out[next++];
    const auto shape = v.GetTensorTypeAndShapeInfo().GetShape();  // (1, slots, chars)
    const size_t C = shape.size() == 3 ? static_cast<size_t>(shape[2]) : 0;
    const float* c = v.GetTensorData<float>();
    char_logits->assign(c, c + static_cast<size_t>(S) * C);
    if (chars) *chars = C;
  }
  return true;
}

std::vector<float> Reranker::score(const Sequence& seq, Time until) const {
  const size_t K = seq.markers.size();
  if (K == 0) return {};
  std::vector<float> p;
  if (until == Time::max()) {
    if (!run(seq, &p, nullptr, nullptr, nullptr)) return {};
  } else {
    if (std::chrono::steady_clock::now() >= until) return {};
    const StopAt stop(until);
    try {
      if (!run(seq, &p, nullptr, nullptr, nullptr, &stop.options())) return {};
      // A running device kernel can finish after the timer fires, even on the last node.
      if (std::chrono::steady_clock::now() >= until) return {};
    } catch (const Ort::Exception&) {
      if (std::chrono::steady_clock::now() < until) throw;  // not stopped: it failed
      return {};
    }
  }
  if (p.size() != K) return {};
  float mx = *std::max_element(p.begin(), p.end());
  float sum = 0;
  for (auto& v : p) sum += (v = std::exp(v - mx));
  for (auto& v : p) v /= sum;
  return p;
}

Sequence Reranker::continuation_sequence(const std::string& context, const std::vector<Unit>& units) const {
  const auto& tok = *tok_;
  // A long context keeps the prefix and the text nearest the caret.
  Sequence seq;
  auto ctx = tok.encode(vocab_->context_prefix() + context);
  const size_t max_ctx = static_cast<size_t>(vocab_->max_context_tokens());
  if (ctx.size() > max_ctx) {
    const size_t keep = max_ctx - std::min(max_ctx, context_prefix_ids_.size());
    std::vector<int64_t> cut(context_prefix_ids_);
    cut.insert(cut.end(), ctx.end() - static_cast<std::ptrdiff_t>(keep), ctx.end());
    ctx = std::move(cut);
  }
  seq.ids.push_back(tok.cls_id());
  seq.ids.insert(seq.ids.end(), ctx.begin(), ctx.end());
  seq.ids.push_back(tok.sep_id());
  append_slots(seq, units);
  return seq;
}

std::vector<std::vector<float>> Reranker::continuation(const std::string& context,
                                                       const std::vector<Unit>& units) const {
  if (!vocab_ || !char_logits_output_ || units.empty() || units.size() > static_cast<size_t>(vocab_->max_slots()))
    return {};
  const Sequence seq = continuation_sequence(context, units);
  std::vector<float> raw;
  size_t C = 0;
  if (!run(seq, nullptr, &raw, &C, nullptr) || C == 0) return {};
  std::vector<std::vector<float>> out(seq.slots.size());
  for (size_t j = 0; j < seq.slots.size(); ++j) {
    // ln softmax over the characters the unit can spell (the others are never predicted).
    masked_ln_softmax(raw.data() + j * C, C, vocab_->allowed(seq.units[static_cast<size_t>(seq.slots[j])]), out[j]);
  }
  return out;
}

std::shared_ptr<const Encoded> Reranker::encode(const std::string& context, const std::vector<Unit>& units) const {
  if (!decoder_ || !vocab_ || units.empty() || units.size() > static_cast<size_t>(vocab_->max_slots())) return nullptr;
  const Sequence seq = continuation_sequence(context, units);
  auto encoded = std::make_shared<Encoded>();
  if (!run(seq, nullptr, nullptr, nullptr, encoded.get())) return nullptr;
  return encoded;
}

namespace {

// The first n characters of a path, as a cache key.
std::string path_key(const std::vector<int>& chars, size_t n) {
  return std::string(reinterpret_cast<const char*>(chars.data()), n * sizeof(int));
}

}  // namespace

std::vector<std::vector<float>> Reranker::decode_cached(const Encoded& enc,
                                                       const std::vector<std::vector<int>>& prefixes, size_t slot,
                                                       DecoderCache& cache) const {
  const int64_t B = static_cast<int64_t>(prefixes.size()), L = enc.length, d = enc.width;
  const int64_t t = static_cast<int64_t>(slot);
  for (const auto& p : prefixes) {
    if (p.size() < slot) return {};
  }
  if (cache.cross_shape.empty()) {
    const int64_t s_mem[3] = {1, L, d};
    Ort::Value in = Ort::Value::CreateTensor<float>(*mem_, const_cast<float*>(enc.memory.data()),
                                                    enc.memory.size(), s_mem, 3);
    const char* in_names[1] = {"memory"};
    const char* out_names[2] = {"cross_k", "cross_v"};
    auto out = decoder_memory_->Run(Ort::RunOptions{nullptr}, in_names, &in, 1, out_names, 2);
    const auto info = out[0].GetTensorTypeAndShapeInfo();
    if (info.GetShape().size() != 4) return {};
    const size_t n = info.GetElementCount();
    cache.cross_k.assign(out[0].GetTensorData<float>(), out[0].GetTensorData<float>() + n);
    cache.cross_v.assign(out[1].GetTensorData<float>(), out[1].GetTensorData<float>() + n);
    cache.cross_shape = info.GetShape();
  }
  if (t == 0) {
    cache.paths.clear();
    cache.positions = 0;
  }
  if (cache.positions != t) return {};  // not the slot after the last call's
  const int64_t NL = cache.cross_shape[0], H = cache.cross_shape[1], dh = cache.cross_shape[3];
  const size_t row = static_cast<size_t>(NL * H * t * dh);
  std::vector<float> past_k(static_cast<size_t>(B) * row), past_v(static_cast<size_t>(B) * row);
  std::vector<int64_t> prev(static_cast<size_t>(B), -1);
  for (int64_t b = 0; b < B; ++b) {
    if (t == 0) break;
    const std::vector<int>& p = prefixes[static_cast<size_t>(b)];
    const auto it = cache.paths.find(path_key(p, slot - 1));
    if (it == cache.paths.end() || it->second.first.size() != row) return {};
    std::copy(it->second.first.begin(), it->second.first.end(), past_k.begin() + static_cast<std::ptrdiff_t>(b * row));
    std::copy(it->second.second.begin(), it->second.second.end(), past_v.begin() + static_cast<std::ptrdiff_t>(b * row));
    prev[static_cast<size_t>(b)] = p[slot - 1];
  }
  float empty = 0.0f;  // the first slot has no keys before it: a tensor of 0 elements
  const int64_t s_mask[2] = {1, L}, s_slot[2] = {1, d}, s_prev[1] = {B}, s_past[5] = {B, NL, H, t, dh};
  std::vector<Ort::Value> in;
  in.push_back(Ort::Value::CreateTensor<float>(*mem_, cache.cross_k.data(), cache.cross_k.size(),
                                               cache.cross_shape.data(), 4));
  in.push_back(Ort::Value::CreateTensor<float>(*mem_, cache.cross_v.data(), cache.cross_v.size(),
                                               cache.cross_shape.data(), 4));
  in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, const_cast<int64_t*>(enc.mask.data()), enc.mask.size(),
                                                 s_mask, 2));
  in.push_back(Ort::Value::CreateTensor<float>(*mem_, const_cast<float*>(enc.slot_vec.data()) + t * d,
                                               static_cast<size_t>(d), s_slot, 2));
  in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, prev.data(), prev.size(), s_prev, 1));
  in.push_back(Ort::Value::CreateTensor<float>(*mem_, past_k.empty() ? &empty : past_k.data(), past_k.size(),
                                               s_past, 5));
  in.push_back(Ort::Value::CreateTensor<float>(*mem_, past_v.empty() ? &empty : past_v.data(), past_v.size(),
                                               s_past, 5));
  const char* in_names[7] = {"cross_k", "cross_v", "memory_mask", "slot_vec", "prev", "past_k", "past_v"};
  const char* out_names[3] = {"char_logits", "present_k", "present_v"};
  auto out = decoder_step_->Run(Ort::RunOptions{nullptr}, in_names, in.data(), in.size(), out_names, 3);
  const auto shape = out[0].GetTensorTypeAndShapeInfo().GetShape();  // (B, chars)
  const auto present = out[1].GetTensorTypeAndShapeInfo().GetShape();  // (B, layers, heads, t + 1, head_dim)
  if (shape.size() != 2 || shape[0] != B || present.size() != 5 || present[3] != t + 1) return {};
  const size_t C = static_cast<size_t>(shape[1]);
  const size_t next_row = static_cast<size_t>(NL * H * (t + 1) * dh);
  const float* data = out[0].GetTensorData<float>();
  const float* pk = out[1].GetTensorData<float>();
  const float* pv = out[2].GetTensorData<float>();
  std::unordered_map<std::string, std::pair<std::vector<float>, std::vector<float>>> paths;
  const std::vector<uint8_t>& ok = vocab_->allowed(enc.unit_ids[slot]);
  std::vector<std::vector<float>> result(static_cast<size_t>(B));
  for (int64_t b = 0; b < B; ++b) {
    auto& kept = paths[path_key(prefixes[static_cast<size_t>(b)], slot)];
    if (kept.first.empty()) {
      kept.first.assign(pk + b * next_row, pk + (b + 1) * next_row);
      kept.second.assign(pv + b * next_row, pv + (b + 1) * next_row);
    }
    masked_ln_softmax(data + static_cast<size_t>(b) * C, C, ok, result[static_cast<size_t>(b)]);
  }
  cache.paths = std::move(paths);
  cache.positions = t + 1;
  return result;
}

std::vector<std::vector<float>> Reranker::decode(const Encoded& enc, const std::vector<std::vector<int>>& prefixes,
                                                 size_t slot, DecoderCache* cache) const {
  if (!decoder_ || !vocab_ || prefixes.empty() || static_cast<int64_t>(slot) >= enc.slots || enc.width == 0) return {};
  if (cache && has_decoder_cache()) {
    auto result = decode_cached(enc, prefixes, slot, *cache);
    if (result.size() == prefixes.size()) return result;
    cache->positions = -1;  // out of step: the rest of this reading without the cache
  }
  const int64_t B = static_cast<int64_t>(prefixes.size()), L = enc.length, d = enc.width;
  const int64_t T = static_cast<int64_t>(slot) + 1;
  // The reading repeated for every prefix (the decoder graph wants matching batches).
  std::vector<float> memory(static_cast<size_t>(B * L * d)), slot_vec(static_cast<size_t>(B * T * d));
  std::vector<int64_t> mask(static_cast<size_t>(B * L)), prev(static_cast<size_t>(B * T), -1);
  for (int64_t b = 0; b < B; ++b) {
    std::copy(enc.memory.begin(), enc.memory.end(), memory.begin() + static_cast<std::ptrdiff_t>(b * L * d));
    std::copy(enc.mask.begin(), enc.mask.end(), mask.begin() + static_cast<std::ptrdiff_t>(b * L));
    std::copy(enc.slot_vec.begin(), enc.slot_vec.begin() + static_cast<std::ptrdiff_t>(T * d),
              slot_vec.begin() + static_cast<std::ptrdiff_t>(b * T * d));
    const std::vector<int>& p = prefixes[static_cast<size_t>(b)];
    for (int64_t t = 1; t < T; ++t) {
      if (static_cast<size_t>(t - 1) < p.size()) prev[static_cast<size_t>(b * T + t)] = p[static_cast<size_t>(t - 1)];
    }
  }
  const int64_t s_mem[3] = {B, L, d}, s_mask[2] = {B, L}, s_slot[3] = {B, T, d}, s_prev[2] = {B, T};
  std::vector<Ort::Value> in;
  in.push_back(Ort::Value::CreateTensor<float>(*mem_, memory.data(), memory.size(), s_mem, 3));
  in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, mask.data(), mask.size(), s_mask, 2));
  in.push_back(Ort::Value::CreateTensor<float>(*mem_, slot_vec.data(), slot_vec.size(), s_slot, 3));
  in.push_back(Ort::Value::CreateTensor<int64_t>(*mem_, prev.data(), prev.size(), s_prev, 2));
  const char* in_names[4] = {"memory", "memory_mask", "slot_vec", "prev"};
  const char* out_names[1] = {"char_logits"};
  auto out = decoder_->Run(Ort::RunOptions{nullptr}, in_names, in.data(), in.size(), out_names, 1);
  const auto shape = out[0].GetTensorTypeAndShapeInfo().GetShape();  // (B, T, chars)
  if (shape.size() != 3 || shape[0] != B || shape[1] != T) return {};
  const size_t C = static_cast<size_t>(shape[2]);
  const float* data = out[0].GetTensorData<float>();
  const std::vector<uint8_t>& ok = vocab_->allowed(enc.unit_ids[slot]);
  std::vector<std::vector<float>> result(static_cast<size_t>(B));
  for (int64_t b = 0; b < B; ++b) {
    masked_ln_softmax(data + static_cast<size_t>(b * T + static_cast<int64_t>(slot)) * C, C, ok,
                      result[static_cast<size_t>(b)]);
  }
  return result;
}

}  // namespace laya
