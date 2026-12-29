// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// Issue #128 (style.language_notice): after the user switches the input language, the language switched to stands for a
// moment just below the text caret, one character on a tinted background. The window never takes the focus or a click.
// Used on one thread, whose messages end it: the one with the server's candidate window, or, in the programs the server
// cannot draw over (issue #131), the program's own.
#ifndef CXXIME_LANGUAGE_NOTICE_H_
#define CXXIME_LANGUAGE_NOTICE_H_

#include <windows.h>

#include <cxxime/ime_menu.h>
#include <cxxime/popups/popup_window.h>

namespace cxxime {

struct Config;

struct LanguageNoticeLook {
    const wchar_t* text = L"";
    COLORREF background = 0;
    COLORREF color = 0;  // of the text
};

// `language`: ime_status_language(). `dark`: as the candidate window. In high contrast the system's colours.
LanguageNoticeLook language_notice_look(ImeMenuCommand language, bool dark, bool high_contrast);
bool draw_language_notice(PopupCanvas& canvas, const LanguageNoticeLook& look, float scale);  // `scale`: DPI / 96

class LanguageNotice {
public:
    // By `caret`, in the coordinates of the program's `view`, for what is left of style.language_notice_ms since the tick
    // `since`. Nothing when that is over, or the caret is on no monitor or cannot be one. `owner`: PopupWindow::show().
    void show(HWND owner, HWND view, RECT caret, ImeMenuCommand language, const Config& config, ULONGLONG since);
    void hide() { window_.hide(); }
    HWND native_handle() const { return window_.native_handle(); }  // null before it was first shown

private:
    class Content : public PopupContent {
    public:
        RECT anchor() const override { return caret; }
        bool draw(PopupCanvas& canvas, const PopupPlace& place, PopupHit hover, bool pressed) override;
        POINT position(SIZE size, const PopupPlace& place) const override;
        std::uint32_t close_after_ms() const override { return ms; }
        void clear() override {}

        ImeMenuCommand language = ImeMenuCommand::kChinese;
        RECT caret = {};  // pixels of the screen
        bool dark = false;
        std::uint32_t ms = 0;
    };

    Content content_;
    PopupWindow window_{{L"Zhiyi IME Language", true}, content_};
};

}  // namespace cxxime

#endif  // CXXIME_LANGUAGE_NOTICE_H_
