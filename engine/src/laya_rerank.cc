// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include <cxxime/laya_rerank.h>

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <memory>
#include <mutex>
#include <numeric>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

#include <cxxime/aux_code.h>
#include <cxxime/config.h>
#include <cxxime/data_path.h>
#include <cxxime/dictionary_manifest.h>
#include <cxxime/english_lexicon.h>
#include <cxxime/fuzzy_pinyin.h>
#include <cxxime/pinyin_composer.h>
#include <cxxime/pinyin_typo.h>
#include <cxxime/profile_stats.h>
#include <cxxime/reading_penalty.h>
#include <cxxime/script_convert.h>
#include <cxxime/segmentor.h>
#include <cxxime/steady_text.h>
#include <cxxime/translation_result.h>

#include "laya/continuation_cache.h"
#include "laya/decoder_composer.h"
#include "laya/model_sentences.h"
#include "laya/next_words.h"
#include "laya/ngram.h"
#include "laya/reranker.h"
#include "laya/slots.h"
#include "laya/text_util.h"
#include "onnx_runtime.h"
#include "slot_aux.h"

namespace cxxime {

namespace {

// Always-on (also in Release): the model is the one component most likely to be missing or
// broken on a user's machine. View with DebugView / a debugger.
void laya_log(const std::wstring& message) {
    OutputDebugStringW((L"[ZhiyiIME][laya] " + message + L"\n").c_str());
}

// A generation of continuation scores: about 40 syllable paths of 8 syllables (a composition
// has 1 to laya.continuation_paths); the largest composition, 4 paths x 24 syllables (2.4 MB),
// still fits.
constexpr size_t kContinuationCacheBytes = 8u << 20;

// A model that composes by its decoder (zhen-feather-1206): the sentences it wrote for one syllable path
// (compose_lm, best first; empty when it failed or wrote none).
struct ComposedRows {
    std::vector<laya::ScoredSentence> rows;
};
size_t cache_bytes(const ComposedRows& c) {
    size_t bytes = sizeof(ComposedRows);
    for (const auto& r : c.rows) bytes += sizeof(r) + r.text.size();
    return bytes;
}
// ... and a page candidate it did not write, scored on the same path on the same scale (DecoderComposer::score_texts,
// promote_model_sentence's lead); NaN when the path cannot spell it or the model failed.
struct ForcedScore {
    double ln_p = 0.0;
};
size_t cache_bytes(const ForcedScore&) { return sizeof(ForcedScore); }
constexpr size_t kForcedScoreCacheBytes = 1u << 20;

struct State {
    std::mutex mu;
    std::shared_ptr<laya::Reranker> model;
    // The word n-gram next to it (laya.ngram), loaded with the model; nullptr when off or missing.
    std::shared_ptr<const laya::Ngram> ngram;
    // Issue #62: Traditional's (laya.ngram_hant), loaded on its own while Traditional is ticked or in use
    // (wants_traditional), not with the model: a change of it never reloads the model. `ngram_hant_file` the file it
    // is (or is being loaded) from; `ngram_hant_generation` makes a loader of an older file or of before an unload
    // drop what it read.
    std::shared_ptr<const laya::Ngram> ngram_hant;
    std::string ngram_hant_file;
    bool ngram_hant_disabled = false;  // An old session's config cannot re-enable Traditional.
    bool ngram_hant_loading = false;
    bool ngram_hant_failed = false;
    std::uint64_t ngram_hant_generation = 0;
    // Next words (联想): the model's next-word decoder with its rows (next_rows.json beside the
    // model); nullptr when the model has none. Refers to `model` (kept with it).
    std::shared_ptr<const laya::NextWords> next;
    // Composition by the model's decoder (zhen-feather-1206); nullptr for any other model. Refers to `model`.
    std::shared_ptr<const laya::DecoderComposer> composer;
    std::string model_key;
    bool loading = false;
    bool failed = false;
    // No scenario uses the model (LayaRerank::configure): get_model answers nullptr until a configure()
    // with needs. `generation` counts the changes that make a loader in flight stale (a new model key,
    // an unload): a loader that finds it moved on drops its model instead of installing it.
    bool unloaded = false;
    std::uint64_t generation = 0;
    // context|pinyin|cands -> the model's score of each, with the prior and the n-gram, before the penalties
    std::unordered_map<std::string, std::vector<double>> cache_scores;
    // Continuation scores: context and the typed units -> ln P per slot and character, at most
    // 2 x kContinuationCacheBytes.
    laya::ContinuationCache continuation{kContinuationCacheBytes};
    // A decoder model's readings (laya::Encoded), the same way.
    laya::GenerationCache<laya::Encoded> encoded{kContinuationCacheBytes};
    // A decoder-composing model's sentences per syllable path, the same way, and the page's other candidates
    // scored on those paths (key: the path's key, \x1c, the text).
    laya::GenerationCache<ComposedRows> composed{kContinuationCacheBytes};
    laya::GenerationCache<ForcedScore> forced{kForcedScoreCacheBytes};
    bool continuation_in_background = false;
    // Where the text before the caret began last, by use (steady_text.h).
    std::string words_start, english_start, sentences_start, next_start;
    LayaRerankStats stats;
    LayaRerank::CaptureFn capture;
};

// Intentionally leaked: the detached loader thread may still touch it during process exit.
State& state() {
    static State* s = new State;
    return *s;
}

// At most `chars` characters of the text before the caret, for the use whose start is `start`.
std::string text_for_model(const std::string& context, int chars, std::string State::*start) {
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    return steady_text(context, static_cast<size_t>((std::max)(0, chars)), &(s.*start));
}

std::string resolve_model_dir(const std::string& dir) {
    std::filesystem::path p(laya::utf8_to_wide(dir));
    if (p.is_relative()) {
        wchar_t buf[MAX_PATH * 4];
        DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
        p = std::filesystem::path(std::wstring(buf, n)).parent_path() / p;
    }
    return laya::wide_to_utf8(p.lexically_normal().wstring());
}

// <local data>\laya-cache (%LOCALAPPDATA%\zhiyi\ or the chosen data folder's local\):
// machine-specific (the packed layout depends on the CPU), so not in what users back up.
std::string laya_cache_dir() { return local_data_path("laya-cache"); }

// The one graph with the context's KV cache (laya/reranker.h kOneGraphFiles) in `dir`.
bool has_one_graph(const std::string& dir) {
    for (const char* f : laya::kOneGraphFiles) {
        std::error_code ec;
        if (std::filesystem::exists(std::filesystem::path(laya::utf8_to_wide(dir)) / laya::utf8_to_wide(f), ec))
            return true;
    }
    return false;
}

bool has_file(const std::string& dir, const std::string& name) {
    std::error_code ec;
    return std::filesystem::exists(std::filesystem::path(laya::utf8_to_wide(dir)) / laya::utf8_to_wide(name), ec);
}

laya::RerankerOptions model_options(const Config& config) {
    laya::RerankerOptions opt;
    opt.model_dir = resolve_model_dir(config.laya.model_dir);
    opt.onnx_file = config.laya.onnx;
    opt.intra_threads = (std::max)(1, config.laya.threads);
    if (config.laya.cache) opt.cache_dir = laya_cache_dir();
    // The installer ships only the one graph (1.6.5: the model runs on the CPU only, so the
    // whole graph the graphics card took is left out): without the whole graph, the one graph
    // runs whatever laya.context_cache says.
    opt.context_cache = config.laya.context_cache || !has_file(opt.model_dir, opt.onnx_file);
    return opt;
}

// onnxruntime.dll is delay-loaded: make sure it and the model exist before any ONNX Runtime
// call (otherwise the delay-load helper raises an SEH exception). Returns what is missing.
std::wstring missing_model_file(const laya::RerankerOptions& opt) {
    // (rl_agent_config.json is optional: only the Laya prompt format reads it, and zhen-feather-1127 has none.)
    if (!has_file(opt.model_dir, "tokenizer.json")) return L"tokenizer.json";
    // the whole graph, or the one graph (which needs the unified model's vocabulary)
    if (!has_file(opt.model_dir, opt.onnx_file) &&
        !(has_one_graph(opt.model_dir) && has_file(opt.model_dir, "unified_vocab.json")))
        return laya::utf8_to_wide(opt.onnx_file);
    if (!load_onnx_runtime()) return L"onnxruntime.dll";
    return {};
}

// laya.ngram as a path ("" when off).
std::string ngram_path(const Config& config) {
    return config.laya.ngram.empty() ? std::string() : resolve_model_dir(config.laya.ngram);
}

// Issue #62: the configuration is Traditional's (method_config with Language::kHant): the model reads the <zh-Hant>
// tag, Traditional's n-gram replaces laya.ngram.
bool traditional(const Config& config) { return config.script == Language::kHant; }

// Traditional is in use or ticked among the languages: its n-gram is kept loaded.
bool wants_traditional(const Config& config) { return traditional(config) || hant_wanted(config); }

// laya.ngram_hant as a path ("" when off).
std::string ngram_hant_path(const Config& config) {
    if (config.laya.ngram_hant == "ngram/zh-Hant.ngram") {
        return hant_resource_path(config.laya.ngram_hant, resolve_model_dir(config.laya.ngram_hant));
    }
    return config.laya.ngram_hant.empty() ? std::string() : resolve_model_dir(config.laya.ngram_hant);
}

// Drops Traditional's n-gram (the caller holds the lock): a loader in flight drops what it reads.
void drop_ngram_hant(State& s) {
    s.ngram_hant.reset();
    s.ngram_hant_file.clear();
    s.ngram_hant_loading = false;
    s.ngram_hant_failed = false;
    ++s.ngram_hant_generation;
    s.stats.ngram_hant_ready = false;
}

// Traditional's n-gram, starting a background load (a mapped file: a few hundred ms) on first use; nullptr until it
// is loaded, when Traditional is not wanted, when no scenario uses the model, or when laya.ngram_hant is off or
// missing.
std::shared_ptr<const laya::Ngram> get_ngram_hant(const Config& config) {
    if (!laya_needs(config).any() || !wants_traditional(config)) return nullptr;
    const std::string file = ngram_hant_path(config);
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    if (s.unloaded || s.ngram_hant_disabled) return nullptr;
    if (s.ngram_hant_file != file) {
        drop_ngram_hant(s);
        s.ngram_hant_file = file;
    }
    if (file.empty() || s.ngram_hant || s.ngram_hant_loading || s.ngram_hant_failed) return s.ngram_hant;
    s.ngram_hant_loading = true;
    const std::uint64_t generation = s.ngram_hant_generation;
    std::thread([file, generation] {
        auto ngram = std::make_shared<laya::Ngram>();
        if (ngram->open(file)) {
            laya_log(L"Traditional n-gram loaded from " + laya::utf8_to_wide(file) + L" (" +
                     std::to_wstring(ngram->bytes() >> 20) + L" MB)");
        } else {
            laya_log(L"no Traditional n-gram: " + laya::utf8_to_wide(file) + L" missing or not a .ngram file");
            ngram.reset();
        }
        State& st = state();
        std::lock_guard<std::mutex> lk(st.mu);
        if (st.ngram_hant_generation != generation) return;  // another file, or unloaded, while loading
        st.ngram_hant_loading = false;
        st.ngram_hant = ngram;
        st.ngram_hant_failed = !ngram;
        st.stats.ngram_hant_ready = static_cast<bool>(ngram);
    }).detach();
    return nullptr;
}

// The word n-gram of the configuration's script: laya.ngram, or under Traditional laya.ngram_hant (never the
// Simplified one: its words are not Traditional's).
std::shared_ptr<const laya::Ngram> ngram_for(const Config& config) {
    if (traditional(config)) return get_ngram_hant(config);
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    return s.ngram;
}

// Text as Traditional's n-gram reads it: in Taiwan forms (ngram-ml-1024 holds no others; the dictionary's words are
// in OpenCC's standard forms, 裏 / 着, or the user's region's).
std::string taiwan_forms(const std::string& text) {
    return ScriptConverter::shared()->apply_variants(text, Variant::kTaiwan);
}

// ln P(each text | the context) by `ngram`; under Traditional the context and the texts in Taiwan forms first.
std::vector<double> ngram_scores(const laya::Ngram& ngram, bool hant, const std::string& context,
                                 const std::vector<std::string>& texts) {
    if (!hant) return ngram.score(context, texts);
    std::vector<std::string> forms;
    for (const auto& t : texts) forms.push_back(taiwan_forms(t));
    return ngram.score(taiwan_forms(context), forms);
}

// Returns the shared model, starting a background load on first use. nullptr until ready.
std::shared_ptr<laya::Reranker> get_model(const Config& config) {
    if (!laya_needs(config).any()) return nullptr;  // nothing uses the model: do not load it
    laya::RerankerOptions opt = model_options(config);
    const std::string ngram_file = ngram_path(config);
    const std::string key = opt.model_dir + "|" + opt.onnx_file + "|" + ngram_file + "|" +
                            (opt.context_cache ? "one" : "whole");
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    // Unloaded on purpose (no scenario needs the model): a straggler holding an old config cannot
    // bring it back, only configure() with needs does.
    if (s.unloaded) return nullptr;
    if (s.model_key != key) {  // first use, or the configured model changed
        s.model_key = key;
        s.model.reset();
        s.ngram.reset();
        s.next.reset();
        s.composer.reset();
        s.stats.ngram_ready = false;
        s.failed = false;
        s.cache_scores.clear();
        s.continuation.clear();
        s.composed.clear();
        s.forced.clear();
        // A loader of the old key may still be running: it must not install its model, and the new key
        // must be able to start its own loader.
        ++s.generation;
        s.loading = false;
    }
    if (s.model || s.loading || s.failed) return s.model;
    // Checked here, before a loader thread exists, so processes without a model (tests, tools)
    // never start one.
    const std::wstring missing = missing_model_file(opt);
    if (!missing.empty()) {
        laya_log(L"disabled: " + missing + L" not found (model dir " + laya::utf8_to_wide(opt.model_dir) + L")");
        s.failed = true;
        s.stats.model_failed = true;
        return nullptr;
    }
    s.loading = true;
    const std::uint64_t generation = s.generation;
    std::thread([opt, generation, ngram_file] {
        std::shared_ptr<laya::Reranker> model;
        auto t0 = std::chrono::steady_clock::now();
        try {
            model = std::make_shared<laya::Reranker>(opt);
            auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - t0).count();
            laya_log(L"model loaded from " + laya::utf8_to_wide(opt.model_dir) + L" in " +
                     std::to_wstring(ms) + L" ms (" + laya::utf8_to_wide(model->load_note()) + L")");
        } catch (const std::exception& e) {
            laya_log(L"failed to load model from " + laya::utf8_to_wide(opt.model_dir) + L": " +
                     laya::utf8_to_wide(e.what()));
        }
        // The n-gram (a mapped file: a few hundred ms at most) before the model counts as ready, so
        // the first page has both.
        std::shared_ptr<laya::Ngram> ngram;
        if (model && !ngram_file.empty()) {
            ngram = std::make_shared<laya::Ngram>();
            if (ngram->open(ngram_file)) {
                laya_log(L"n-gram loaded from " + laya::utf8_to_wide(ngram_file) + L" (" +
                         std::to_wstring(ngram->bytes() >> 20) + L" MB)");
            } else {
                laya_log(L"no n-gram: " + laya::utf8_to_wide(ngram_file) + L" missing or not a .ngram file");
                ngram.reset();
            }
        }
        // The next-word decoder's rows, when the model has the decoder.
        std::shared_ptr<laya::NextWords> next;
        if (model && model->has_next()) {
            const std::string rows = opt.model_dir + "/next_rows.json";
            try {
                next = std::make_shared<laya::NextWords>(*model, rows);
                laya_log(L"next words: the model's decoder with " + laya::utf8_to_wide(rows));
            } catch (const std::exception& e) {
                laya_log(L"no next words (" + laya::utf8_to_wide(e.what()) + L")");
            }
        }
        // Composition by the decoder (zhen-feather-1206): its token table and masks.
        std::shared_ptr<laya::DecoderComposer> composer;
        if (model && model->composes_by_decoder()) {
            try {
                composer = std::make_shared<laya::DecoderComposer>(*model, opt.model_dir);
                laya_log(L"composition: the model's decoder (compose_lm)");
            } catch (const std::exception& e) {
                laya_log(L"no composition by the decoder (" + laya::utf8_to_wide(e.what()) + L")");
            }
        }
        State& st = state();
        std::lock_guard<std::mutex> lk(st.mu);
        if (st.generation != generation) return;  // the key changed or the model was unloaded while loading
        st.loading = false;
        st.model = model;
        st.ngram = ngram;
        st.next = next;
        st.composer = composer;
        st.stats.ngram_ready = static_cast<bool>(ngram);
        st.failed = !model;
        st.stats.model_ready = static_cast<bool>(model);
        st.stats.model_failed = !model;
        st.stats.model_name = !model ? std::string()
                              : !model->graph_name().empty() ? model->graph_name()
                                                             : std::filesystem::path(laya::utf8_to_wide(opt.onnx_file)).stem().string();
    }).detach();
    return nullptr;
}

// "jintian" -> "jin'tian", the format the model was trained with.
// A typed apostrophe ("xi'an") separates syllables there.
std::string pinyin_for_model(const std::string& raw) {
    thread_local PinyinSegmentor segmentor;
    std::string out;
    std::string letters;
    auto flush = [&] {
        if (letters.empty()) return;
        std::vector<std::string> syllables = segmentor.segment_best(letters);
        if (syllables.empty()) syllables.push_back(letters);
        for (const auto& s : syllables) {
            if (!out.empty()) out += '\'';
            out += s;
        }
        letters.clear();
    };
    for (char c : raw) {
        if (c >= 'a' && c <= 'z') {
            letters += c;
        } else if (c == '\'') {
            flush();
        }
    }
    flush();
    return out;
}

const TextSelectionAction* text_action(const CandidateEntry& entry) {
    return std::get_if<TextSelectionAction>(&entry.selection);
}

// The model's scores averaged with the 0.5B's (one per word; another length: no answer, the model's stay as they are).
std::vector<double> averaged(const std::vector<double>& model, const std::vector<Score>& second, double weight) {
    if (second.size() != model.size()) return model;
    const std::vector<Score> merged = average_scores({model.begin(), model.end()}, second, weight);
    std::vector<double> out(model);
    for (size_t i = 0; i < out.size(); ++i) {
        if (merged[i]) out[i] = *merged[i];
    }
    return out;
}

}  // namespace

