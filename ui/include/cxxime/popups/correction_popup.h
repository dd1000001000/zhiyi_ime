// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// 改错's window under the text: the text with its changes, below it the message and the keys, which can be clicked.
#ifndef CXXIME_CORRECTION_POPUP_H_
#define CXXIME_CORRECTION_POPUP_H_

#include <cstddef>
#include <utility>
#include <vector>

#include <wrl/client.h>

#include <cxxime/popups/popup_window.h>

namespace cxxime {

class CorrectionPopup : public PopupContent {
public:
    // True: to be drawn now, not with the next frame.
    bool set(const CorrectionView& view, const PopupStyle& style);
    bool waiting() const { return view_.waiting; }

    RECT anchor() const override { return view_.text_on_screen; }
    bool draw(PopupCanvas& canvas, const PopupPlace& place, PopupHit hover, bool pressed) override;
    POINT position(SIZE size, const PopupPlace& place) const override;
    PopupHit hit(POINT pixel) const override;
    bool scroll(float notches) override;
    std::uint32_t close_after_ms() const override { return view_.close_after_ms; }
    void clear() override;

private:
    struct Button {
        D2D1_RECT_F rect;
        PopupTarget target;
    };

    CorrectionView view_;
    PopupStyle style_;
    float scroll_ = 0.0f;  // DIPs the text is moved up
    bool reveal_ = false;  // view_.reveal, until it is drawn
    // Of the last picture, for hit():
    float scale_ = 1.0f;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> text_;
    D2D1_RECT_F text_rect_ = {};                         // what is seen of it
    std::vector<std::pair<std::size_t, int>> run_ends_;  // end of a run in the text, its change
    std::vector<Button> buttons_;
};

}  // namespace cxxime

#endif  // CXXIME_CORRECTION_POPUP_H_
