// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
// Run in separate processes per device. See docs/intel-npu.md.
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <future>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <thread>

#include <json.hpp>

#include "laya/decoder_composer.h"
#include "laya/next_words.h"
#include "laya/ngram.h"
#include "laya/reranker.h"
#include "laya/text_util.h"

namespace {
using Clock = std::chrono::steady_clock;
using Json = nlohmann::json;
using namespace std::chrono_literals;

const std::vector<std::string> contexts{
    "为了赢得这场比赛，我们必须", "每个人都享有平等的",       "公司决定把这项",
    "昨天晚上我和朋友一起去",     "关于这个问题，我们还需要", "大家早上好，今天的",
    "请在出发之前再次检查",       "这家餐厅最有名的菜是"};
const std::string paragraph =
    "周五下午，大家在会议室里讨论了下个月的安排。考虑到天气和交通，我们决定先把车票订好，"
    "到达后再根据实际情况调整行程。小王整理了一份详细的清单，发给了每一位参加活动的同事。";
const std::vector<laya::Unit> syllables{{'f', "qu"},  {'f', "bei"}, {'f', "jing"},
                                        {'f', "chi"}, {'f', "kao"}, {'f', "ya"}};

struct Query {
    std::vector<laya::Unit> units;
    std::vector<std::string> words;
};
const std::vector<Query> queries{
    {{{'f', "quan"}, {'f', "li"}},
     {"权利", "权力", "全力", "圈里", "全理", "泉里", "权力的", "权利人", "全力以赴", "全", "权",
      "圈", "泉", "劝"}},
    {{{'f', "shi"}},
     {"是", "时", "事", "市", "式", "湿", "师", "使", "石", "食", "十", "失", "试", "士"}},
    {{{'f', "bei"}, {'f', "jing"}},
     {"北京", "背景", "北境", "背井", "背静", "贝景", "北京人", "背景图", "北", "被", "背", "倍",
      "杯", "备"}},
    {{{'f', "shi"}, {'f', "yan"}},
     {"实验", "誓言", "试验", "食盐", "失言", "时延", "饰演", "十堰", "师严", "使眼", "石岩",
      "试演", "是", "使"}},
    {{{'f', "jin"}, {'f', "tian"}},
     {"今天", "金田", "津田", "近天", "进田", "今天的", "今天是", "今天下午", "今", "进", "近",
      "金", "尽", "仅"}},
};

void require(bool ok, const std::string& what) {
    if (!ok) throw std::runtime_error(what);
}

double ms(Clock::duration t) { return std::chrono::duration<double, std::milli>(t).count(); }

// CPU time of ALL threads in this process, including ORT workers and the device driver in process.
double cpu_ms() {
    FILETIME start, end, kernel, user;
    require(GetProcessTimes(GetCurrentProcess(), &start, &end, &kernel, &user) != 0,
            "GetProcessTimes failed");
    auto ticks = [](FILETIME t) { return (uint64_t(t.dwHighDateTime) << 32) + t.dwLowDateTime; };
    return (ticks(kernel) + ticks(user)) / 10000.0;
}

const DWORD processors = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);

template <class Fn>
Json measure(const laya::Reranker& model, int n, int encoders, Fn fn, bool paced = false) {
    // The eight distinct contexts exceed the four-entry LRU. End on index 7 to preserve
    // the same hit/miss pattern at the start of measurement.
    for (int i = 0; i < 8; ++i)
        fn(i);
    std::vector<double> times(n);
    const auto before = model.encoder_runs();
    const double cpu = cpu_ms();
    const auto start = Clock::now();
    for (int i = 0; i < n; ++i) {
        const auto t = Clock::now();
        fn(i);
        times[i] = ms(Clock::now() - t);
        if (paced) std::this_thread::sleep_until(start + (i + 1) * 200ms);
    }
    const double elapsed = ms(Clock::now() - start);
    const double used = cpu_ms() - cpu;
    const auto runs = model.encoder_runs() - before;
    require(runs == static_cast<uint64_t>(encoders) * n,
            "unexpected number of device calls (CPU fallback?)");
    std::sort(times.begin(), times.end());
    return {{"n", n},
            {"encoder_runs", runs},
            {"wall_ms", elapsed},
            {"process_cpu_ms", used},
            {"requests_per_second", n * 1000.0 / elapsed},
            {"mean_ms", std::accumulate(times.begin(), times.end(), 0.0) / n},
            {"p50_ms", times[(n - 1) / 2]},
            {"p95_ms", times[(95 * n - 1) / 100]},
            {"cpu_ms_per_call", used / n},
            {"cpu_percent", used * 100 / elapsed / processors}};
}

std::vector<float> rank(const laya::Reranker& model, const std::string& context, const Query& q) {
    auto p = model.score(context, q.words, q.units);
    require(p.size() == q.words.size() &&
                std::abs(std::accumulate(p.begin(), p.end(), 0.0) - 1) < 1e-4,
            "invalid probabilities");
    return p;
}

