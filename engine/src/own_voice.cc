// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include <cxxime/own_voice.h>

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <limits>
#include <mutex>
#include <numeric>
#include <utility>

#include <onnxruntime_cxx_api.h>

#include <cxxime/data_path.h>
#include <cxxime/utf8_path.h>
#include <cxxime/voice_recognizer.h>

#include "user_data_file.h"
#include "voice_fft.h"
#include "voice_ort.h"

namespace cxxime {
namespace voice {

namespace {

using detail::kFftSize;
using detail::kPi;

constexpr std::size_t kHop = 160;     // 10 ms: a mel frame, and a row of probabilities
constexpr std::size_t kWindow = 400;  // 25 ms, in the middle of the FFT's 512 samples
constexpr std::size_t kSpectrum = kFftSize / 2 + 1;
constexpr double kPreemphasis = 0.97;
constexpr double kLogFloor = 1.0 / (1 << 24);

constexpr std::size_t kGap = kSampleRate / 2;  // silence between the sample and the recording

// The model works on blocks of 8 mel frames (80 ms). It reads the sound in pieces of 27.2 s, each with up
// to 3.2 s of what follows, and remembers earlier pieces as block embeddings: a cache of the most telling
// blocks, then the latest ones.
constexpr std::size_t kBlock = 8;
constexpr std::size_t kPieceFrames = 340 * kBlock;
constexpr std::size_t kAheadFrames = 40 * kBlock;
constexpr std::size_t kEmbedding = 512;
constexpr std::size_t kCacheBlocks = 264;
constexpr std::size_t kRecentBlocks = 40;
constexpr std::size_t kMoveBlocks = 300;  // moved from the latest ones to the cache at once, at least

using Matrix = std::vector<float>;  // rows one after the other

std::size_t blocks(std::size_t frames) { return (frames + kBlock - 1) / kBlock; }

void append_rows(Matrix* to, const Matrix& from, std::size_t first, std::size_t last, std::size_t columns) {
    to->insert(to->end(), from.begin() + first * columns, from.begin() + last * columns);
}

// ---- Mel frames ----

// Slaney's mel scale: linear below 1000 Hz, logarithmic above.
double mel_to_hz(double mel) {
    return mel < 15.0 ? mel * 200.0 / 3.0 : 1000.0 * std::exp((mel - 15.0) * std::log(6.4) / 27.0);
}
double hz_to_mel(double hz) {
    return hz < 1000.0 ? hz * 3.0 / 200.0 : 15.0 + std::log(hz / 1000.0) * 27.0 / std::log(6.4);
}

// One mel bin's weights over the FFT bins [first, first + weights.size()).
struct MelBin {
    std::size_t first = 0;
    std::vector<double> weights;
};

// Triangles of equal area from 0 to 8000 Hz (librosa.filters.mel, norm "slaney").
const std::vector<MelBin>& mel_bins() {
    static const std::vector<MelBin> bins = [] {
        const double step = hz_to_mel(kSampleRate / 2.0) / (kGateMelBins + 1);
        std::vector<MelBin> out(kGateMelBins);
        for (std::size_t b = 0; b < kGateMelBins; ++b) {
            const double left = mel_to_hz(b * step);
            const double center = mel_to_hz((b + 1) * step);
            const double right = mel_to_hz((b + 2) * step);
            for (std::size_t k = 0; k < kSpectrum; ++k) {
                const double hz = static_cast<double>(k) * kSampleRate / kFftSize;
                if (hz <= left || hz >= right) continue;
                if (out[b].weights.empty()) out[b].first = k;
                const double height = (std::min)((hz - left) / (center - left), (right - hz) / (right - center));
                out[b].weights.push_back(height * 2.0 / (right - left));
            }
        }
        return out;
    }();
    return bins;
}

// numpy.hanning(size)[i]
double hann(std::size_t i, std::size_t size) { return 0.5 - 0.5 * std::cos(2.0 * kPi * i / (size - 1)); }

// ---- What the model remembers of earlier pieces ----

struct SpeakerMemory {
    Matrix cache;         // block embeddings
    Matrix cache_probs;   // their speaker probabilities; the model's own until the cache is first compressed
    bool compressed = false;
    Matrix recent;        // block embeddings

