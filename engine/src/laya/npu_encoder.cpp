// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
// scripts/npu/prepare.py cuts Feather at the normalized embeddings and after its
// eight transformer layers. ORT keeps the dynamic vocabulary, n-gram, masks and
// output heads. An ORT custom op runs the shared encoder on the selected device.
#include "reranker.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <type_traits>

#include <cxxime/dictionary_manifest.h>
#include <json.hpp>
#include <onnxruntime_cxx_api.h>

#include "text_util.h"

namespace laya {
namespace {

namespace fs = std::filesystem;
constexpr std::array<size_t, 3> kLengths{32, 96, 192};
constexpr size_t kPast = 144;
constexpr size_t kLayers = 8;
constexpr size_t kHeads = 4;
constexpr size_t kDim = 64;
constexpr size_t kHidden = kHeads * kDim;

fs::path encoder_folder(const std::string& model_dir) {
  // The DLL directory is fixed relative to this executable. Never take it from a
  // user-configured model path, a backup, PATH or the current working directory.
  wchar_t exe[32768];
  const DWORD n = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
  if (!n || n >= std::size(exe)) throw std::runtime_error("cannot locate executable");
  const fs::path dir = fs::path(exe).parent_path() / L"npu";
  std::ifstream stream(dir / L"manifest.json");
  if (!stream) throw std::runtime_error("optional npu/manifest.json missing");
  const auto manifest = nlohmann::json::parse(stream);
  std::string digest;
  if (manifest.at("format") != 1 || !cxxime::compute_file_sha256(model_dir + "/laya.feather.onnx", digest) ||
      digest != manifest.at("source"))
    throw std::runtime_error("NPU files do not match Feather");
  auto verify = [&](const std::string& file) {
    if (!cxxime::compute_file_sha256(wide_to_utf8((dir / file).wstring()), digest) ||
        digest != manifest.at("files").at(file))
      throw std::runtime_error("missing or stale npu/" + file);
  };
  verify("host.onnx");
  for (size_t length : kLengths) {
    const std::string stem = "encoder-" + std::to_string(length);
    verify(stem + ".xml");
    verify(stem + ".bin");
  }
  return dir;
}

// OpenVINO 2026.4 C ABI (openvino/c). Only opaque pointers cross the DLL
// boundary. A normal build needs neither its SDK nor its import libraries.
struct Core;
struct Model;
struct Request;
struct Tensor;
class Runtime {
 public:
  explicit Runtime(const fs::path& dir)
      : module_(LoadLibraryExW((dir / L"openvino_c.dll").c_str(), nullptr,
                               LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32),
                FreeLibrary) {}

 private:
  std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(&FreeLibrary)> module_;
  template <typename T>
  T* load(const char* name) {
    if (!module_) throw std::runtime_error("cannot load npu/openvino_c.dll or its dependencies");
    auto proc = GetProcAddress(module_.get(), name);
    if (!proc) throw std::runtime_error(std::string("OpenVINO missing ") + name);
    return reinterpret_cast<T*>(proc);
  }

