// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Draws 改错's window into a bitmap and says what is under the mouse. In software, as the voice bar: no graphics card to
// depend on. One thread.
#ifndef CXXIME_SERVER_CORRECTION_PAINTER_H_
#define CXXIME_SERVER_CORRECTION_PAINTER_H_

#include <windows.h>

#include <string>
#include <vector>

#include <d2d1.h>
#include <dwrite.h>

#include <cxxime/render_context.h>

#include "correction_ui.h"

struct CorrectionStyle {
    cxxime::Theme theme;
    bool high_contrast = false;
    std::string table = "zh-CN";  // ui.<table>.json
    float scale = 1.0f;           // DPI / 96
    SIZE most = {};               // the largest window without its shadow, pixels
};

class CorrectionPainter {
public:
    enum class Target { kNone, kChange, kApply, kCopy, kCancel };
    struct Hit {
        Target target = Target::kNone;
        std::size_t change = 0;
        bool operator==(const Hit& other) const { return target == other.target && change == other.change; }
    };

    CorrectionPainter();
    ~CorrectionPainter();
    CorrectionPainter(const CorrectionPainter&) = delete;
    CorrectionPainter& operator=(const CorrectionPainter&) = delete;

    // `scroll`: DIPs the text is moved up; put back into its limits. `reveal`: moved so that view.current is seen.
    bool draw(const CorrectionView& view, const CorrectionStyle& style, const Hit& hover, float* scroll, bool reveal = false);
    Hit hit(POINT pixel) const;               // of the picture of draw()
    HDC dc() const { return dc_; }
    SIZE size() const { return size_; }       // with the shadow
    int shadow() const;                       // pixels of it on each side
    const std::uint32_t* pixels() const { return pixels_; }  // BGRA, premultiplied

private:
    struct Button {
        D2D1_RECT_F rect;
        Target target;
    };
    bool make_bitmap(SIZE size);
    void free_bitmap();
    IDWriteTextLayout* make_layout(const std::wstring& text, IDWriteTextFormat* format, float width) const;

    ID2D1Factory* factory_ = nullptr;
    IDWriteFactory* dwrite_ = nullptr;
    ID2D1DCRenderTarget* target_ = nullptr;
    HDC dc_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ old_bitmap_ = nullptr;
    std::uint32_t* pixels_ = nullptr;
    SIZE size_ = {};
    float scale_ = 1.0f;
    // Of the last picture, for hit():
    IDWriteTextLayout* text_ = nullptr;
    D2D1_RECT_F text_rect_ = {};              // what is seen of it
    float scroll_ = 0.0f;
    std::vector<std::pair<std::size_t, int>> run_ends_;  // end of a run in the text, its change
    std::vector<Button> buttons_;
};

#endif  // CXXIME_SERVER_CORRECTION_PAINTER_H_