LayaRerank& LayaRerank::instance() {
    static LayaRerank* r = new LayaRerank;
    return *r;
}

void LayaRerank::preload(const Config& config) {
    if (laya_needs(config).any()) get_model(config);
}

void LayaRerank::configure(const Config& config) {
    if (laya_needs(config).any()) {
        {
            State& s = state();
            std::lock_guard<std::mutex> lk(s.mu);
            s.unloaded = false;
            s.stats.unloaded = false;
            s.ngram_hant_disabled = !wants_traditional(config);
            if (s.ngram_hant_disabled) drop_ngram_hant(s);
        }
        get_model(config);  // starts the background load when it is not loaded
        get_ngram_hant(config);  // ... and Traditional's n-gram while Traditional is ticked
        return;
    }
    // Declared model, ngram, next, composer: destroyed in the reverse order, so the decoder and the composer
    // (which refer to the model) go first, and all of it after the lock is released.
    std::shared_ptr<laya::Reranker> model;
    std::shared_ptr<const laya::Ngram> ngram;
    std::shared_ptr<const laya::NextWords> next;
    std::shared_ptr<const laya::DecoderComposer> composer;
    std::shared_ptr<const laya::Ngram> ngram_hant;
    State& s = state();
    {
        std::lock_guard<std::mutex> lk(s.mu);
        s.unloaded = true;
        ngram_hant = std::move(s.ngram_hant);
        drop_ngram_hant(s);
        ++s.generation;
        s.loading = false;
        s.failed = false;
        s.model_key.clear();
        model = std::move(s.model);
        ngram = std::move(s.ngram);
        next = std::move(s.next);
        composer = std::move(s.composer);
        s.model.reset();
        s.ngram.reset();
        s.next.reset();
        s.composer.reset();
        s.cache_scores.clear();
        s.continuation.clear();
        s.encoded.clear();
        s.composed.clear();
        s.forced.clear();
        s.stats.model_ready = false;
        s.stats.ngram_ready = false;
        s.stats.model_failed = false;
        s.stats.model_name.clear();
        s.stats.unloaded = true;
    }
}

void LayaRerank::set_capture(CaptureFn capture) {
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    s.capture = std::move(capture);
}

LayaRerankStats LayaRerank::stats() const {
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    return s.stats;
}

