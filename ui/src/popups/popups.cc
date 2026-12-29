// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
#include <cxxime/popups/popups.h>

namespace cxxime {

Popups::Popups(std::function<void(PopupId, PopupHit)> clicked)
    : correction_({L"Zhiyi IME Correction", false}, [clicked](PopupHit hit) { clicked(PopupId::kCorrection, hit); }),
      voice_({L"Zhiyi IME Voice", false}, [clicked](PopupHit hit) { clicked(PopupId::kVoice, hit); }) {}

template <typename Content, typename View>
bool Popups::present(Popup<Content>& popup, const std::optional<View>& view, const PopupStyle& style, HWND owner, HWND front) {
    if (!view) {
        popup.window.hide();
        return true;
    }
    if (view->revision <= popup.revision) return true;
    popup.revision = view->revision;
    try {
        if (!popup.content.set(*view, style)) return true;
    } catch (...) {  // out of memory: it must not reach the program
        popup.window.hide();
        return false;
    }
    return popup.window.show(owner, front, true);
}

bool Popups::present(const PopupViews& views, HWND owner, HWND front) {
    refresh_ms_ = views.style.refresh_ms;
    const bool correction = present(correction_, views.correction, views.style, owner, front);
    const bool voice = present(voice_, views.voice, views.style, owner, nullptr);
    return correction && voice;
}

void Popups::hide() {
    correction_.window.hide();
    voice_.window.hide();
}

void Popups::forget() {
    hide();
    correction_.revision = voice_.revision = 0;
}

}  // namespace cxxime