 public:
  // Keep the signature beside each export.
#define OV_API(name, signature) std::add_pointer_t<signature> name = load<signature>(#name)
  OV_API(ov_core_create, int(Core**));
  OV_API(ov_core_free, void(Core*));
  OV_API(ov_core_compile_model_from_file_unicode, int(const Core*, const wchar_t*, const char*, size_t, Model**, ...));
  OV_API(ov_core_get_property, int(const Core*, const char*, const char*, char**));
  OV_API(ov_compiled_model_get_property, int(const Model*, const char*, char**));
  OV_API(ov_compiled_model_create_infer_request, int(const Model*, Request**));
  OV_API(ov_compiled_model_free, void(Model*));
  OV_API(ov_infer_request_free, void(Request*));
  OV_API(ov_infer_request_get_input_tensor_by_index, int(const Request*, size_t, Tensor**));
  OV_API(ov_infer_request_get_output_tensor_by_index, int(const Request*, size_t, Tensor**));
  OV_API(ov_infer_request_infer, int(Request*));
  OV_API(ov_tensor_get_byte_size, int(const Tensor*, size_t*));
  OV_API(ov_tensor_data, int(const Tensor*, void**));
  OV_API(ov_tensor_free, void(Tensor*));
  OV_API(ov_free, void(const char*));
#undef OV_API
};

void check(int code, const char* what) {
  if (code != 0) throw std::runtime_error(std::string("OpenVINO ") + what + " failed (" + std::to_string(code) + ")");
}

// One reusable infer request per static shape. Each tensor belongs to its request.
class Profile {
 public:
  Profile(const Runtime& api, const Core* core, const fs::path& dir, const std::string& device, size_t length)
      : api_(api)
      , length_(length)
      , model_(nullptr, api.ov_compiled_model_free)
      , request_(nullptr, api.ov_infer_request_free) {
    const auto path = dir / ("encoder-" + std::to_string(length) + ".xml");
    Model* model = nullptr;
    check(api.ov_core_compile_model_from_file_unicode(core, path.c_str(), device.c_str(), 0, &model), "compile");
    model_.reset(model);
    char* actual = nullptr;
    check(api.ov_compiled_model_get_property(model, "EXECUTION_DEVICES", &actual), "execution devices");
    std::unique_ptr<const char, decltype(api.ov_free)> name(actual, api.ov_free);
    // A single-device plugin can qualify its default device with an index.
    if (!actual || (device != actual && !((device == "GPU" || device == "NPU") && device + ".0" == actual)))
      throw std::runtime_error("unexpected OpenVINO execution device");
    Request* request = nullptr;
    check(api.ov_compiled_model_create_infer_request(model, &request), "create request");
    request_.reset(request);
  }

  void infer(Ort::KernelContext& ctx, size_t n, size_t past) {
    // The graph receives the original, unpadded positions and RoPE values.
    for (size_t i = 0; i < 3; ++i) {
      const size_t width = i == 0 ? kHidden : kDim;
      const float* src = input<float>(ctx, i, n * width);
      float* dst = buffer<float>(true, i, length_ * width);
      std::copy_n(src, n * width, dst);
      std::fill(dst + n * width, dst + length_ * width, 0.f);
    }
    // In both masks true means hidden. Past and new keys are padded separately.
    // Leave one key visible on discarded queries to avoid an all-masked softmax.
    for (size_t i : {3, 4}) {
      const bool* src = input<bool>(ctx, i, n * (past + n));
      const size_t stride = kPast + length_;
      bool* dst = buffer<bool>(true, i, length_ * stride);
      std::fill_n(dst, length_ * stride, true);
      for (size_t row = 0; row < n; ++row) {
        std::copy_n(src, past, dst + row * stride);
        std::copy_n(src + past, n, dst + row * stride + kPast);
        src += past + n;
      }
      for (size_t row = n; row < length_; ++row)
        dst[row * stride + kPast] = false;
    }
    constexpr size_t rows = kLayers * kHeads;
    for (size_t i : {5, 6}) {
      float* dst = buffer<float>(true, i, rows * kPast * kDim);
      std::fill_n(dst, rows * kPast * kDim, 0.f);
      if (past == 0) continue;
      const float* src = input<float>(ctx, i, rows * past * kDim);
      for (size_t row = 0; row < rows; ++row)
        std::copy_n(src + row * past * kDim, past * kDim, dst + row * kPast * kDim);
    }

    check(api_.ov_infer_request_infer(request_.get()), "infer");

    // Remove padding before ORT's heads see it. The KV cache stays in the
    // original (layers, 1, heads, tokens, head_dim) layout on either device.
    const int64_t tokens = static_cast<int64_t>(n);
    for (size_t i = 0; i < 3; ++i) {
      const size_t width = i == 0 ? kHidden : kDim;
      const size_t count = i == 0 ? 1 : rows;
      const float* src = buffer<float>(false, i, count * length_ * width);
      auto out = i == 0 ? ctx.GetOutput(i, {1, tokens, kHidden}) : ctx.GetOutput(i, {kLayers, 1, kHeads, tokens, kDim});
      if (!out) continue;
      float* dst = out.GetTensorMutableData<float>();
      for (size_t row = 0; row < count; ++row)
        std::copy_n(src + row * length_ * width, n * width, dst + row * n * width);
      if (!std::all_of(dst, dst + count * n * width, [](float x) { return std::isfinite(x); }))
        throw std::runtime_error("non-finite encoder output");
    }
  }

