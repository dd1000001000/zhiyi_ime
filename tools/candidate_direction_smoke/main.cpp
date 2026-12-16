// Copyright (c) 2026 CxxIME Contributors. Apache License 2.0.
// 候选框方向回归：竖直列表翻到光标上方时，编号仍 1、2、3……，但 1 必须挨着光标。
// 只创建隐藏窗口，不抢焦点、不模拟键盘、不在屏幕显示任何内容。

#include <windows.h>

#include <cxxime/candidate.h>
#include <cxxime/candidate_window.h>
#include <cxxime/config.h>

#include <iostream>
#include <string>
#include <vector>

namespace {

int failures = 0;

void check(bool ok, const std::string& what) {
    std::cout << (ok ? "通过：" : "失败：") << what << '\n';
    if (!ok) ++failures;
}

std::string order_text(const std::vector<cxxime::CandidateRect>& rects) {
    std::string text;
    for (const auto& rect : rects) {
        if (!text.empty()) text += " ";
        text += std::to_string(rect.index + 1);
    }
    return text;
}

bool is_top_to_bottom(const std::vector<cxxime::CandidateRect>& rects) {
    for (std::size_t i = 1; i < rects.size(); ++i) {
        if (rects[i - 1].highlight_rect.top >= rects[i].highlight_rect.top) return false;
    }
    return true;
}

cxxime::CandidateWindow* make_window(HWND owner, const cxxime::Config& config) {
    auto* window = new cxxime::CandidateWindow();
    if (!window->create(owner, config)) {
        delete window;
        return nullptr;
    }
    return window;
}

cxxime::CandidatePage next_word_page() {
    cxxime::CandidatePage page;
    page.highlighted = 0;
    for (const char* word : {"，", "就是", "是", "啊", "了", "我", "已经"}) {
        cxxime::Candidate candidate;
        candidate.text = word;
        page.candidates.push_back(std::move(candidate));
    }
    return page;
}

RECT place(cxxime::CandidateWindow& window, const cxxime::CandidatePage& page,
            const RECT& caret) {
    // 和 TSF 本地窗口一样：先给光标、再交新内容、最后让实际窗口跟过去。
    window.move_to_caret(caret);
    window.update(page);
    window.move_to_caret(caret);
    RECT actual = {};
    window.get_window_rect(&actual);
    return actual;
}

} // namespace

int main() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HWND owner = CreateWindowExW(0, L"STATIC", L"候选框方向回归宿主", WS_OVERLAPPEDWINDOW,
                                 0, 0, 120, 80, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!owner) {
        std::cerr << "无法创建隐藏宿主窗口\n";
        return 2;
    }
    MONITORINFO monitor = {sizeof(monitor)};
    if (!GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &monitor)) {
        DestroyWindow(owner);
        return 2;
    }
    const RECT work = monitor.rcWork;
    const LONG middle = work.top + (work.bottom - work.top) * 2 / 5;
    const RECT below_fits_caret = {work.left + 240, middle, work.left + 242, middle + 26};
    const RECT only_above_fits_caret = {work.left + 240, work.bottom - 28, work.left + 242,
                                        work.bottom - 2};
    const RECT only_below_fits_caret = {work.left + 240, work.top + 2, work.left + 242,
                                        work.top + 28};

    cxxime::Config config;
    config.layout = "vertical";
    config.render_backend = "gdi";
    cxxime::CandidatePage page = next_word_page();
    check(page.candidates.size() == 7, "测试页有七个下一词候选，和实拍一致，首项是标点候选");

    cxxime::CandidateWindow* window = make_window(owner, config);
    check(window != nullptr, "隐藏候选窗口创建成功");
    if (window) {
        window->set_layout("vertical");
        window->set_page_info(1, 1);
        RECT actual = place(*window, page, below_fits_caret);
        auto rects = window->candidate_rects_for_test();
        check(actual.top >= below_fits_caret.bottom,
              "下方展示时窗口在光标下方");
        check(order_text(rects) == "1 2 3 4 5 6 7" && is_top_to_bottom(rects),
              "下方展示：从上到下是 1、2、3、4、5、6、7（实际：" + order_text(rects) + "）");
        check(!rects.empty() && rects.front().index == 0,
              "下方展示：1 号在最靠近光标的顶部");

        actual = place(*window, page, only_above_fits_caret);
        rects = window->candidate_rects_for_test();
        check(actual.bottom <= only_above_fits_caret.top,
              "下方放不下时窗口翻到光标上方");
        check(order_text(rects) == "7 6 5 4 3 2 1" && is_top_to_bottom(rects),
              "上方展示：视觉顺序反转为 7、6、5、4、3、2、1（实际：" + order_text(rects) + "）");
        check(!rects.empty() && rects.back().index == 0,
              "上方展示：逻辑选词序号仍是 1，只是排在最靠近光标的底部");
        bool labels_match = true;
        for (const auto& rect : rects) {
            if (rect.index < 0 || rect.index >= static_cast<int>(page.candidates.size()) ||
                rect.text != page.candidates[rect.index].text ||
                rect.label != cxxime::candidate_label(rect.index, false)) {
                labels_match = false;
            }
        }
        check(labels_match, "上方展示：每行的标签和文字仍跟着自己的逻辑序号，只换行位置");
        check(!rects.empty() && rects.front().index == static_cast<int>(rects.size()) - 1,
              "上方展示：最高一格是最后一号，不再是最靠近光标的 1 号");

        actual = place(*window, page, only_below_fits_caret);
        rects = window->candidate_rects_for_test();
        check(actual.top >= only_below_fits_caret.bottom,
              "光标上方放不下、下方放得下时回到下方");
        check(order_text(rects) == "1 2 3 4 5 6 7" && !rects.empty() && rects.front().index == 0,
              "从上方切回下方：顺序恢复 1、2、3、4、5、6、7（实际：" + order_text(rects) + "）");
        delete window;
    }

    cxxime::Config horizontal = config;
    horizontal.layout = "horizontal";
    window = make_window(owner, horizontal);
    if (window) {
        window->set_layout("horizontal");
        window->set_page_info(1, 1);
        RECT actual = place(*window, page, only_above_fits_caret);
        auto rects = window->candidate_rects_for_test();
        check(actual.bottom <= only_above_fits_caret.top,
              "横排候选框在底部同样翻到光标上方");
        check(order_text(rects) == "1 2 3 4 5 6 7",
              "横排保持从左到右 1 至 7，不误反转（实际：" + order_text(rects) + "）");
        delete window;
    }

    window = make_window(owner, config);
    if (window) {
        window->set_layout("vertical");
        window->set_page_info(1, 2);
        RECT actual = place(*window, page, only_above_fits_caret);
        auto rects = window->candidate_rects_for_test();
        const RECT previous = window->page_button_rect_for_test(cxxime::CandidatePageDirection::Previous);
        const RECT next = window->page_button_rect_for_test(cxxime::CandidatePageDirection::Next);
        check(order_text(rects) == "7 6 5 4 3 2 1", "多页竖直列表翻到上方后同样倒序");
        check(actual.bottom <= only_above_fits_caret.top,
              "多页竖直列表仍贴着光标上方");
        check(previous.right <= actual.right - actual.left && previous.right > 0 &&
                  next.right <= actual.right - actual.left && next.bottom <= actual.bottom - actual.top,
              "多页按钮落在窗口范围内，不撑破右边界或下边界");
        delete window;
    }

    DestroyWindow(owner);
    if (failures != 0) {
        std::cerr << "候选框方向回归失败项数：" << failures << '\n';
        return 1;
    }
    std::cout << "候选框方向回归全部通过\n";
    return 0;
}