    // A piece was read: `piece` holds its block embeddings (without the look-ahead), `probs` the speakers of
    // each block of cache + recent + piece, `silence` the embedding of silence.
    void update(const Matrix& piece, const Matrix& probs, const float* silence);

private:
    void compress(const float* silence);
};

void SpeakerMemory::update(const Matrix& piece, const Matrix& probs, const float* silence) {
    const std::size_t cached = cache.size() / kEmbedding;
    recent.insert(recent.end(), piece.begin(), piece.end());
    const std::size_t count = recent.size() / kEmbedding;
    if (count <= kRecentBlocks) return;
    const std::size_t moved = (std::min)((std::max)(kMoveBlocks, count - kRecentBlocks), count);
    if (!compressed) cache_probs.assign(probs.begin(), probs.begin() + cached * kGateSpeakers);
    append_rows(&cache, recent, 0, moved, kEmbedding);
    append_rows(&cache_probs, probs, cached, cached + moved, kGateSpeakers);
    recent.erase(recent.begin(), recent.begin() + moved * kEmbedding);
    if (cache.size() / kEmbedding > kCacheBlocks) compress(silence);
}

// Keeps kCacheBlocks blocks in their order: those that tell most about each speaker, and one of silence per
// speaker. The numbers are the model's (its reference code does the same).
void SpeakerMemory::compress(const float* silence) {
    constexpr float kLeast = 0.25f;
    constexpr double kNever = -std::numeric_limits<double>::infinity();
    constexpr double kAlways = std::numeric_limits<double>::infinity();
    constexpr int kPerSpeaker = static_cast<int>(kCacheBlocks / kGateSpeakers) - 1;
    const double ln2 = std::log(2.0);
    const std::size_t count = cache.size() / kEmbedding;

    // Scores by speaker, then block; block `count` is the silence. A block counts for a speaker who talks in it,
    // more when nobody else does.
    const std::size_t stride = count + 1;
    std::vector<double> scores(kGateSpeakers * stride, kNever);
    for (std::size_t block = 0; block < count; ++block) {
        const float* p = cache_probs.data() + block * kGateSpeakers;
        float quiet = 0.0f;
        for (std::size_t s = 0; s < kGateSpeakers; ++s) quiet += std::log((std::max)(1.0f - p[s], kLeast));
        for (std::size_t s = 0; s < kGateSpeakers; ++s) {
            if (p[s] <= 0.5f) continue;
            const float odds = std::log((std::max)(p[s], kLeast)) - std::log((std::max)(1.0f - p[s], kLeast));
            scores[s * stride + block] = static_cast<double>(odds + quiet) + ln2;
        }
    }
    const auto best_first = [&scores](std::size_t a, std::size_t b) { return scores[a] > scores[b]; };
    for (std::size_t s = 0; s < kGateSpeakers; ++s) {
        double* score = scores.data() + s * stride;
        // Enough blocks where this speaker is clear: the others are not needed.
        if (std::count_if(score, score + count, [](double v) { return v > 0; }) >= kPerSpeaker / 2) {
            std::replace_if(score, score + count, [](double v) { return v <= 0; }, kNever);
        }
        for (std::size_t block = kCacheBlocks; block < count; ++block) score[block] += 0.05;  // the new ones
        // Every speaker gets a share: his best blocks are raised, the very best twice.
        std::vector<std::size_t> order(count);
        const std::pair<int, double> shares[] = {{kPerSpeaker * 3 / 4, 2 * ln2}, {kPerSpeaker * 3 / 2, ln2}};
        for (const auto& [share, raise] : shares) {
            std::iota(order.begin(), order.end(), s * stride);
            std::stable_sort(order.begin(), order.end(), best_first);
            for (int i = 0; i < share; ++i) scores[order[i]] += raise;
        }
        score[count] = kAlways;
    }
    std::vector<std::size_t> chosen(scores.size());
    std::iota(chosen.begin(), chosen.end(), std::size_t{0});
    std::stable_sort(chosen.begin(), chosen.end(), best_first);
    chosen.resize(kCacheBlocks);
    // Places left over are silence, at the end.
    for (std::size_t& i : chosen) {
        if (scores[i] == kNever) i = scores.size();
    }
    std::sort(chosen.begin(), chosen.end());

    append_rows(&cache, Matrix(silence, silence + kEmbedding), 0, 1, kEmbedding);
    cache_probs.resize(cache_probs.size() + kGateSpeakers);
    Matrix kept, kept_probs;
    for (const std::size_t i : chosen) {
        const std::size_t block = i == scores.size() ? count : i % stride;
        append_rows(&kept, cache, block, block + 1, kEmbedding);
        append_rows(&kept_probs, cache_probs, block, block + 1, kGateSpeakers);
    }
    cache = std::move(kept);
    cache_probs = std::move(kept_probs);
    compressed = true;
}

// ---- The voice sample's file ----

constexpr char kSampleFile[] = "own-voice-sample.wav";
constexpr std::size_t kMinSample = kSampleRate;       // 1 s
constexpr std::size_t kMaxSample = 30 * kSampleRate;  // 30 s

// Copies of the sample left when saving was interrupted (write_user_data_file_atomically).
void delete_interrupted_copies() {
    const std::wstring path = own_voice_sample_path();
    const std::wstring folder = path.substr(0, path.find_last_of(L"\\/") + 1);
    WIN32_FIND_DATAW entry;
    const HANDLE find = FindFirstFileW((path + L".tmp.*").c_str(), &entry);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        DeleteFileW((folder + entry.cFileName).c_str());
    } while (FindNextFileW(find, &entry));
    FindClose(find);
}

// The header of a 16 kHz mono 16-bit PCM WAV file with `count` samples.
std::string wav_header(std::size_t count) {
    std::string out;
    const auto number = [&out](std::uint32_t value, int bytes) {
        for (int i = 0; i < bytes; ++i) out.push_back(static_cast<char>(value >> (8 * i)));
    };
    const std::uint32_t bytes = static_cast<std::uint32_t>(count * 2);
    out += "RIFF";
    number(36 + bytes, 4);
    out += "WAVEfmt ";
    number(16, 4);               // size of the format
    number(1, 2);                // PCM
    number(1, 2);                // mono
    number(kSampleRate, 4);
    number(kSampleRate * 2, 4);  // bytes a second
    number(2, 2);                // bytes a sample
    number(16, 2);               // bits a sample
    out += "data";
    number(bytes, 4);
    return out;
}

}  // namespace

std::vector<float> own_voice_mel(const std::vector<float>& sound, std::size_t first, std::size_t last) {
    static const std::vector<double> window = [] {
        std::vector<double> w(kFftSize);
        for (std::size_t i = 0; i < kWindow; ++i) w[(kFftSize - kWindow) / 2 + i] = hann(i, kWindow);
        return w;
    }();
    const std::vector<MelBin>& bins = mel_bins();
    std::vector<float> out((last - first) * kGateMelBins);
    std::vector<std::complex<double>> spectrum(kFftSize);
    std::vector<double> power(kSpectrum);
    for (std::size_t frame = first; frame < last; ++frame) {
        // The frame's middle is at frame * kHop; before and after the sound there is silence.
        for (std::size_t i = 0; i < kFftSize; ++i) {
            const std::ptrdiff_t at = static_cast<std::ptrdiff_t>(frame * kHop + i) - kFftSize / 2;
            double value = 0.0;
            if (at >= 0 && at < static_cast<std::ptrdiff_t>(sound.size())) {
                value = sound[at] - kPreemphasis * (at > 0 ? sound[at - 1] : 0.0f);
            }
            spectrum[i] = value * window[i];
        }
        detail::fft(spectrum);
        for (std::size_t k = 0; k < kSpectrum; ++k) power[k] = std::norm(spectrum[k]);
        float* row = out.data() + (frame - first) * kGateMelBins;
        for (std::size_t b = 0; b < kGateMelBins; ++b) {
            const MelBin& bin = bins[b];
            const double energy =
                std::inner_product(bin.weights.begin(), bin.weights.end(), power.begin() + bin.first, 0.0);
            row[b] = static_cast<float>(std::log(energy + kLogFloor));
        }
    }
    return out;
}

int own_voice_speaker(const std::vector<float>& probabilities, std::size_t sample_frames, float threshold) {
    const std::size_t frames = (std::min)(sample_frames, probabilities.size() / kGateSpeakers);
    double sums[kGateSpeakers] = {};
    for (std::size_t i = 0; i < frames * kGateSpeakers; ++i) sums[i % kGateSpeakers] += probabilities[i];
    const std::size_t user = std::max_element(sums, sums + kGateSpeakers) - sums;
    for (std::size_t frame = 0; frame < frames; ++frame) {
        if (probabilities[frame * kGateSpeakers + user] > threshold) return static_cast<int>(user);
    }
    return -1;
}

bool apply_own_voice(const std::vector<float>& user, std::size_t offset, const std::vector<float>& recording,
                     const GateOptions& options, std::vector<float>* gated) {
    const std::ptrdiff_t size = static_cast<std::ptrdiff_t>(recording.size());
    const std::ptrdiff_t start = static_cast<std::ptrdiff_t>(offset);
    const std::ptrdiff_t hop = static_cast<std::ptrdiff_t>(kHop);
    const std::ptrdiff_t margin = options.margin_ms * (kSampleRate / 1000);
    // What is kept: for each of the user's frames in the recording, its 10 ms and the margins.
    struct Range {
        std::ptrdiff_t first, last;
    };
    std::vector<Range> kept;
    for (std::size_t frame = 0; frame < user.size(); ++frame) {
        const std::ptrdiff_t middle = static_cast<std::ptrdiff_t>(frame) * hop - start;
        if (!(user[frame] > options.threshold) || middle + hop / 2 <= 0) continue;
        const std::ptrdiff_t first = (std::max)(middle - hop / 2 - margin, std::ptrdiff_t{0});
        const std::ptrdiff_t last = (std::min)(middle + hop / 2 + margin, size);
        if (first >= last) continue;
        if (kept.empty() || first > kept.back().last) {
            kept.push_back({first, last});
        } else {
            kept.back().last = last;
        }
    }
    if (kept.empty()) return false;

    std::vector<char> open(recording.size());
    for (const Range& range : kept) std::fill(open.begin() + range.first, open.begin() + range.last, char{1});
    // Raised-cosine fades. The recording's own start and end are not faded.
    const std::ptrdiff_t fade = options.fade_ms * (kSampleRate / 1000);
    std::vector<double> weights(fade);
    for (std::ptrdiff_t i = 0; i < fade; ++i) weights[i] = hann(i + 1, fade + 2);
    const double total = std::accumulate(weights.begin(), weights.end(), 0.0);
    // How much of a sample is kept: the share of what is open around it, 0 at the edge of a range (half of it is
    // open there) and 1 from half a fade inside.
    const auto gain = [&](std::ptrdiff_t at) {
        double share = 0.0;
        for (std::ptrdiff_t i = 0; i < fade; ++i) {
            if (open[std::clamp(at - fade / 2 + i, std::ptrdiff_t{0}, size - 1)]) share += weights[i];
        }
        return static_cast<float>(std::clamp(2.0 * share / total - 1.0, 0.0, 1.0));
    };

    const std::ptrdiff_t lead =
        (std::max)(options.lead_ms * std::ptrdiff_t{kSampleRate / 1000} - kept.front().first, std::ptrdiff_t{0});
    gated->assign(lead + size, 0.0f);
    for (const Range& range : kept) {
        for (std::ptrdiff_t at = range.first; at < range.last; ++at) {
            const bool near_edge = at - range.first < fade / 2 || range.last - at <= fade / 2;
            (*gated)[lead + at] = near_edge ? recording[at] * gain(at) : recording[at];
        }
    }
    return true;
}

// ---- The model ----

struct OwnVoiceGate::Impl {
    std::unique_ptr<Ort::Session> session;
    std::mutex mutex;                    // guards `running`
    Ort::RunOptions* running = nullptr;  // of the speakers() going on

