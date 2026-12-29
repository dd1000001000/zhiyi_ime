// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Shows the popups beside the candidate box from their views (issue #131): the same in the server and in a text service
// that draws them itself. One thread, whose messages they live on.
#ifndef CXXIME_POPUPS_H_
#define CXXIME_POPUPS_H_

#include <cstdint>
#include <functional>
#include <optional>
#include <utility>

#include <windows.h>

#include <cxxime/popup_views.h>
#include <cxxime/popups/correction_popup.h>
#include <cxxime/popups/popup_window.h>
#include <cxxime/popups/voice_popup.h>

namespace cxxime {

class Popups {
public:
    // `clicked`: as PopupWindow's.
    explicit Popups(std::function<void(PopupId, PopupHit)> clicked);

    // Shows what is in `views` and hides the rest. A view is taken only when its revision is greater than the last one's:
    // an older answer changes nothing, and a message whose time was over does not come back. `owner`: as in
    // PopupWindow::show(), and `front` too, of the correction. False: a window could not be made.
    bool present(const PopupViews& views, HWND owner, HWND front);
    void hide();
    // Hides, and takes any revision again: another server counts from 1, or there was no window to stand over.
    void forget();
    // How often to ask for the views, a view shown waits for something; 0: none does.
    std::uint32_t refresh_ms() const { return correction_.content.waiting() || voice_.content.waiting() ? refresh_ms_ : 0; }

private:
    template <typename Content>
    struct Popup {
        Popup(PopupWindow::Options options, std::function<void(PopupHit)> clicked) : window(options, content, std::move(clicked)) {}
        Content content;
        PopupWindow window;
        std::uint64_t revision = 0;  // the last one taken
    };
    template <typename Content, typename View>
    static bool present(Popup<Content>& popup, const std::optional<View>& view, const PopupStyle& style, HWND owner, HWND front);

    Popup<CorrectionPopup> correction_;
    Popup<VoicePopup> voice_;
    std::uint32_t refresh_ms_ = 0;
};

}  // namespace cxxime

#endif  // CXXIME_POPUPS_H_
