// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The one window of all popups beside the candidate box, in the server and in the text service alike (issue #131). What
// a popup shows, where it stands and what is under the mouse says its PopupContent. The window never takes the focus.
#ifndef CXXIME_POPUP_WINDOW_H_
#define CXXIME_POPUP_WINDOW_H_

#include <cstdint>
#include <functional>

#include <windows.h>

#include <cxxime/popup_views.h>
#include <cxxime/popups/popup_canvas.h>

namespace cxxime {

struct PopupPlace {  // the monitor a popup is on
    RECT work = {};  // its work area
    float scale = 1.0f;  // DPI / 96
    bool high_contrast = false;
};

// Everything in pixels of the screen or of the picture. Used on the window's thread.
class PopupContent {
public:
    virtual ~PopupContent() = default;
    virtual RECT anchor() const = 0;  // what it stands by; its monitor is the popup's
    // Draws the whole popup (canvas.begin() .. end()). False: there is nothing to show.
    virtual bool draw(PopupCanvas& canvas, const PopupPlace& place, PopupHit hover, bool pressed) = 0;
    virtual POINT position(SIZE size, const PopupPlace& place) const = 0;
    virtual PopupHit hit(POINT) const { return {}; }
    virtual bool scroll(float /*notches*/) { return false; }       // true: to be drawn again
    virtual std::uint32_t frame_ms() const { return 0; }           // frame() and drawn again that often; 0: not
    virtual void frame() {}                                        // the next one; draw() alone moves nothing on
    virtual std::uint32_t close_after_ms() const { return 0; }     // 0: stays
    virtual void clear() = 0;                                      // it was hidden: its text goes
};

class PopupWindow {
public:
    struct Options {
        const wchar_t* title;  // tells the popups apart; never shown
        bool click_through;
        // Of a menu, else null: whether a mouse button went down since the last call, and where the mouse is. A press
        // outside closes it.
        std::function<bool(POINT* mouse)> pressed = {};
        // Of a menu, else null: whether the user went elsewhere, which closes it. Asked in place of show()'s `front`.
        std::function<bool()> left = {};
    };
    // `clicked`: a target of the content was clicked, or kClosed: it went by itself, not by hide() or a failed show(). Called
    // last in a message, so it may show, hide or delete the popup. `content` outlives the window.
    PopupWindow(Options options, PopupContent& content, std::function<void(PopupHit)> clicked = {});
    ~PopupWindow();
    PopupWindow(const PopupWindow&) = delete;
    PopupWindow& operator=(const PopupWindow&) = delete;

    // Shows what the content has now. `owner`: a window of this program it stands over, or null. `front`: it closes when
    // another window comes to the front; null: it does not watch. `restart_time`: close_after_ms() counts from now, as
    // always for one that was not shown.
    // False: it could not be shown and is hidden.
    bool show(HWND owner, HWND front, bool restart_time);
    void hide();
    HWND native_handle() const { return hwnd_; }  // made when first shown; again when its owner took it along

    static void unregister_class();

private:
    static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT handle(UINT msg, WPARAM wp, LPARAM lp);
    bool create(HWND owner);
    bool set_owner(HWND owner);
    bool render();
    void redraw();
    void set_timer(UINT_PTR id, UINT ms);
    void update_frames();
    void report(PopupHit hit);
    void close();
    bool left() const;
    void forget_window();
    void clear();
    void notify(DWORD event) const;

    const Options options_;
    PopupContent& content_;
    const std::function<void(PopupHit)> clicked_;
    PopupCanvas canvas_;
    HWND hwnd_ = nullptr;
    HWND front_ = nullptr;
    bool shown_ = false;
    RECT rect_ = {};  // where it was drawn last
    std::uint32_t frame_ms_ = 0;
    PopupHit hover_, pressed_;
    bool tracking_ = false;
};

// For Options::pressed. Asked again and again while the menu is open instead of a hook for the whole system: in a
// sandboxed program Windows shows the buttons only while the program is in front; Options::left covers the rest.
std::function<bool(POINT* mouse)> mouse_presses();

// DPI / 96 of a monitor.
float monitor_scale(HMONITOR monitor);

}  // namespace cxxime

#endif  // CXXIME_POPUP_WINDOW_H_