    // `running` for as long as this lives.
    struct Running {
        Impl& impl;
        Ort::RunOptions options;
        explicit Running(Impl& owner) : impl(owner) { set(&options); }
        ~Running() { set(nullptr); }
        void set(Ort::RunOptions* now) {
            std::lock_guard<std::mutex> lock(impl.mutex);
            impl.running = now;
        }
    };

    // One piece: `mel` holds `frames` mel frames, the last `ahead` blocks only look ahead. Appends the rows of
    // the piece itself to *probabilities.
    bool read_piece(const Ort::RunOptions& options, Matrix* mel, std::size_t frames, std::size_t ahead,
                    SpeakerMemory* memory, Matrix* probabilities);
};

OwnVoiceGate::OwnVoiceGate() : impl_(std::make_unique<Impl>()) {}
OwnVoiceGate::~OwnVoiceGate() = default;

bool OwnVoiceGate::loaded() const { return impl_->session != nullptr; }

void OwnVoiceGate::unload() { impl_->session.reset(); }

void OwnVoiceGate::interrupt() {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->running) impl_->running->SetTerminate();
}

bool OwnVoiceGate::load(const std::wstring& model, int threads, std::string* error) {
    unload();
    if (!runtime_available()) {
        if (error) *error = "onnxruntime.dll not found";
        return false;
    }
    try {
        Ort::SessionOptions options;
        options.SetIntraOpNumThreads((std::max)(1, threads));
        options.SetInterOpNumThreads(1);
        options.AddConfigEntry("session.intra_op.allow_spinning", "0");
        // By path: the weights are in a second file beside it.
        impl_->session = std::make_unique<Ort::Session>(detail::voice_ort_env(), model.c_str(), options);
    } catch (const Ort::Exception& e) {
        if (error) *error = std::string("onnxruntime: ") + e.what();
        return false;
    }
    return true;
}

