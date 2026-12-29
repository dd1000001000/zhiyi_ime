// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The right-click menu of the taskbar button, drawn by the text service in the programs where Windows shows no menu of
// its own (the search box, Start, Store apps). A window of the server would lie under those. For the mouse only: the keys
// that close it are the text service's.
#ifndef CXXIME_INDICATOR_MENU_H_
#define CXXIME_INDICATOR_MENU_H_

#include <functional>
#include <utility>
#include <vector>

#include <windows.h>

#include <cxxime/ime_menu.h>
#include <cxxime/popups/popup_window.h>

namespace cxxime {

struct IndicatorMenuView {
    std::vector<ImeMenuRow> rows;
    bool chinese = true;  // the rows' language
    bool dark = false;    // as the taskbar
    RECT button = {};     // on the screen, in pixels: the menu stands above it, or below
    LONG x = 0;           // where it was clicked: the menu's left edge
};

class IndicatorMenuContent : public PopupContent {
public:
    RECT anchor() const override { return view.button; }
    bool draw(PopupCanvas& canvas, const PopupPlace& place, PopupHit hover, bool pressed) override;
    POINT position(SIZE size, const PopupPlace& place) const override;
    PopupHit hit(POINT pixel) const override;
    void clear() override;

    IndicatorMenuView view;

private:
    // Of the last picture:
    float scale_ = 1.0f;
    std::vector<std::pair<D2D1_RECT_F, ImeMenuCommand>> rows_;
};

class IndicatorMenu {
public:
    // `chosen`: called when the menu is closed already; it may delete the menu. The others: PopupWindow::Options.
    IndicatorMenu(std::function<void(ImeMenuCommand)> chosen, std::function<bool()> left,
                  std::function<bool(POINT*)> pressed = mouse_presses());

    // In place of one that is open. `owner` and the result: as PopupWindow::show().
    bool show(HWND owner, IndicatorMenuView view);
    void hide() { window_.hide(); }
    bool visible() const { return window_.native_handle() && IsWindowVisible(window_.native_handle()); }
    HWND native_handle() const { return window_.native_handle(); }  // null before it was first shown

private:
    void on_hit(PopupHit hit);

    const std::function<void(ImeMenuCommand)> chosen_;
    IndicatorMenuContent content_;
    PopupWindow window_;
};

}  // namespace cxxime

#endif  // CXXIME_INDICATOR_MENU_H_