namespace {

// ln P(the right word is the r-th candidate the model compares), measured on the training data
// (bench: eng_train.jsonl for Chinese, en192_train.jsonl for English). The model is trained on
// shuffled lists and has no position preference of its own; the engine's order (frequency,
// spelling credibility) comes back through this prior, weighted by laya.rank_prior_weight.
constexpr double kRankPriorZh[] = {-0.2615, -2.3137, -3.1248, -3.5859, -4.0583, -4.4188, -4.6940,
                                   -4.9568, -5.0688, -5.2175, -7.1806, -7.2324, -7.7867, -7.7867};
constexpr double kRankPriorEn[] = {-0.3147, -2.1045, -3.0250, -3.4286, -3.8235, -4.1113, -3.9639,
                                   -4.6219};

template <size_t N>
double rank_prior(const double (&table)[N], size_t rank) {
    return table[(std::min)(rank, N - 1)];
}

// Issue #78: one run of the model (not a cache hit) in `scene`, for the Profile page's speed.
void count_model_time(ProfileStats::Scene scene, double ms) {
    std::string model;
    {
        State& s = state();
        std::lock_guard<std::mutex> lk(s.mu);
        model = s.stats.model_name;
    }
    if (model.empty()) return;
    ProfileStats::instance().count_latency(ProfileStats::provider_key(false, model), scene,
                                           static_cast<std::uint32_t>(ms + 0.5));
}

// Nothing before the caret (or only spaces and line breaks): the model has nothing to go on,
// so the engine's order stays.
bool has_context(const std::string& context) {
    for (size_t i = 0; i < context.size(); ++i) {
        const char c = context[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        if (context.compare(i, 3, "\xE3\x80\x80") == 0) {  // U+3000 ideographic space
            i += 2;
            continue;
        }
        return true;
    }
    return false;
}

size_t utf8_length(const std::string& s) {
    return static_cast<size_t>(std::count_if(s.begin(), s.end(), [](char c) {
        return (static_cast<unsigned char>(c) & 0xC0) != 0x80;
    }));
}

// Sentences compared at most: more long options than this overflow the model's option budget
// (head_max_len 256 tokens), which then cuts every option short.
constexpr size_t kMaxSentenceOptions = 8;

// A Latin letter of a letter word (U盘): the model writes no Latin letters (laya::kLatinLetterId).
bool is_latin_letter(const std::string& utf8_char) {
    return utf8_char.size() == 1 && ((utf8_char[0] >= 'A' && utf8_char[0] <= 'Z') ||
                                     (utf8_char[0] >= 'a' && utf8_char[0] <= 'z'));
}

std::string letters_only(const std::string& code) {
    std::string out;
    for (char c : code)
        if (c >= 'a' && c <= 'z') out += c;
    return out;
}

// The typed pinyin as the unified model's slots: the syllables of the leading candidate's
// reading ("zhong:guo") aligned with the code as typed (slot_units); none when they do not
// align (the model then judges by the context alone, as the plain choice model does).
std::vector<laya::Unit> pinyin_units(const laya::Reranker& model, const std::string& syllables,
                                     const std::string& code) {
    if (!model.has_slots() || syllables.empty()) return {};
    std::vector<laya::Unit> units = laya::slot_units(laya::split_syllables(syllables), letters_only(code));
    if (units.size() > static_cast<size_t>(model.vocab()->max_slots())) units.clear();
    return units;
}

// "zhong:guo", as Candidate::syllables.
std::string join_syllables(const std::vector<std::string>& syllables) {
    std::string out;
    for (const auto& s : syllables) out += (out.empty() ? "" : ":") + s;
    return out;
}

bool jyutping_keys(const LayaTyped& typed) { return typed.kind == LayaTyped::Kind::kJyutping; }

// The model's unit kind of a syllable typed in full: 'f', jyutping's 'F' (jf:).
char full_kind(const LayaTyped& typed) { return jyutping_keys(typed) ? 'F' : 'f'; }

// The model's units of `syllables` as typed in `code` (laya::slot_units, `erhua` its 儿 slots); when the
// code does not spell them so (shuangpin keys, a fuzzy reading): every syllable as typed in full. `typed` (issue #62
// M): jyutping's units, zhuyin's tones.
std::vector<laya::Unit> units_or_full(const std::vector<std::string>& syllables, const std::string& code,
                                      uint32_t* erhua, char erhua_key, const LayaTyped& typed = {}) {
    std::vector<laya::Unit> units = laya::slot_units(syllables, code, erhua, erhua_key, jyutping_keys(typed));
    if (units.empty()) {
        for (const auto& s : syllables) units.push_back({full_kind(typed), s});
    }
    laya::set_tones(units, typed.tones);
    return units;
}

// The last unit typed in full read as a prefix too (p:zu: every syllable it starts, for 座 zuo; jyutping's jp:):
// true, and `units` ends in that prefix unit, when the prefix reads more than the syllable does (zhong starts no
// other).
bool read_last_as_prefix(const laya::UnifiedVocab& vocab, std::vector<laya::Unit>& units) {
    if (units.empty() || (units.back().kind != 'f' && units.back().kind != 'F') || units.back().tone) return false;
    const char kind = laya::prefix_kind(units.back().kind);
    const int64_t full = vocab.unit_id(units.back());
    const int64_t prefix = vocab.unit_id({kind, units.back().text});
    if (!full || !prefix || vocab.allowed(prefix) == vocab.allowed(full)) return false;
    units.back().kind = kind;
    return true;
}

// Fuzzy pinyin: the penalty units of a candidate's reading of the input it covers (0: read as typed, or
// fuzzy pinyin off).
double fuzzy_units(const FuzzyPinyin* fuzzy, const CandidateEntry& entry, const std::string& input) {
    const TextSelectionAction* a = text_action(entry);
    if (!fuzzy || !a || a->consumed_input_bytes == 0 || a->consumed_input_bytes > input.size() ||
        entry.candidate.syllables.empty() || entry.candidate.source != CandidateSource::kPinyin)
        return 0.0;
    // A typo correction reads its own letters (input_code: the keys with the change, perhaps one key
    // more or less than it consumes), not the keys typed.
    const std::string letters =
        reads_corrected(entry) ? entry.candidate.input_code : input.substr(0, a->consumed_input_bytes);
    return fuzzy->reading_units(letters, entry.candidate.syllables);
}

// Read as typed: no fuzzy spelling, no key changed (issue #64). The decoder writes sentences for such
// readings only.
bool reads_as_typed(const FuzzyPinyin* fuzzy, const CandidateEntry& entry, const std::string& input) {
    return !(fuzzy_units(fuzzy, entry, input) > 0.0) && !reads_corrected(entry);
}

std::string continuation_key(const std::string& context, const std::vector<laya::Unit>& units) {
    std::string key = context + '\x1f';
    for (const auto& u : units) {
        key += u.kind + u.text;
        for (const auto& syllable : u.syllables) key += '|' + syllable;  // a set slot's
        if (u.tone) key += '^' + std::to_string(u.tone);                // a zhuyin tone
        key += ':';
    }
    return key;
}

using SlotScores = std::shared_ptr<const std::vector<std::vector<float>>>;

SlotScores cached_continuation(const std::string& key) {
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    return s.continuation.find(key);
}

void cache_continuation(const std::string& key, SlotScores scores) {
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    s.continuation.insert(key, std::move(scores));
}

SlotScores run_continuation(laya::Reranker& model, const std::string& context,
                            const std::vector<laya::Unit>& units) {
    std::vector<std::vector<float>> scores;
    try {
        scores = model.continuation(context, units);
    } catch (const std::exception& e) {
        laya_log(L"continuation failed: " + laya::utf8_to_wide(e.what()));
        scores.clear();
    }
    return std::make_shared<const std::vector<std::vector<float>>>(std::move(scores));
}

using EncodedPtr = std::shared_ptr<const laya::Encoded>;

EncodedPtr cached_encoded(const std::string& key) {
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    return s.encoded.find(key);
}

void cache_encoded(const std::string& key, EncodedPtr encoded) {
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    s.encoded.insert(key, std::move(encoded));
}

// The model's reading; an empty one (no slots) when it fails, so the key is not asked again.
EncodedPtr run_encode(laya::Reranker& model, const std::string& context, const std::vector<laya::Unit>& units) {
    EncodedPtr encoded;
    try {
        encoded = model.encode(context, units);
    } catch (const std::exception& e) {
        laya_log(L"encode failed: " + laya::utf8_to_wide(e.what()));
        encoded = nullptr;
    }
    return encoded ? encoded : std::make_shared<const laya::Encoded>();
}

// A decoder-composing model (zhen-feather-1206): laya.compose_beam / compose_sentences / compose_lm_weight; under
// Traditional (issue #62) the <zh-Hant> tag and Traditional's characters (ComposeLang) and compose_lm_weight_hant.
struct ComposeSettings {
    laya::ComposeSearchOptions search;
    double lm_weight = laya::kComposeLmWeightSimplified;
    laya::ComposeLang lang = laya::ComposeLang::kSimplified;
};

ComposeSettings compose_settings(const Config& config) {
    const auto& lc = config.laya;
    ComposeSettings cs;
    cs.search.beam = static_cast<size_t>((std::max)(1, lc.compose_beam));
    cs.search.count = static_cast<size_t>((std::max)(1, lc.compose_sentences));
    cs.lang = traditional(config) ? laya::ComposeLang::kTraditional : laya::ComposeLang::kSimplified;
    cs.lm_weight = traditional(config) ? lc.compose_lm_weight_hant : lc.compose_lm_weight;
    return cs;
}

// The units' key, with the 儿 slots (they change what the decoder may write), the settings and the language (the
// same syllables write other sentences under Traditional).
std::string compose_key(const std::string& context, const std::vector<laya::Unit>& units, uint32_t erhua,
                        const ComposeSettings& cs) {
    std::string key = continuation_key(context, units);
    if (erhua) key += "\x1e" + std::to_string(erhua);
    key += "\x1d" + std::to_string(cs.search.beam) + ',' + std::to_string(cs.search.count) + ',' +
           std::to_string(cs.lm_weight);
    if (cs.lang == laya::ComposeLang::kTraditional) key += ",zh-Hant";
    return key;
}

// Issue #96: the aux codes the sentences of one syllable path keep to: the character written in slot i has every
// code of codes[i] (none: any character). No codes at all: an ordinary path.
struct SlotCodes {
    SlotAuxConstraint constraint;  // the table and the scheme; its marks are `codes`, by slot
    SlotCodeList codes;

    bool on() const { return !codes.empty(); }
    // Goes after the path's compose_key; empty without codes.
    std::string key() const {
        if (!on()) return {};
        return "\x1b" + codes_key(codes, 0, codes.size()) + '#' + std::to_string(constraint.table->version()) + ':' +
               std::to_string(static_cast<int>(constraint.scheme));
    }
    bool matches(const std::string& sentence) const {
        return laya::utf8_length(sentence) == codes.size() && word_has_codes(constraint, codes, 0, sentence);
    }
    // ComposeInput::slot_filter: the vocabulary's characters with each slot's code.
    std::vector<std::vector<uint8_t>> filter(const laya::UnifiedVocab& vocab) const {
        std::vector<std::vector<uint8_t>> rows(codes.size());
        for (size_t i = 0; i < codes.size(); ++i) {
            if (codes[i].empty()) continue;
            rows[i].reserve(vocab.char_count());
            for (const auto& character : vocab.chars()) {
                rows[i].push_back(has_codes(constraint, character, codes[i]) ? 1 : 0);
            }
        }
        return rows;
    }
};

using ComposedPtr = std::shared_ptr<const ComposedRows>;

ComposedPtr cached_composed(const std::string& key) {
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    return s.composed.find(key);
}

void cache_composed(const std::string& key, ComposedPtr rows) {
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    s.composed.insert(key, std::move(rows));
}

laya::ComposeInput compose_input(const laya::DecoderComposer& composer, const std::string& context,
                                 const std::vector<laya::Unit>& units, uint32_t erhua, const SlotCodes& codes,
                                 const ComposeSettings& cs) {
    laya::ComposeInput in = composer.sequence(context, units, cs.lang);
    in.erhua = erhua;
    in.slot_filter = codes.filter(composer.vocab());
    return in;
}

// The decoder's sentences for one path (compose_lm, a single sentence with its language-model term too: the scale
// of score_texts); none when it fails, so the key is not asked again; nullptr when `stale` (may be empty) said the
// work went stale between the search and the language model (nothing to cache).
ComposedPtr run_compose(const laya::DecoderComposer& composer, const std::string& context,
                        const std::vector<laya::Unit>& units, uint32_t erhua, const SlotCodes& codes,
                        const ComposeSettings& cs, const std::function<bool()>& stale = {}) {
    auto rows = std::make_shared<ComposedRows>();
    try {
        const laya::ComposeInput in = compose_input(composer, context, units, erhua, codes, cs);
        auto scored = composer.compose_scored(context, in, cs.search, cs.lm_weight, stale);
        if (!scored) return nullptr;
        rows->rows = std::move(*scored);
    } catch (const std::exception& e) {
        laya_log(L"composition failed: " + laya::utf8_to_wide(e.what()));
        rows->rows.clear();
    }
    return rows;
}

std::string forced_key(const std::string& path_key, const std::string& text) { return path_key + "\x1c" + text; }

std::shared_ptr<const ForcedScore> cached_forced(const std::string& key) {
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    return s.forced.find(key);
}

// The page's candidates `texts` on one path (DecoderComposer::score_texts), each cached, NaN too (not asked again).
std::vector<double> score_and_cache(const laya::DecoderComposer& composer, const std::string& context,
                                    const std::string& path_key, const std::vector<laya::Unit>& units,
                                    uint32_t erhua, const SlotCodes& codes, const ComposeSettings& cs,
                                    const std::vector<std::string>& texts) {
    std::vector<double> ln_p(texts.size(), std::numeric_limits<double>::quiet_NaN());
    try {
        const laya::ComposeInput in = compose_input(composer, context, units, erhua, codes, cs);
        ln_p = composer.score_texts(context, in, texts, cs.search, cs.lm_weight);
    } catch (const std::exception& e) {
        laya_log(L"scoring a candidate failed: " + laya::utf8_to_wide(e.what()));
    }
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    for (size_t i = 0; i < texts.size(); ++i) {
        auto v = std::make_shared<ForcedScore>();
        v->ln_p = i < ln_p.size() ? ln_p[i] : std::numeric_limits<double>::quiet_NaN();
        s.forced.insert(forced_key(path_key, texts[i]), std::move(v));
    }
    return ln_p;
}

// The texts of `texts` a path still has to score: not among its rows, not cached.
std::vector<std::string> unscored(const std::string& path_key, const ComposedRows& rows,
                                  const std::vector<std::string>& texts) {
    std::vector<std::string> out;
    for (const auto& t : texts) {
        if (std::any_of(rows.rows.begin(), rows.rows.end(), [&](const laya::ScoredSentence& r) { return r.text == t; }))
            continue;
        if (!cached_forced(forced_key(path_key, t))) out.push_back(t);
    }
    return out;
}

}  // namespace

struct ContinuationWork {
    std::string context;
    std::vector<std::vector<laya::Unit>> units;  // one per syllable path the scorer lacked
    std::vector<uint32_t> erhua;  // a decoder-composing model's: per path, its 儿 slots (slot_units)
    std::vector<SlotCodes> codes;  // ... and its aux codes (issue #96)
    // ... and per path, the page's candidates to score on it besides its sentences (promote_model_sentence's lead).
    std::vector<std::vector<std::string>> texts;
    // sentence_scores' work: without the decoder's language-model term, for the search counts the n-gram's.
    bool language_apart = false;
};

namespace {

// The head's own sentences of one syllable path it read (laya.model_sentences).
struct PathSentences {
    std::string syllables;   // as the composer joins them (a:b:c)
    std::string code;        // the composer's Candidate::code and input_code for the path
    std::string input_code;
    std::vector<uint16_t> typed_ends;  // the page's candidate's (Candidate::typed_ends)
    SlotScores scores;  // the head's slot scores the rows came from
    std::vector<laya::ScoredSentence> rows;
    // A decoder-composing model's: the page's other candidates on this path, on the rows' scale (NaN: cannot spell).
    std::unordered_map<std::string, double> others;
    // A set reading's (fuzzy pinyin, ComposeScorer::read_paths): per slot the readings it may write, the syllable as
    // typed first (alone: an ordinary slot). Empty for any other path.
    std::vector<std::vector<FuzzyReading>> set_slots;
};

constexpr size_t kModelSentenceChars = 3;  // characters kept per slot (bench sim_free_sentences.py)
constexpr float kNotWritten = -1e4f;  // below model_sentences.cpp kWritable: a character no row writes

// The composer's lattice scorer (pinyin_composer.h): the slot scores of at most
// laya.continuation_paths syllable paths per translation, from the shared cache or (not in the
// background) one model call each.
class ContinuationScorer : public SpanScorer {
public:
    ContinuationScorer(std::shared_ptr<laya::Reranker> model, std::string context,
                       const Config::LayaConfig& lc, bool background)
        : model_(std::move(model)),
          context_(std::move(context)),
          weight_(lc.continuation_weight),
          min_syllables_(static_cast<size_t>((std::max)(1, lc.continuation_min_syllables))),
          max_calls_(static_cast<size_t>((std::max)(1, lc.continuation_paths))),
          model_sentences_(static_cast<size_t>((std::max)(0, lc.model_sentences))),
          background_(background) {}
    void set_erhua_key(char key) { erhua_key_ = key; }

    bool prepare(const CompositionPath& path, const std::string& input) override {
        current_ = nullptr;
        if (!path.syllables || path.syllables->size() < min_syllables_ ||
            path.syllables->size() > static_cast<size_t>(model_->vocab()->max_slots())) {
            return false;
        }
        // The slots are the code as typed (f:zhong p:g), not the path's reading of it: every
        // expansion of an initial ("g" as guo, gong, ge...) shares one model call, the unit's
        // characters being all those an expansion can start with.
        const std::string code = letters_only(path.input_code ? *path.input_code : input);
        uint32_t erhua = 0;  // the slots of a 儿 typed as r (huar)
        std::vector<laya::Unit> units = units_or_full(*path.syllables, code, &erhua, erhua_key_);
        const std::string key = continuation_key(context_, units);
        auto it = cache_.find(key);
        if (it == cache_.end()) {
            // At most laya.continuation_paths distinct paths a translation: in the background
            // the same ones every time, so the translation after the work finds them all.
            if (cache_.size() + missing_keys_.size() >= max_calls_ && !missing_keys_.count(key)) {
                trace_prepare(path, code, key, "(no calls left)");
                return false;
            }
            SlotScores scores = cached_continuation(key);
            if (!scores && background_) {
                if (model_sentences_ > 0 && !prefix_tried_) {  // in the same work as the path
                    prefix_tried_ = true;
                    add_prefix_reading(path, input, units, erhua);
                }
                if (missing_keys_.insert(key).second) missing_.push_back(std::move(units));
                trace_prepare(path, code, key, "(computed in the background)");
                return false;
            }
            trace_prepare(path, code, key, scores ? "(cached)" : "(model call)");
            if (!scores) {
                scores = run_continuation(*model_, context_, units);
                cache_continuation(key, scores);
            }
            it = cache_.emplace(key, std::move(scores)).first;
            if (model_sentences_ > 0 && it->second->size() == path.syllables->size()) {
                add_model_sentences(path, input, it->second, erhua);
                if (!prefix_tried_) {
                    prefix_tried_ = true;
                    add_prefix_reading(path, input, units, erhua);
                }
            }
        } else {
            trace_prepare(path, code, key, "(cached)");
        }
        if (it->second->size() != path.syllables->size()) return false;
        current_ = it->second.get();
        scored_ = true;
        return true;
    }

    const std::string& context() const override { return context_; }
    // The head's own sentences of the paths it read this translation, in reading order.
    const std::vector<PathSentences>& model_sentences() const { return sentences_; }

    // ln P the head gives `text` with the slot scores `ps` came from; false when it is not one
    // character per slot.
    bool row_ln_p(const PathSentences& ps, const std::string& text, double& ln_p) const {
        const laya::UnifiedVocab& vocab = *model_->vocab();
        std::vector<int> ids;
        for (const auto& c : laya::utf8_chars(text)) {
            ids.push_back(is_latin_letter(c) ? laya::kLatinLetterId : vocab.char_index(c));
        }
        return ps.scores && laya::sentence_ln_p(*ps.scores, ids, ln_p);
    }

    bool score(const std::string& text, size_t start, size_t end, double& ln_p) const override {
        if (!current_ || end > current_->size() || start >= end) return false;
        const std::vector<std::string> chars = laya::utf8_chars(text);
        if (chars.size() != end - start) return false;
        const laya::UnifiedVocab& vocab = *model_->vocab();
        ln_p = 0.0;
        for (size_t i = 0; i < chars.size(); ++i) {
            const std::vector<float>& row = (*current_)[start + i];
            if (is_latin_letter(chars[i])) {
                ln_p += laya::latin_letter_ln_p(row);
                continue;
            }
            const int k = vocab.char_index(chars[i]);
            ln_p += k < 0 ? -20.0 : static_cast<double>(row[static_cast<size_t>(k)]);
        }
        return true;
    }