bool OwnVoiceGate::Impl::read_piece(const Ort::RunOptions& options, Matrix* mel, std::size_t frames,
                                    std::size_t ahead, SpeakerMemory* memory, Matrix* probabilities) {
    Matrix known = memory->cache;
    known.insert(known.end(), memory->recent.begin(), memory->recent.end());
    const std::size_t before = known.size() / kEmbedding;
    const std::size_t read = blocks(frames);
    std::vector<std::int64_t> mask(before + read, 1);
    known.reserve(1);  // a pointer even when nothing is known yet
    const std::int64_t mel_shape[] = {1, static_cast<std::int64_t>(frames), kGateMelBins};
    const std::int64_t known_shape[] = {1, static_cast<std::int64_t>(before), kEmbedding};
    const std::int64_t mask_shape[] = {1, static_cast<std::int64_t>(mask.size())};
    const Ort::MemoryInfo cpu = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    const Ort::Value inputs[] = {
        Ort::Value::CreateTensor<float>(cpu, mel->data(), mel->size(), mel_shape, 3),
        Ort::Value::CreateTensor<float>(cpu, known.data(), known.size(), known_shape, 3),
        Ort::Value::CreateTensor<std::int64_t>(cpu, mask.data(), mask.size(), mask_shape, 2),
    };
    const char* input_names[] = {"input_features", "cached_embeds", "attention_mask"};
    const char* output_names[] = {"logits", "chunk_embeds", "silence_embeds"};
    const std::vector<Ort::Value> outputs =
        session->Run(options, input_names, inputs, 3, output_names, 3);
    const auto values = [&outputs](int i) { return outputs[i].GetTensorTypeAndShapeInfo().GetElementCount(); };
    if (values(0) != mask.size() * kBlock * kGateSpeakers || values(1) != read * kEmbedding ||
        values(2) != kEmbedding) {
        return false;
    }

    Matrix rows(values(0));
    std::transform(outputs[0].GetTensorData<float>(), outputs[0].GetTensorData<float>() + rows.size(), rows.begin(),
                   [](float logit) { return 1.0f / (1.0f + std::exp(-logit)); });
    append_rows(probabilities, rows, before * kBlock, (mask.size() - ahead) * kBlock, kGateSpeakers);

    Matrix block_probs(mask.size() * kGateSpeakers);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        block_probs[i / (kBlock * kGateSpeakers) * kGateSpeakers + i % kGateSpeakers] += rows[i] / kBlock;
    }
    const float* embeddings = outputs[1].GetTensorData<float>();
    memory->update(Matrix(embeddings, embeddings + (read - ahead) * kEmbedding), block_probs,
                   outputs[2].GetTensorData<float>());
    return true;
}

