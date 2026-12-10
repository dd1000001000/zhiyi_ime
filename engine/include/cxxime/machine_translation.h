// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Offline translation of candidates the language pack has no translation for
// (docs/learning-mode.md): the downloaded model run by llama.cpp's llama-server.exe
// (translator_files.h) on a graphics card or the CPU, asked over HTTP on 127.0.0.1 with a random
// key. One request per candidate; the server's parallel slots translate a page at once. On the
// processor, the first page of a new context is one request with "shared_prefix" (the patched
// runtime computes the prompts' common start once).
#ifndef CXXIME_MACHINE_TRANSLATION_H_
#define CXXIME_MACHINE_TRANSLATION_H_

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <cxxime/context_budget.h>

namespace cxxime {
namespace mt {

// The parallel slots: a page has at most this many candidates to translate.
constexpr int kParallel = 10;

// learning.translator_device for the processor instead of a graphics card.
inline constexpr char kCpuDevice[] = "cpu";

// How a model is asked (translator.json "prompt"; the model was trained on it):
//   ""            Hy-MT2-1.8B (translator v1): its own Chinese template, through the chat API
//   "zhiyi-mt-1"  the distilled models (v2, v3): student_prompt(), raw through /completion
inline constexpr char kStudentPrompt[] = "zhiyi-mt-1";

struct InstalledModel {
    std::wstring dir;     // ...\translator\ (ends in '\')
    std::wstring model;   // the .gguf file
    std::wstring server;  // runtime\llama-server.exe
    std::uint32_t version = 0;
    std::string name;     // the version as shown after "v" ("4-1026"); "" = `version`
    std::string prompt;   // "" or kStudentPrompt
};

// The model and runtime in local_data_dir()\translator, when both are there.
bool find_installed(InstalledModel* installed);

struct Item {
    std::string target;  // en ja ko fr de es ru zh
    std::string text;
    std::string source = "zh";  // the candidate's language: zh, or en for English candidates
};

// Whether a candidate is worth translating: some letters, at most 32 characters, not only
// digits and symbols.
bool translatable(const std::string& text);

// The model's answer as shown after a candidate: the first line, trimmed, without quotes;
// empty when it only repeats the candidate.
std::string clean_translation(const std::string& source, const std::string& answer);

// A candidate's translation, with the parts of speech the model's head found for it in its
// context (translator v4-1026 and later on the patched runtime): Universal Dependencies tags
// (plus CLF, ONOM, NONE) and their probabilities, most likely first; empty without a head.
struct Translation {
    std::string text;
    std::vector<std::pair<std::string, float>> pos;
};

// learning.translator_pos_min_probability and learning.translator_pos_max_labels.
struct PosLabels {
    float min_probability = 0.4f;
    int max_labels = 3;
};

// A translation as the candidate window takes it (candidate_presentation.h): with the parts of
// speech at least labels.min_probability likely, at most labels.max_labels of them, as the
// glossary's labels ("adv./adj."). Tags with the same label count together (NOUN and PROPN are
// both "n."); NONE (phrases, sentences), X, SYM and PUNCT get none.
std::string labelled_translation(const Translation& translation, const PosLabels& labels);

// The prompt for one candidate (Hy-MT2's templates), with the text before it when given.
std::string translation_prompt(const std::string& target, const std::string& text,
                               const std::string& context);

// The distilled model's prompt (kStudentPrompt), byte for byte what it was trained on
// (bench/mt_student.py; a test compares the two):
//   <|im_start|>system\nTranslate the input method candidate into English. ...<|im_end|>\n
//   <|im_start|>user\nContext: <text before>\nChinese: <candidate><|im_end|>\n
//   <|im_start|>assistant\n
// without the Context line when there is no text before.
std::string student_prompt(const Item& item, const std::string& context);

// F4 (D6): the server's slot holds 512 tokens and 48 are predicted; the instruction and the chat template
// take at most 96. The rest is for the context and the candidate: kTranslateContextTokens
// (context_budget.h), from which the translator's cap in characters is derived too.
constexpr std::size_t kContextTokenBudget = static_cast<std::size_t>(kTranslateContextTokens);
// The context cut from its start so that the context and the longest candidate of `items` together take at
// most kContextTokenBudget bytes (a byte-level tokenizer never makes more tokens than bytes): a prompt never
// overflows the slot, which the server would refuse. Starts on a character; a short context is unchanged
// except for its line breaks (normalize_translation_context, applied first: the cut counts the one-line text).
std::string fit_translation_context(const std::string& context, const std::vector<Item>& items);

// The text before the caret on one line, as the translator was trained (user 2026-12-08: 0 of ~650k training
// contexts held a line break, and the line above leaked into translations). Every run of line breaks (CR, LF,
// VT, FF, U+0085, U+2028, U+2029), with the spaces and tabs next to it, becomes one ASCII space; such a run at
// either end goes. Other whitespace is left as it is. Plugins get the raw text (plugin_translation.cc).
std::string normalize_translation_context(const std::string& context);

// The key of a remembered translation (server/src/machine_translator.cc): the target, a 64-bit hash of the
// context with its length (the cache keeps no copy of the text before the caret) and the candidate.
std::string cache_key(const std::string& target, const std::string& context, const std::string& text);

// One running llama-server.exe. Not thread-safe except translate(), which may run from several
// threads at once.
class LlamaServer {
public:
    LlamaServer();
    ~LlamaServer();
    LlamaServer(const LlamaServer&) = delete;
    LlamaServer& operator=(const LlamaServer&) = delete;

    // Starts it on the graphics card `device_key` (gpu_adapters.h), or the processor for
    // kCpuDevice, and waits until it is ready and warmed up (a few seconds). False with a
    // log-style reason in *error.
    bool start(const InstalledModel& installed, const std::string& device_key, std::string* error);
    void stop();
    bool running() const;
    const std::string& device() const { return device_; }

    // The translations, in the order of `items` (empty where it failed), asked in parallel; with
    // their parts of speech when the model has a head.
    std::vector<Translation> translate(const std::vector<Item>& items, const std::string& context,
                                       int timeout_ms = 10000);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    std::string device_;
    std::string prompt_;  // InstalledModel::prompt of the running model
};

}  // namespace mt
}  // namespace cxxime

#endif  // CXXIME_MACHINE_TRANSLATION_H_