    double word_weight() const override { return weight_; }
    size_t min_syllables() const override { return min_syllables_; }
    bool scored() const override { return scored_; }
    void discard() override { scored_ = false; }

    // The paths it lacked, for the background (nullptr when none).
    std::shared_ptr<const ContinuationWork> take_work() {
        if (missing_.empty()) return nullptr;
        auto work = std::make_shared<ContinuationWork>();
        work->context = context_;
        work->units = std::move(missing_);
        missing_.clear();
        missing_keys_.clear();
        prefix_missing_ = false;
        return work;
    }

private:
    // `erhua`: the slots of a 儿 typed as r, where the rows write 儿 only, as the dictionary's
    // candidates do (keep_erhua_characters in pinyin_translator.cc; not 职工而没 for "zhigongr...").
    void add_model_sentences(const CompositionPath& path, const std::string& input, SlotScores scores,
                             uint32_t erhua) {
        if (erhua) scores = only_er_child(scores, erhua);
        if (!scores) return;
        PathSentences ps;
        ps.syllables = join_syllables(*path.syllables);
        ps.code = path.input_code ? *path.input_code : input;
        if (path.input_code) ps.input_code = *path.input_code;
        ps.scores = scores;
        ps.rows = laya::best_sentences(*scores, model_->vocab()->chars(), kModelSentenceChars, model_sentences_);
        if (!ps.rows.empty()) sentences_.push_back(std::move(ps));
    }

    // The first path's last syllable typed in full may be unfinished ("...zu" for 座 zuo, "...yi"
    // for 婴 ying): the composer reads it as that syllable only, so the head also reads it as a
    // prefix (p:zu: every syllable it starts) for its own sentences. One model call more per
    // composition (in the background as the paths'), not counted in laya.continuation_paths.
    void add_prefix_reading(const CompositionPath& path, const std::string& input, std::vector<laya::Unit> units,
                            uint32_t erhua) {
        if (!read_last_as_prefix(*model_->vocab(), units)) return;
        const std::string key = continuation_key(context_, units);
        SlotScores scores = cached_continuation(key);
        if (!scores && background_) {
            if (!prefix_missing_ && !missing_keys_.count(key)) missing_.push_back(std::move(units));
            prefix_missing_ = true;
            trace_prepare(path, input, key, "(prefix reading, in the background)");
            return;
        }
        trace_prepare(path, input, key, scores ? "(prefix reading, cached)" : "(prefix reading, model call)");
        if (!scores) {
            scores = run_continuation(*model_, context_, units);
            cache_continuation(key, scores);
        }
        if (scores->size() == path.syllables->size()) add_model_sentences(path, input, scores, erhua);
    }

    // The slot scores with every character but 儿 unwritable in the slots of `erhua`; nullptr when
    // the head has no 儿.
    SlotScores only_er_child(const SlotScores& scores, uint32_t erhua) const {
        const int er = model_->vocab()->char_index("儿");
        if (!scores || er < 0) return nullptr;
        auto out = std::make_shared<std::vector<std::vector<float>>>(*scores);
        for (size_t i = 0; i < out->size() && i < 32; ++i) {
            if (!(erhua & (1u << i))) continue;
            auto& slot = (*out)[i];
            if (static_cast<size_t>(er) >= slot.size()) return nullptr;
            const float keep = slot[static_cast<size_t>(er)];
            std::fill(slot.begin(), slot.end(), kNotWritten);
            slot[static_cast<size_t>(er)] = keep;
        }
        return out;
    }

    void trace_prepare(const CompositionPath& path, const std::string& code, const std::string& key,
                       const char* how) const {
        if (!std::getenv("LAYA_TRACE")) return;
        std::string syl;
        for (const auto& s : *path.syllables) syl += s + ':';
        std::fprintf(stderr, "[trace] prepare path %s code %s units %s %s\n", syl.c_str(), code.c_str(),
                     key.substr(key.find('\x1f') + 1).c_str(), how);
    }

    std::shared_ptr<laya::Reranker> model_;
    std::string context_;
    double weight_;
    size_t min_syllables_;
    size_t max_calls_;
    size_t model_sentences_;
    bool background_;
    char erhua_key_ = 'r';  // the scheme's erhua key (F8 §6.5; slot_units)
    bool scored_ = false;
    std::unordered_map<std::string, SlotScores> cache_;  // the paths this translation scored
    std::vector<std::vector<laya::Unit>> missing_;       // the paths left for the background
    std::unordered_set<std::string> missing_keys_;
    std::vector<PathSentences> sentences_;
    bool prefix_tried_ = false;    // add_prefix_reading, once a translation
    bool prefix_missing_ = false;  // its units wait in missing_ (not in missing_keys_: no path's call)
    const std::vector<std::vector<float>>* current_ = nullptr;
};

// A decoder model's scorer (pinyin_composer.h, sequential): prepare reads the path once
// (encode, cached as the continuation scores are, computed in the background the same way);
// the composer's character beam then asks it for the next character of every path it keeps
// (step: one decoder call), word by word over the dictionary (char_ln_p).
class DecoderScorer : public SpanScorer {
public:
    DecoderScorer(std::shared_ptr<laya::Reranker> model, std::string context, const Config::LayaConfig& lc,
                  bool background)
        : model_(std::move(model)),
          context_(std::move(context)),
          weight_(lc.decoder_weight),
          beam_(static_cast<size_t>((std::max)(1, lc.decoder_beam))),
          use_cache_(lc.decoder_cache && model_->has_decoder_cache()),
          min_syllables_(static_cast<size_t>((std::max)(1, lc.continuation_min_syllables))),
          max_calls_(static_cast<size_t>((std::max)(1, lc.continuation_paths))),
          background_(background) {}
    void set_erhua_key(char key) { erhua_key_ = key; }

    bool prepare(const CompositionPath& path, const std::string& input) override {
        current_ = nullptr;
        current_cache_ = nullptr;
        ln_p_.clear();
        if (!path.syllables || path.syllables->size() < min_syllables_ ||
            path.syllables->size() > static_cast<size_t>(model_->vocab()->max_slots())) {
            return false;
        }
        const std::string code = letters_only(path.input_code ? *path.input_code : input);
        std::vector<laya::Unit> units = units_or_full(*path.syllables, code, nullptr, erhua_key_);
        const std::string key = continuation_key(context_, units);
        auto it = cache_.find(key);
        if (it == cache_.end()) {
            if (cache_.size() + missing_keys_.size() >= max_calls_ && !missing_keys_.count(key)) return false;
            EncodedPtr encoded = cached_encoded(key);
            if (!encoded && background_) {
                if (missing_keys_.insert(key).second) missing_.push_back(std::move(units));
                return false;
            }
            if (!encoded) {
                encoded = run_encode(*model_, context_, units);
                cache_encoded(key, encoded);
            }
            it = cache_.emplace(key, std::move(encoded)).first;
        }
        if (!it->second || it->second->slots != static_cast<int64_t>(path.syllables->size())) return false;
        current_ = it->second;
        if (use_cache_) current_cache_ = &kv_[key];
        scored_ = true;
        return true;
    }

    bool score(const std::string&, size_t, size_t, double&) const override { return false; }
    bool sequential() const override { return true; }

    bool step(const std::vector<std::string>& prefixes, size_t slot) override {
        ln_p_.clear();
        if (!current_) return false;
        const laya::UnifiedVocab& vocab = *model_->vocab();
        std::vector<std::vector<int>> ids(prefixes.size());
        for (size_t i = 0; i < prefixes.size(); ++i) {
            for (const std::string& c : laya::utf8_chars(prefixes[i])) ids[i].push_back(vocab.char_index(c));
        }
        try {
            ln_p_ = model_->decode(*current_, ids, slot, current_cache_);
        } catch (const std::exception& e) {
            laya_log(L"decode failed: " + laya::utf8_to_wide(e.what()));
            ln_p_.clear();
        }
        if (ln_p_.size() != prefixes.size()) {
            ln_p_.clear();
            return false;
        }
        return true;
    }

    bool char_ln_p(size_t prefix, const std::string& utf8_char, double& ln_p) const override {
        if (prefix >= ln_p_.size()) return false;
        if (is_latin_letter(utf8_char)) {
            ln_p = laya::latin_letter_ln_p(ln_p_[prefix]);
            return true;
        }
        const int k = model_->vocab()->char_index(utf8_char);
        if (k < 0 || static_cast<size_t>(k) >= ln_p_[prefix].size()) {
            ln_p = -20.0;  // a character the model does not write
            return true;
        }
        ln_p = static_cast<double>(ln_p_[prefix][static_cast<size_t>(k)]);
        return true;
    }

    size_t beam_width() const override { return beam_; }
    double word_weight() const override { return weight_; }
    size_t min_syllables() const override { return min_syllables_; }
    bool scored() const override { return scored_; }
    void discard() override { scored_ = false; }

    std::shared_ptr<const ContinuationWork> take_work() {
        if (missing_.empty()) return nullptr;
        auto work = std::make_shared<ContinuationWork>();
        work->context = context_;
        work->units = std::move(missing_);
        missing_.clear();
        missing_keys_.clear();
        return work;
    }

private:
    std::shared_ptr<laya::Reranker> model_;
    std::string context_;
    double weight_;
    size_t beam_;
    size_t min_syllables_;
    size_t max_calls_;
    bool background_;
    char erhua_key_ = 'r';  // the scheme's erhua key (F8 §6.5; slot_units)
    bool scored_ = false;
    bool use_cache_;
    std::unordered_map<std::string, EncodedPtr> cache_;  // the paths this translation read
    std::unordered_map<std::string, laya::DecoderCache> kv_;  // ... and their KV caches
    laya::DecoderCache* current_cache_ = nullptr;
    std::vector<std::vector<laya::Unit>> missing_;
    std::unordered_set<std::string> missing_keys_;
    EncodedPtr current_;
    std::vector<std::vector<float>> ln_p_;  // the last step's, per prefix
};

// A model that composes by its decoder (zhen-feather-1206, laya/decoder_composer.h): it does not score the lattice
// (lattice() false: the translator composes as without a model); after the translation, prepare_sentences gives it
// the page, and for the syllable paths of the candidates for the whole input it collects the decoder's sentences
// (compose_lm), cached as the continuation scores are and computed in the background the same way.
// promote_model_sentence then puts the best first when it beats the first candidate.
class ComposeScorer : public SpanScorer {
public:
    ComposeScorer(std::shared_ptr<laya::Reranker> model, std::shared_ptr<const laya::DecoderComposer> composer,
                  std::string context, const Config::LayaConfig& lc, ComposeSettings settings, size_t candidate_limit,
                  bool background)
        : model_(std::move(model)),
          composer_(std::move(composer)),
          context_(std::move(context)),
          settings_(std::move(settings)),
          min_syllables_(static_cast<size_t>((std::max)(1, lc.continuation_min_syllables))),
          max_paths_(static_cast<size_t>((std::max)(1, lc.continuation_paths))),
          candidate_limit_(candidate_limit),
          background_(background) {}
    void set_erhua_key(char key) { erhua_key_ = key; }
    void set_typed(LayaTyped typed) { typed_ = std::move(typed); }
    // Issue #96: the aux code typed after the input, for the last character (AuxMatchMode::kLast), and those
    // typed inside it.
    void set_aux(const AuxConstraint& aux) { aux_ = aux; }
    void set_slot_aux(const SlotAuxConstraint& slots) { slots_ = slots; }

    bool prepare(const CompositionPath&, const std::string&) override { return false; }
    bool score(const std::string&, size_t, size_t, double&) const override { return false; }
    double word_weight() const override { return 0.0; }
    size_t min_syllables() const override { return min_syllables_; }
    bool scored() const override { return false; }  // the page is ranked by the word choice as any dictionary page
    bool lattice() const override { return false; }

