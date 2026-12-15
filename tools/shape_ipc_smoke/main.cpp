// 真实后台进程的集成验收：通过知意公开的 IPC 客户端发送 Windows 虚拟键码，
// 检查服务端返回的上屏文本、预编辑、候选和落盘结果。不是窗口级 TSF 端到端测试。
// 用法：cxxime-shape-ipc-smoke.exe            首次验收并产生一次形码学习
//       cxxime-shape-ipc-smoke.exe verify     重启后台后核对学到的首选
#include <windows.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include <cxxime/ipc_client.h>

namespace fs = std::filesystem;
int failures = 0;
int checks = 0;

void check(bool ok, const std::string& what) {
    ++checks;
    if (!ok) ++failures;
    std::cout << (ok ? "[通过] " : "[失败] ") << what << "\n";
}

struct Reply {
    bool transport = false;
    bool ok = false;
    std::string commit;
    std::string preedit;
    bool composing = false;
    std::vector<std::string> candidates;
    int mode = -1;
};

Reply key(cxxime::IpcClient& client, uint32_t session, char ch) {
    cxxime::IPCResponse r;
    const uint32_t code = ch == ' ' ? VK_SPACE : static_cast<uint32_t>(std::toupper(static_cast<unsigned char>(ch)));
    Reply out;
    out.transport = client.process_key(session, code, 0, r);
    out.ok = out.transport && r.status == cxxime::IPCStatus::OK;
    out.commit = r.commit_text;
    out.preedit = r.preedit;
    out.composing = r.composing != 0;
    out.mode = static_cast<int>(r.ime_status.input_mode);
    for (uint32_t i = 0; i < r.candidate_count; ++i) out.candidates.emplace_back(r.candidates[i]);
    return out;
}

Reply type(cxxime::IpcClient& client, uint32_t session, const std::string& keys) {
    Reply last;
    for (char ch : keys) {
        last = key(client, session, ch);
        if (!last.transport) { std::cout << "IPC 传输失败，按键=" << ch << "\n"; return last; }
        if (!last.commit.empty()) std::cout << "  [按键 " << ch << " 提交 " << last.commit << "，下一组输入=" << last.preedit << "]\n";
    }
    return last;
}

std::string join(const std::vector<std::string>& items) {
    std::string out;
    for (std::size_t i = 0; i < items.size(); ++i) { if (i) out += " / "; out += items[i]; }
    return out;
}

void show(const std::string& label, const Reply& r) {
    std::cout << label << " 传输=" << r.transport << " 状态=" << r.ok << " 上屏=[" << r.commit
              << "] 预编辑=[" << r.preedit << "] 模式=" << r.mode << " 候选=" << join(r.candidates) << "\n";
}

