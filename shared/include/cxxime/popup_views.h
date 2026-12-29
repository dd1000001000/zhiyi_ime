// Copyright (c) 2026 Zhiyi IME Contributors. GPL-3.0-only.
//
// The popups beside the candidate box, as plain data (issue #131). zhiyi-server makes the views and draws them
// (cxxime/popups/ in ui), or sends them to a text service that draws them itself (popup_wire.h). Words are in the UI
// language already. What the mouse can be on, or what else a popup tells, is a PopupHit.
#ifndef CXXIME_POPUP_VIEWS_H_
#define CXXIME_POPUP_VIEWS_H_

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <windows.h>

namespace cxxime {

enum class PopupId : std::uint32_t { kCorrection = 1, kVoice = 2 };

enum class PopupTarget : std::uint32_t {
    kNone,
    kClosed,      // it is gone: its time is over, another window came to the front, or its owner took it along
    kCannotShow,  // the text service cannot make the window: the server is to show it
    kStop,
    kChange,
    kApply,
    kCopy,
    kCancel,
    kMenuItem,  // of the taskbar button's menu: its ImeMenuCommand. The text service's own, never sent
};

struct PopupHit {
    PopupTarget target = PopupTarget::kNone;
    std::uint32_t item = 0;  // of kChange: its index; of kMenuItem: its command
    bool operator==(const PopupHit& other) const { return target == other.target && item == other.item; }
};

// The plain colours of the settings: a skin styles the candidate box only.
struct PopupStyle {
    COLORREF background = RGB(255, 255, 255), text = RGB(0, 0, 0);
    COLORREF hint = RGB(102, 102, 102), border = RGB(200, 200, 200);
    COLORREF accent = RGB(0, 103, 192), on_accent = RGB(255, 255, 255);  // the chosen candidate's
    std::wstring font;             // empty: the UI language's own
    std::uint32_t font_size = 14;  // points
    std::string table = "zh-CN";   // the words' language: ui.<table>.json
    std::uint32_t frame_ms = 33;   // style.popup_frame_ms
    std::uint32_t refresh_ms = 1000;  // style.popup_refresh_ms
};

struct CorrectionWords {
    std::wstring apply, cancel, copy;
    std::wstring skip_one, skip_this, restore_this;  // one of several changes; the only or present one; it is off
    std::wstring select, space;                      // the arrow keys' word; the name of the space key
};

// 改错's window.
struct CorrectionView {
    struct Change {
        std::size_t start = 0, length = 0;  // UTF-16 units of CorrectionView::text
        std::wstring text;
        bool on = true;
    };
    std::uint64_t revision = 0;             // greater with every change of the view
    std::uint64_t number = 0;               // of the text: a new one is placed again and begins at the top
    std::wstring text;                      // empty: only the message, as a small box
    std::vector<Change> changes;            // in order; the first nine have a number
    std::size_t done = 0;                   // the text up to here has been looked at, the rest is drawn grey
    bool can_apply = false, can_copy = false;
    int current = -1;                       // index into `changes`: the one the arrow keys are at; -1: none yet
    bool reveal = false;                    // a key was pressed for it: it is scrolled into sight
    std::wstring message;
    bool waiting = false;                   // for the model: more will come
    CorrectionWords words;
    RECT text_on_screen = {};               // pixels
    std::uint32_t close_after_ms = 0;       // 0: stays
};

// The voice bar.
struct VoiceView {
    static constexpr std::size_t kMostLevels = 22;  // as many as the bar draws

    enum class Mode : std::uint32_t { kMessage, kListening, kRecognizing };
    std::uint64_t revision = 0;             // as CorrectionView's
    Mode mode = Mode::kMessage;
    std::wstring label;                     // the message; what is done while recognizing
    std::wstring partial;                   // the text so far; while recognizing the last one, if it stays
    std::wstring time;                      // how long the recording may go on; empty: not said
    std::wstring time_widest;               // the longest `time`, for the room it gets
    std::vector<std::uint8_t> levels;       // the last ones, newest last; 0: nobody speaks
    std::uint32_t level_count = 0;          // of the whole recording
    std::uint32_t close_after_ms = 0;       // as CorrectionView's
};

struct PopupViews {
    PopupStyle style;
    std::optional<CorrectionView> correction;  // none: it is not shown
    std::optional<VoiceView> voice;
    bool any() const { return correction || voice; }
};

}  // namespace cxxime

#endif  // CXXIME_POPUP_VIEWS_H_