    // The candidates covering the whole input, in page order: their readings as typed (slot_units; every
    // syllable in full when the code does not spell them: shuangpin keys, a fuzzy reading), distinct, at most
    // laya.continuation_paths; the first also with its last syllable as a prefix (as the head's
    // add_prefix_reading), not counted. Not in shuangpin (`model_pinyin` set): there a syllable takes its two keys,
    // so one typed in full is finished (hx is hua; huan is hr) and that prefix would only lengthen it (浇花
    // ...jnhx read as 交换). There the candidates' codes are their own pinyin: a path keeps a prefix only for a
    // syllable whose keys are not all typed (d for dang), never a longer one.
    // The candidates promote_model_sentence may find first (the word choice picks among the first
    // laya_candidate_count() covering the input; pinned ones never move) are scored on the paths too, on the rows'
    // scale, when the decoder did not write them.
    // Fuzzy pinyin (`fuzzy`): see add_fuzzy_paths; a candidate read through fuzzy spellings is no path of its own.
    void read_paths(const std::string& input, const std::string& model_pinyin, const TranslationResult& result,
                    const FuzzyPinyin* fuzzy) {
        const size_t max_slots = static_cast<size_t>((std::max)(0, model_->vocab()->max_slots()));
        rivals_.clear();
        for (size_t i = 0; i < (std::min)(result.entries.size(), candidate_limit_); ++i) {
            const CandidateEntry& entry = result.entries[i];
            const TextSelectionAction* a = text_action(entry);
            if (!a || a->consumed_input_bytes != input.size() || entry.candidate.text.empty() || entry.candidate.pinned)
                continue;
            if (std::find(rivals_.begin(), rivals_.end(), entry.candidate.text) == rivals_.end())
                rivals_.push_back(entry.candidate.text);
        }
        std::unordered_set<std::string> seen;
        size_t paths = 0;
        // No candidate names the slots of the codes inside the input on a fuzzy path.
        if (fuzzy && !slots_.on()) add_fuzzy_paths(input, result, *fuzzy, max_slots, seen, paths);
        for (const CandidateEntry& entry : result.entries) {
            if (paths >= max_paths_) break;
            const TextSelectionAction* a = text_action(entry);
            const Candidate& c = entry.candidate;
            if (!a || a->consumed_input_bytes != input.size() || c.text.empty() || c.syllables.empty()) continue;
            // A fuzzy or typo reading's sentences come from the dictionary's composer.
            if (!reads_as_typed(fuzzy, entry, input)) continue;
            const std::vector<std::string> syllables = laya::split_syllables(c.syllables);
            if (syllables.size() < min_syllables_ || syllables.size() > max_slots) continue;
            const std::string code =
                letters_only(!c.input_code.empty() ? c.input_code : model_pinyin.empty() ? input : model_pinyin);
            uint32_t erhua = 0;  // the slots of a 儿 typed as r (huar)
            std::vector<laya::Unit> units = units_or_full(syllables, code, &erhua, erhua_key_, typed_);
            const std::string key = compose_key(context_, units, erhua, settings_);
            if (!seen.insert(key).second) continue;
            PathSentences ps;
            ps.syllables = join_syllables(syllables);
            ps.code = c.code.empty() ? input : c.code;
            ps.input_code = c.input_code;
            ps.typed_ends = c.typed_ends;
            const SlotCodes codes = slot_codes(syllables.size(), c.typed_ends);
            const bool first = paths++ == 0;
            add_path(key, units, erhua, codes, ps);
            // The first path's last syllable typed in full may be unfinished ("...zu" for 座 zuo); in full pinyin
            // and jyutping only (above; a zhuyin syllable is finished).
            if (!first || !model_pinyin.empty() || typed_.kind == LayaTyped::Kind::kZhuyin ||
                (erhua & (1u << ((units.size() - 1) & 31))) ||
                !read_last_as_prefix(*model_->vocab(), units)) {
                continue;
            }
            const std::string prefix_key = compose_key(context_, units, erhua, settings_);
            if (seen.insert(prefix_key).second) add_path(prefix_key, units, erhua, codes, ps);
        }
    }

    // A set reading's sentence `text`: per character, the cheapest reading of its slot that writes it (a character
    // no reading writes: one unit). Its units summed; `syllables`, when given, gets the syllables read (a:b:c).
    double set_units(const PathSentences& ps, const std::string& text, std::string* syllables = nullptr) const {
        const laya::UnifiedVocab& vocab = *model_->vocab();
        const std::vector<std::string> chars = laya::utf8_chars(text);
        double units = 0.0;
        std::vector<std::string> read;
        for (size_t i = 0; i < ps.set_slots.size(); ++i) {
            const std::vector<FuzzyReading>& slot = ps.set_slots[i];
            const int c = i < chars.size() ? vocab.char_index(chars[i]) : -1;
            const FuzzyReading* best = nullptr;
            for (const FuzzyReading& r : slot) {
                const int64_t id = vocab.unit_id({full_kind(typed_), r.syllable});
                if (c >= 0 && id && vocab.allowed(id)[static_cast<size_t>(c)] && (!best || r.units < best->units))
                    best = &r;
            }
            if (slot.size() > 1 && c >= 0) units += best ? best->units : 1.0;
            read.push_back(best && slot.size() > 1 ? best->syllable : slot.front().syllable);
        }
        if (syllables) *syllables = join_syllables(read);
        return units;
    }

    const std::string& context() const override { return context_; }
    // The decoder's sentences of the paths read, in reading order.
    const std::vector<PathSentences>& model_sentences() const { return sentences_; }

    std::shared_ptr<const ContinuationWork> take_work() {
        if (missing_.empty()) return nullptr;
        auto work = std::make_shared<ContinuationWork>();
        work->context = context_;
        work->units = std::move(missing_);
        work->erhua = std::move(missing_erhua_);
        work->codes = std::move(missing_codes_);
        work->texts = std::move(missing_texts_);
        missing_.clear();
        missing_erhua_.clear();
        missing_codes_.clear();
        missing_texts_.clear();
        missing_keys_.clear();
        return work;
    }

private:
    // Fuzzy pinyin, before the page's paths: the input's syllables as typed, when no candidate for the whole input
    // reads them so (fuzzy sentences may fill the page; counted in laya.continuation_paths), and the set reading of
    // them (not counted): each syllable with fuzzy readings becomes a set slot that may write any of them, so one
    // decoder call weighs every mix of typed and fuzzy syllables.
    void add_fuzzy_paths(const std::string& input, const TranslationResult& result, const FuzzyPinyin& fuzzy,
                         size_t max_slots, std::unordered_set<std::string>& seen, size_t& paths) {
        const std::string letters = letters_only(input);
        std::vector<std::string> page_typed;  // the first candidate's for the whole input read as typed
        for (const CandidateEntry& e : result.entries) {
            const TextSelectionAction* a = text_action(e);
            if (!a || a->consumed_input_bytes != input.size() || e.candidate.text.empty() ||
                e.candidate.syllables.empty() || !reads_as_typed(&fuzzy, e, input))
                continue;
            page_typed = laya::split_syllables(e.candidate.syllables);
            if (!laya::slot_units(page_typed, letters, nullptr, erhua_key_, jyutping_keys(typed_)).empty()) break;
            page_typed.clear();
        }
        const std::vector<std::string> typed = fuzzy.typed_syllables(letters);
        if (page_typed.empty() && typed.size() >= min_syllables_ && typed.size() <= max_slots) {
            uint32_t erhua = 0;
            const std::vector<laya::Unit> units =
                laya::slot_units(typed, letters, &erhua, erhua_key_, jyutping_keys(typed_));
            const std::string key = compose_key(context_, units, erhua, settings_);
            if (!units.empty() && seen.insert(key).second) {
                PathSentences ps;
                ps.syllables = join_syllables(typed);
                ps.code = input;
                ++paths;
                add_path(key, units, erhua, slot_codes(units.size(), {}), std::move(ps));
            }
        }
        // The set reading.
        const std::vector<std::string>& base = typed.empty() ? page_typed : typed;
        if (base.size() < min_syllables_ || base.size() > max_slots) return;
        uint32_t erhua = 0;
        std::vector<laya::Unit> units = laya::slot_units(base, letters, &erhua, erhua_key_, jyutping_keys(typed_));
        const laya::UnifiedVocab& vocab = *model_->vocab();
        const char full = full_kind(typed_);
        PathSentences ps;
        ps.syllables = join_syllables(base);
        ps.code = input;
        bool any = false;
        for (size_t i = 0; i < units.size(); ++i) {
            std::vector<FuzzyReading> readings = {{base[i]}};
            if (units[i].kind == full && !(erhua & (1u << (i & 31)))) readings = fuzzy.readings(base[i]);
            if (readings.size() > 1) {
                // The encoder reads the readings' common initial (p:s for san / shan / sang / shang), else the
                // syllable as typed.
                const std::string initial(1, base[i][0]);
                const bool same_initial = std::all_of(readings.begin(), readings.end(), [&](const FuzzyReading& r) {
                    return r.syllable[0] == base[i][0];
                });
                const char prefix = laya::prefix_kind(full);
                units[i] = same_initial && vocab.unit_id({prefix, initial}) ? laya::Unit{prefix, initial}
                                                                            : laya::Unit{full, base[i]};
                for (const FuzzyReading& r : readings) units[i].syllables.push_back(r.syllable);
                any = true;
            }
            ps.set_slots.push_back(std::move(readings));
        }
        const std::string key = compose_key(context_, units, erhua, settings_);
        if (any && seen.insert(key).second) add_path(key, units, erhua, slot_codes(units.size(), {}), std::move(ps));
    }

    // The aux codes of a path of `slots` syllables: the one typed after the input on its last, those typed inside
    // it where the path's syllables end (`typed_ends`, of the page's candidate).
    SlotCodes slot_codes(size_t slots, const std::vector<uint16_t>& typed_ends) const {
        const bool end_code = aux_.on() && !aux_.aux.empty();
        if (slots == 0 || (!end_code && !slots_.on())) return {};
        SlotCodes codes{{end_code ? aux_.table : slots_.table, end_code ? aux_.scheme : slots_.scheme, {}},
                        SlotCodeList(slots)};
        if (end_code) codes.codes.back().push_back(aux_.aux);
        for (const SlotAux& mark : slots_.marks) {
            const auto at = std::find(typed_ends.begin(), typed_ends.end(), mark.at);
            const size_t slot = static_cast<size_t>(at - typed_ends.begin());
            if (at != typed_ends.end() && slot < slots) codes.codes[slot].push_back(mark.code);
        }
        return codes;
    }

    // `plain_key`: the path's compose_key, without its aux codes.
    void add_path(const std::string& plain_key, const std::vector<laya::Unit>& units, uint32_t erhua,
                  SlotCodes codes, PathSentences ps) {
        // The page's candidates of this path's length: the ones it may have to weigh.
        std::vector<std::string> texts;
        for (const auto& t : rivals_)
            if (laya::utf8_length(t) == units.size()) texts.push_back(t);
        ComposedPtr rows = cached_composed(plain_key);
        // The sentences written before the code was typed serve when every one keeps to it.
        if (rows && codes.on()) {
            const bool all_match = std::all_of(rows->rows.begin(), rows->rows.end(),
                                               [&](const laya::ScoredSentence& r) { return codes.matches(r.text); });
            if (all_match) codes = {};
            else rows = nullptr;
        }
        const std::string key = plain_key + codes.key();
        if (!rows && codes.on()) rows = cached_composed(key);
        if (!rows && background_) {
            queue(key, units, erhua, codes, std::move(texts));
            trace(ps, key, "(computed in the background)");
            return;
        }
        trace(ps, key, rows ? "(cached)" : "(model call)");
        if (!rows) {
            rows = run_compose(*composer_, context_, units, erhua, codes, settings_);
            cache_composed(key, rows);
        }
        if (rows->rows.empty()) return;
        // The candidates it did not write, on the same scale: from the cache, else in the background (until then a
        // lead among them keeps its place) or now.
        std::vector<std::string> missing = unscored(key, *rows, texts);
        if (!missing.empty()) {
            if (background_) {
                queue(key, units, erhua, codes, missing);
            } else {
                score_and_cache(*composer_, context_, key, units, erhua, codes, settings_, missing);
            }
        }
        for (const auto& t : texts) {
            if (const auto f = cached_forced(forced_key(key, t))) ps.others[t] = f->ln_p;
        }
        ps.rows = rows->rows;
        sentences_.push_back(std::move(ps));
    }

    void queue(const std::string& key, const std::vector<laya::Unit>& units, uint32_t erhua, const SlotCodes& codes,
               std::vector<std::string> texts) {
        if (!missing_keys_.insert(key).second) return;
        missing_.push_back(units);
        missing_erhua_.push_back(erhua);
        missing_codes_.push_back(codes);
        missing_texts_.push_back(std::move(texts));
    }

    void trace(const PathSentences& ps, const std::string& key, const char* how) const {
        if (!std::getenv("LAYA_TRACE")) return;
        std::fprintf(stderr, "[trace] compose path %s code %s units %s %s\n", ps.syllables.c_str(), ps.code.c_str(),
                     key.substr(key.find('\x1f') + 1).c_str(), how);
    }