 private:
  template <typename T>
  static const T* input(Ort::KernelContext& ctx, size_t index, size_t count) {
    auto value = ctx.GetInput(index);
    if (value.GetTensorTypeAndShapeInfo().GetElementCount() != count)
      throw std::runtime_error("unexpected Feather input");
    return value.GetTensorData<T>();
  }

  template <typename T>
  T* buffer(bool in, size_t index, size_t count) {
    Tensor* tensor = nullptr;
    auto get = in ? api_.ov_infer_request_get_input_tensor_by_index : api_.ov_infer_request_get_output_tensor_by_index;
    check(get(request_.get(), index, &tensor), "get tensor");
    std::unique_ptr<Tensor, decltype(api_.ov_tensor_free)> handle(tensor, api_.ov_tensor_free);
    size_t bytes = 0;
    void* data = nullptr;
    check(api_.ov_tensor_get_byte_size(tensor, &bytes), "tensor size");
    check(api_.ov_tensor_data(tensor, &data), "tensor data");
    if (!data || bytes != count * sizeof(T)) throw std::runtime_error("unexpected OpenVINO tensor size");
    return static_cast<T*>(data);
  }

  const Runtime& api_;
  const size_t length_;
  std::unique_ptr<Model, decltype(api_.ov_compiled_model_free)> model_;
  std::unique_ptr<Request, decltype(api_.ov_infer_request_free)> request_;
};

struct Device {
  Runtime api;
  std::unique_ptr<Core, decltype(api.ov_core_free)> core;
  std::array<std::unique_ptr<Profile>, kLengths.size()> profiles;
  std::string name;
  std::atomic<bool> failed{false};
  std::atomic<uint64_t> runs{0};

  Device(const fs::path& dir, const std::string& device)
      : api(dir)
      , core(nullptr, api.ov_core_free) {
    Core* ptr = nullptr;
    check(api.ov_core_create(&ptr), "create core");
    core.reset(ptr);
    char* value = nullptr;
    check(api.ov_core_get_property(ptr, device.c_str(), "FULL_DEVICE_NAME", &value), "device query");
    std::unique_ptr<const char, decltype(api.ov_free)> hold(value, api.ov_free);
    name = value ? value : device;
    for (size_t i = 0; i < kLengths.size(); ++i)
      profiles[i] = std::make_unique<Profile>(api, ptr, dir, device, kLengths[i]);
  }
};

struct Kernel {
  Device& device;

  OrtStatusPtr ComputeV2(OrtKernelContext* context) noexcept {
    try {
      Ort::KernelContext ctx(context);
      auto shape = ctx.GetInput(0).GetTensorTypeAndShapeInfo().GetShape();
      auto kv = ctx.GetInput(5).GetTensorTypeAndShapeInfo().GetShape();
      if (shape.size() != 3 || shape[1] <= 0 || static_cast<size_t>(shape[1]) > kLengths.back() || kv.size() != 5 ||
          kv[3] < 0 || static_cast<size_t>(kv[3]) > kPast)
        throw std::runtime_error("unexpected Feather sequence length");
      const size_t n = static_cast<size_t>(shape[1]);
      const auto length = std::lower_bound(kLengths.begin(), kLengths.end(), n);
      device.profiles[length - kLengths.begin()]->infer(ctx, n, static_cast<size_t>(kv[3]));
      return nullptr;
    } catch (const std::exception& e) {
      device.failed = true;
      return Ort::GetApi().CreateStatus(ORT_FAIL, e.what());
    }
  }
};

struct EncoderOp : Ort::CustomOpBase<EncoderOp, Kernel, true> {
  Device& device;
  explicit EncoderOp(Device& d)
      : device(d) {}

