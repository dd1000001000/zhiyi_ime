// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.

#include "preview.h"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <memory>
#include <set>

#include <json.hpp>

#include <cxxime/candidate_presentation.h>
#include <cxxime/config.h>
#include <cxxime/data_path.h>
#include <cxxime/skin_draw.h>
#include <cxxime/skin_render.h>

namespace cxxime {
namespace skin_tool {
namespace {

using json = nlohmann::ordered_json;

constexpr char kGenerator[] = "zhiyi-skin";

struct State {
    std::string name;
    bool dark = false;
    SkinPreviewState preview;
};

CandidatePage page_of(const std::vector<const char*>& texts, int highlighted = 0) {
    CandidatePage page;
    for (const char* text : texts) {
        Candidate candidate;
        candidate.text = text;
        page.candidates.push_back(candidate);
    }
    page.highlighted = page.candidates.empty() ? -1 : highlighted;
    return page;
}

// `dark`: the skin is for a dark box (base moon_dark): the stand-in document is dark too.
std::vector<State> preview_states(bool dark) {
    SkinPreviewState basic;
    basic.page = page_of({"知意", "之一", "只一", "指意", "知"});
    basic.preedit = "zhi'yi";
    basic.syllable_boundaries = true;
    basic.page_current = 1;
    basic.page_total = 3;

    std::vector<State> states;
    const auto add = [&states, dark](const char* name, const SkinPreviewState& preview) {
        states.push_back({name, dark, preview});
    };
    add("horizontal", basic);

    SkinPreviewState hover = basic;
    hover.hovered = 2;
    add("hover", hover);

    SkinPreviewState long_preedit = basic;
    long_preedit.preedit = "zhi'yi'shu'ru'fa'gen'ju'guang'biao'qian'de'wen'zi'tui'jian";
    long_preedit.page = page_of({"知意输入法根据光标前的文字推荐", "知意输入法", "知意", "之一"});
    add("long-preedit", long_preedit);

    SkinPreviewState second_page = basic;
    second_page.page = page_of({"直译", "质疑", "志异", "旨意", "止"}, 1);
    second_page.page_current = 2;
    add("page-2", second_page);

    SkinPreviewState recommended = basic;
    recommended.page = page_of({"权利", "权力", "全力", "权", "全"}, 1);
    recommended.page.candidates[0].recommended = true;
    recommended.preedit = "quan'li";
    add("recommended", recommended);

    SkinPreviewState vertical = basic;
    vertical.layout = "vertical";
    vertical.page.candidates[0].comment = "zhī yì";
    vertical.page.candidates[1].comment = "one of";
    add("vertical", vertical);

    // The pinyin shown in the program: the window is the candidates alone.
    SkinPreviewState no_preedit = basic;
    no_preedit.preedit.clear();
    add("no-preedit", no_preedit);

    SkinPreviewState vertical_no_preedit = vertical;
    vertical_no_preedit.preedit.clear();
    add("vertical-no-preedit", vertical_no_preedit);

    // Learning mode, the pinyin in the program.
    SkinPreviewState translations = no_preedit;
    translations.page.candidates[0].gloss = std::string("n.") + kGlossLabelSeparator + "meaning";
    translations.page.candidates[1].gloss = std::string("pron.") + kGlossLabelSeparator + "one of";
    add("translations", translations);

    SkinPreviewState preedit_only = basic;
    preedit_only.page = CandidatePage{};
    preedit_only.preedit = "zhiyv";
    preedit_only.syllable_boundaries = false;
    preedit_only.page_total = 1;
    add("preedit-only", preedit_only);

    SkinPreviewState above = basic;
    above.above_caret = true;
    add("above-caret", above);
    return states;
}

// ---- pictures ----

void fill(SkinBitmap* canvas, const RECT& rect, const SkinColor& color) {
    if (rect.right <= rect.left || rect.bottom <= rect.top) return;
    composite_skin_bitmap(canvas,
                          make_skin_bitmap(rect.right - rect.left, rect.bottom - rect.top, color),
                          rect.left, rect.top);
}

// One line of text on an opaque part of the canvas (GDI), centered in the height of `rect`.
void draw_text(SkinBitmap* canvas, const RECT& rect, const wchar_t* text, const SkinColor& color,
               int size, bool right_aligned = false) {
    const RECT all = {0, 0, canvas->width, canvas->height};
    RECT area = {};
    if (!IntersectRect(&area, &rect, &all)) return;
    const int width = area.right - area.left, height = area.bottom - area.top;
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (dc && bitmap && bits) {
        const std::size_t row = static_cast<std::size_t>(width) * 4;
        auto* pixels = static_cast<std::uint8_t*>(bits);
        for (int y = 0; y < height; ++y) {
            std::memcpy(pixels + row * y, canvas->pixel(area.left, area.top + y), row);
        }
        HGDIOBJ old_bitmap = SelectObject(dc, bitmap);
        HFONT font = CreateFontW(-size, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, 0,
                                 L"Microsoft YaHei UI");
        HGDIOBJ old_font = SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(color.r, color.g, color.b));
        RECT local = {rect.left - area.left, rect.top - area.top, rect.right - area.left,
                      rect.bottom - area.top};
        DrawTextW(dc, text, -1, &local,
                  DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | (right_aligned ? DT_RIGHT : DT_LEFT));
        GdiFlush();
        for (int y = 0; y < height; ++y) {
            std::memcpy(canvas->pixel(area.left, area.top + y), pixels + row * y, row);
            for (int x = 0; x < width; ++x) canvas->pixel(area.left + x, area.top + y)[3] = 255;
        }
        SelectObject(dc, old_font);
        SelectObject(dc, old_bitmap);
        DeleteObject(font);
    }
    if (bitmap) DeleteObject(bitmap);
    if (dc) DeleteDC(dc);
}

// The window over a stand-in document: lines of text as gray bars, the line being typed marked
// across the whole width, its text ending at the caret (red).
SkinBitmap over_document(const SkinPreview& preview, int percent, bool dark) {
    const auto pixels = [percent](int dips) { return MulDiv(dips, percent, 100); };
    const RECT caret = preview.caret_rect;
    RECT area = {};
    UnionRect(&area, &preview.window_rect, &caret);
    area.left = (std::min)(area.left - pixels(12), caret.left - pixels(190));
    area.right = (std::max)(area.right + pixels(24), caret.left + pixels(240));
    area.top -= pixels(24);
    area.bottom += pixels(24);

    const SkinColor paper = dark ? SkinColor{30, 31, 34, 255} : SkinColor{255, 255, 255, 255};
    const SkinColor words = dark ? SkinColor{58, 60, 66, 255} : SkinColor{226, 228, 232, 255};
    const SkinColor line = dark ? SkinColor{72, 64, 30, 255} : SkinColor{255, 243, 184, 255};
    const SkinColor ink = dark ? SkinColor{220, 220, 220, 255} : SkinColor{40, 40, 40, 255};
    const int width = area.right - area.left, height = area.bottom - area.top;
    SkinBitmap canvas = make_skin_bitmap(width, height, paper);
    if (canvas.empty()) return canvas;

    const int caret_x = caret.left - area.left;
    const int caret_top = caret.top - area.top;
    const int caret_bottom = caret.bottom - area.top;
    const int pitch = (std::max)(1, pixels(30));
    int bar = 0;
    for (int y = caret_top % pitch - pitch; y < height; y += pitch, ++bar) {
        if (y + pixels(20) > caret_top - 2 && y < caret_bottom + 2) continue;
        int x = pixels(12);
        for (int word = 0; x < width - pixels(12); ++word) {
            const int length = pixels(30 + (bar * 37 + word * 53) % 70);
            fill(&canvas,
                 {x, y + pixels(7), (std::min)(x + length, width - pixels(12)), y + pixels(13)},
                 words);
            x += length + pixels(8);
        }
    }
    // The caret's line as the decoration rule sees it: 2 pixels more above and below.
    fill(&canvas, {0, caret_top - 2, width, caret_bottom + 2}, line);
    draw_text(&canvas, {0, caret_top, caret_x - pixels(2), caret_bottom}, L"正在输入的这一行", ink,
              pixels(14), true);
    composite_skin_bitmap(&canvas, preview.window, preview.window_rect.left - area.left,
                          preview.window_rect.top - area.top);
    fill(&canvas, {caret_x, caret_top, caret_x + (std::max)(2, pixels(2)), caret_bottom},
         {230, 30, 30, 255});
    return canvas;
}

// ---- files ----

bool make_folders(const std::wstring& folder) {
    for (std::size_t i = 3; i <= folder.size(); ++i) {
        if (i == folder.size() || folder[i] == L'\\') {
            CreateDirectoryW(folder.substr(0, i).c_str(), nullptr);
        }
    }
    const DWORD attributes = GetFileAttributesW(folder.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

std::wstring widen(const std::string& text) {
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    std::wstring result(size > 1 ? size - 1 : 0, L'\0');
    if (!result.empty()) MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, &result[0], size);
    return result;
}

bool write_text(const std::wstring& path, const std::string& text) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written,
                              nullptr) &&
                    written == text.size();
    CloseHandle(file);
    return ok;
}

std::string read_text(const std::wstring& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    const DWORD size = GetFileSize(file, nullptr);
    std::string text(size <= (1u << 20) ? size : 0, '\0');
    DWORD read = 0;
    if (!text.empty() && !ReadFile(file, &text[0], size, &read, nullptr)) read = 0;
    CloseHandle(file);
    text.resize(read);
    return text;
}

// The pictures an earlier preview listed in this folder's layout.json, so that none that is no
// longer made stays to be taken for current. Nothing else is touched.
void remove_earlier_pictures(const std::wstring& folder) {
    const std::string text = read_text(folder + L"layout.json");
    const json document = json::parse(text, nullptr, false);
    if (!document.is_object() || !document.contains("generator") ||
        document["generator"] != kGenerator || !document.contains("states") ||
        !document["states"].is_array()) {
        return;
    }
    for (const json& state : document["states"]) {
        if (!state.is_object() || !state.contains("file") || !state["file"].is_string()) continue;
        const std::string name = state["file"].get<std::string>();
        if (name.find_first_of("\\/:") != std::string::npos || name.size() < 5 ||
            name.compare(name.size() - 4, 4, ".png") != 0 ||
            name.find('@') == std::string::npos) {
            continue;
        }
        DeleteFileW((folder + widen(name)).c_str());
    }
}

json rect_json(const RECT& rect) {
    return json::array({rect.left, rect.top, rect.right, rect.bottom});
}

const char* hidden_zh(SkinHideReason reason) {
    switch (reason) {
    case SkinHideReason::kOtherPlacement: return "placements 不含光标的这一侧";
    case SkinHideReason::kNoCaret: return "拿不到光标位置";
    case SkinHideReason::kCaretLine: return "会挡住正在输入的那一行（caret_overlap: hide）";
    case SkinHideReason::kOffScreen: return "在屏幕外";
    case SkinHideReason::kShown: break;
    }
    return "";
}

const char* hidden_en(SkinHideReason reason) {
    switch (reason) {
    case SkinHideReason::kOtherPlacement: return "\"placements\" leaves out that side";
    case SkinHideReason::kNoCaret: return "there is no caret rectangle";
    case SkinHideReason::kCaretLine:
        return "it would cover the line being typed (caret_overlap: hide)";
    case SkinHideReason::kOffScreen: return "it is off the screen";
    case SkinHideReason::kShown: break;
    }
    return "";
}

}  // namespace

