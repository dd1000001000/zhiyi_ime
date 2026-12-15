// 知意通用形码最小版验收程序：用真实的 Engine、Dict 与生成的运行时词典按键，不模拟候选结果。
// 用法：cxxime-shape-smoke.exe <data目录> <独立测试数据目录>
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <cxxime/config.h>
#include <cxxime/dict.h>
#include <cxxime/engine.h>
#include <cxxime/engine_runtime.h>
#include <cxxime/ipc_protocol.h>
#include <cxxime/pinyin_resource.h>
#include <cxxime/pinyin_scheme.h>

namespace fs = std::filesystem;
using namespace cxxime;

int failures = 0;
int checks = 0;

void check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) ++failures;
    std::cout << (ok ? "[通过] " : "[失败] ") << what << "\n";
}

const char* result_name(ProcessResult r) {
    switch (r) {
    case ProcessResult::ACCEPTED: return "ACCEPTED";
    case ProcessResult::REJECTED: return "REJECTED";
    case ProcessResult::COMMITTED: return "COMMITTED";
    case ProcessResult::CANDIDATE_SELECTED: return "CANDIDATE_SELECTED";
    default: return "OTHER";
    }
}

struct KeyResult {
    ProcessResult result;
    std::string commit;
    bool composing = false;
    std::string input;
    std::vector<std::string> candidates;
};

KeyResult press(Engine& engine, char ch) {
    KeyEvent event;
    if (ch == ' ') event.keycode = VK_SPACE;
    else if (ch == '\n') event.keycode = VK_RETURN;
    else event.keycode = static_cast<uint32_t>(std::toupper(static_cast<unsigned char>(ch)));
    KeyResult out;
    out.result = engine.process_key(event);
    out.commit = engine.take_commit_text_with_source().first;
    const Context& ctx = engine.context();
    out.composing = ctx.is_composing();
    out.input = ctx.active_input();
    const int count = ctx.candidate_count();
    for (int i = 0; i < count; ++i) {
        const Candidate* c = ctx.candidate(i);
        out.candidates.push_back(c ? c->text : std::string("<null>"));
    }
    return out;
}

KeyResult type(Engine& engine, const std::string& keys) {
    KeyResult last{};
    for (char ch : keys) {
        last = press(engine, ch);
        if (!last.commit.empty()) std::cout << "  [连打时按键 " << ch << " 提交了 " << last.commit << "，下一组输入=" << last.input << "]\n";
    }
    return last;
}

std::string join(const std::vector<std::string>& v) {
    std::string out;
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (i) out += " / ";
        out += v[i];
    }
    return out;
}

void show(const std::string& label, const KeyResult& r) {
    std::cout << label << " 结果=" << result_name(r.result) << " 上屏=[" << r.commit
              << "] 正在输入=[" << r.input << "] 候选=" << join(r.candidates) << "\n";
}

std::shared_ptr<const EngineRuntimeState> make_runtime(const fs::path& data, const fs::path& run,
                                                        int mode, const std::string& tag) {
    const fs::path p = run / tag;
    fs::create_directories(p);
    Config config;
    config.input_mode = mode;
    config.page_size = 20;
    config.candidate_learning = true;
    config.wubi_auto_commit = true;
    config.wubi_commit_first_on_fifth_key = true;
    config.wubi_restart_on_fifth_after_miss = true;
    const auto& scheme = resolve_pinyin_scheme(config.pinyin_scheme);
    config.pinyin_scheme = scheme.id;

    auto pinyin = std::make_shared<Dict>(UserDictKind::PINYIN);
    if (!pinyin->open_bundle((data / "pinyin.dict.bin").string(), (p / "user_pinyin.tsv").string(),
                             (data / "pinyin.dict.idx").string(),
                             (data / "pinyin.topn.bin").string())) return nullptr;
    auto pinyin_resources = PinyinResourceSet::create(
        scheme.id, scheme.kind, (data / "pinyin.spellings.bin").string(),
        PinyinSpellingRequirement::kRequired);
    if (!pinyin_resources) return nullptr;

    auto wubi = std::make_shared<Dict>(UserDictKind::WUBI);
    if (!wubi->open_wubi_bundle((data / "wubi86.dict.bin").string(), (p / "user_wubi.tsv").string(),
                                (data / "wubi86.dict.idx").string())) return nullptr;
    if (!wubi->load_candidate_preferences((p / "learning_wubi.tsv").string())) return nullptr;
    if (!wubi->load_manual_candidate_order((p / "candidate_order_wubi.tsv").string())) return nullptr;
    if (!wubi->load_disabled_system_entries((p / "disabled_wubi.tsv").string())) return nullptr;

    auto shape = std::make_shared<Dict>(UserDictKind::WUBI);
    if (!shape->open_wubi_bundle((data / "xiaohe_shape.dict.bin").string(), (p / "user_shape.tsv").string(),
                                 (data / "xiaohe_shape.dict.idx").string())) return nullptr;
    if (!shape->load_candidate_preferences((p / "learning_shape.tsv").string())) return nullptr;
    if (!shape->load_manual_candidate_order((p / "candidate_order_shape.tsv").string())) return nullptr;
    if (!shape->load_disabled_system_entries((p / "disabled_shape.tsv").string())) return nullptr;

    return EngineRuntimeState::create(config, pinyin, wubi, pinyin_resources, nullptr, nullptr, shape);
}