    std::shared_ptr<laya::Reranker> model_;
    std::shared_ptr<const laya::DecoderComposer> composer_;
    std::string context_;
    ComposeSettings settings_;
    size_t min_syllables_;
    size_t max_paths_;
    size_t candidate_limit_;
    bool background_;
    char erhua_key_ = 'r';  // the scheme's erhua key (F8 §6.5; slot_units)
    LayaTyped typed_;       // zhuyin's tones, jyutping's units (issue #62 M)
    AuxConstraint aux_;     // set_aux; off: none
    SlotAuxConstraint slots_;  // set_slot_aux; off: none
    std::vector<std::string> rivals_;  // the page's candidates covering the input (read_paths)
    std::vector<std::vector<laya::Unit>> missing_;  // the paths left for the background
    std::vector<uint32_t> missing_erhua_;
    std::vector<SlotCodes> missing_codes_;
    std::vector<std::vector<std::string>> missing_texts_;
    std::unordered_set<std::string> missing_keys_;
    std::vector<PathSentences> sentences_;
};

}  // namespace

std::unique_ptr<SpanScorer> LayaRerank::span_scorer(const Config& config, const std::string& context, char erhua_key,
                                                    const LayaTyped& typed) {
    const auto& lc = config.laya;
    if (!lc.continuation || !laya_needs(config).sentences) return nullptr;
    std::shared_ptr<laya::Reranker> model = get_model(config);
    if (!model || !model->has_slots() || !model->has_continuation()) return nullptr;
    const std::string ctx = text_for_model(context, lc.compose_context_chars, &State::sentences_start);
    bool background = false;
    std::shared_ptr<const laya::DecoderComposer> composer;
    {
        State& s = state();
        std::lock_guard<std::mutex> lk(s.mu);
        background = s.continuation_in_background;
        if (s.model == model) composer = s.composer;
    }
    // A model that composes by its decoder writes from nothing before the caret too (the model card's examples).
    if (model->composes_by_decoder()) {
        if (!composer || lc.model_sentences <= 0) return nullptr;
        auto scorer = std::make_unique<ComposeScorer>(
            std::move(model), std::move(composer), ctx, lc, compose_settings(config),
            static_cast<size_t>((std::max)(2, config.laya_candidate_count())), background);
        scorer->set_erhua_key(erhua_key);
        scorer->set_typed(typed);
        return scorer;
    }
    // The older models (a continuation head, a character decoder) were not trained with the <zh-Hant> tag, zhuyin's
    // tones or jyutping.
    if (traditional(config) || typed.kind != LayaTyped::Kind::kPinyin || !has_context(context)) return nullptr;
    if (model->has_decoder()) {
        auto scorer = std::make_unique<DecoderScorer>(std::move(model), ctx, lc, background);
        scorer->set_erhua_key(erhua_key);
        return scorer;
    }
    auto scorer = std::make_unique<ContinuationScorer>(std::move(model), ctx, lc, background);
    scorer->set_erhua_key(erhua_key);
    return scorer;
}

bool LayaRerank::prepare_sentences(const Config& config, const std::string& input, const std::string& model_pinyin,
                                   const TranslationResult& result, SpanScorer& scorer, const FuzzyPinyin* fuzzy,
                                   const AuxConstraint* aux, const SlotAuxConstraint* slots) {
    auto* composed = dynamic_cast<ComposeScorer*>(&scorer);
    if (!composed || !laya_needs(config).sentences) return false;
    if (aux) composed->set_aux(*aux);
    if (slots) composed->set_slot_aux(*slots);
    composed->read_paths(input, model_pinyin, result, fuzzy);
    return true;
}

void LayaRerank::set_continuation_in_background(bool on) {
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    s.continuation_in_background = on;
}

std::shared_ptr<const ContinuationWork> LayaRerank::take_continuation_work(SpanScorer& scorer) {
    if (auto* continuation = dynamic_cast<ContinuationScorer*>(&scorer)) return continuation->take_work();
    if (auto* decoder = dynamic_cast<DecoderScorer*>(&scorer)) return decoder->take_work();
    if (auto* composed = dynamic_cast<ComposeScorer*>(&scorer)) return composed->take_work();
    return nullptr;
}

bool LayaRerank::compute_continuation(const Config& config, const ContinuationWork& work,
                                      const std::function<bool()>& stale, bool profile) {
    if (!laya_needs(config).sentences) return false;  // work queued before a compose plugin was chosen
    std::shared_ptr<laya::Reranker> model = get_model(config);
    if (!model || !model->has_slots() || !model->has_continuation()) return false;
    // Issue #78: the whole job's time, once it ran the model (a job found all cached is not counted).
    const auto started = std::chrono::steady_clock::now();
    bool ran = false;
    auto counted = [&](bool done) {
        if (profile && ran && done) {
            count_model_time(ProfileStats::Scene::kSentence,
                             std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count());
        }
        return done;
    };
    if (model->composes_by_decoder()) {  // the decoder's sentences per path (ComposeScorer)
        std::shared_ptr<const laya::DecoderComposer> composer;
        {
            State& s = state();
            std::lock_guard<std::mutex> lk(s.mu);
            if (s.model == model) composer = s.composer;
        }
        if (!composer) return false;
        ComposeSettings cs = compose_settings(config);
        if (work.language_apart) cs.lm_weight = 0.0;
        // Stale (a newer composition of the session, or the worker stopping): no more paths; a path stopped between
        // its search and its language model is not cached.
        return counted(laya::run_until_stale(work.units.size(), stale, [&](size_t i) {
            const uint32_t erhua = i < work.erhua.size() ? work.erhua[i] : 0;
            const SlotCodes codes = i < work.codes.size() ? work.codes[i] : SlotCodes{};
            const std::string key = compose_key(work.context, work.units[i], erhua, cs) + codes.key();
            ComposedPtr rows = cached_composed(key);
            if (!rows) {
                ran = true;
                rows = run_compose(*composer, work.context, work.units[i], erhua, codes, cs, stale);
                if (!rows) return false;
                cache_composed(key, rows);
            }
            if (rows->rows.empty() || i >= work.texts.size()) return true;
            const std::vector<std::string> texts = unscored(key, *rows, work.texts[i]);
            if (texts.empty()) return true;
            if (stale && stale()) return false;
            ran = true;
            score_and_cache(*composer, work.context, key, work.units[i], erhua, codes, cs, texts);
            return true;
        }));
    }
    return counted(laya::run_until_stale(work.units.size(), stale, [&](size_t i) {
        const auto& units = work.units[i];
        const std::string key = continuation_key(work.context, units);
        if (model->has_decoder()) {
            if (!cached_encoded(key)) {
                ran = true;
                cache_encoded(key, run_encode(*model, work.context, units));
            }
        } else if (!cached_continuation(key)) {
            ran = true;
            cache_continuation(key, run_continuation(*model, work.context, units));
        }
        return true;
    }));
}

bool LayaRerank::apply(const Config& config, const std::string& context, const std::string& input,
                       TranslationResult& result, const std::string& model_pinyin,
                       const LayaApplyOptions& options) {
    const auto& lc = config.laya;
    // Each kind only with its switch (issue #95: laya.rank, laya.compose).
    const bool score_words = options.score_words && lc.rank;
    const bool score_sentences = options.score_sentences && lc.compose;
    if (result.entries.size() < 2 || (!score_words && !score_sentences)) return false;
    // Both kinds (the default) is the one pass over the page as it always was. One kind: the model
    // compares only the covering candidates of that kind, and only on a page that kind leads.
    const bool both_kinds = score_words && score_sentences;
    // The word n-gram, for pinyin (options.slots; Wubi was not measured with it): with it the
    // choice also runs with nothing before the caret (laya.ngram_without_context). Traditional's under Traditional.
    const bool hant = traditional(config);
    const double ngram_weight = hant ? lc.ngram_weight_hant : lc.ngram_weight;
    std::shared_ptr<const laya::Ngram> ngram;
    if (options.slots && ngram_weight > 0) ngram = ngram_for(config);
    if (!has_context(context) && !(ngram && lc.ngram_without_context)) return false;

    // The candidates the model compares: those covering the whole input among the first
    // laya_candidate_count() (2 * page_size by default; the engine fetches that many for the
    // first page and shows page_size of them).
    const size_t limit = (std::min)(result.entries.size(),
                                    static_cast<size_t>((std::max)(2, config.laya_candidate_count())));
    // The words the user's manual order put first keep their places: the model chooses among
    // the others, and its pick goes after them.
    auto covers_input = [&](size_t i) {
        const TextSelectionAction* a = text_action(result.entries[i]);
        return a && a->consumed_input_bytes == input.size() && !result.entries[i].candidate.text.empty() &&
               !result.entries[i].candidate.pinned;
    };
    // The kinds the model may judge (options.score_words / score_sentences).
    auto in_group = [&](size_t i) {
        if (both_kinds) return true;
        const bool composed = result.entries[i].candidate.origin == CandidateOrigin::kComposed;
        return score_sentences ? composed : !composed;
    };
    if (!both_kinds) {
        // Only the leading kind: the first candidate covering the input must be of the kind we judge.
        size_t first = 0;
        while (first < limit && !covers_input(first)) ++first;
        if (first == limit || !in_group(first)) return false;
    }
    // laya.exact_pinyin_first (issue #34): when one of them spells the input exactly, only such a
    // candidate goes first (先 for "xian", not 想 completing xiang).
    auto exact = [&](size_t i) {
        return options.spells_exactly && options.spells_exactly(result.entries[i].candidate);
    };
    size_t exact_count = 0;
    for (size_t i = 0; i < limit; ++i)
        if (covers_input(i) && in_group(i) && exact(i)) ++exact_count;
    const bool any_exact = exact_count > 0;
    // A table's code (Quick): the model chooses among the characters with exactly that code, two or more.
    if (!options.slots && options.spells_exactly && exact_count < 2) return false;

    // Sentences the model composed in its own lattice (laya.continuation): when the first
    // candidate for the whole input is one (no dictionary word leads, as 眼科医院 would), it goes
    // first, recommended, and the page is not reranked (the word choice picks worse sentences
    // than the lattice), unless laya.continuation_rerank. A leading dictionary word is left to
    // the word choice as before (bench: forcing the sentence over it lost 4 points), and so is
    // a sentence that does not spell the input exactly when another candidate does.
    if (score_sentences && options.lattice_scored && !lc.continuation_rerank) {
        size_t start = 0;  // the first slot the model may fill: after the user's order
        while (start < result.entries.size() && result.entries[start].candidate.pinned) ++start;
        for (size_t i = start; i < result.entries.size(); ++i) {
            if (!covers_input(i)) continue;
            const Candidate& lead = result.entries[i].candidate;
            if (lead.origin != CandidateOrigin::kComposed || lead.composed_score >= 0 ||
                utf8_length(lead.text) < static_cast<size_t>((std::max)(1, lc.sentence_min_chars)) ||
                (any_exact && !exact(i))) {
                break;
            }
            result.entries[i].candidate.recommended = true;
            result.entries[i].candidate.recommended_by = RecommendedBy::kLayaSentence;
            result.entries[i].candidate.promoted = i != start;
            if (i == start) return false;
            std::rotate(result.entries.begin() + static_cast<std::ptrdiff_t>(start),
                        result.entries.begin() + static_cast<std::ptrdiff_t>(i),
                        result.entries.begin() + static_cast<std::ptrdiff_t>(i) + 1);
            return true;
        }
    }

    // 1. The candidates covering the whole input, any length (显示 / 西安市, 今天 / 今天是).
    //    Candidates for part of the input (飘 for "piaol") keep their places.
    std::vector<size_t> idx;
    for (size_t i = 0; i < limit; ++i)
        if (covers_input(i) && in_group(i)) idx.push_back(i);
    if (static_cast<int>(idx.size()) < (std::max)(2, lc.min_candidates)) return false;
    // Behind a candidate for part of the input the pick could not take the place it is for (first, or second
    // with laya.promote_position 2): the engine's order stays, nothing starred.
    for (size_t i = 0; i < idx[0]; ++i) {
        const TextSelectionAction* a = text_action(result.entries[i]);
        if (a && a->consumed_input_bytes < input.size() && !result.entries[i].candidate.pinned) return false;
    }

    // A long input no dictionary word covers: its candidates are sentences the engine composed.
    // The model was trained to guess a word; alone it picks worse sentences than the composer's
    // own order, so the composer's ln score is mixed in (bench eval_long.py, 822 phrases of 4-16
    // characters typed in full: 41% right in the composer's order, 33% by the model alone, 50%
    // mixed with weight 1).
    const Candidate& lead = result.entries[idx[0]].candidate;
    const bool sentences = lc.sentence_score_weight > 0 && lead.origin == CandidateOrigin::kComposed &&
                           lead.composed_score < 0 &&
                           utf8_length(lead.text) >= static_cast<size_t>((std::max)(1, lc.sentence_min_chars));
    if (sentences && idx.size() > kMaxSentenceOptions) idx.resize(kMaxSentenceOptions);
    // Fuzzy pinyin: each compared candidate's penalty units (0: read as typed).
    std::vector<double> fuzzy(idx.size(), 0.0);
    for (size_t k = 0; k < idx.size(); ++k) fuzzy[k] = fuzzy_units(options.fuzzy, result.entries[idx[k]], input);
    // Issue #64 typo correction: a candidate read with a key changed (pinyin_typo.h).
    std::vector<bool> corrected(idx.size(), false);
    for (size_t k = 0; k < idx.size(); ++k) corrected[k] = reads_corrected(result.entries[idx[k]]);

    // laya.unfinished_penalty: beside a word typed in full, one whose last syllable is not (国家 for
    // "guoji") or typed by initials. Not the shuangpin bridge's: keys typed as initials nearly always read as
    // two syllables in full too (哈哈哈哈, not 行行, for xiaohe "hhhh").
    std::vector<bool> unfinished(idx.size(), false);
    if (options.finished && lc.unfinished_penalty > 0.0) {
        bool any_finished = false;
        for (size_t k = 0; k < idx.size(); ++k) {
            const Candidate& c = result.entries[idx[k]].candidate;
            const bool finished = options.finished(c);
            any_finished = any_finished || finished;
            unfinished[k] = !finished && !c.learned && !c.shuangpin_bridge && !corrected[k] &&
                            c.source == CandidateSource::kPinyin;
        }
        if (!any_finished) unfinished.assign(idx.size(), false);
    }

    // 2. Score with the model (cached).
    const bool reads_pinyin = options.slots && options.one_reading;
    const std::string pinyin = reads_pinyin ? pinyin_for_model(model_pinyin.empty() ? input : model_pinyin)
                                            : std::string();
    const std::string ctx = text_for_model(context, lc.context_chars, &State::words_start);
    std::vector<std::string> texts;
    // Issue #62 zhuyin: a candidate off the first tone Space typed (filter_zhuyin_tones).
    const double tone_penalty = config.zhuyin_space_tone_penalty;
    std::string key = ctx + '\x1f' + pinyin + '\x1f' + std::to_string(lc.rank_prior_weight) + '\x1f' +
                      (sentences ? std::to_string(lc.sentence_score_weight) : std::string()) + '' +
                      (ngram ? std::to_string(ngram_weight) : std::string());
    // One kind only: its own cache entries (the default key stays as it always was).
    if (!both_kinds) key += std::string("\x1d") + (score_sentences ? "S" : "W");
    if (hant) key += "\x1dzh-Hant";  // the model reads the tag and the typed letters: another order
    // Zhuyin's symbols and tones, Quick's code.
    if (hant && !options.typed.text.empty()) key += "\x1d" + options.typed.text;
    for (size_t k = 0; k < idx.size(); ++k) {
        texts.push_back(result.entries[idx[k]].candidate.text);
        key += '\x1f' + texts.back();
        if (fuzzy[k] > 0.0) key += '\x1c' + std::to_string(fuzzy[k]);
        if (corrected[k]) key += "\x1c~";
        if (unfinished[k]) key += "\x1c-" + std::to_string(lc.unfinished_penalty);
        if (result.entries[idx[k]].candidate.off_space_tone) key += "\x1c^" + std::to_string(tone_penalty);
    }
    // The composer's score of each candidate (composed_reading_score); anything else (a learned or
    // user word) gets the best of the others, so only the model weighs it.
    std::vector<double> composed(idx.size(), 0.0);
    if (sentences) {
        double best = -1e300;
        std::vector<bool> known(idx.size(), false);
        for (size_t k = 0; k < idx.size(); ++k) {
            const std::optional<double> score = composed_reading_score(result.entries[idx[k]].candidate);
            if (!score) continue;
            composed[k] = *score;
            known[k] = true;
            best = (std::max)(best, composed[k]);
        }
        for (size_t k = 0; k < idx.size(); ++k)
            if (!known[k]) composed[k] = best;
    }

    State& s = state();
    {
        CaptureFn capture;
        {
            std::lock_guard<std::mutex> lk(s.mu);
            capture = s.capture;
        }
        if (capture && !capture(ctx, input, texts)) return false;
    }
    auto model = get_model(config);
    if (!model) return false;
    std::vector<double> raw;  // by position in `texts`: the model with the prior and the n-gram, before the penalties
    {
        std::lock_guard<std::mutex> lk(s.mu);
        ++s.stats.calls;
        auto scored = s.cache_scores.find(key);
        if (scored != s.cache_scores.end()) raw = scored->second;
    }
    double model_ms = -1.0;  // the model ran (not the cache): its time, for the Profile page (issue #78)
    if (raw.empty()) {
        try {
            auto t0 = std::chrono::steady_clock::now();
            // The typed pinyin as slots (a unified model): the leading candidate's reading,
            // as typed (with fuzzy pinyin: the first candidate read as typed). Wubi candidates
            // (options.slots off) go without.
            size_t slots_from = 0;
            while (slots_from + 1 < idx.size() && (fuzzy[slots_from] > 0.0 || corrected[slots_from])) ++slots_from;
            const auto until = options.deadline.enabled ? options.deadline.expires_at
                                                        : QueryDeadline::Clock::time_point::max();
            std::vector<float> p;
            if (hant) {
                // Traditional (issue #62): the <zh-Hant> tag and the typed letters as text, shuangpin's as full
                // pinyin (the model pinyin), jyutping's as typed, zhuyin's symbols (M), Quick's code. A model
                // without that format leaves the order.
                if (!model->has_hant_choice()) return false;
                const std::string typed = !options.typed.text.empty() ? options.typed.text
                                          : reads_pinyin
                                              ? letters_only(model_pinyin.empty() ? input : model_pinyin)
                                              : std::string();
                p = model->score_hant(ctx, typed, texts, until);
            } else {
                const std::vector<laya::Unit> units =
                    reads_pinyin ? pinyin_units(*model, result.entries[idx[slots_from]].candidate.syllables,
                                                 model_pinyin.empty() ? input : model_pinyin)
                                  : std::vector<laya::Unit>();
                p = model->score(ctx, texts, units, until);
            }
            if (p.size() != texts.size()) return false;  // stopped at options.deadline, too
            // ln P(candidate | the text before it) by the n-gram (bench sci_combo.py: added to
            // the choice logits, lam tuned on choice2 dev).
            const std::vector<double> ng =
                ngram ? ngram_scores(*ngram, hant, ctx, texts) : std::vector<double>(texts.size(), 0.0);
            std::vector<double> mixed(p.size());
            for (size_t i = 0; i < p.size(); ++i) {
                mixed[i] = std::log((std::max)(p[i], 1e-9f)) +
                           lc.rank_prior_weight * rank_prior(kRankPriorZh, i) +
                           (sentences ? lc.sentence_score_weight * composed[i] : 0.0) +
                           (ngram ? ngram_weight * ng[i] : 0.0);
            }
            double ms = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - t0).count();
            model_ms = ms;
            std::lock_guard<std::mutex> lk(s.mu);
            s.stats.last_ms = ms;
            if (s.cache_scores.size() > 4096) s.cache_scores.clear();
            s.cache_scores[key] = mixed;
            raw = std::move(mixed);
        } catch (const std::exception& e) {
            laya_log(L"inference failed: " + laya::utf8_to_wide(e.what()));
            return false;
        }
    }
    if (options.context_read) *options.context_read = ctx;
    // options.first_stays_by, as a head start in this model's score: 高级选词, averaged in next, is not held back by it.
    bool prefers_another = false;  // the model would put another word first but for the head start: no star then
    if (options.first_stays_by > 0.0) {
        for (size_t k = 1; k < raw.size(); ++k) prefers_another = prefers_another || (exact(idx[k]) && raw[k] > raw[0]);
        raw[0] += options.first_stays_by;
    }
    // 高级选词, before the penalties: those are rules, not a model's opinion.
    if (options.second_scores && lead.origin != CandidateOrigin::kComposed && !sentences) {
        raw = averaged(raw, options.second_scores(texts), options.second_scores.weight);
    }
    std::vector<double> order_scores(raw.size());  // by position in `texts`
    for (size_t i = 0; i < raw.size(); ++i) {
        order_scores[i] = after_reading_penalty(raw[i], fuzzy[i], corrected[i]) -
                          (result.entries[idx[i]].candidate.off_space_tone ? tone_penalty : 0.0) -
                          (unfinished[i] ? lc.unfinished_penalty : 0.0);
    }
    std::vector<size_t> order(order_scores.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return order_scores[a] > order_scores[b]; });
    if (options.scores && order_scores.size() == texts.size()) {
        options.scores->clear();
        for (size_t k = 0; k < texts.size(); ++k) options.scores->emplace_back(texts[k], order_scores[k]);
    }

    // 3. The model's pick moves to the group's first slot (marked as recommended), or a word to the
    //    second with laya.promote_position 2 (place_word_pick); every other entry, partial-input ones
    //    included, keeps its order. With an exact spelling among them, the pick is the model's best of those.
    size_t top = order.front();
    for (size_t k : order) {
        if (!any_exact || exact(idx[k])) {
            top = k;
            break;
        }
    }
    // The word that would have been the pick but for laya.unfinished_penalty (国家): right behind the pick, on
    // the page even when the engine's own order had it further down.
    std::string held_back;
    if (!unfinished[top]) {
        const auto next = std::find_if(order.begin(), order.end(), [&](size_t k) { return unfinished[k]; });
        if (next != order.end() && order_scores[*next] + lc.unfinished_penalty > order_scores[top]) {
            held_back = texts[*next];
        }
    }
    size_t at = idx[0];
    if (top != 0) {
        at = place_word_pick(config, result.entries, idx[0], idx[top], any_exact ? options.spells_exactly : nullptr);
        std::lock_guard<std::mutex> lk(s.mu);
        ++s.stats.reordered;
    }
    if (!held_back.empty()) {
        const auto behind = result.entries.begin() + static_cast<std::ptrdiff_t>(at) + 1;
        const auto held = std::find_if(behind, result.entries.end(), [&](const CandidateEntry& entry) {
            return entry.candidate.text == held_back && !entry.candidate.pinned;
        });
        if (held != result.entries.end()) std::rotate(behind, held, held + 1);
    }
    Candidate& recommended = result.entries[at].candidate;
    const bool sentence = recommended.origin == CandidateOrigin::kComposed;
    if (top != 0 || !prefers_another) {
        recommended.recommended = true;
        recommended.recommended_by = sentence ? RecommendedBy::kLayaSentence : RecommendedBy::kLayaWord;
        recommended.promoted = top != 0;
    }
    if (options.profile && model_ms >= 0.0) {
        count_model_time(sentence ? ProfileStats::Scene::kSentence : ProfileStats::Scene::kWord, model_ms);
    }
    return top != 0;
}