GateResult OwnVoiceGate::speakers(const std::vector<float>& sound, const std::function<bool()>& cancelled,
                                  std::vector<float>* probabilities, std::string* error) {
    probabilities->clear();
    if (!loaded()) {
        if (error) *error = "model not loaded";
        return GateResult::kFailed;
    }
    const std::size_t frames = sound.size() / kHop;
    SpeakerMemory memory;
    try {
        Impl::Running running(*impl_);
        for (std::size_t first = 0; first < frames; first += kPieceFrames) {
            if (cancelled && cancelled()) return GateResult::kCancelled;
            const std::size_t last = (std::min)(first + kPieceFrames, frames);
            const std::size_t ahead = (std::min)(last + kAheadFrames, frames);
            Matrix mel = own_voice_mel(sound, first, ahead);
            if (!impl_->read_piece(running.options, &mel, ahead - first, blocks(ahead - first) - blocks(last - first),
                                   &memory, probabilities)) {
                if (error) *error = "unexpected model output";
                return GateResult::kFailed;
            }
            probabilities->resize(last * kGateSpeakers);  // the last block may go past the end
        }
    } catch (const Ort::Exception& e) {
        if (cancelled && cancelled()) return GateResult::kCancelled;  // interrupt()
        if (error) *error = std::string("onnxruntime: ") + e.what();
        return GateResult::kFailed;
    }
    return GateResult::kOk;
}