struct Workload {
    const laya::Reranker& model;
    laya::NextWords next;
    laya::DecoderComposer composer;
    laya::Ngram ngram;

    Workload(const laya::Reranker& m, const std::string& dir, const std::string& path)
        : model(m)
        , next(m, dir + "/next_rows.json")
        , composer(m, dir) {
        if (!path.empty()) require(ngram.open(path), "cannot open ngram file");
    }

    std::string predict(const std::string& context) const {
        auto words =
            next.predict_mixed(context, "zh", 7, 12, ngram.is_open() ? &ngram : nullptr, .75, 7, 10,
                               .001, 1, 4, .05, {laya::MarkStyle::kFullWidth, 1, 7});
        require(!words.empty() && std::isfinite(words[0].ln_p), "no next words");
        return words[0].text;
    }

    std::string compose(const std::string& context) const {
        auto in = composer.sequence(context, syllables);
        auto rows = composer.compose_lm(context, in, {}, laya::kComposeLmWeightSimplified);
        require(!rows.empty() && std::isfinite(rows[0].ln_p), "no composition");
        return rows[0].text;
    }

    Json bench(int n, int paced, bool accelerated) const {
        Json result;
        const int calls = accelerated ? 1 : 0;
        auto hot = [&](int i) { rank(model, contexts.front(), queries[i % queries.size()]); };
        result["rank_cached"] = measure(model, n, calls, hot);
        std::string prefix;
        for (const char* name : {"rank_short", "rank_medium", "rank_long"}) {
            std::vector<std::string> texts = contexts;
            for (auto& t : texts)
                t = prefix + t;
            result[name] = measure(model, n, 2 * calls, [&](int i) {
                rank(model, texts[i % texts.size()], queries[i % queries.size()]);
            });
            prefix += paragraph;
        }
        result["next"] =
            measure(model, n / 4, calls, [&](int i) { predict(contexts[i % contexts.size()]); });
        result["compose"] = measure(model, n / 8, 2 * calls,
                                    [&](int i) { compose(contexts[i % contexts.size()]); });
        if (paced) result["typing_5hz"] = measure(model, paced, calls, hot, true);
        return result;
    }

    void exercise_limits(bool accelerated) const {
        const auto& q = queries.front();
        const auto seq = model.build("我最喜欢", q.words, q.units);
        const auto before = model.encoder_runs();
        require(model.score(seq, Clock::now() - 1ms).empty() && model.encoder_runs() == before,
                "expired query was not skipped");
        // A very fast device may finish this one in time. In either case the next
        // request must work and the cancellation must not disable the device.
        const auto until = Clock::now() + 1ms;
        auto limited = model.score(seq, until);
        require(limited.empty() || limited.size() == q.words.size(),
                "partial result after deadline");
        rank(model, "我最喜欢", q);

        // Exercise the exact profile limits and the first oversized block. The
        // original CPU session must receive every token when there is no match.
        for (int length : {32, 33, 96, 97, 192, 193}) {
            std::vector<int64_t> block(length, model.tokenizer().mask_id());
            block.front() = model.tokenizer().cls_id();
            block.back() = model.tokenizer().sep_id();
            const auto calls = model.encoder_runs();
            auto kv = model.next_context(block);
            require(kv && kv->ids == block && kv->enc_k.size() == 8 * 256 * length,
                    "invalid context cache");
            require(model.encoder_runs() == calls + (accelerated && length <= 192),
                    "wrong shape dispatch");
        }

        // The past has its own limit. Its first oversized key uses the CPU, even
        // though the context itself still fits in the largest device profile.
        const auto sep = std::find(seq.ids.begin(), seq.ids.end(), model.tokenizer().sep_id());
        require(sep != seq.ids.end(), "missing separator");
        for (int past : {144, 145}) {
            auto padded = seq;
            const auto extra = past - (sep - seq.ids.begin() + 1);
            require(extra > 0, "unexpected prompt size");
            padded.ids.insert(padded.ids.begin() + 1, extra, model.tokenizer().unk_id());
            padded.units.insert(padded.units.begin() + 1, extra, 0);
            for (auto& pos : padded.markers)
                pos += extra;
            for (auto& pos : padded.slots)
                pos += extra;
            const auto calls = model.encoder_runs();
            require(model.score(padded).size() == q.words.size(), "failed to score long context");
            require(model.encoder_runs() == calls + (accelerated ? 1 + (past <= 144) : 0),
                    "wrong past dispatch");
        }

        // Concurrent requests share the LRU but must not overwrite each other's device tensors.
        auto worker = std::async(std::launch::async, [&] {
            for (const auto& text : contexts)
                predict(text);
        });
        for (const auto& text : contexts)
            rank(model, text, q);
        worker.get();
        require(model.encoder_active() == accelerated,
                "concurrent use or a deadline disabled the encoder");
    }