bool starts_with(const std::vector<std::string>& values, const std::vector<std::string>& prefix) {
    if (values.size() < prefix.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i) if (values[i] != prefix[i]) return false;
    return true;
}

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    std::cout << std::unitbuf;
    const bool verify_only = argc > 1 && std::string(argv[1]) == "verify";
    cxxime::IpcClient client;
    check(client.connect(), "IPC 客户端连接到正在运行的真实知意后台");
    if (!client.is_connected()) return 2;
    check(client.ping(), "真实后台响应 ping");
    uint32_t session = 0;
    check(client.start_session(session), "向真实后台建立输入会话");
    Reply r;
    if (verify_only) {
        r = type(client, session, "ui"); show("重启真后台后打 ui", r);
        check(r.ok && r.mode == 3 && r.composing && r.preedit == "ui", "新会话默认就是形码模式，预编辑为 ui");
        check(starts_with(r.candidates, {"室", "事"}), "重启后候选首选仍为学过的“室”");
        r = key(client, session, ' '); show("重启后按空格", r);
        check(r.commit == "室", "重启后空格上屏已学首选“室”");
        client.end_session(session); client.disconnect();
        std::cout << "后台集成复核：" << checks << " 项，失败 " << failures << " 项\n";
        return failures == 0 ? 0 : 1;
    }
    r = key(client, session, 'w'); show("真后台按 w", r);
    check(r.ok && r.mode == 3 && r.composing && r.preedit == "w", "真实后台启动后即为形码模式，按 w 的预编辑为 w");
    check(starts_with(r.candidates, {"我", "位"}), "真实后台一码 w 候选是我、位");
    r = key(client, session, ' '); show("真后台按空格", r); check(r.commit == "我", "真实后台空格上屏“我”");
    r = type(client, session, "f"); show("真后台按 f", r); check(starts_with(r.candidates, {"发", "非"}), "真实后台一码 f 候选为发、非");
    r = key(client, session, '2'); show("真后台按数字 2", r); check(r.commit == "非", "真实后台数字选第二候选“非”");
    r = type(client, session, "wf"); show("真后台打 wf", r); check(r.composing && starts_with(r.candidates, {"问", "文"}), "真实后台两码 wf 候选为问、文");
    r = key(client, session, ' '); show("真后台 wf 后按空格", r); check(r.commit == "问", "真实后台两码按空格上屏“问”");
    r = type(client, session, "wsm"); show("真后台打 wsm", r); check(r.composing && starts_with(r.candidates, {"为什么"}), "真实后台三码 wsm 候选为为什么");
    r = key(client, session, ' '); show("真后台 wsm 后按空格", r); check(r.commit == "为什么", "真实后台三码按空格上屏“为什么”");
    for (char ch : std::string("xhyx")) { r = key(client, session, ch); show(std::string("真后台 xhyx 按 " ) + ch, r); }
    check(r.ok && r.commit == "小鹤音形" && !r.composing, "真实后台四码唯一自动上屏“小鹤音形”");
    r = type(client, session, "yiyy"); show("真后台打 yiyy", r);
    check(r.composing && starts_with(r.candidates, {"又臭又硬", "越扯越远", "议"}), "真实后台四码重码停住且候选顺序正确");
    r = key(client, session, 'w'); show("真后台四码重码后按第五码 w", r);
    check(r.commit == "又臭又硬" && r.composing && r.preedit == "w" && starts_with(r.candidates, {"我", "位"}), "真实后台第五码先提交首选“又臭又硬”，并开始新一组 w 候选我、位");
    r = key(client, session, ' '); show("真后台新一组按空格", r); check(r.commit == "我", "新一组空格上屏“我”");
    r = type(client, session, "yiyy"); show("真后台再打 yiyy", r);
    r = key(client, session, '3'); show("真后台 yiyy 按数字 3", r); check(r.commit == "议", "真实后台四码重码数字选第三候选“议”");
    r = type(client, session, "ui"); show("真后台学习前打 ui", r);
    const std::vector<std::string> before = r.candidates;
    check(r.composing && starts_with(r.candidates, {"事", "室"}), "真实后台学习前候选为事、室");
    r = key(client, session, '2'); show("真后台选第二候选", r); check(r.commit == "室", "真实后台选择“室”上屏");
    r = type(client, session, "ui"); show("真后台学习后再打 ui", r);
    check(r.composing && starts_with(r.candidates, {"室", "事"}), "真实后台学习一次后“室”前移到首选");
    std::vector<std::string> a = before, b = r.candidates; std::sort(a.begin(), a.end()); std::sort(b.begin(), b.end());
    check(a == b, "真实后台学习只重排已有候选，没有新增或丢失候选");
    client.end_session(session); client.disconnect();
    std::this_thread::sleep_for(std::chrono::milliseconds(2400));
    const fs::path profile = fs::u8path(std::getenv("USERPROFILE")) / "zhiyi";
    std::error_code ec;
    const fs::path shape_learning = profile / "learning_shape.tsv";
    const fs::path wubi_learning = profile / "learning_wubi.tsv";
    std::cout << "用户目录=" << profile.u8string() << "\n";
    check(fs::exists(shape_learning, ec) && fs::file_size(shape_learning, ec) > 0, "真实后台自动保存了 learning_shape.tsv");
    if (fs::exists(shape_learning, ec)) { std::cout << "--- learning_shape.tsv ---\n" << std::endl; std::system(("type \"" + shape_learning.u8string() + "\"").c_str()); std::cout << std::endl; }
    check(!fs::exists(wubi_learning, ec), "真实后台做形码学习时未生成 learning_wubi.tsv");
    std::cout << "后台集成验收：" << checks << " 项，失败 " << failures << " 项\n";
    return failures == 0 ? 0 : 1;
}