bool LayaRerank::promote_model_sentence(const Config& config, const std::string& input,
                                        TranslationResult& result, SpanScorer& scorer,
                                        const std::function<bool(const Candidate&)>& spells_exactly) {
    const auto& lc = config.laya;
    // The continuation head's rows, or the sentences a decoder-composing model wrote (prepare_sentences).
    auto* head = dynamic_cast<ContinuationScorer*>(&scorer);
    auto* composed = head ? nullptr : dynamic_cast<ComposeScorer*>(&scorer);
    const std::vector<PathSentences>* paths =
        head ? &head->model_sentences() : composed ? &composed->model_sentences() : nullptr;
    if (lc.model_sentences <= 0 || !paths || paths->empty() || !laya_needs(config).sentences) {
        return false;
    }
    const std::string& context = head ? head->context() : composed->context();
    auto covers_input = [&](const CandidateEntry& entry) {
        const TextSelectionAction* a = text_action(entry);
        return a && a->consumed_input_bytes == input.size() && !entry.candidate.text.empty();
    };
    // After the words the user's manual order put first.
    size_t first = 0;
    while (first < result.entries.size() && result.entries[first].candidate.pinned) ++first;
    while (first < result.entries.size() && !covers_input(result.entries[first])) ++first;
    if (first == result.entries.size()) return false;
    // The sentence competes with the model's word pick, wherever laya.promote_position put it (second
    // under 2), so a sentence wins or loses the same way at either position.
    size_t lead_at = first;
    for (size_t i = first; i < result.entries.size(); ++i) {
        const Candidate& c = result.entries[i].candidate;
        if (c.recommended_by == RecommendedBy::kLayaWord && covers_input(result.entries[i])) {
            lead_at = i;
            break;
        }
    }
    const Candidate& lead = result.entries[lead_at].candidate;

    // Every path's rows, a text once (its best ln P), and the lead: one n-gram call.
    std::vector<std::string> texts;
    std::vector<double> ln_p;
    std::vector<const PathSentences*> from;
    // Fuzzy pinyin: a set reading's sentence loses kFuzzySentenceWeight per unit of the readings it takes.
    auto penalty = [&](const PathSentences& ps, const std::string& text) {
        return composed && !ps.set_slots.empty() ? kFuzzySentenceWeight * composed->set_units(ps, text) : 0.0;
    };
    for (const auto& ps : *paths) {
        for (const auto& row : ps.rows) {
            const double v = row.ln_p - penalty(ps, row.text);
            auto it = std::find(texts.begin(), texts.end(), row.text);
            if (it == texts.end()) {
                texts.push_back(row.text);
                ln_p.push_back(v);
                from.push_back(&ps);
            } else if (v > ln_p[static_cast<size_t>(it - texts.begin())]) {
                ln_p[static_cast<size_t>(it - texts.begin())] = v;
                from[static_cast<size_t>(it - texts.begin())] = &ps;
            }
        }
    }
    const std::shared_ptr<const laya::Ngram> ngram = ngram_for(config);
    const double weight = ngram ? lc.model_sentence_ngram_weight : 0.0;
    std::vector<double> ng(texts.size() + 1, 0.0);
    if (weight != 0.0) {
        std::vector<std::string> all = texts;
        all.push_back(lead.text);
        ng = ngram_scores(*ngram, traditional(config), context, all);
        if (ng.size() != all.size()) return false;
    }
    size_t best = 0;
    for (size_t i = 1; i < texts.size(); ++i)
        if (ln_p[i] + weight * ng[i] > ln_p[best] + weight * ng[best]) best = i;
    // The lead with the same slot scores (a row of another length: not one the head can weigh). The decoder's: on
    // the rows' scale, its row where a path wrote it, else its score on the path (score_texts), the best path; a
    // lead no path could score (not spelled by them, or not scored yet: in the background) keeps its place.
    double lead_ln_p = 0.0;
    if (head && !head->row_ln_p(*from[best], lead.text, lead_ln_p)) return false;
    if (composed) {
        if (laya::utf8_length(lead.text) != laya::utf8_length(texts[best])) return false;
        lead_ln_p = std::numeric_limits<double>::quiet_NaN();
        for (const auto& ps : *paths) {
            const double v = laya::path_ln_p(ps.rows, ps.others, lead.text) - penalty(ps, lead.text);
            if (std::isfinite(v) && (std::isnan(lead_ln_p) || v > lead_ln_p)) lead_ln_p = v;
        }
    }
    const double best_score = ln_p[best] + weight * ng[best];
    const double lead_score = lead_ln_p + weight * ng.back();
    if (std::getenv("LAYA_TRACE")) {
        std::fprintf(stderr, "[trace] model sentence %s %.2f vs first %s %.2f (%zu rows)\n", texts[best].c_str(),
                     best_score, lead.text.c_str(), lead_score, texts.size());
    }
    if (texts[best] == lead.text) return false;
    if (composed ? !laya::replaces_lead(best_score, lead_score, lc.model_sentence_margin)
                 : best_score <= lead_score + lc.model_sentence_margin) {
        return false;
    }

    Candidate pick;
    pick.text = texts[best];
    pick.code = from[best]->code;
    pick.input_code = from[best]->input_code;
    pick.syllables = from[best]->syllables;
    pick.typed_ends = from[best]->typed_ends;
    if (!from[best]->set_slots.empty()) composed->set_units(*from[best], pick.text, &pick.syllables);
    pick.origin = CandidateOrigin::kComposed;
    pick.source = CandidateSource::kPinyin;
    pick.frequency = lead.frequency;
    pick.composed_score = lead.composed_score < 0 ? lead.composed_score : -1;
    pick.recommended = true;
    pick.recommended_by = RecommendedBy::kLayaSentence;
    pick.promoted = true;
    // laya.exact_pinyin_first (issue #34): a sentence that does not spell the input exactly does
    // not displace one that does.
    if (spells_exactly && spells_exactly(lead) && !spells_exactly(pick)) return false;
    // A sentence the user's order already pins stays where it is, above.
    if (std::any_of(result.entries.begin(), result.entries.begin() + static_cast<std::ptrdiff_t>(first),
                    [&](const CandidateEntry& e) { return e.candidate.text == pick.text; })) {
        return false;
    }

    // The lead loses its star, and so does the word the model put second (laya.promote_position 2).
    for (size_t i = first; i < result.entries.size(); ++i) {
        Candidate& c = result.entries[i].candidate;
        if (i != first && c.recommended_by != RecommendedBy::kLayaWord) continue;
        c.recommended = false;
        c.recommended_by = RecommendedBy::kNone;
        c.promoted = false;
    }
    auto same = std::find_if(result.entries.begin(), result.entries.end(), [&](const CandidateEntry& e) {
        return covers_input(e) && e.candidate.text == pick.text;
    });
    if (same != result.entries.end()) {
        CandidateEntry entry = std::move(*same);
        entry.candidate.recommended = true;
        entry.candidate.recommended_by = RecommendedBy::kLayaSentence;
        entry.candidate.promoted = true;
        result.entries.erase(same);
        result.entries.insert(result.entries.begin() + static_cast<std::ptrdiff_t>(first), std::move(entry));
    } else {
        result.entries.insert(result.entries.begin() + static_cast<std::ptrdiff_t>(first),
                              make_text_candidate_entry(std::move(pick), input.size()));
    }
    return true;
}