    Json check(bool accelerated) const {
        Json result;
        const auto before = model.encoder_runs();
        for (const auto& prefix : {std::string(), paragraph, paragraph + paragraph}) {
            for (const auto& context : contexts) {
                const auto text = prefix + context;
                for (const auto& q : queries)
                    result["rank"].push_back(rank(model, text, q));
                result["next"].push_back(predict(text));
                result["compose"].push_back(compose(text));
            }
        }
        // Short and ambiguous cases, including other input modes.
        const Query rights{{{'f', "quan"}, {'f', "li"}}, {"权利", "权力", "全力", "圈里", "泉里"}};
        for (const auto& text :
             {"公民依法享有选举的", "不能滥用手中的", "我们一定要尽", "她一向重视个人的", "你好",
              "你觉得", "他在北京工作了十年，最后才发现", ""}) {
            result["rank"].push_back(rank(model, text, rights));
            result["rank"].push_back(
                model.score_hant(text, "shijian", {"時間", "事件", "實踐", "世間"}));
        }
        for (const auto& text : {"I'd like to", "We need to", "Could you", "It's time to"})
            result["rank"].push_back(
                model.score(text, "re", {"read", "rest", "reply", "return"}, laya::Task::kEnglish));
        for (const auto& text :
             {"今天", "你明天", "我们一起", "我现在", "下班以后", "工作安排", "你好", "大家早上"}) {
            result["next"].push_back(predict(text));
            auto in =
                composer.sequence(text, {{'f', "hai"}, {'f', "shi"}, {'f', "yao"}, {'f', "qu"}});
            auto rows = composer.compose_lm(text, in, {}, laya::kComposeLmWeightSimplified);
            require(!rows.empty(), "no composition");
            result["compose"].push_back(rows[0].text);
        }
        if (accelerated)
            require(model.encoder_active() && model.encoder_runs() >= before +
                                                                          result["rank"].size() +
                                                                          result["compose"].size(),
                    "verification used CPU fallback");
        exercise_limits(accelerated);
        return result;
    }
};
} // namespace

int wmain(int argc, wchar_t** argv) try {
    namespace fs = std::filesystem;
    laya::RerankerOptions opt;
    opt.model_dir = laya::wide_to_utf8((fs::absolute(argv[0]).parent_path() / L"laya").wstring());
    std::string device = "CPU", ngram;
    int n = 320, paced = 0;
    bool verify = false, fallback = false;
    for (int i = 1; i < argc; ++i) {
        const auto arg = laya::wide_to_utf8(argv[i]);
        auto value = [&] {
            require(++i < argc, "missing value for " + arg);
            return laya::wide_to_utf8(argv[i]);
        };
        if (arg == "--help") {
            std::cout << "zhiyi-npu-bench [--device CPU|CPU-original|NPU|GPU.0|GPU.1] "
                         "[--model-dir DIR] [--ngram FILE] [--iterations N] [--paced N] "
                         "[--check] [--expect-fallback]\n";
            return 0;
        }
        if (arg == "--device")
            device = value();
        else if (arg == "--model-dir")
            opt.model_dir = value();
        else if (arg == "--ngram")
            ngram = value();
        else if (arg == "--iterations")
            n = std::stoi(value());
        else if (arg == "--paced")
            paced = std::stoi(value());
        else if (arg == "--check")
            verify = true;
        else if (arg == "--expect-fallback")
            fallback = true;
        else
            throw std::runtime_error("unknown option " + arg);
    }
    require(n >= 8 && n <= 100000 && paced >= 0 && paced <= 100000, "invalid iteration count");
    if (device == "CPU-original")
        opt.stop_spinning = false;
    else if (device != "CPU")
        opt.encoder_device = device;
    const bool accelerated = !opt.encoder_device.empty() && !fallback;
    require(!fallback || !opt.encoder_device.empty(), "specify a device for a fallback check");
    const auto start = Clock::now();
    laya::Reranker model(opt);
    const double load_ms = ms(Clock::now() - start);
    std::cerr << model.load_note() << std::endl;
    require(model.encoder_active() == accelerated, "wrong device");
    Workload workload(model, opt.model_dir, ngram);
    Json report{{"device", device},         {"model", model.graph_name()},
                {"load_ms", load_ms},       {"note", model.load_note()},
                {"processors", processors}, {"threads", opt.intra_threads},
                {"ngram", !ngram.empty()}};
    if (verify || fallback) {
        report["check"] = workload.check(accelerated);
    } else {
        const auto first = Clock::now();
        rank(model, contexts.front(), queries.front());
        report["first_query_ms"] = ms(Clock::now() - first);
        report["timings"] = workload.bench(n, paced, accelerated);
    }
    require(model.encoder_active() == accelerated, "encoder failed during inference");
    std::cout << report.dump() << std::endl;
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << std::endl;
    return 1;
}