GateResult OwnVoiceGate::run(const std::vector<float>& sample, const std::vector<float>& recording,
                             const GateOptions& options, const std::function<bool()>& cancelled,
                             std::vector<float>* gated, std::string* error) {
    std::vector<float> sound = sample;
    sound.resize(sample.size() + kGap, 0.0f);
    sound.insert(sound.end(), recording.begin(), recording.end());
    std::vector<float> probabilities;
    const GateResult result = speakers(sound, cancelled, &probabilities, error);
    if (result != GateResult::kOk) return result;
    const int speaker = own_voice_speaker(probabilities, sample.size() / kHop, options.threshold);
    if (speaker < 0) {
        if (error) *error = "no voice in the sample";
        return GateResult::kFailed;
    }
    std::vector<float> user(probabilities.size() / kGateSpeakers);
    for (std::size_t frame = 0; frame < user.size(); ++frame) {
        user[frame] = probabilities[frame * kGateSpeakers + speaker];
    }
    return apply_own_voice(user, sample.size() + kGap, recording, options, gated) ? GateResult::kOk
                                                                                  : GateResult::kNotFound;
}

// ---- The voice sample's file ----

std::wstring own_voice_sample_path() { return utf8_to_wide_path(local_data_path(kSampleFile)); }

std::string own_voice_sample_to_wav(const std::vector<float>& sample) {
    std::vector<std::int16_t> pcm(sample.size());
    std::transform(sample.begin(), sample.end(), pcm.begin(), [](float value) {
        return static_cast<std::int16_t>(std::clamp(std::lround(value * 32768.0f), -32768L, 32767L));
    });
    std::string wav = wav_header(pcm.size());
    wav.append(reinterpret_cast<const char*>(pcm.data()), pcm.size() * 2);
    return wav;
}

bool own_voice_sample_from_wav(const std::string& wav, std::vector<float>* sample) {
    const std::size_t header = wav_header(0).size();
    if (wav.size() < header) return false;
    const std::size_t count = (wav.size() - header) / 2;
    if (count < kMinSample || count > kMaxSample || wav.compare(0, header, wav_header(count)) != 0) return false;
    std::vector<std::int16_t> pcm(count);
    std::memcpy(pcm.data(), wav.data() + header, count * 2);
    sample->resize(count);
    std::transform(pcm.begin(), pcm.end(), sample->begin(), [](std::int16_t value) { return value / 32768.0f; });
    return true;
}

bool read_own_voice_sample(std::vector<float>* sample) {
    std::string wav;
    return read_text_file_utf8(local_data_path(kSampleFile), &wav, wav_header(0).size() + kMaxSample * 2) &&
           own_voice_sample_from_wav(wav, sample);
}

bool write_own_voice_sample(const std::vector<float>& sample) {
    if (sample.size() < kMinSample || sample.size() > kMaxSample) return false;
    delete_interrupted_copies();
    return write_user_data_file_atomically(local_data_path(kSampleFile), own_voice_sample_to_wav(sample));
}

bool delete_own_voice_sample() {
    delete_interrupted_copies();
    return DeleteFileW(own_voice_sample_path().c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND;
}

}  // namespace voice
}  // namespace cxxime