std::string LayaRerank::ngram_file(const Config& config) {
    if (traditional(config) && config.method == "jyutping") {
        if (config.laya.ngram_yue == "ngram/zh-yue.ngram") {
            return hant_resource_path(config.laya.ngram_yue, resolve_model_dir(config.laya.ngram_yue));
        }
        return config.laya.ngram_yue.empty() ? std::string() : resolve_model_dir(config.laya.ngram_yue);
    }
    return traditional(config) ? ngram_hant_path(config) : ngram_path(config);
}

std::vector<double> LayaRerank::word_scores(const Config& config, const std::string& context, const std::string& input,
                                            const std::string& syllables, const std::vector<std::string>& texts,
                                            bool profile, std::string* context_read) {
    const auto& lc = config.laya;
    if (texts.size() < 2 || (!has_context(context) && !lc.ngram_without_context)) return {};
    const std::string ctx = text_for_model(context, lc.context_chars, &State::words_start);
    State& s = state();
    CaptureFn capture;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        capture = s.capture;
    }
    if (capture && !capture(ctx, input, texts)) return {};
    const std::shared_ptr<laya::Reranker> model = get_model(config);
    if (!model) return {};
    const std::vector<laya::Unit> units = pinyin_units(*model, syllables, input);
    const bool hant = traditional(config);  // its format takes the letters as text
    const bool zhuyin = std::any_of(input.begin(), input.end(), [](char c) { return (c & 0x80) != 0; });  // or its symbols
    if (hant && !model->has_hant_choice()) return {};
    std::string key = "lattice\x1f" + continuation_key(ctx, units);
    if (hant) key += "\x1fhant " + input;
    for (const std::string& text : texts) key += '\x1f' + text;
    if (context_read) *context_read = ctx;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        ++s.stats.calls;
        const auto scored = s.cache_scores.find(key);
        if (scored != s.cache_scores.end()) return scored->second;
    }
    std::vector<double> ln_p;
    const auto started = std::chrono::steady_clock::now();
    try {
        const std::vector<float> scored =
            hant ? model->score_hant(ctx, syllables.empty() ? std::string() : zhuyin ? input : letters_only(input), texts) : model->score(ctx, texts, units);
        for (const float p : scored) ln_p.push_back(std::log((std::max)(p, 1e-9f)));
    } catch (const std::exception& e) {
        laya_log(L"inference failed: " + laya::utf8_to_wide(e.what()));
    }
    if (ln_p.size() != texts.size()) return {};
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    {
        std::lock_guard<std::mutex> lk(s.mu);
        s.stats.last_ms = ms;
        if (s.cache_scores.size() > 4096) s.cache_scores.clear();
        s.cache_scores[key] = ln_p;
    }
    if (profile) count_model_time(ProfileStats::Scene::kWord, ms);
    return ln_p;
}

std::vector<std::vector<LayaRerank::PathSentence>> LayaRerank::sentence_scores(
    const Config& config, const std::string& context, const std::vector<SentencePath>& paths,
    std::shared_ptr<const ContinuationWork>* work) {
    std::vector<std::vector<PathSentence>> scores(paths.size());
    const auto& lc = config.laya;
    if (paths.empty() || !lc.continuation || lc.model_sentences <= 0 || !laya_needs(config).sentences) return scores;
    const std::shared_ptr<laya::Reranker> model = get_model(config);
    std::shared_ptr<const laya::DecoderComposer> composer;
    bool background = false;
    {
        State& s = state();
        std::lock_guard<std::mutex> lk(s.mu);
        if (s.model == model) composer = s.composer;
        background = s.continuation_in_background;
    }
    if (!model || !composer) return scores;
    auto missing = std::make_shared<ContinuationWork>();
    missing->context = text_for_model(context, lc.compose_context_chars, &State::sentences_start);
    missing->language_apart = true;
    std::vector<std::string> keys;  // of the paths it can read
    std::vector<std::size_t> read;
    ComposeSettings cs = compose_settings(config);
    cs.lm_weight = 0.0;
    LayaTyped typed;
    if (config.method == "jyutping") typed.kind = LayaTyped::Kind::kJyutping;
    for (std::size_t i = 0; i < paths.size(); ++i) {
        const std::size_t length = paths[i].syllables.size();
        if (length < static_cast<std::size_t>((std::max)(1, lc.continuation_min_syllables)) ||
            length > static_cast<std::size_t>(model->vocab()->max_slots())) {
            continue;
        }
        std::uint32_t erhua = 0;
        std::vector<laya::Unit> units = units_or_full(paths[i].syllables, paths[i].letters, &erhua, 'r', typed);
        laya::set_tones(units, paths[i].tones);
        read.push_back(i);
        keys.push_back(compose_key(missing->context, units, erhua, cs));
        const ComposedPtr rows = cached_composed(keys.back());
        if (rows && (rows->rows.empty() || unscored(keys.back(), *rows, paths[i].texts).empty())) continue;
        missing->units.push_back(std::move(units));
        missing->erhua.push_back(erhua);
        missing->texts.push_back(paths[i].texts);
    }
    if (!missing->units.empty()) {
        if (background) *work = missing;
        else compute_continuation(config, *missing);
    }
    for (std::size_t k = 0; k < read.size(); ++k) {
        const ComposedPtr rows = cached_composed(keys[k]);
        if (!rows) continue;
        std::vector<PathSentence>& path = scores[read[k]];
        for (const laya::ScoredSentence& row : rows->rows) path.push_back({row.text, row.ln_p, true});
        for (const std::string& text : paths[read[k]].texts) {
            const auto forced = cached_forced(forced_key(keys[k], text));
            const bool listed = std::any_of(path.begin(), path.end(), [&](const PathSentence& p) { return p.text == text; });
            if (!listed && forced && std::isfinite(forced->ln_p)) path.push_back({text, forced->ln_p, false});
        }
    }
    return scores;
}

bool LayaRerank::apply_english(const Config& config, const std::string& context,
                               const std::string& typed, std::vector<EnglishWord>& words, bool profile,
                               const SecondScores& second_scores, std::string* context_read) {
    const auto& lc = config.laya;
    if (!lc.english || words.size() < 2 || typed.empty() || !has_context(context) ||
        !laya_needs(config).words) {
        return false;
    }
    const std::string ctx = text_for_model(context, lc.english_context_chars, &State::english_start);
    std::vector<std::string> texts;
    std::string key = std::string("en") + '\x1f' + ctx + '\x1f' + typed + '\x1f' +
                      std::to_string(lc.english_rank_prior_weight);
    for (const auto& w : words) {
        texts.push_back(w.text);
        key += '\x1f' + w.text;
        if (w.cost != 0.0f) key += '\x1e' + std::to_string(w.cost);  // learned bonuses change it
    }

    State& s = state();
    {
        // Tools and tests (set_capture): told what the model would compare, before it is even loaded.
        CaptureFn capture;
        {
            std::lock_guard<std::mutex> lk(s.mu);
            capture = s.capture;
        }
        if (capture && !capture(ctx, typed, texts)) return false;
    }
    auto model = get_model(config);
    if (!model) return false;
    std::vector<double> scores;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        ++s.stats.calls;
        auto scored = s.cache_scores.find(key);
        if (scored != s.cache_scores.end()) scores = scored->second;
    }
    double model_ms = -1.0;  // as in apply
    if (scores.empty()) {
        try {
            auto t0 = std::chrono::steady_clock::now();
            std::vector<float> p = model->score(ctx, typed, texts, laya::Task::kEnglish);  // typed letters as slots
            if (p.size() != texts.size()) return false;
            // Frequency prior: score = 100 * Zipf, so P_freq is proportional to 10^(score/100).
            // Normalizing it over the candidates only shifts every log P_freq by the same amount,
            // which does not change the order.
            // Spelling corrections: the model was trained on completions of what was typed, so a
            // correction pays for its typing cost (english_correction_weight * log10 per unit).
            std::vector<double> mixed(p.size());
            for (size_t i = 0; i < p.size(); ++i)
                mixed[i] = std::log((std::max)(p[i], 1e-9f)) +
                           lc.english_rank_prior_weight * rank_prior(kRankPriorEn, i) +
                           lc.english_freq_weight * (words[i].score / 100.0) * std::log(10.0) -
                           lc.english_correction_weight * words[i].cost * std::log(10.0);
            double ms = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - t0).count();
            model_ms = ms;
            std::lock_guard<std::mutex> lk(s.mu);
            s.stats.last_ms = ms;
            if (s.cache_scores.size() > 4096) s.cache_scores.clear();
            s.cache_scores[key] = mixed;
            scores = std::move(mixed);
        } catch (const std::exception& e) {
            laya_log(L"inference failed: " + laya::utf8_to_wide(e.what()));
            return false;
        }
    }
    if (profile && model_ms >= 0.0) count_model_time(ProfileStats::Scene::kWord, model_ms);
    if (context_read) *context_read = ctx;

    if (second_scores) scores = averaged(scores, second_scores(texts), second_scores.weight);

    // The model's pick goes first; the others keep the dictionary (frequency) order.
    const size_t top = static_cast<size_t>(std::max_element(scores.begin(), scores.end()) - scores.begin());
    if (top != 0) {
        std::rotate(words.begin(), words.begin() + static_cast<std::ptrdiff_t>(top),
                    words.begin() + static_cast<std::ptrdiff_t>(top) + 1);
        std::lock_guard<std::mutex> lk(s.mu);
        ++s.stats.reordered;
    }
    return true;
}

bool LayaRerank::has_next_words() const {
    State& s = state();
    std::lock_guard<std::mutex> lk(s.mu);
    return s.next != nullptr;
}

std::vector<std::string> LayaRerank::next_words(const Config& config, const std::string& context,
                                                const std::string& lang, size_t k, bool chinese_punctuation,
                                                std::vector<ProposedWord>* pool, int propose) {
    if (pool) pool->clear();
    if (!laya_needs(config).next) return {};  // a next plugin serves it, or the settings switch it off
    std::shared_ptr<laya::Reranker> model = get_model(config);
    std::shared_ptr<const laya::NextWords> next;
    std::shared_ptr<const laya::Ngram> ngram;
    {
        State& s = state();
        std::lock_guard<std::mutex> lk(s.mu);
        if (s.model != model) return {};
        next = s.next;
        ngram = s.ngram;
    }
    if (!model || !next || k == 0 || !next->has_language(lang)) return {};
    const auto& lc = config.laya;
    // Punctuation marks as the punctuation keys type them now: full-width with Chinese punctuation, else half-width.
    laya::MarkOptions marks;
    marks.style = chinese_punctuation ? laya::MarkStyle::kFullWidth : laya::MarkStyle::kHalfWidth;
    marks.per_page = static_cast<size_t>((std::max)(0, lc.next_marks_per_page));
    marks.page_size = static_cast<size_t>((std::max)(1, config.page_size));
    // Traditional (issue #62): the decoder's words are Simplified, so it reads the context in Simplified (and the
    // Simplified n-gram with it) and its words are put in Traditional, in the user's forms (languages.zh_hant.variant).
    const bool hant = traditional(config) && lang == "zh";
    const std::shared_ptr<const ScriptConverter> converter = hant ? ScriptConverter::shared() : nullptr;
    // Longer than the number: the word just committed, which is read whole.
    const int chars = Config::ContextConfig().next;
    const std::string before = count_characters(context) > static_cast<size_t>(chars)
                                   ? context
                                   : text_for_model(context, chars, &State::next_start);
    const std::string read = hant ? converter->convert(before, ConvertDirection::kToSimplified) : before;
    const size_t wanted = pool ? static_cast<size_t>((std::max)(0, propose)) : 0;
    std::vector<laya::NextWord> words;
    std::vector<laya::NextWord> gathered;
    try {
        words = next->predict_mixed(read, lang, k, (std::max)(static_cast<size_t>((std::max)(1, lc.next_beam)), wanted),
                                    ngram.get(), lc.next_ngram_weight, (std::max)(k, wanted),
                                    static_cast<size_t>((std::max)(0, lc.next_ngram_pool)),
                                    lc.next_min_probability, (std::max)(1, lc.next_min_chars),
                                    (std::max)(1, lc.next_max_chars), lc.next_relative_probability, marks,
                                    pool ? &gathered : nullptr);
    } catch (const std::exception& e) {
        laya_log(L"next words failed: " + laya::utf8_to_wide(e.what()));
        return {};
    }
    std::vector<std::string> out;
    const Variant variant = parse_variant(hant_variant_for(config.input_methods, config.method)).value_or(Variant::kGeneric);
    const auto as_typed = [&](std::string text) {
        return hant ? converter->apply_variants(converter->convert(text, ConvertDirection::kToTraditional), variant) : text;
    };
    for (auto& w : words) {
        std::string text = as_typed(std::move(w.text));
        // Two Simplified words may be one Traditional word: once, where the better came.
        if (std::find(out.begin(), out.end(), text) == out.end()) out.push_back(std::move(text));
    }
    for (auto& w : gathered) {
        ProposedWord word{as_typed(std::move(w.text)), std::isnan(w.ln_p) ? Score() : Score(w.ln_p), w.mark};
        const auto same = std::find_if(pool->begin(), pool->end(), [&](const ProposedWord& p) { return p.text == word.text; });
        if (same == pool->end()) pool->push_back(std::move(word));
        else if (word.ln_p && (!same->ln_p || *same->ln_p < *word.ln_p)) same->ln_p = word.ln_p;
    }
    return out;
}

}  // namespace cxxime
