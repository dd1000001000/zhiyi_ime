// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// "Only my own voice" (issue #118, docs/voice-input.md): before a recording is recognized, everything
// the user did not say is muted. The speaker model (Nemotron 3 Diarization, voice_files.h) hears the
// user's voice sample, half a second of silence and the recording in one go and tells for every 10 ms
// which of up to 8 speakers talk; the user is the speaker of the sample. CPU only.
#ifndef CXXIME_OWN_VOICE_H_
#define CXXIME_OWN_VOICE_H_

#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <cxxime/voice_files.h>

namespace cxxime {
namespace voice {

struct GateOptions {
    float threshold = 0.5f;  // the user speaks where the probability is above this
    int margin_ms = 100;     // kept before and after
    int fade_ms = 20;        // inside the margins
    int lead_ms = 300;       // at least this much sound before the first kept speech
};

enum class GateResult {
    kOk,
    kNotFound,   // nothing in the recording is the sample's speaker
    kCancelled,
    kFailed,     // *error tells why; the caller goes on with the raw recording
};

constexpr std::size_t kGateSpeakers = 8;
constexpr std::size_t kGateMelBins = 128;

// Sound is 16 kHz mono in [-1, 1]. One thread at a time.
class OwnVoiceGate {
public:
    OwnVoiceGate();
    ~OwnVoiceGate();
    OwnVoiceGate(const OwnVoiceGate&) = delete;
    OwnVoiceGate& operator=(const OwnVoiceGate&) = delete;

    // model: InstalledOwnVoice::model. False with *error when it or the runtime cannot be loaded.
    bool load(const std::wstring& model, int threads, std::string* error);
    bool loaded() const;
    void unload();
    // *gated (only with kOk): the recording with everything but the user's voice muted. Nothing is cut out;
    // silence is put in front when the speech starts earlier than lead_ms. `cancelled` (may be empty) is
    // asked before each piece of 27.2 s, and after interrupt().
    GateResult run(const std::vector<float>& sample, const std::vector<float>& recording, const GateOptions& options,
                   const std::function<bool()>& cancelled, std::vector<float>* gated, std::string* error);
    // The first step of run(): for each whole 10 ms of `sound` how likely each of the kGateSpeakers talks
    // (row by row). kOk, kCancelled or kFailed.
    GateResult speakers(const std::vector<float>& sound, const std::function<bool()>& cancelled,
                        std::vector<float>* probabilities, std::string* error);
    // From any thread, once `cancelled` returns true: ends the piece the model is working on. Never waits.
    void interrupt();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// The steps without the model.

// The model's log mel frames [first, last) of `sound`: 10 ms each, kGateMelBins, row by row.
std::vector<float> own_voice_mel(const std::vector<float>& sound, std::size_t first, std::size_t last);
// The user among the speakers: the likeliest one over the first `sample_frames` frames; -1 when nobody
// there is above the threshold.
int own_voice_speaker(const std::vector<float>& probabilities, std::size_t sample_frames, float threshold);
// Mutes the recording, which starts `offset` samples into the sound the user's probabilities (one per
// 10 ms) are about. False when nothing is kept.
bool apply_own_voice(const std::vector<float>& user, std::size_t offset, const std::vector<float>& recording,
                     const GateOptions& options, std::vector<float>* gated);

// The user's voice sample, own-voice-sample.wav in local_data_dir() (16 kHz mono 16-bit PCM). It leaves this
// PC only in a backup the user exports: never in a log, or anything a plugin or an AI program gets.
std::wstring own_voice_sample_path();
// False when there is none, or it is not such a file of 1 to 30 s.
bool read_own_voice_sample(std::vector<float>* sample);
// Replaces the old one, which stays when this fails.
bool write_own_voice_sample(const std::vector<float>& sample);
// True when there is none afterwards.
bool delete_own_voice_sample();
// The file's bytes, which a backup carries too, and back. False when they are not such a file of 1 to 30 s.
std::string own_voice_sample_to_wav(const std::vector<float>& sample);
bool own_voice_sample_from_wav(const std::string& wav, std::vector<float>* sample);

}  // namespace voice
}  // namespace cxxime

#endif  // CXXIME_OWN_VOICE_H_