  const char* GetName() const { return "FeatherEncoder"; }
  size_t GetInputTypeCount() const { return 7; }
  ONNXTensorElementDataType GetInputType(size_t i) const {
    return (i == 3 || i == 4) ? ONNX_TENSOR_ELEMENT_DATA_TYPE_BOOL : ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT;
  }
  size_t GetOutputTypeCount() const { return 3; }
  ONNXTensorElementDataType GetOutputType(size_t) const { return ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT; }
  OrtStatusPtr CreateKernelV2(const OrtApi& api, const OrtKernelInfo*, void** out) const noexcept {
    *out = new (std::nothrow) Kernel{device};
    return *out ? nullptr : api.CreateStatus(ORT_FAIL, "could not allocate encoder kernel");
  }
};
} // namespace

struct Reranker::OpenVinoEncoder {
  Device device;
  EncoderOp op;
  Ort::CustomOpDomain domain{"org.zhiyi"};
  Ort::Session session{nullptr};
  std::mutex mutex;

  OpenVinoEncoder(Ort::Env& env, const fs::path& dir, const RerankerOptions& opt)
      : device(dir, opt.encoder_device)
      , op(device) {
    domain.Add(&op);
    Ort::SessionOptions so;
    so.SetLogSeverityLevel(3);
    so.SetIntraOpNumThreads(opt.intra_threads);
    so.SetInterOpNumThreads(1);
    // Keep parallel output heads without busy-waiting while the device is running.
    so.AddConfigEntry("session.intra_op.allow_spinning", "0");
    so.Add(domain);
    session = Ort::Session(env, (dir / L"host.onnx").c_str(), so);
  }
};

void Reranker::load_encoder(const RerankerOptions& opt) {
  try {
    encoder_ = std::make_shared<OpenVinoEncoder>(*env_, encoder_folder(opt.model_dir), opt);
    load_note_ += "; OpenVINO " + opt.encoder_device + " encoder (" + encoder_->device.name + ")";
  } catch (const std::exception& e) {
    load_note_ += "; CPU fallback (" + std::string(e.what()) + ")";
  }
}

bool Reranker::encoder_active() const { return encoder_ && !encoder_->device.failed; }
uint64_t Reranker::encoder_runs() const { return encoder_ ? encoder_->device.runs.load() : 0; }

std::vector<Ort::Value> Reranker::run_encoder(size_t tokens, size_t past, const Ort::RunOptions& options,
                                              const char* const* names, const std::vector<Ort::Value>& inputs,
                                              const char* const* outputs, size_t count) const {
  if (encoder_active() && tokens && tokens <= kLengths.back() && past <= kPast) {
    // A background prediction must never make the interactive thread wait for a device request.
    std::unique_lock lock(encoder_->mutex, std::try_to_lock);
    if (lock && encoder_active()) {
      try {
        auto result = encoder_->session.Run(options, names, inputs.data(), inputs.size(), outputs, count);
        ++encoder_->device.runs;
        return result;
      } catch (const Ort::Exception& e) {
        // Retry with the same cancellation flag. A deadline interrupts both sessions
        // and propagates to score(). A host-only failure disables the accelerator.
        auto result = session_->Run(options, names, inputs.data(), inputs.size(), outputs, count);
        encoder_->device.failed = true;
        OutputDebugStringA(e.what());
        return result;
      }
    }
  }
  return session_->Run(options, names, inputs.data(), inputs.size(), outputs, count);
}

} // namespace laya
