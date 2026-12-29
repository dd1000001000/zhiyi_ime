// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The voice bar at the bottom of the screen the focused program is on (docs/voice-input.md). While recording: a
// microphone, a waveform that moves while someone speaks (dots otherwise), the text so far, the seconds left, a stop
// button. Then that the speech is being turned into text, or a short message.
#ifndef CXXIME_VOICE_POPUP_H_
#define CXXIME_VOICE_POPUP_H_

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <string>

#include <cxxime/popups/popup_window.h>

namespace cxxime {

class VoicePopup : public PopupContent {
public:
    // True: to be drawn now, not with the next frame.
    bool set(const VoiceView& view, const PopupStyle& style);
    bool waiting() const { return view_.mode != VoiceView::Mode::kMessage; }

    RECT anchor() const override;
    bool draw(PopupCanvas& canvas, const PopupPlace& place, PopupHit hover, bool pressed) override;
    POINT position(SIZE size, const PopupPlace& place) const override;
    PopupHit hit(POINT pixel) const override;
    std::uint32_t frame_ms() const override { return waiting() ? style_.frame_ms : 0; }
    void frame() override;
    std::uint32_t close_after_ms() const override { return view_.close_after_ms; }
    void clear() override;

private:
    using Bars = std::array<float, VoiceView::kMostLevels>;  // 0..1, newest last

    void find_monitor();
    const std::wstring& fit_partial(float room, const std::function<float(const std::wstring&)>& width_of);

    VoiceView view_;
    PopupStyle style_;
    HMONITOR monitor_ = nullptr;
    std::deque<std::uint8_t> new_levels_;  // not played yet: they come several at a time in a text service
    Bars levels_ = {}, bars_ = {};         // played; as drawn: up at once, down slowly
    float seconds_ = 0.0f;                 // of the moving parts
    // Of the last picture:
    float scale_ = 1.0f;
    D2D1_POINT_2F stop_ = {};              // the stop button's middle
    std::wstring fitted_;                  // the end of view_.partial that has room
    float fitted_room_ = 0.0f, fitted_scale_ = 0.0f;  // for this room; 0: to be found
};

}  // namespace cxxime

#endif  // CXXIME_VOICE_POPUP_H_
