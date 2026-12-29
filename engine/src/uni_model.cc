// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/uni_model.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>

#include <windows.h>

#include <json.hpp>

#include <cxxime/config.h>
#include <cxxime/data_path.h>
#include <cxxime/llama_process.h>
#include <cxxime/model_provider.h>
#include <cxxime/script_convert.h>
#include <cxxime/uni_files.h>

#include "laya/text_util.h"

namespace cxxime {
namespace uni {
namespace {

constexpr const char* kLoraIds[] = {"choice", "predict", "compose", "correct", "memory"};  // in the order of Lora

using Clock = std::chrono::steady_clock;

constexpr int kSlotTokens = 2048;
// The slots share their room, and one prompt can take more than its part: ten long notes with all the other fields
// have about 2,500 tokens, and correct reads two at once.
constexpr int kMinContext = 6144;
constexpr char kCpuDevice[] = "cpu";
// llama-server guesses the next tokens without a model: it looks for the last kGuessAfter tokens earlier in the prompt and
// tries the up to kGuessTokens that followed them there. What 改错 and 整理 write is nearly a copy of their input.
constexpr int kGuessAfter = 2;
constexpr int kGuessTokens = 12;

// What a card reads once when the model has started: a middle and a long text before the caret, and ten notes with it
// (more than llama-server computes at once). Other tags, so that none finds the start of another in the cache.
struct WarmUp {
    const char* tag;
    size_t before, notes;
};
constexpr WarmUp kWarmUps[] = {{kTagPinyin, 256, 0}, {kTagWubi, 512, 0}, {kTagMemory, 512, 10}};
constexpr int kWarmUpTimeoutMs = 60000;

// How much of each field the model was trained with, in characters (and notes, words): more only confuses it.
constexpr size_t kMaxNotes = 10;
constexpr size_t kMaxNote = 256;
constexpr size_t kMaxBefore = 512;
constexpr size_t kMaxAfter = 128;
constexpr size_t kMaxInput = 256;
constexpr size_t kMaxWords = 10;

std::wstring wide(const std::string& s) { return laya::utf8_to_wide(s); }

bool file_exists(const std::wstring& path) {
    std::error_code error;
    return std::filesystem::is_regular_file(path, error);
}

// The text in Unicode's composed form (NFC), as the tokenizer of the training made it: llama-server does not, and
// "e" with a combining accent would be other tokens. A text that is not valid stays as it is.
std::string composed(const std::string& text) {
    const std::wstring in = wide(text);
    const int length = static_cast<int>(in.size());
    if (length == 0 || IsNormalizedString(NormalizationC, in.data(), length)) return text;
    // The first answer is a guess; when it is too small the next one says how much is wanted.
    for (int size = NormalizeString(NormalizationC, in.data(), length, nullptr, 0); size > 0;) {
        std::wstring out(static_cast<size_t>(size), L'\0');
        const int written = NormalizeString(NormalizationC, in.data(), length, out.data(), size);
        if (written > 0) {
            out.resize(static_cast<size_t>(written));
            return laya::wide_to_utf8(out);
        }
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) break;
        size = -written;
    }
    return text;
}

// What the user typed, safe inside a prompt: llama-server reads special tokens (<|...|>) anywhere in it.
std::string safe(const std::string& text) { return laya::replace_all(composed(text), "<|", "< |"); }

std::string first_characters(const std::string& text, size_t count) {
    size_t end = 0;
    for (; end < text.size(); ++end) {
        const bool starts_character = (static_cast<unsigned char>(text[end]) & 0xC0) != 0x80;
        if (starts_character && count-- == 0) break;
    }
    return text.substr(0, end);
}

}  // namespace

std::string note_line(const std::string& note, const std::string& tag) {
    std::string line = laya::replace_all(composed(note), "\r\n", " ");
    std::replace_if(line.begin(), line.end(), [](char c) { return c == '\r' || c == '\n'; }, ' ');
    for (const char* mark : {"<|", "|>"}) line = laya::replace_all(line, mark, "");
    const bool hant = tag.rfind("繁體", 0) == 0;
    if (hant || tag.rfind("简体", 0) == 0) {
        const std::shared_ptr<const ScriptConverter> converter = ScriptConverter::shared();
        if (!hant) line = converter->convert(line, ConvertDirection::kToSimplified);
        else if (converter->has_simplified_only(line)) line = converter->traditional_text(line, Variant::kTaiwan);
    }
    return first_characters(safe(line), kMaxNote);
}

const char* lora_id(Lora lora) { return kLoraIds[static_cast<int>(lora)]; }

bool lora_from_id(const std::string& id, Lora* lora) {
    const auto found = std::find(std::begin(kLoraIds), std::end(kLoraIds), id);
    if (found == std::end(kLoraIds)) return false;
    *lora = static_cast<Lora>(found - std::begin(kLoraIds));
    return true;
}

int slots_of(Lora lora) { return lora == Lora::kCorrect || lora == Lora::kCompose ? 2 : 1; }

bool InstalledModel::has(Lora lora) const {
    return std::any_of(loras.begin(), loras.end(), [lora](const InstalledLora& one) { return one.lora == lora; });
}

std::vector<std::string> InstalledModel::can(Lora lora) const {
    const auto found = std::find_if(loras.begin(), loras.end(), [lora](const InstalledLora& one) { return one.lora == lora; });
    return found == loras.end() ? std::vector<std::string>() : found->can;
}

bool InstalledModel::can(Lora lora, const std::string& what) const {
    const std::vector<std::string> all = can(lora);
    return std::find(all.begin(), all.end(), what) != all.end();
}

bool operator==(const InstalledModel& a, const InstalledModel& b) {
    return a.version == b.version && a.dir == b.dir && a.server == b.server && a.base == b.base &&
           std::equal(a.loras.begin(), a.loras.end(), b.loras.begin(), b.loras.end(),
                      [](const InstalledLora& x, const InstalledLora& y) { return x.lora == y.lora && x.file == y.file; });
}

const char* model_dir(bool large) { return large ? kUniLargeDir : kUniDir; }

bool find_installed(bool large, InstalledModel* installed) {
    const std::wstring root = wide(local_data_dir()) + wide(model_dir(large)) + L"\\";
    std::ifstream file(root + wide(kUniInstalled));
    const nlohmann::json state = nlohmann::json::parse(file, nullptr, false);
    const auto text = [](const nlohmann::json& object, const char* name) {
        const auto found = object.is_object() ? object.find(name) : object.end();
        return found != object.end() && found->is_string() ? found->get<std::string>() : std::string();
    };
    if (!state.is_object() || text(state, "dir").empty() || !state.contains("base")) return false;
    const std::string base_file = text(state["base"], "file");
    const std::string base_version = text(state["base"], "version");
    if (base_file.empty()) return false;

    InstalledModel found;
    if (state.contains("version") && state["version"].is_number_unsigned()) {
        found.version = state["version"].get<std::uint32_t>();
    }
    found.dir = root + wide(text(state, "dir")) + L"\\";
    found.base = found.dir + wide(base_file);
    found.server = found.dir + wide(kUniRuntimeDir) + L"\\" + wide(kUniServerExe);
    if (!file_exists(found.base) || !file_exists(found.server)) return false;
    if (state.contains("loras") && state["loras"].is_array()) {
        for (const nlohmann::json& one : state["loras"]) {
            InstalledLora lora;
            lora.file = wide(text(one, "file"));
            // A LoRA of another base would write nonsense; one of a later program is not known here.
            if (!lora_from_id(text(one, "id"), &lora.lora) || found.has(lora.lora) || lora.file.empty() ||
                text(one, "base") != base_version || !file_exists(found.dir + lora.file)) {
                continue;
            }
            if (one.contains("can") && one["can"].is_array()) {
                for (const nlohmann::json& name : one["can"]) {
                    if (name.is_string()) lora.can.push_back(name.get<std::string>());
                }
            }
            found.loras.push_back(std::move(lora));
        }
    }
    std::sort(found.loras.begin(), found.loras.end(),
              [](const InstalledLora& a, const InstalledLora& b) { return a.lora < b.lora; });
    if (installed) *installed = std::move(found);
    return true;
}

bool mixed_ready(const Config& config) {
    if (!config.uni.enable) return false;
    if (!own_model(config.plugins, AdvancedFunction::kConvert).empty()) return true;
    InstalledModel installed;
    return find_installed(config.uni.large_model(), &installed) && installed.has(Lora::kCompose);
}

bool mixed_reads_code(const Config& config) {
    if (!own_model(config.plugins, AdvancedFunction::kConvert).empty()) return true;
    InstalledModel installed;
    return find_installed(config.uni.large_model(), &installed) && installed.can(Lora::kCompose, kUniCanCode);
}

bool correct_ready(const Config& config) {
    if (!config.uni.enable || !config.uni.correct.enable) return false;
    if (!own_model(config.plugins, AdvancedFunction::kCorrect).empty()) return true;
    InstalledModel installed;
    return !config.uni.device.empty() && find_installed(config.uni.large_model(), &installed) && installed.has(Lora::kCorrect);
}

std::string prompt_start(const Prompt& prompt) {
    std::string out = "<|file_sep|>" + prompt.tag;
    size_t notes = 0;  // pinned and recalled together
    const auto add_notes = [&](const char* token, const std::vector<std::string>& list) {
        std::string before = token;
        for (const std::string& note : list) {
            if (notes == kMaxNotes) return;
            const std::string line = note_line(note, prompt.tag);
            if (line.find_first_not_of(' ') == std::string::npos) continue;
            out += before + line;
            before = "\n";
            ++notes;
        }
    };
    add_notes("<|repo_name|>", prompt.pinned);
    add_notes("<|object_ref_start|>", prompt.recalled);
    return out + "<|fim_suffix|>" + laya::utf8_tail(safe(prompt.before), kMaxBefore);
}

std::string build_prompt(const Prompt& prompt) {
    std::string out = prompt_start(prompt);
    if (!prompt.after.empty()) out += "<|quad_start|>" + first_characters(safe(prompt.after), kMaxAfter);
    out += "<|fim_prefix|>" + first_characters(safe(prompt.input), kMaxInput);
    for (size_t i = 0; i < prompt.words.size() && i < kMaxWords; ++i) {
        out += (i == 0 ? "<|fim_pad|>" : "、") + safe(prompt.words[i]);
    }
    return out + "<|fim_middle|>" + safe(prompt.written);
}

namespace {

int slot_count(const std::vector<InstalledLora>& loras) {
    int slots = 0;
    for (const InstalledLora& one : loras) slots += slots_of(one.lora);
    return (std::max)(1, slots);
}

// The body all requests start with: the prompt, the LoRA (its place in --lora) and its slot. Each LoRA keeps slots of
// its own, so that the prompt it has read stays there while others are asked. Null when it is not installed.
nlohmann::json request_body(const InstalledModel& installed, Lora lora, int slot, const std::string& prompt) {
    int first_slot = 0;
    for (size_t id = 0; id < installed.loras.size(); ++id) {
        if (installed.loras[id].lora == lora) {
            return {{"prompt", prompt},
                    {"id_slot", first_slot + slot},
                    {"lora", {{{"id", id}, {"scale", 1.0}}}}};
        }
        first_slot += slots_of(installed.loras[id].lora);
    }
    return nullptr;
}

std::string dump(const nlohmann::json& body) {
    return body.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

}  // namespace

struct Model::Impl {
    LlamaProcess process;
    InstalledModel installed;
};

Model::Model() : impl_(new Impl) {}
Model::~Model() { stop(); }

bool Model::start(const InstalledModel& installed, const Options& options, std::string* error) {
    stop();
    const int slots = slot_count(installed.loras);
    LlamaProcess::Launch launch;
    launch.server = installed.server;
    launch.model = installed.base;
    launch.device = options.device;
    launch.threads = options.threads;
    launch.cancel = options.cancel;
    // --kv-unified: the slots share one cache, so an idle one costs nothing (and /score needs it). -fit off: the
    // server would otherwise choose a smaller context by itself.
    const int context = options.context_tokens > 0 ? options.context_tokens : (std::max)(kSlotTokens * slots, kMinContext);
    launch.arguments = L" -np " + std::to_wstring(slots) + L" -c " + std::to_wstring(context) +
                       L" --kv-unified -fit off --spec-type ngram-simple --spec-ngram-simple-size-n " +
                       std::to_wstring(kGuessAfter) + L" --spec-ngram-simple-size-m " + std::to_wstring(kGuessTokens);
    if (!installed.loras.empty()) {
        // One value with commas between the files: relative to the server's folder, because the user's path may
        // hold a comma itself.
        std::wstring files;
        for (const InstalledLora& one : installed.loras) files += (files.empty() ? L"..\\" : L",..\\") + one.file;
        launch.arguments += L" --lora " + files + L" --lora-init-without-apply";
    }
    if (!impl_->process.start(launch, error)) return false;
    impl_->installed = installed;
    if (options.device == kCpuDevice || installed.loras.empty()) return true;
    // Prompts of new lengths make the card's driver build compute pipelines (seconds, until its cache on the disk
    // has them): do that now, not at the first requests.
    std::string text;
    while (text.size() < 3 * kMaxBefore) text += "今天的天气很好，我们一起去公园里走一走。";
    for (const WarmUp& one : kWarmUps) {
        Prompt prompt;
        prompt.tag = one.tag;
        prompt.before = first_characters(text, one.before);
        prompt.recalled.assign(one.notes, text);
        if (write(installed.loras[0].lora, 0, prompt, 0, kWarmUpTimeoutMs, options.cancel).status != Status::kOk) {
            if (error) *error = "the warm-up failed";
            stop();
            return false;
        }
    }
    return true;
}

void Model::stop() {
    impl_->process.stop();
    impl_->installed = InstalledModel();
}

bool Model::running() const { return impl_->process.running(); }

bool Model::crashed() const { return impl_->process.crashed(); }

const std::string& Model::device() const { return impl_->process.device(); }

const InstalledModel& Model::installed() const { return impl_->installed; }

Written Model::write(Lora lora, int slot, const Prompt& prompt, int max_tokens, int timeout_ms,
                     const std::atomic<bool>* cancel) const {
    Written written;
    nlohmann::json body = request_body(impl_->installed, lora, slot, build_prompt(prompt));
    if (body.is_null() || !running()) {
        written.status = Status::kUnavailable;
        return written;
    }
    body["n_predict"] = max_tokens;
    body["samplers"] = {"top_k"};
    body["top_k"] = 1;
    body["temperature"] = 0;
    body["cache_prompt"] = true;
    body["stream"] = true;
    body["n_probs"] = 1;
    // The last output ids were trained for correct only; the others must not choose them.
    body["shared_tokens"] = lora != Lora::kCorrect;
    // Guessed tokens come without their probabilities, which 混输 and 记忆 need.
    body["guess"] = lora == Lora::kCorrect;

    const auto deadline = Clock::now() + std::chrono::milliseconds(timeout_ms);
    bool finished = false;
    int http_status = 0;
    impl_->process.stream(L"/completion", dump(body), timeout_ms, cancel, [&](const std::string& line) {
        if (line.rfind("data: ", 0) != 0) return true;  // empty lines and pings
        const nlohmann::json event = nlohmann::json::parse(line.begin() + 6, line.end(), nullptr, false);
        if (!event.is_object() || event.contains("error")) return false;
        if (event.value("stop", false)) {
            finished = true;
            written.ended = event.value("stop_type", "") == "eos";
            return true;
        }
        Token token;
        token.text = event.value("content", "");
        if (token.text.empty() || max_tokens <= 0) return true;  // the end token, or the one nobody asked for
        const auto probabilities = event.find("completion_probabilities");
        if (probabilities != event.end() && probabilities->is_array() && !probabilities->empty()) {
            token.probability = static_cast<float>(std::exp(probabilities->front().value("logprob", -1e9)));
        }
        written.text += token.text;
        written.tokens.push_back(std::move(token));
        return true;
    }, &http_status);
    if (finished && http_status == 200) written.status = Status::kOk;
    else if (cancel && *cancel) written.status = Status::kCancelled;
    else if (Clock::now() >= deadline) written.status = Status::kTimeout;
    return written;
}

Scores Model::score(Lora lora, const Prompt& prompt, const std::vector<std::string>& candidates,
                    int timeout_ms) const {
    Scores scores;
    nlohmann::json body = request_body(impl_->installed, lora, 0, build_prompt(prompt));
    if (body.is_null() || !running()) {
        scores.status = Status::kUnavailable;
        return scores;
    }
    body["candidates"] = nlohmann::json::array();
    for (const std::string& candidate : candidates) body["candidates"].push_back(composed(candidate));

    const auto deadline = Clock::now() + std::chrono::milliseconds(timeout_ms);
    const std::string text = dump(body);
    int http_status = 0;
    const nlohmann::json answer = nlohmann::json::parse(
        impl_->process.request(L"/score", &text, timeout_ms, &http_status), nullptr, false);
    if (http_status == 200 && answer.is_object() && answer.contains("scores") && answer["scores"].is_array() &&
        answer["scores"].size() == candidates.size()) {
        for (const nlohmann::json& one : answer["scores"]) {
            scores.ln_p.push_back(one.is_number() ? one.get<double>() : -std::numeric_limits<double>::infinity());
        }
        scores.status = Status::kOk;
    } else if (http_status == 0 && Clock::now() >= deadline) {
        scores.status = Status::kTimeout;
    }
    return scores;
}

Status Model::read(Lora lora, const std::string& start, int timeout_ms) const {
    nlohmann::json body = request_body(impl_->installed, lora, 0, start);
    if (body.is_null() || !running()) return Status::kUnavailable;
    body["candidates"] = nlohmann::json::array({"。"});  // one is needed; its score is not used
    const auto deadline = Clock::now() + std::chrono::milliseconds(timeout_ms);
    const std::string text = dump(body);
    int http_status = 0;
    impl_->process.request(L"/score", &text, timeout_ms, &http_status);
    if (http_status == 200) return Status::kOk;
    return http_status == 0 && Clock::now() >= deadline ? Status::kTimeout : Status::kFailed;
}

int Model::time_conversion() const {
    // About 35 characters, Chinese with English words, whose right answer is known: a card that computes wrongly
    // is found out here.
    Prompt sentence;
    sentence.tag = kTagPinyin;
    sentence.before = "今天的会议改到下午三点，请大家提前十分钟到会议室。";
    sentence.input = "wo men xian ba PR de comment gai wan , ran hou tao lun xia ge yue de ji hua , zui hou jue ding shei lai fu ze ce shi .";
    const std::string right = "我们先把 PR 的 comment 改完，然后讨论下个月的计划，最后决定谁来负责测试。";
    Prompt other;
    other.tag = kTagCangjie5;
    constexpr int kMaxTokens = 40;
    constexpr int kTimeoutMs = 30000;  // the first ones may still build compute pipelines (Model::start)

    int fastest = 0;
    for (int run = 0; run < 4; ++run) {
        // Another prompt makes the slot forget the sentence, so that every run reads it again.
        if (write(Lora::kCompose, 0, other, 0, kTimeoutMs).status != Status::kOk) return 0;
        const auto started = Clock::now();
        if (write(Lora::kCompose, 0, sentence, kMaxTokens, kTimeoutMs).text != right) return 0;
        const double ms = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
        const int rounded = (std::max)(1, static_cast<int>(std::lround(ms)));
        if (run == 1 || (run > 1 && rounded < fastest)) fastest = rounded;  // the first run warms up
    }
    return fastest;
}

}  // namespace uni
}  // namespace cxxime
