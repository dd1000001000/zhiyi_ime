// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The popups beside the candidate box (issue #131): one of each at a time, of one session. A service says what is shown
// and hears the clicks. The windows are the server's, on a thread of their own, or the text service's, in a program the
// server cannot draw over (kClientCapabilityLocalPopups): such a session is told that something changed and gets the
// views with every answer.
//
// Any thread. A service may hold its lock while it calls: nothing here waits for a service or calls one with a lock held.
#ifndef CXXIME_SERVER_POPUP_HOST_H_
#define CXXIME_SERVER_POPUP_HOST_H_

#include <array>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>

#include <windows.h>

#include <cxxime/config.h>
#include <cxxime/popup_views.h>
#include <cxxime/popups/popups.h>

class PopupHost {
public:
    using ClickHandler = std::function<void(std::uint32_t session, cxxime::PopupHit hit)>;

    PopupHost() = default;
    ~PopupHost() { stop(); }
    PopupHost(const PopupHost&) = delete;
    PopupHost& operator=(const PopupHost&) = delete;

    // `notify`: the popups of a session that draws them itself changed. On the host's thread, no lock held.
    bool start(std::function<void(std::uint32_t session)> notify);
    void stop();

    void session_started(std::uint32_t session);  // one that draws the popups itself
    void session_ended(std::uint32_t session);    // any
    void update_config(const cxxime::Config& config);

    // Takes the place of what another session showed. `front`: the window it closes with when another comes to the front.
    // The view's revision is set here.
    void show(std::uint32_t session, cxxime::CorrectionView view, HWND front);
    void show(std::uint32_t session, cxxime::VoiceView view);
    void hide(std::uint32_t session, cxxime::PopupId id);  // nothing when another session's is shown

    // {}: no more calls, and none is running when it returns.
    void on_click(cxxime::PopupId id, ClickHandler handler);
    void clicked(std::uint32_t session, cxxime::PopupId id, cxxime::PopupHit hit);  // in a text service
    cxxime::PopupViews views_for(std::uint32_t session);  // what a session that draws itself is to show now

    void copy_text(std::wstring text);  // to the clipboard, a moment later

private:
    static constexpr std::size_t kPopupCount = 2;  // the PopupIds, from 1

    struct Popup {
        std::uint32_t session = 0;  // 0: not shown
        bool in_program = false;    // the session draws it
        HWND front = nullptr;
        std::uint64_t revision = 0;
        std::uint32_t close_after_ms = 0;
        ClickHandler handler;
        int calls = 0;              // of the handler, running
    };
    struct Presented {
        std::uint32_t session = 0;
        std::uint64_t revision = 0;
    };

    // With the lock.
    Popup* find(cxxime::PopupId id);
    void drop(cxxime::PopupId id);
    // The popup is `session`'s from now on; the revision of its new view.
    std::uint64_t take(cxxime::PopupId id, std::uint32_t session, std::uint32_t close_after_ms, HWND front);
    void choose_drawer(cxxime::PopupId id);  // for its new view
    cxxime::PopupViews drawn_in(std::uint32_t session) const;
    void changed(std::uint32_t session);  // the session's popup, or it lost it to another: it is told
    void wake();                          // the thread: update()

    void click(std::uint32_t session, cxxime::PopupId id, cxxime::PopupHit hit, std::uint64_t revision);

    // The host's thread.
    void run(std::promise<bool> started);
    static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    void update();
    void click_presented(cxxime::PopupId id, cxxime::PopupHit hit);

    std::thread thread_;
    std::function<void(std::uint32_t)> notify_;  // set before the thread starts

    std::mutex mutex_;
    std::condition_variable call_ended_;
    HWND hwnd_ = nullptr;  // gets the thread's messages and owns the clipboard; never shown
    bool update_posted_ = false;
    std::set<std::uint32_t> drawing_sessions_;  // they draw their popups themselves
    std::set<std::uint32_t> to_notify_;
    std::array<Popup, kPopupCount> popups_;
    cxxime::PopupViews views_;                  // of the popups shown, and the style
    std::uint64_t revision_ = 0;                // the last one given: never goes back
    std::wstring to_copy_;
    std::array<Presented, kPopupCount> presented_;  // what update() saw last; only the thread writes it

    std::unique_ptr<cxxime::Popups> windows_;  // the thread's only
};

#endif  // CXXIME_SERVER_POPUP_HOST_H_