bool starts_with(const std::vector<std::string>& v, const std::vector<std::string>& prefix) {
    if (v.size() < prefix.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i) if (v[i] != prefix[i]) return false;
    return true;
}

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    std::cout << std::unitbuf;
    std::cerr << std::unitbuf;
    if (argc != 3) {
        std::cerr << "需要 data目录 和 独立测试数据目录 两个参数\n";
        return 2;
    }
    const fs::path data = fs::absolute(argv[1]);
    const fs::path run = fs::absolute(argv[2]);
    fs::create_directories(run);
    const fs::path learn_dir = run / "learning_isolation";
    std::vector<std::string> before_order;

    {
        auto rt = make_runtime(data, run, 3, "short_codes");
        Engine engine; engine.initialize(rt); engine.switch_mode(InputMode::SHAPE);
        KeyResult r = type(engine, "w"); show("w 候选", r);
        check(r.composing && r.candidates.size() >= 2 && r.candidates[0] == "我" && r.candidates[1] == "位", "一码 w 不自动上屏，候选是我、位");
        r = press(engine, ' '); show("w 按空格", r);
        check(r.commit == "我" && !r.composing, "一码 w 按空格选首选“我”上屏");
        r = type(engine, "f"); show("f 候选", r);
        check(r.composing && starts_with(r.candidates, {"发", "非"}), "一码 f 顺序为发、非（按本机新版调整）");
        r = press(engine, '2'); show("f 按 2", r);
        check(r.commit == "非", "数字键可选非首选候选“非”");
        r = type(engine, "wf"); show("wf 候选", r);
        check(r.composing && starts_with(r.candidates, {"问", "文"}), "两码 wf 候选以问、文开头");
        r = press(engine, ' '); show("wf 按空格", r);
        check(r.commit == "问" && !r.composing, "两码 wf 按空格提交首选“问”，下一组输入干净");
        for (char ch : std::string("wsm")) { r = press(engine, ch); show(std::string("wsm 连打按 ") + ch, r); }
        check(r.composing && !r.candidates.empty() && r.candidates[0] == "为什么", "三码 wsm 候选首选为为什么");
        r = press(engine, ' '); check(r.commit == "为什么", "空格提交三码首选词");
    }
    {
        auto rt = make_runtime(data, run, 3, "unique_four");
        Engine engine; engine.initialize(rt); engine.switch_mode(InputMode::SHAPE);
        KeyResult r;
        for (char ch : std::string("xhyx")) { r = press(engine, ch); show(std::string("xhyx 按 ") + ch, r); }
        check(r.commit == "小鹤音形" && !r.composing, "四码唯一候选自动上屏“小鹤音形”");
    }
    {
        auto rt = make_runtime(data, run, 3, "repeated_four");
        Engine engine; engine.initialize(rt); engine.switch_mode(InputMode::SHAPE);
        KeyResult r = type(engine, "yiyy"); show("yiyy 候选", r);
        check(r.composing && starts_with(r.candidates, {"又臭又硬", "越扯越远", "议"}), "四码重码停住，候选以又臭又硬、越扯越远、议开头");
        r = press(engine, '3'); show("yiyy 按 3", r);
        check(r.commit == "议", "四码重码可按数字选第三候选“议”");
    }
    {
        auto rt = make_runtime(data, run, 3, "repeated_four");
        Engine engine; engine.initialize(rt); engine.switch_mode(InputMode::SHAPE);
        KeyResult r = type(engine, "yiyy"); show("整组四码后", r);
        r = type(engine, "w"); show("再按普通字母 w", r);
        check(r.commit == "又臭又硬", "四码重码后按第五个普通字母，先提交首选“又臭又硬”");
        check(r.composing && r.input == "w" && starts_with(r.candidates, {"我", "位"}), "第五码同时开始下一组形码 w，候选是我、位");
        r = press(engine, ' '); show("新一组按空格", r); check(r.commit == "我", "新一组可继续选首选上屏");
    }
    {
        auto rt = make_runtime(data, run, 3, "repeated_four");
        Engine engine; engine.initialize(rt); engine.switch_mode(InputMode::SHAPE);
        KeyResult r = type(engine, "yiyy");
        r = press(engine, ' '); show("四码重码按空格", r);
        check(r.commit == "又臭又硬" && !r.composing, "四码重码按空格只提交首选，不开始新一组");
    }
    {
        auto rt = make_runtime(data, run, 3, "learning_isolation");
        Engine engine; engine.initialize(rt); engine.switch_mode(InputMode::SHAPE);
        KeyResult r = type(engine, "ui"); show("ui 初始候选", r);
        before_order = r.candidates;
        check(r.composing && starts_with(r.candidates, {"事", "室"}), "学习前两码 ui 候选以事、室开头");
        r = press(engine, '2'); show("选室", r);
        check(r.commit == "室", "选择第二候选“室”并上屏");
        r = type(engine, "ui"); show("同一引擎再打 ui", r);
        check(r.composing && !r.candidates.empty() && r.candidates[0] == "室", "学习一次后已有候选“室”前移到首选");
        check(r.candidates.size() == before_order.size(), "学习只改顺序，不新增候选");
        std::vector<std::string> sorted_before = before_order, sorted_after = r.candidates;
        std::sort(sorted_before.begin(), sorted_before.end()); std::sort(sorted_after.begin(), sorted_after.end());
        check(sorted_before == sorted_after, "学习前后候选集合完全相同");
        const bool saved = rt->shape_dict_ptr()->save_candidate_preferences();
        check(saved, "形码候选偏好成功保存到独立学习文件");
        std::error_code file_ec;
        const fs::path shape_learning = learn_dir / "learning_shape.tsv";
        const fs::path wubi_learning = learn_dir / "learning_wubi.tsv";
        check(fs::exists(shape_learning, file_ec) && fs::file_size(shape_learning, file_ec) > 0, "learning_shape.tsv 已生成且非空");
        check(!fs::exists(wubi_learning, file_ec), "形码学习没有写入 learning_wubi.tsv");
    }
    {
        auto rt = make_runtime(data, run, 3, "learning_isolation");
        Engine engine; engine.initialize(rt); engine.switch_mode(InputMode::SHAPE);
        KeyResult r = type(engine, "ui"); show("重开后打 ui", r);
        check(r.composing && !r.candidates.empty() && r.candidates[0] == "室", "重新加载后学习结果仍在，“室”仍是首选");
        check(r.candidates.size() == before_order.size(), "重启后候选数量不变，仍没有造新候选");
        std::vector<std::string> sorted_before = before_order, sorted_after = r.candidates;
        std::sort(sorted_before.begin(), sorted_before.end()); std::sort(sorted_after.begin(), sorted_after.end());
        check(sorted_before == sorted_after, "重启后候选集合仍与学习前完全相同");
        r = press(engine, ' '); check(r.commit == "室", "重开后空格可直接上屏已学习的首选“室”");
    }
    {
        auto rt = make_runtime(data, run, 1, "learning_isolation");
        check(rt != nullptr && rt->wubi_dict() != nullptr, "同一数据目录仍能创建原五笔运行时");
        Engine engine; check(engine.initialize(rt), "引擎按原五笔配置初始化"); engine.switch_mode(InputMode::WUBI);
        KeyResult r = type(engine, "w"); show("原五笔按 w", r);
        check(r.composing && !r.candidates.empty() && r.candidates[0] != "我", "原五笔仍查自己的词库，不串入小鹤单码候选");
        r = press(engine, ' '); show("原五笔一码按空格", r); check(!r.commit.empty(), "原五笔一码空格仍能提交候选");
        r = type(engine, "wqiy"); show("原五笔打 wqiy", r);
        check(r.composing && starts_with(r.candidates, {"你", "仰泳"}), "原五笔重码四码仍停住，候选为你、仰泳");
        r = press(engine, ' '); show("原五笔 wqiy 按空格", r); check(r.commit == "你", "原五笔空格仍可选首重码四码候选“你”");
        r = type(engine, "aaan"); show("原五笔打唯一四码 aaan", r);
        check(r.commit == "工艺" && !r.composing, "原五笔四码唯一仍自动上屏“工艺”");
        r = type(engine, "t"); show("原五笔再按 t", r);
        check(r.composing && !r.candidates.empty(), "原五笔一码仍停住显示候选，没被形码策略改坏");
        r = press(engine, ' '); check(!r.commit.empty(), "原五笔空格仍能提交候选");
    }

    {
        // 反向隔离：原五笔自己的学习仍写入 learning_wubi.tsv，不碰形码学习。
        auto rt = make_runtime(data, run, 1, "wubi_learning");
        Engine engine; check(rt && engine.initialize(rt), "原五笔回归：创建独立运行时并初始化"); engine.switch_mode(InputMode::WUBI);
        KeyResult r = type(engine, "wqiy"); show("原五笔学习前 wqiy", r);
        r = press(engine, '2'); show("原五笔选第二候选", r);
        check(r.commit == "仰泳", "原五笔可照常选择第二候选“仰泳”");
        r = type(engine, "wqiy"); show("原五笔学习后再打 wqiy", r);
        const bool saved = rt->wubi_dict_ptr()->save_candidate_preferences();
        check(saved, "原五笔候选偏好保存调用成功");
        std::error_code file_ec;
        const fs::path wl = run / "wubi_learning" / "learning_wubi.tsv";
        const fs::path sl = run / "wubi_learning" / "learning_shape.tsv";
        check(fs::exists(wl, file_ec) && fs::file_size(wl, file_ec) > 0, "原五笔学习仍写入 learning_wubi.tsv");
        check(!fs::exists(sl, file_ec), "原五笔学习不会写入 learning_shape.tsv");
    }

    std::cout << "验收检查：" << checks << " 项，失败 " << failures << " 项\n";
    return failures == 0 ? 0 : 1;
}
