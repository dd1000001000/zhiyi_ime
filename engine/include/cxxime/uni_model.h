// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 高级模型: one base, of 0.5B or 1.7B, with a LoRA for each function (uni_files.h), run by our llama-server
// (llama_process.h). It writes (/completion) and gives candidates a score (/score). zhiyi-server asks it through
// uni_queue.h only; Settings starts its own for the speed line.
#ifndef CXXIME_UNI_MODEL_H_
#define CXXIME_UNI_MODEL_H_

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace cxxime {

struct Config;

namespace uni {

enum class Lora { kChoice, kPredict, kCompose, kCorrect, kMemory };  // slots and --lora ids follow this order
const char* lora_id(Lora lora);                       // "choice" "predict" "compose" "correct" "memory"
bool lora_from_id(const std::string& id, Lora* lora);
int slots_of(Lora lora);                              // 2 for kCorrect (改错 and 整理 at once) and kCompose
                                                      // (without and with found notes), else 1

struct InstalledLora {
    Lora lora = Lora::kChoice;
    std::wstring file;  // file name only
    std::vector<std::string> can;  // uni_files.h
};
struct InstalledModel {
    std::uint32_t version = 0;
    std::wstring dir, server, base;    // the version's folder (ends in '\'), llama-server.exe and the base, full paths
    std::vector<InstalledLora> loras;  // in the order of Lora
    bool has(Lora lora) const;
    std::vector<std::string> can(Lora lora) const;  // InstalledLora::can; none when it is not installed
    bool can(Lora lora, const std::string& what) const;
};
bool operator==(const InstalledModel& a, const InstalledModel& b);
inline bool operator!=(const InstalledModel& a, const InstalledModel& b) { return !(a == b); }
// The 1.7B (`large`, playground.uni.model) or the 0.5B. False without a base and a runtime. A LoRA whose file is missing or
// that names another base is left out.
bool find_installed(bool large, InstalledModel* installed);
const char* model_dir(bool large);  // its folder in local_data_dir()
// 混输 can be used: 高级模型 is on, and its compose LoRA is installed or the user's own model is chosen for it. Reads files, so it is asked when a config is
// applied and when a session gets the focus, never on a key.
bool mixed_ready(const Config& config);
// The model 混输 has reads the marks of code (MixedOptions::code): the user's own, or a LoRA that learned them. Asked as mixed_ready.
bool mixed_reads_code(const Config& config);
// 改错 can be used: it is on, and its LoRA is installed or the user's own model is chosen for it. Reads files, as mixed_ready.
bool correct_ready(const Config& config);

// What the prompt starts with: the way of typing or the task, as the model was trained (TAGS of
// bench/unimodel/fourlora.py).
inline constexpr char kTagPinyin[] = "简体拼音";
inline constexpr char kTagWubi[] = "简体五笔";
inline constexpr char kTagHantPinyin[] = "繁體拼音";
inline constexpr char kTagZhuyin[] = "繁體注音";
inline constexpr char kTagJyutping[] = "繁體粵拼";
inline constexpr char kTagHantWubi[] = "繁體五笔";
inline constexpr char kTagCorrectHans[] = "简体改错";
inline constexpr char kTagCorrectHant[] = "繁體改錯";
inline constexpr char kTagTidyHans[] = "简体整理";
inline constexpr char kTagTidyHant[] = "繁體整理";
inline constexpr char kTagCangjie5[] = "繁體倉頡五代";
inline constexpr char kTagCangjie3[] = "繁體倉頡三代";
inline constexpr char kTagQuick[] = "繁體速成";
inline constexpr char kTagArray[] = "繁體行列";
inline constexpr char kTagMemory[] = "记忆排序";
inline constexpr char kTagNotes[] = "记忆总结";
inline constexpr char kTagEnglish[] = "英文";

struct Prompt {                                       // UTF-8, as typed; build_prompt makes it safe
    std::string tag;                                  // one of the kTag... constants above
    std::vector<std::string> pinned, recalled;        // notes, together at most 10
    std::string before, after;                        // around the caret: the last 512, the first 128 characters
    std::string input;                                // 256
    std::vector<std::string> words;                   // 10
    std::string written;                              // put after <|fim_middle|>: the model goes on from here
};
std::string build_prompt(const Prompt& prompt);
std::string prompt_start(const Prompt& prompt);       // build_prompt up to the end of `before`
// A note as the LoRAs were trained with it: one line, in the script of the tag. Traditional (always the Taiwan forms, as
// OpenCC's s2tw) only when it holds a character that is Simplified and nothing else (issue #107): 朴元淳 and 幸福里 stay.
// Any other tag (记忆总结) gets it as it is.
std::string note_line(const std::string& note, const std::string& tag);

// kLoading: the time limit passed while the model was still being loaded (混输 says so in the candidate window).
// kUnavailable: not installed, or it does not run on this device.
enum class Status { kOk, kCancelled, kTimeout, kLoading, kUnavailable, kFailed };
struct Token {
    std::string text;
    float probability = 0;  // the model's, 0..1
};
struct Written {
    Status status = Status::kFailed;
    std::string text;
    std::vector<Token> tokens;
    bool ended = false;  // the model ended it, not max_tokens
    int waited_ms = 0;   // behind other requests, before the model got it (UniQueue)
};
struct Scores {
    Status status = Status::kFailed;
    // One per candidate, in order. -infinity where the model has no opinion: an empty one, or one of more than 127 tokens.
    std::vector<double> ln_p;
};

class Model {                                         // one running server
public:
    struct Options {
        std::string device;  // "cpu", or a card key (gpu_adapters.h)
        int threads = 4;     // on the processor
        const std::atomic<bool>* cancel = nullptr;  // looked at while it starts
        int context_tokens = 0;  // for all slots together; 0: by their number
    };
    Model();
    ~Model();
    Model(const Model&) = delete;
    Model& operator=(const Model&) = delete;

    // Until it is ready and, on a card, warmed up: that takes seconds the first time on a computer.
    bool start(const InstalledModel& installed, const Options& options, std::string* error);
    void stop();                                      // not while a request runs, as LlamaProcess
    bool running() const;
    bool crashed() const;                             // as LlamaProcess
    const std::string& device() const;
    const InstalledModel& installed() const;
    // `slot`: 0 .. slots_of(lora) - 1. One request a slot at a time. max_tokens 0: only reads the prompt (llama-server
    // still writes one token, which is dropped).
    Written write(Lora lora, int slot, const Prompt& prompt, int max_tokens, int timeout_ms,
                  const std::atomic<bool>* cancel = nullptr) const;
    // At most 256 candidates.
    Scores score(Lora lora, const Prompt& prompt, const std::vector<std::string>& candidates, int timeout_ms) const;
    // Only reads `start`, the beginning of a prompt: a later score() whose prompt starts the same reads the rest.
    Status read(Lora lora, const std::string& start, int timeout_ms) const;
    // Settings' speed line: the fixed sentence, once to warm up and three times; the fastest in ms, 0 when an answer is wrong.
    int time_conversion() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace uni
}  // namespace cxxime

#endif  // CXXIME_UNI_MODEL_H_