bool write_preview(const PreviewRequest& request, PreviewReport* report) {
    *report = PreviewReport{};
    if (!request.skin.ok() || request.folder.empty() || request.percent.empty()) {
        report->error = "无法预览 / nothing to preview";
        return false;
    }
    std::wstring folder = request.folder;
    if (folder.back() != L'\\') folder += L'\\';
    if (!make_folders(folder.substr(0, folder.size() - 1))) {
        report->error = "无法创建输出文件夹（用 --out 换一个） / cannot create the output folder "
                        "(choose another with --out)";
        return false;
    }

    // The packaged settings, not the user's: the same picture on every computer.
    Config config;
    if (!config.load(data_path("default.json")) || !config.load_themes(data_path("themes.json"))) {
        report->error = "读不到程序的 data\\default.json 或 themes.json / cannot read "
                        "data\\default.json or themes.json of the installation";
        return false;
    }

    remove_earlier_pictures(folder);

    const std::vector<State> states = preview_states(request.skin.package->base == "moon_dark");
    json document;
    document["generator"] = kGenerator;
    document["skin"] = request.skin.package->id;
    document["monitor"] = json::array({1920, 1080});
    document["font_size"] = config.font_size;
    document["states"] = json::array();

    struct Tile {
        std::string label;
        SkinBitmap picture;
    };
    std::vector<std::vector<Tile>> rows;
    // Per decoration: whether any state showed it, and why others did not.
    std::map<std::string, bool> shown;
    std::map<std::string, std::set<SkinHideReason>> reasons;
    bool images_without_d2d = false;
    bool document_saved = false;

    const auto save = [&](const SkinBitmap& bitmap, const std::string& name) {
        if (save_skin_png(bitmap, folder + widen(name))) {
            report->files.push_back(name);
            return true;
        }
        report->error = "无法写入 / cannot write " + name;
        return false;
    };

    for (const State& state : states) {
        rows.emplace_back();
        for (const int percent : request.percent) {
            const std::shared_ptr<const SkinPackage> skin = request.skin.package;
            SkinPreviewState wanted = state.preview;
            wanted.dpi = static_cast<UINT>(MulDiv(96, percent, 100));
            SkinPreview preview;
            std::string error;
            if (!render_skin_preview(config, skin, wanted, &preview, &error)) {
                report->error = "无法绘制 " + state.name + " / cannot draw " + state.name +
                                (error.empty() ? "" : ": " + error);
                return false;
            }
            const std::string file = state.name + "@" + std::to_string(percent) + ".png";
            if (!save(preview.window, file)) return false;
            const SkinBitmap composite = over_document(preview, percent, state.dark);
            if (!document_saved) {
                if (!save(composite, "document.png")) return false;
                document_saved = true;
            }
            rows.back().push_back({state.name + "  " + std::to_string(percent) + "%", composite});

            json entry;
            entry["name"] = state.name;
            entry["file"] = file;
            entry["dpi_percent"] = percent;
            entry["layout"] = wanted.layout;
            entry["dark"] = state.dark;
            entry["per_pixel_alpha"] = preview.layered;
            entry["above_caret"] = preview.above_caret;
            entry["font"] = preview.font;
            entry["box"] = rect_json(preview.box_rect);
            entry["window"] = rect_json(preview.window_rect);
            entry["caret"] = rect_json(preview.caret_rect);
            entry["decorations"] = json::array();
            for (const SkinPreviewDecoration& decoration : preview.decorations) {
                const bool visible = decoration.hidden == SkinHideReason::kShown;
                entry["decorations"].push_back(
                    {{"id", decoration.id},
                     {"layer", decoration.back_layer ? "back" : "top"},
                     {"rect", rect_json(decoration.rect)},
                     {"visible", rect_json(decoration.visible)},
                     {"hidden", skin_hide_reason_name(decoration.hidden)}});
                shown[decoration.id] = shown[decoration.id] || visible;
                if (!visible) reasons[decoration.id].insert(decoration.hidden);
            }
            images_without_d2d = images_without_d2d ||
                                 preview.decorations.size() !=
                                     skin->candidate(wanted.layout).decorations.size();
            document["states"].push_back(std::move(entry));
        }
    }

    // The sheet: a row per state, a column per scale.
    constexpr int kGap = 16, kLabel = 22;
    int width = kGap, height = kGap;
    std::vector<int> columns(request.percent.size(), 0);
    for (const auto& row : rows) {
        int tallest = 0;
        for (std::size_t i = 0; i < row.size(); ++i) {
            columns[i] = (std::max)(columns[i], (std::max)(row[i].picture.width, 200));
            tallest = (std::max)(tallest, row[i].picture.height);
        }
        height += kLabel + tallest + kGap;
    }
    for (const int column : columns) width += column + kGap;
    SkinBitmap sheet = make_skin_bitmap(width, height, {168, 172, 180, 255});
    if (sheet.empty()) {
        report->error = "拼图太大 / the contact sheet is too large";
        return false;
    }
    int y = kGap;
    for (const auto& row : rows) {
        int x = kGap, tallest = 0;
        for (std::size_t i = 0; i < row.size(); ++i) {
            draw_text(&sheet, {x, y, x + columns[i], y + kLabel}, widen(row[i].label).c_str(),
                      {20, 20, 20, 255}, 15);
            composite_skin_bitmap(&sheet, row[i].picture, x, y + kLabel);
            tallest = (std::max)(tallest, row[i].picture.height);
            x += columns[i] + kGap;
        }
        y += kLabel + tallest + kGap;
    }
    if (!save(sheet, "sheet.png")) return false;
    if (!write_text(folder + L"layout.json",
                    document.dump(2, ' ', false, json::error_handler_t::replace) + "\n")) {
        report->error = "无法写入 / cannot write layout.json";
        return false;
    }
    report->files.push_back("layout.json");

    for (const auto& [id, visible] : shown) {
        if (visible) continue;
        std::string zh, en;
        for (const SkinHideReason reason : reasons[id]) {
            zh += (zh.empty() ? "" : "；") + std::string(hidden_zh(reason));
            en += (en.empty() ? "" : "; ") + std::string(hidden_en(reason));
        }
        report->notes.push_back({false, "", "装饰 " + id + " 在所有预览状态里都没有显示：" + zh,
                                 "decoration " + id + " is not shown in any preview state: " + en});
    }
    if (images_without_d2d) {
        report->notes.push_back(
            {false, "", "这台电脑上无法用 Direct2D 绘制：预览里只有颜色和布局",
             "Direct2D is not available here: the preview has only the colors and geometry"});
    }
    return true;
}

}  // namespace skin_tool
}  // namespace cxxime
